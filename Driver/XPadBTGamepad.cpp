/*
 * XPadBTGamepad: the GameSir G7 Pro over Bluetooth Classic, published as an
 * Xbox Wireless Controller. See XPadBTGamepad.iig.
 *
 * The provider is the IOHIDInterface of the IOHIDUserDevice bluetoothd
 * makes for the pad. It is used the way Apple's IOUserHIDEventService uses
 * its own (HIDDriverKit, disassembled from this Mac's DriverKit runtime):
 * buffers of MaxInputReportSize go into the interface's report pool with
 * AddReportToPool before Open(this, 0, action); each report arrives in one
 * of them through the ReportAvailable action and is handed back with
 * AddReportToPool once read; Stop closes the interface and then cancels
 * the action.
 *
 * Every method runs on the service's default dispatch queue (the report
 * action and get/setReport are delivered there), so the ivars need no
 * locking, and nothing here blocks.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <stdio.h>
#include <string.h>
#include <os/log.h>

#include <DriverKit/IOLib.h>
#include <DriverKit/IOBufferMemoryDescriptor.h>
#include <DriverKit/OSAction.h>
#include <DriverKit/OSCollections.h>
#include <DriverKit/OSData.h>
#include <DriverKit/OSDictionary.h>
#include <HIDDriverKit/IOHIDDeviceKeys.h>
#include <HIDDriverKit/IOHIDInterface.h>

#include "XPadBTGamepad.h"
#include "XPadCommon.h"

static constexpr uint32_t kPoolCount = 4;           /* report buffers lent to the interface */
static constexpr uint32_t kPoolSizeMin = 64;        /* or MaxInputReportSize, if larger */
static constexpr uint32_t kPoolSizeMax = 1024;
static constexpr uint32_t kDefaultIntervalUs = 8000;
static constexpr uint32_t kRawKeep = 16;            /* bytes of each report ID kept to spot changes */
static constexpr uint32_t kRawIDs = 8;              /* report IDs 0..7 tracked (the pad uses 1, 2, 6, 7) */
/* The raw reports logged, so the button mapping can be confirmed from the
 * system log (log stream --predicate 'eventMessage CONTAINS "XPad: GameSir BT"')
 * without Input Monitoring: the first kLogFirst that differ from the last
 * report of their ID, then up to kLogChanges more whose buttons changed
 * (report 7's hat and button bytes, any change of reports 1 and 2). */
static constexpr uint64_t kLogFirst = 40;
static constexpr uint64_t kLogChanges = 200;
static constexpr uint64_t kLogErrors = 10;

struct XPadBTGamepad_IVars {
    IOHIDInterface           *interface;
    bool                      interfaceOpen;
    OSAction                 *reportAction;
    IOBufferMemoryDescriptor *pool[kPoolCount];
    uint8_t                  *poolBytes[kPoolCount];
    uint32_t                  poolSize;

    IOBufferMemoryDescriptor *xboxReport;           /* input report 1, 17 bytes */
    uint8_t                  *xboxBytes;

    xpad_gamesir_bt           pad;
    xpad_state                state;
    bool                      stopping, tornDown;

    uint16_t                  vid, pid;
    uint64_t                  locationID;
    uint32_t                  reportIntervalUs;
    char                      serial[64];

    uint8_t                   raw[kRawIDs][kRawKeep];   /* the last report of each ID */
    uint8_t                   rawLength[kRawIDs];
    uint64_t                  loggedFirst, loggedChanges;
    uint64_t                  reports, reportsById[kRawIDs], reportsOther, ignored;
    uint64_t                  reportErrors, poolErrors, rumbleDropped;
    bool                      idPrepended;
};

bool XPadBTGamepad::init()
{
    if (!super::init()) return false;
    ivars = IONewZero(XPadBTGamepad_IVars, 1);
    return ivars != nullptr;
}

