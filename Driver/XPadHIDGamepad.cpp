/*
 * XPadHIDGamepad: GameSir 3537:1022 (HID mode) as an Xbox Wireless
 * Controller. See XPadHIDGamepad.iig and docs/DESIGN.md.
 *
 * Every method here runs on the service's default dispatch queue (the
 * superclass delivers its USB completions there too), so the ivars need no
 * locking.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <os/log.h>

#include <DriverKit/IOLib.h>
#include <DriverKit/IOBufferMemoryDescriptor.h>
#include <DriverKit/IODispatchQueue.h>
#include <DriverKit/IOTimerDispatchSource.h>
#include <DriverKit/OSAction.h>
#include <DriverKit/OSCollections.h>
#include <DriverKit/OSData.h>
#include <DriverKit/OSDictionary.h>
#include <USBDriverKit/IOUSBHostInterface.h>

#include "XPadHIDGamepad.h"
#include "XPadCommon.h"
#include "XPadShare.h"
#include "xpad.h"

/* Output buffers used in turn: the superclass keeps a reference to the one
 * it is sending until the transfer completes, so a new rumble request
 * never rewrites the bytes of one still in flight (GameController's
 * requests are synchronous; four is a wide margin). */
static constexpr uint32_t kRumbleBuffers = 4;

/* Reports that do not parse are dropped; the first few are logged. */
static constexpr uint64_t kLogDropped = 5;

static constexpr uint64_t kTimerLeewayNs = 10 * 1000000ull;
static constexpr long     kStopRetryMs = 100;      /* a stop that failed is sent again this much later */
static constexpr uint32_t kStopRetries = 5;        /* ... at most this many times in a row */

struct XPadHIDGamepad_IVars {
    IOBufferMemoryDescriptor *xboxReport;           /* the translated input report 1, 17 bytes */
    uint8_t                  *xboxBytes;
    IOBufferMemoryDescriptor *rumble[kRumbleBuffers];   /* GameSir output reports, 4 bytes each */
    uint8_t                  *rumbleBytes[kRumbleBuffers];
    uint32_t                  rumbleNext;

    /* Rumble expiry: the GameSir holds a level until told otherwise, a
     * real Xbox pad stops after the report's own play time (100 ms for
     * GameController's, which it re-sends while a haptic plays). At
     * rumbleUntil the driver sends a stop of its own: after a start, when
     * no report followed it; after a stop, once, as a backup (the driver
     * does not see whether the client's stop reached the pad); after a
     * stop of its own that failed, again. Every report from the client
     * moves the deadline. */
    long                      rumbleUntil;          /* XPadNowMs() deadline; 0 = none */
    bool                      rumbleOn;             /* the client's last report was a start */
    uint32_t                  stopRetries;
    IOBufferMemoryDescriptor *stopReport;           /* the GameSir stop, never rewritten */
    uint8_t                  *stopBytes;
    bool                      stopping;
    IODispatchQueue          *queue;
    IOTimerDispatchSource    *rumbleTimer;          /* NULL: no expiry (setup failed) */
    OSAction                 *rumbleTimerAction;
    OSAction                 *stopAction;
    mach_timebase_info_data_t timebase;
    uint64_t                  rumbleExpired;
    XPadMapping               rawInput;             /* the superclass's interrupt-IN buffer */
    uint64_t                  locationID;
    uint64_t                  reports, dropped;
};

bool XPadHIDGamepad::init()
{
    if (!super::init()) return false;
    ivars = IONewZero(XPadHIDGamepad_IVars, 1);
    return ivars != nullptr;
}

void XPadHIDGamepad::free()
{
    if (ivars) {
        XPadMappingReset(&ivars->rawInput);
        OSSafeReleaseNULL(ivars->xboxReport);
        for (uint32_t i = 0; i < kRumbleBuffers; i++) OSSafeReleaseNULL(ivars->rumble[i]);
        OSSafeReleaseNULL(ivars->stopReport);
        OSSafeReleaseNULL(ivars->rumbleTimer);
        OSSafeReleaseNULL(ivars->rumbleTimerAction);
        OSSafeReleaseNULL(ivars->stopAction);
        OSSafeReleaseNULL(ivars->queue);
        IOSafeDeleteNULL(ivars, XPadHIDGamepad_IVars, 1);
    }
    super::free();
}