void XPadBTGamepad::free()
{
    if (ivars) {
        for (uint32_t i = 0; i < kPoolCount; i++) OSSafeReleaseNULL(ivars->pool[i]);
        OSSafeReleaseNULL(ivars->reportAction);
        OSSafeReleaseNULL(ivars->xboxReport);
        OSSafeReleaseNULL(ivars->interface);
        IOSafeDeleteNULL(ivars, XPadBTGamepad_IVars, 1);
    }
    super::free();
}

kern_return_t IMPL(XPadBTGamepad, Start)
{
    /* IOUserHIDDevice::Start calls handleStart, then publishes the HID
     * device with newDeviceDescription and newReportDescriptor. */
    kern_return_t ret = Start(provider, SUPERDISPATCH);
    if (ret != kIOReturnSuccess) {
        XPadLog("GameSir BT: Start failed: 0x%x", ret);
        teardown();
        return ret;
    }
    /* IOUserHIDDevice leaves this to the concrete class: without it the
     * kernel's AppleUserHIDDevice stays unregistered and nothing in user
     * space (IOHIDManager, GameController) ever sees the pad. */
    ret = RegisterService();
    if (ret != kIOReturnSuccess) {
        XPadLog("GameSir BT: RegisterService: 0x%x", ret);
        teardown();
        return ret;
    }
    XPadLog("GameSir BT %{public}s: published as Xbox Wireless Controller 045E:0B13", ivars->serial);
    return kIOReturnSuccess;
}

kern_return_t IMPL(XPadBTGamepad, Stop)
{
    XPadLog("GameSir BT %{public}s: stopping after %llu reports (7: %llu, 2: %llu, 1: %llu, 6: %llu, other: %llu; "
            "%llu not taken)", ivars->serial, ivars->reports, ivars->reportsById[7], ivars->reportsById[2],
            ivars->reportsById[1], ivars->reportsById[6], ivars->reportsOther, ivars->ignored);
    teardown();
    return Stop(provider, SUPERDISPATCH);
}

/* Quiesces everything; called once, from Stop or from a failed Start. */
void XPadBTGamepad::teardown()
{
    if (ivars->tornDown) return;
    ivars->tornDown = true;
    ivars->stopping = true;

    /* As IOUserHIDEventService::Stop: Close (no more reports), then cancel
     * the action, which keeps this object alive until it is cancelled. */
    if (ivars->interfaceOpen) {
        kern_return_t ret = ivars->interface->Close(this, 0);
        if (ret != kIOReturnSuccess) XPadLog("GameSir BT: interface Close: 0x%x", ret);
        ivars->interfaceOpen = false;
    }
    XPadCancelAction(&ivars->reportAction);
}

bool XPadBTGamepad::handleStart(IOService *provider)
{
    xpad_state idle;
    kern_return_t ret;

    if (!super::handleStart(provider)) return false;

    ret = XPadCreateBuffer(kIOMemoryDirectionInOut, XPAD_XBOX_INPUT_LEN, &ivars->xboxReport, &ivars->xboxBytes);
    if (ret != kIOReturnSuccess) {
        XPadLog("GameSir BT: input report buffer: 0x%x", ret);
        return false;
    }
    xpad_gamesir_bt_reset(&ivars->pad);
    xpad_state_reset(&idle);
    ivars->state = idle;
    xpad_xbox_build_input(&idle, ivars->xboxBytes, XPAD_XBOX_INPUT_LEN);

    return openInterface(provider);
}

bool XPadBTGamepad::openInterface(IOService *provider)
{
    IOHIDInterface *interface = OSDynamicCast(IOHIDInterface, provider);
    OSDictionary *properties = nullptr;
    uint64_t maxInput = 0;
    const char *transport = nullptr;
    char transportText[24] = "?";
    kern_return_t ret;

    if (!interface) {
        XPadLog("GameSir BT: provider is not an IOHIDInterface");
        return false;
    }
    interface->retain();
    ivars->interface = interface;

    /* Who the pad is: the interface carries the device's HID properties
     * (IOHIDInterface.iig: VendorID, ProductID, Transport, SerialNumber,
     * LocationID, ReportInterval...). The serial number is the pad's
     * Bluetooth address. */
    if (provider->CopyProperties(&properties) == kIOReturnSuccess && properties) {
        const char *serial = OSDictionaryGetStringValue(properties, kIOHIDSerialNumberKey);
        ivars->vid = (uint16_t)OSDictionaryGetUInt64Value(properties, kIOHIDVendorIDKey);
        ivars->pid = (uint16_t)OSDictionaryGetUInt64Value(properties, kIOHIDProductIDKey);
        ivars->locationID = OSDictionaryGetUInt64Value(properties, kIOHIDLocationIDKey);
        ivars->reportIntervalUs = (uint32_t)OSDictionaryGetUInt64Value(properties, kIOHIDReportIntervalKey);
        maxInput = OSDictionaryGetUInt64Value(properties, kIOHIDMaxInputReportSizeKey);
        if (serial) snprintf(ivars->serial, sizeof ivars->serial, "%s", serial);
        transport = OSDictionaryGetStringValue(properties, kIOHIDTransportKey);
        if (transport) snprintf(transportText, sizeof transportText, "%s", transport);
        properties->release();
    }
    if (!ivars->serial[0]) snprintf(ivars->serial, sizeof ivars->serial, "%s", "(no serial)");

    /* The pool: a buffer has to hold the longest input report (13 bytes on
     * this pad, report ID included). */
    ivars->poolSize = maxInput > kPoolSizeMin ? (uint32_t)(maxInput < kPoolSizeMax ? maxInput : kPoolSizeMax)
                                              : kPoolSizeMin;
    for (uint32_t i = 0; i < kPoolCount; i++) {
        ret = XPadCreateBuffer(kIOMemoryDirectionInOut, ivars->poolSize, &ivars->pool[i], &ivars->poolBytes[i]);
        if (ret == kIOReturnSuccess) ret = interface->AddReportToPool(ivars->pool[i]);
        if (ret != kIOReturnSuccess) {
            XPadLog("GameSir BT: report pool %u: 0x%x", i, ret);
            return false;
        }
    }

    ret = CreateActionInterfaceReport(0, &ivars->reportAction);
    if (ret != kIOReturnSuccess) {
        XPadLog("GameSir BT: report action: 0x%x", ret);
        return false;
    }
    ret = interface->Open(this, 0, ivars->reportAction);
    if (ret != kIOReturnSuccess) {
        XPadLog("GameSir BT: interface Open: 0x%x", ret);
        return false;
    }
    ivars->interfaceOpen = true;

    XPadLog("GameSir BT %{public}s: %04x:%04x, Transport %{public}s, location 0x%08llx, MaxInputReportSize %llu, "
            "interval %u us: interface open, %u report buffers of %u bytes", ivars->serial, ivars->vid, ivars->pid,
            transportText, (unsigned long long)ivars->locationID, (unsigned long long)maxInput,
            ivars->reportIntervalUs, kPoolCount, ivars->poolSize);
    return true;
}