bool XPadHIDGamepad::handleStart(IOService *provider)
{
    OSDictionary *properties = nullptr;
    xpad_state idle;
    kern_return_t ret;

    if (!super::handleStart(provider)) {
        XPadLog("GameSir HID: superclass handleStart failed");
        return false;
    }

    /* The USB location names the pad when it has no serial number. */
    if (provider->CopyProperties(&properties) == kIOReturnSuccess && properties) {
        ivars->locationID = OSDictionaryGetUInt64Value(properties, "locationID");
        properties->release();
    }

    ret = XPadCreateBuffer(kIOMemoryDirectionInOut, XPAD_XBOX_INPUT_LEN, &ivars->xboxReport, &ivars->xboxBytes);
    if (ret != kIOReturnSuccess) {
        XPadLog("GameSir HID: input report buffer: 0x%x", ret);
        return false;
    }
    /* Until the pad reports, a getReport answers "idle". */
    xpad_state_reset(&idle);
    xpad_xbox_build_input(&idle, ivars->xboxBytes, XPAD_XBOX_INPUT_LEN);

    for (uint32_t i = 0; i < kRumbleBuffers; i++) {
        ret = XPadCreateBuffer(kIOMemoryDirectionOut, XPAD_GAMESIR_HID_OUT_LEN, &ivars->rumble[i],
                               &ivars->rumbleBytes[i]);
        if (ret != kIOReturnSuccess) {
            XPadLog("GameSir HID: rumble buffer: 0x%x", ret);
            return false;
        }
    }

    /* Rumble expiry. Without it the pad still works; only a client that
     * dies mid-haptic could then leave it rumbling. */
    {
        xpad_rumble off = {};

        ret = XPadCreateBuffer(kIOMemoryDirectionOut, XPAD_GAMESIR_HID_OUT_LEN, &ivars->stopReport, &ivars->stopBytes);
        if (ret == kIOReturnSuccess &&
            xpad_gamesir_build_rumble(&off, ivars->stopBytes, XPAD_GAMESIR_HID_OUT_LEN) != XPAD_GAMESIR_HID_OUT_LEN)
            ret = kIOReturnInternalError;
        if (ret == kIOReturnSuccess) ret = mach_timebase_info(&ivars->timebase);
        if (ret == kIOReturnSuccess && !ivars->timebase.numer) ret = kIOReturnError;
        if (ret == kIOReturnSuccess) ret = CopyDispatchQueue(kIOServiceDefaultQueueName, &ivars->queue);
        if (ret == kIOReturnSuccess) ret = CreateActionRumbleStopSent(0, &ivars->stopAction);
        if (ret == kIOReturnSuccess) ret = IOTimerDispatchSource::Create(ivars->queue, &ivars->rumbleTimer);
        if (ret == kIOReturnSuccess) ret = CreateActionRumbleExpired(0, &ivars->rumbleTimerAction);
        if (ret == kIOReturnSuccess) ret = ivars->rumbleTimer->SetHandler(ivars->rumbleTimerAction);
        if (ret != kIOReturnSuccess) {
            XPadLog("GameSir HID: rumble expiry timer: 0x%x (rumble stops only when asked)", ret);
            XPadCancelTimer(&ivars->rumbleTimer);
        }
    }

    XPadLog("GameSir 3537:1022 (HID mode) at 0x%08llx: set up as Xbox Wireless Controller 045E:0B13",
            (unsigned long long)ivars->locationID);
    return true;
}

kern_return_t IMPL(XPadHIDGamepad, Start)
{
    /* IOUserUSBHostHIDDevice::Start calls handleStart and sets the HID
     * device up; RegisterService then publishes it. Start does not call
     * Stop when it fails, so the timer and actions handleStart made are
     * cancelled here. */
    kern_return_t ret = Start(provider, SUPERDISPATCH);
    if (ret != kIOReturnSuccess) {
        XPadLog("GameSir HID: Start failed: 0x%x", ret);
        cancelRumbleExpiry();
        return ret;
    }
    /* IOUserUSBHostHIDDevice leaves this to the concrete class (its Start
     * documentation): without it the kernel's AppleUserHIDDevice stays
     * unregistered, gets no IOHIDInterface, and nothing in user space
     * (IOHIDManager, GameController) ever sees the pad. */
    ret = RegisterService();
    if (ret != kIOReturnSuccess) {
        XPadLog("GameSir HID: RegisterService: 0x%x", ret);
        cancelRumbleExpiry();
        return ret;
    }
    XPadLog("GameSir HID: published as Xbox Wireless Controller 045E:0B13");
    return kIOReturnSuccess;
}