void IMPL(XPadBTGamepad, InterfaceReport)
{
    IOBufferMemoryDescriptor *buffer = nullptr;
    const uint8_t *bytes = nullptr;
    uint8_t copy[kPoolSizeMax + 1];
    uint32_t length = reportLength;

    (void)action;

    /* The buffer is one of ours: find its bytes (it maps at the address
     * XPadCreateBuffer got); anything else is copied out. */
    for (uint32_t i = 0; i < kPoolCount; i++) {
        if (report && report == ivars->pool[i]) {
            buffer = ivars->pool[i];
            bytes = ivars->poolBytes[i];
            if (length > ivars->poolSize) length = ivars->poolSize;
            break;
        }
    }
    if (!buffer && report) {
        buffer = OSDynamicCast(IOBufferMemoryDescriptor, report);
        length = (uint32_t)XPadCopyFromDescriptor(report, copy + 1, length < kPoolSizeMax ? length : kPoolSizeMax);
        bytes = copy + 1;
        if (ivars->poolErrors++ < kLogErrors) XPadLog("GameSir BT: a report in a buffer not from the pool");
    }

    if (!ivars->stopping && bytes && length && type == kIOHIDReportTypeInput) {
        xpad_state state;

        /* The buffer starts with the report ID (the pad's descriptor has
         * IDs). If a stack ever strips it, put it back. Whether it did is
         * read from the length (one byte short of the descriptor's for
         * that ID), not from bytes[0]: in a stripped report that is data,
         * report 7's X axis say, and can equal the ID. */
        if (xpad_gamesir_bt_missing_id(reportID, length) && length < kPoolSizeMax) {
            if (bytes != copy + 1) memcpy(copy + 1, bytes, length);
            copy[0] = (uint8_t)reportID;
            bytes = copy;
            length++;
            if (!ivars->idPrepended) {
                ivars->idPrepended = true;
                XPadLog("GameSir BT: report %u came without its ID byte; adding it", reportID);
            }
        }

        ivars->reports++;
        if (bytes[0] < kRawIDs) ivars->reportsById[bytes[0]]++;
        else ivars->reportsOther++;
        logReport(bytes, length, reportID);

        if (xpad_gamesir_bt_parse(&ivars->pad, bytes, length, &state)) {
            ivars->state = state;
            publish(timestamp);
        } else {
            ivars->ignored++;
        }
    }

    /* Back to the pool, or the interface runs out of buffers. */
    if (buffer && ivars->interfaceOpen && !ivars->stopping) {
        kern_return_t ret = ivars->interface->AddReportToPool(buffer);
        if (ret != kIOReturnSuccess && ivars->poolErrors++ < kLogErrors)
            XPadLog("GameSir BT: AddReportToPool: 0x%x", ret);
    }
}

/* Logs a raw report (see kLogFirst / kLogChanges) with what it decodes to. */
void XPadBTGamepad::logReport(const uint8_t *bytes, uint32_t length, uint32_t reportID)
{
    uint8_t id = bytes[0];
    uint32_t keep = length < kRawKeep ? length : kRawKeep;
    bool changed = true, buttons = true;
    char hex[3 * 32 + 4];
    size_t at = 0;

    if (id < kRawIDs) {
        const uint8_t *last = ivars->raw[id];
        uint32_t lastLength = ivars->rawLength[id];

        changed = lastLength != keep || memcmp(last, bytes, keep) != 0;
        if (id == XPAD_GAMESIR_BT_GAMEPAD_ID && lastLength == keep && keep >= 8)
            buttons = memcmp(last + 5, bytes + 5, 3) != 0;     /* hat and the 16 buttons */
        else if (id == XPAD_GAMESIR_BT_MOUSE_ID)
            buttons = false;
        else
            buttons = changed;
        memcpy(ivars->raw[id], bytes, keep);
        ivars->rawLength[id] = (uint8_t)keep;
    }

    if (changed && ivars->loggedFirst < kLogFirst) {
        ivars->loggedFirst++;
    } else if (changed && buttons && ivars->loggedChanges < kLogChanges) {
        ivars->loggedChanges++;
    } else {
        return;
    }

    for (uint32_t i = 0; i < length && i < 32; i++) at += (size_t)snprintf(hex + at, sizeof hex - at, "%02x ", bytes[i]);
    if (length > 32) snprintf(hex + at, sizeof hex - at, "...");
    else if (at) hex[at - 1] = '\0';
    else hex[0] = '\0';

    {
        /* What it decodes to, merged with the reports before it: parsed
         * on a copy of the context (the real parse follows). */
        xpad_gamesir_bt scratch = ivars->pad;
        xpad_state s = {};
        int ok = xpad_gamesir_bt_parse(&scratch, bytes, length, &s);

        XPadLog("GameSir BT raw #%llu id %u (callout %u) len %u: %{public}s -> %{public}s buttons 0x%04x "
                "L %04x,%04x R %04x,%04x LT %u RT %u", ivars->reports, id, reportID, length, hex,
                ok ? "parsed" : "ignored", ok ? s.buttons : 0u, ok ? s.lx : 0u, ok ? s.ly : 0u, ok ? s.rx : 0u,
                ok ? s.ry : 0u, ok ? s.lt : 0u, ok ? s.rt : 0u);
    }
}