kern_return_t IMPL(XPadHIDGamepad, Stop)
{
    cancelRumbleExpiry();
    return Stop(provider, SUPERDISPATCH);
}

void XPadHIDGamepad::cancelRumbleExpiry()
{
    if (ivars->stopping) return;
    ivars->stopping = true;
    ivars->rumbleUntil = 0;
    XPadCancelTimer(&ivars->rumbleTimer);
    /* An action keeps its target (this object) alive until it is cancelled;
     * a completion that lands on a cancelled one is dropped. */
    XPadCancelAction(&ivars->rumbleTimerAction);
    XPadCancelAction(&ivars->stopAction);
}

/* The deadline is in mach_absolute_time ticks (kIOTimerClockMachAbsoluteTime,
 * as in XPadGIPGamepad). A new WakeAtTime replaces the previous one. */
void XPadHIDGamepad::armRumbleTimer(long now)
{
    uint64_t ns, leeway;

    if (!ivars->rumbleTimer || ivars->stopping || !ivars->rumbleUntil) return;
    ns = ivars->rumbleUntil > now ? (uint64_t)(ivars->rumbleUntil - now) * 1000000ull : 0;
    leeway = kTimerLeewayNs * ivars->timebase.denom / ivars->timebase.numer;
    ivars->rumbleTimer->WakeAtTime(kIOTimerClockMachAbsoluteTime,
                                   mach_absolute_time() + ns * ivars->timebase.denom / ivars->timebase.numer,
                                   leeway);
}

void IMPL(XPadHIDGamepad, RumbleExpired)
{
    long now = XPadNowMs();

    (void)action;
    (void)time;
    if (ivars->stopping || !ivars->rumbleUntil) return;     /* stopped, or nothing due */
    if (now < ivars->rumbleUntil) {                         /* woke early (leeway), or moved */
        armRumbleTimer(now);
        return;
    }
    ivars->rumbleUntil = 0;
    if (ivars->rumbleOn && ivars->rumbleExpired++ < kLogDropped)
        XPadLog("GameSir HID: rumble expired with no stop: motors stopped");
    ivars->rumbleOn = false;
    /* XPadGameSirKeys sends it (and sends it again while the pipe fails). */
    XPadRumblePost(ivars->locationID, 0, 0);
}

void IMPL(XPadHIDGamepad, RumbleStopSent)
{
    (void)action;
    (void)actualByteCount;
    if (ivars->stopping) return;
    if (status == kIOReturnSuccess) {
        ivars->stopRetries = 0;
        return;
    }
    XPadLog("GameSir HID: rumble stop: 0x%x", status);
    /* Sent again unless the client asked for something since (its report
     * moved the deadline) or this keeps failing. */
    if (ivars->rumbleUntil || ivars->stopRetries >= kStopRetries) return;
    ivars->stopRetries++;
    ivars->rumbleUntil = XPadNowMs() + kStopRetryMs;
    armRumbleTimer(XPadNowMs());
}

OSDictionary *XPadHIDGamepad::newDeviceDescription()
{
    OSDictionary *base = super::newDeviceDescription();   /* the pad's own: VID/PID, strings, interval */
    XPadIdentity identity = {};
    OSDictionary *description;

    identity.source = "GameSir 3537:1022";
    identity.locationID = ivars->locationID;
    identity.serial = nullptr;                              /* keep the pad's, if any */
    identity.reportIntervalUs = 0;                          /* keep the pad's */
    description = XPadCreateXboxDescription(base, &identity);
    OSSafeReleaseNULL(base);
    if (!description) XPadLog("GameSir HID: no device description");
    return description;
}

OSData *XPadHIDGamepad::newReportDescriptor()
{
    return OSData::withBytes(xpad_xbox_desc, XPAD_XBOX_DESC_LEN);
}

kern_return_t XPadHIDGamepad::handleReport(uint64_t timestamp,
                                           IOMemoryDescriptor *report,
                                           uint32_t reportLength,
                                           IOHIDReportType reportType,
                                           IOOptionBits options)
{
    xpad_state state;
    size_t length;

    if (reportType != kIOHIDReportTypeInput)
        return super::handleReport(timestamp, report, reportLength, reportType, options);

    if (!XPadMappingGet(&ivars->rawInput, report)) {
        XPadLog("GameSir HID: cannot map the input report");
        return kIOReturnNoMemory;
    }
    length = reportLength < ivars->rawInput.length ? reportLength : (size_t)ivars->rawInput.length;

    /* A report the pad's layout does not explain is dropped, not forwarded:
     * passing it on would be read at Xbox offsets. */
    if (!xpad_gamesir_parse(ivars->rawInput.bytes, length, &state)) {
        if (ivars->dropped++ < kLogDropped) XPadLog("GameSir HID: dropped a %zu-byte input report", length);
        return kIOReturnSuccess;
    }
    /* The Share button comes on interface 1 (XPadGameSirKeys). The pad
     * streams this report continuously, so a change shows within a report. */
    if (XPadShareGet(ivars->locationID)) state.buttons |= XPAD_BTN_SHARE;
    if (xpad_xbox_build_input(&state, ivars->xboxBytes, XPAD_XBOX_INPUT_LEN) != XPAD_XBOX_INPUT_LEN)
        return kIOReturnInternalError;
    ivars->reports++;
    return super::handleReport(timestamp, ivars->xboxReport, XPAD_XBOX_INPUT_LEN, kIOHIDReportTypeInput, options);
}

kern_return_t XPadHIDGamepad::setReport(IOMemoryDescriptor *report,
                                        IOHIDReportType reportType,
                                        IOOptionBits options,
                                        uint32_t completionTimeout,
                                        OSAction *action)
{
    xpad_rumble rumble;
    uint32_t count = 0, playMs = 0;

    (void)completionTimeout;

    if (XPadParseRumble(report, reportType, options, &rumble, &count, &playMs)) {
        long now = XPadNowMs();

        /* A start sets the expiry to its play time plus slack; a stop sets
         * a backup stop after the slack. */
        ivars->rumbleOn = (rumble.strong | rumble.weak | rumble.lt | rumble.rt) != 0;
        ivars->rumbleUntil = now + (ivars->rumbleOn ? (long)playMs : 0) + kXPadRumbleSlackMs;
        ivars->stopRetries = 0;
        armRumbleTimer(now);
        /* Interface 0's own output report (4 bytes, LED usages) does not
         * rumble the pad; GameSir's vendor command on interface 1 does,
         * sent by XPadGameSirKeys (XPadShare.h). The trigger motors have
         * no command of their own (SDL dropped GameSir trigger rumble). */
        XPadRumblePost(ivars->locationID, (uint8_t)(rumble.strong * 255u / 100u),
                       (uint8_t)(rumble.weak * 255u / 100u));
        if (action) CompleteReport(action, kIOReturnSuccess, count);
        return kIOReturnSuccess;
    }

    /* The Xbox descriptor has no other output or feature report. The
     * HIDDriverKit dispatcher does not complete the action when setReport
     * fails, so it is completed here or the caller would wait for it. */
    if (action) CompleteReport(action, kIOReturnUnsupported, 0);
    return kIOReturnUnsupported;
}

kern_return_t XPadHIDGamepad::getReport(IOMemoryDescriptor *report,
                                        IOHIDReportType reportType,
                                        IOOptionBits options,
                                        uint32_t completionTimeout,
                                        OSAction *action)
{
    uint32_t count = 0;
    kern_return_t ret;

    (void)completionTimeout;
    /* Never forwarded to the pad: its own reports mean nothing in the
     * Xbox descriptor's terms. */
    ret = XPadServeInputReport(report, reportType, options, ivars->xboxBytes, &count);
    if (action) CompleteReport(action, ret, count);
    return ret;
}