void XPadBTGamepad::publish(uint64_t timestamp)
{
    kern_return_t ret;

    if (xpad_xbox_build_input(&ivars->state, ivars->xboxBytes, XPAD_XBOX_INPUT_LEN) != XPAD_XBOX_INPUT_LEN) return;
    if (!timestamp) timestamp = mach_absolute_time();
    ret = handleReport(timestamp, ivars->xboxReport, XPAD_XBOX_INPUT_LEN, kIOHIDReportTypeInput, 0);
    if (ret != kIOReturnSuccess && ivars->reportErrors++ < kLogErrors)
        XPadLog("GameSir BT: handleReport: 0x%x", ret);
}

OSDictionary *XPadBTGamepad::newDeviceDescription()
{
    char source[32];
    XPadIdentity identity = {};
    OSDictionary *description;

    snprintf(source, sizeof source, "GameSir BT %04x:%04x", ivars->vid, ivars->pid);
    identity.source = source;
    identity.locationID = ivars->locationID;
    identity.serial = ivars->serial[0] && ivars->serial[0] != '(' ? ivars->serial : nullptr;
    identity.reportIntervalUs = ivars->reportIntervalUs ? ivars->reportIntervalUs : kDefaultIntervalUs;
    description = XPadCreateXboxDescription(nullptr, &identity);
    if (!description) XPadLog("GameSir BT: no device description");
    return description;
}

OSData *XPadBTGamepad::newReportDescriptor()
{
    return OSData::withBytes(xpad_xbox_desc, XPAD_XBOX_DESC_LEN);
}

kern_return_t XPadBTGamepad::setReport(IOMemoryDescriptor *report,
                                       IOHIDReportType reportType,
                                       IOOptionBits options,
                                       uint32_t completionTimeout,
                                       OSAction *action)
{
    xpad_rumble rumble;
    uint32_t count = 0;
    kern_return_t ret;

    (void)completionTimeout;
    if (XPadParseRumble(report, reportType, options, &rumble, &count, nullptr)) {
        /* Over Bluetooth the pad has no output report but its keyboard
         * LEDs, and ignores GameSir's USB vendor rumble command: a rumble
         * request succeeds and does nothing, so GameController's haptics
         * engine still starts. */
        if (ivars->rumbleDropped++ == 0)
            XPadLog("GameSir BT %{public}s: rumble requested; the pad has no rumble over Bluetooth, ignored",
                    ivars->serial);
        ret = kIOReturnSuccess;
    } else {
        ret = kIOReturnUnsupported;             /* the descriptor has no other output report */
    }
    /* Completed here, success or not: the HIDDriverKit dispatcher does not
     * complete the action of a failed setReport. */
    if (action) CompleteReport(action, ret, ret == kIOReturnSuccess ? count : 0);
    return ret;
}

kern_return_t XPadBTGamepad::getReport(IOMemoryDescriptor *report,
                                       IOHIDReportType reportType,
                                       IOOptionBits options,
                                       uint32_t completionTimeout,
                                       OSAction *action)
{
    uint32_t count = 0;
    kern_return_t ret;

    (void)completionTimeout;
    ret = XPadServeInputReport(report, reportType, options, ivars->xboxBytes, &count);
    if (action) CompleteReport(action, ret, count);
    return ret;
}
