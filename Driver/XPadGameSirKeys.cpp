/*
 * XPadGameSirKeys: the GameSir's Share button from interface 1. See
 * XPadGameSirKeys.iig and XPadShare.h.
 *
 * Every method runs on the service's default dispatch queue (the pipe
 * completions are delivered there too), so the ivars need no locking.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <stdio.h>
#include <string.h>
#include <os/log.h>

#include <DriverKit/IOLib.h>
#include <DriverKit/IOBufferMemoryDescriptor.h>
#include <DriverKit/IODispatchQueue.h>
#include <DriverKit/IOTimerDispatchSource.h>
#include <DriverKit/OSAction.h>
#include <DriverKit/OSCollections.h>
#include <DriverKit/OSDictionary.h>
#include <USBDriverKit/AppleUSBDescriptorParsing.h>
#include <USBDriverKit/IOUSBHostDevice.h>
#include <USBDriverKit/IOUSBHostInterface.h>
#include <USBDriverKit/IOUSBHostPipe.h>
#include <USBDriverKit/USBDriverKitDefs.h>

#include "XPadGameSirKeys.h"
#include "XPadCommon.h"
#include "XPadShare.h"

static constexpr uint32_t kReadCount = 2;           /* interrupt-IN transfers always queued */
static constexpr uint32_t kReadSize = 64;           /* the endpoint's packet; reports are 5..13 bytes */
static constexpr uint32_t kMaxErrorsInRow = 8;
static constexpr uint64_t kLogEvents = 10;

/* Interface 1's keyboard report: ID 3, modifiers, a constant byte, then
 * ten key codes (an array of HID keyboard usages). The Share button is
 * Print Screen. */
static constexpr uint8_t  kKeyboardReportID = 0x03;
static constexpr uint32_t kFirstKey = 3;
static constexpr uint8_t  kKeyShare = 0x46;         /* Keyboard PrintScreen */

/* GameSir's rumble command (SDL_hidapi_gamesir.c): 64 bytes, A2 03, then
 * the low- and high-frequency motor levels 0..255, the rest zero. */
static constexpr uint32_t kCommandSize = 64;
static constexpr uint8_t  kCommand = 0xA2;
static constexpr uint8_t  kCommandRumble = 0x03;
static constexpr uint64_t kTickNs = 20 * 1000000ull;
static constexpr uint64_t kTickLeewayNs = 5 * 1000000ull;

struct XPadGameSirKeys_IVars {
    IOUSBHostInterface       *interface;
    IOUSBHostPipe            *inPipe;
    IOUSBHostPipe            *outPipe;              /* NULL: no rumble */
    IOBufferMemoryDescriptor *writeBuffer;          /* the dext's own allocation (see XPadGIPGamepad) */
    uint8_t                  *writeBytes;
    OSAction                 *writeAction;
    bool                      writeBusy;
    uint32_t                  sentSeq, inFlightSeq;
    uint32_t                  writeErrorsInRow;
    IODispatchQueue          *queue;
    IOTimerDispatchSource    *timer;
    OSAction                 *timerAction;
    mach_timebase_info_data_t timebase;
    IOBufferMemoryDescriptor *readBuffer[kReadCount];
    XPadMapping               readMap[kReadCount];
    OSAction                 *readAction[kReadCount];
    uint32_t                  readsQueued;
    uint32_t                  readErrors;
    uint64_t                  locationID;
    bool                      interfaceOpen;
    bool                      stopping;
    bool                      tornDown;
    bool                      share;
    uint64_t                  shareEvents, failures;
    uint8_t                   otherReports[256];    /* probe: reports logged, by ID */
};

bool XPadGameSirKeys::init()
{
    if (!super::init()) return false;
    ivars = IONewZero(XPadGameSirKeys_IVars, 1);
    return ivars != nullptr;
}

void XPadGameSirKeys::free()
{
    if (ivars) {
        for (uint32_t i = 0; i < kReadCount; i++) {
            XPadMappingReset(&ivars->readMap[i]);
            OSSafeReleaseNULL(ivars->readBuffer[i]);
            OSSafeReleaseNULL(ivars->readAction[i]);
        }
        OSSafeReleaseNULL(ivars->inPipe);
        OSSafeReleaseNULL(ivars->outPipe);
        OSSafeReleaseNULL(ivars->writeBuffer);
        OSSafeReleaseNULL(ivars->writeAction);
        OSSafeReleaseNULL(ivars->timer);
        OSSafeReleaseNULL(ivars->timerAction);
        OSSafeReleaseNULL(ivars->queue);
        OSSafeReleaseNULL(ivars->interface);
        IOSafeDeleteNULL(ivars, XPadGameSirKeys_IVars, 1);
    }
    super::free();
}

kern_return_t IMPL(XPadGameSirKeys, Start)
{
    kern_return_t ret = Start(provider, SUPERDISPATCH);

    if (ret != kIOReturnSuccess) return ret;
    if (!openInterface(provider)) {
        teardown();
        return kIOReturnError;
    }
    /* XPadShare's slots outlive the services: a level posted before this
     * instance started (by an XPadHIDGamepad that stopped before its expiry
     * posted the stop, then the pad replugged or went to XInput mode, where
     * nothing posts) is not sent. Only posts made from now on are. */
    {
        uint8_t low, high;
        ivars->sentSeq = XPadRumbleRead(ivars->locationID, &low, &high);
    }
    for (uint32_t i = 0; i < kReadCount; i++) {
        ret = submitRead(i);
        if (ret == kIOReturnSuccess) {
            ivars->readsQueued++;
        } else {
            XPadLog("GameSir keys: read %u: AsyncIO: 0x%x", i, ret);
        }
    }
    if (!ivars->readsQueued) {
        teardown();
        return kIOReturnError;
    }
    armTimer();
    XPadLog("GameSir keys (interface 1) at 0x%08llx: reading the Share button%s",
            (unsigned long long)ivars->locationID, ivars->outPipe ? ", sending rumble" : "");
    return kIOReturnSuccess;
}

kern_return_t IMPL(XPadGameSirKeys, Stop)
{
    teardown();
    return Stop(provider, SUPERDISPATCH);
}

/* Quiesces everything; once, from Stop or from a failed Start. */
void XPadGameSirKeys::teardown()
{
    if (ivars->tornDown) return;
    ivars->tornDown = true;
    ivars->stopping = true;

    XPadShareSet(ivars->locationID, false);
    XPadCancelTimer(&ivars->timer);
    if (ivars->inPipe) ivars->inPipe->Abort(kIOUSBAbortAsynchronous, kIOReturnAborted, nullptr);
    if (ivars->outPipe) ivars->outPipe->Abort(kIOUSBAbortAsynchronous, kIOReturnAborted, nullptr);
    if (ivars->interfaceOpen) {
        ivars->interface->Close(this, 0);
        ivars->interfaceOpen = false;
    }
    /* An action keeps its target (this object) alive until it is cancelled. */
    for (uint32_t i = 0; i < kReadCount; i++) {
        XPadCancelAction(&ivars->readAction[i]);
    }
    XPadCancelAction(&ivars->writeAction);
    XPadCancelAction(&ivars->timerAction);
}

bool XPadGameSirKeys::openInterface(IOService *provider)
{
    IOUSBHostInterface *interface = OSDynamicCast(IOUSBHostInterface, provider);
    IOUSBHostDevice *device = nullptr;
    const IOUSBConfigurationDescriptor *config;
    const IOUSBInterfaceDescriptor *descriptor;
    const IOUSBEndpointDescriptor *endpoint = nullptr;
    uint8_t inAddress = 0, outAddress = 0;
    kern_return_t ret;

    if (!interface) {
        XPadLog("GameSir keys: provider is not an IOUSBHostInterface");
        return false;
    }
    interface->retain();
    ivars->interface = interface;

    /* The pad's location: XPadHIDGamepad keys the Share button by it too. */
    if (interface->CopyDevice(&device) == kIOReturnSuccess && device) {
        OSDictionary *properties = nullptr;
        if (device->CopyProperties(&properties) == kIOReturnSuccess && properties) {
            ivars->locationID = OSDictionaryGetUInt64Value(properties, "locationID");
            properties->release();
        }
        device->release();
    }

    ret = interface->Open(this, 0, nullptr);
    if (ret != kIOReturnSuccess) {
        XPadLog("GameSir keys: interface Open: 0x%x", ret);
        return false;
    }
    ivars->interfaceOpen = true;

    config = interface->CopyConfigurationDescriptor();
    descriptor = config ? interface->GetInterfaceDescriptor(config) : nullptr;
    if (descriptor) {
        while ((endpoint = IOUSBGetNextEndpointDescriptor(config, descriptor,
                                                          reinterpret_cast<const IOUSBDescriptorHeader *>(endpoint)))) {
            if (IOUSBGetEndpointType(endpoint) != kIOUSBEndpointTypeInterrupt) continue;
            if (IOUSBGetEndpointDirection(endpoint) == kIOUSBEndpointDirectionIn) {
                if (!inAddress) inAddress = IOUSBGetEndpointAddress(endpoint);
            } else if (!outAddress) {
                outAddress = IOUSBGetEndpointAddress(endpoint);
            }
        }
    }
    if (config) IOUSBHostFreeDescriptor(config);
    if (!inAddress) {
        XPadLog("GameSir keys: no interrupt IN endpoint");
        return false;
    }
    ret = interface->CopyPipe(inAddress, &ivars->inPipe);
    if (ret != kIOReturnSuccess || !ivars->inPipe) {
        XPadLog("GameSir keys: CopyPipe(0x%02x): 0x%x", inAddress, ret);
        return false;
    }

    /* IN buffers from the interface, read through their own mapping (the
     * GIP driver's IN buffers are made the same way and read fine). */
    for (uint32_t i = 0; i < kReadCount; i++) {
        ret = interface->CreateIOBuffer(kIOMemoryDirectionIn, kReadSize, &ivars->readBuffer[i]);
        if (ret == kIOReturnSuccess && ivars->readBuffer[i]) ret = ivars->readBuffer[i]->SetLength(kReadSize);
        if (ret == kIOReturnSuccess && !XPadMappingGet(&ivars->readMap[i], ivars->readBuffer[i]))
            ret = kIOReturnNoMemory;
        if (ret == kIOReturnSuccess) ret = CreateActionReadComplete(sizeof(uint32_t), &ivars->readAction[i]);
        if (ret != kIOReturnSuccess) {
            XPadLog("GameSir keys: read %u setup: 0x%x", i, ret);
            return false;
        }
        *static_cast<uint32_t *>(ivars->readAction[i]->GetReference()) = i;
    }

    /* Rumble: optional, the Share button works without it. */
    if (outAddress) {
        ret = interface->CopyPipe(outAddress, &ivars->outPipe);
        if (ret == kIOReturnSuccess)
            ret = XPadCreateBuffer(kIOMemoryDirectionOut, kCommandSize, &ivars->writeBuffer, &ivars->writeBytes);
        if (ret == kIOReturnSuccess) ret = CreateActionWriteComplete(0, &ivars->writeAction);
        if (ret == kIOReturnSuccess) ret = mach_timebase_info(&ivars->timebase);
        if (ret == kIOReturnSuccess && !ivars->timebase.numer) ret = kIOReturnError;
        if (ret == kIOReturnSuccess) ret = CopyDispatchQueue(kIOServiceDefaultQueueName, &ivars->queue);
        if (ret == kIOReturnSuccess) ret = IOTimerDispatchSource::Create(ivars->queue, &ivars->timer);
        if (ret == kIOReturnSuccess) ret = CreateActionTimerFired(0, &ivars->timerAction);
        if (ret == kIOReturnSuccess) ret = ivars->timer->SetHandler(ivars->timerAction);
        if (ret != kIOReturnSuccess) {
            XPadLog("GameSir keys: rumble setup (OUT 0x%02x): 0x%x", outAddress, ret);
            OSSafeReleaseNULL(ivars->outPipe);
            XPadCancelTimer(&ivars->timer);
        }
    }
    return true;
}

void XPadGameSirKeys::armTimer()
{
    uint64_t tick, leeway;

    if (!ivars->timer || ivars->stopping || !ivars->timebase.numer) return;
    tick = kTickNs * ivars->timebase.denom / ivars->timebase.numer;
    leeway = kTickLeewayNs * ivars->timebase.denom / ivars->timebase.numer;
    ivars->timer->WakeAtTime(kIOTimerClockMachAbsoluteTime, mach_absolute_time() + tick, leeway);
}

void IMPL(XPadGameSirKeys, TimerFired)
{
    (void)action;
    (void)time;
    if (ivars->stopping) return;
    sendRumble();
    armTimer();
}

void XPadGameSirKeys::sendRumble()
{
    uint8_t low, high;
    uint32_t seq;
    kern_return_t ret;

    if (!ivars->outPipe || ivars->writeBusy || ivars->stopping) return;
    seq = XPadRumbleRead(ivars->locationID, &low, &high);
    if (!seq || seq == ivars->sentSeq) return;

    memset(ivars->writeBytes, 0, kCommandSize);
    ivars->writeBytes[0] = kCommand;
    ivars->writeBytes[1] = kCommandRumble;
    ivars->writeBytes[2] = low;
    ivars->writeBytes[3] = high;
    ret = ivars->outPipe->AsyncIO(ivars->writeBuffer, kCommandSize, ivars->writeAction, 0);
    if (ret == kIOReturnSuccess) {
        ivars->writeBusy = true;
        ivars->inFlightSeq = seq;
    } else if (ivars->failures++ < kLogEvents) {
        XPadLog("GameSir keys: rumble AsyncIO: 0x%x", ret);     /* tried again on the next tick */
    }
}

void IMPL(XPadGameSirKeys, WriteComplete)
{
    (void)action;
    (void)actualByteCount;
    (void)completionTimestamp;

    ivars->writeBusy = false;
    if (ivars->stopping) return;
    if (status == kIOReturnSuccess) {
        ivars->sentSeq = ivars->inFlightSeq;            /* a newer post is sent on the next tick */
        ivars->writeErrorsInRow = 0;
        return;
    }
    /* Not sent: sentSeq stays, so the next tick sends the latest level
     * again. Any error but a timeout halts the endpoint: clear it, a
     * bounded number of times in a row. */
    if (ivars->failures++ < kLogEvents) XPadLog("GameSir keys: rumble write: 0x%x", status);
    if (status != kIOReturnAborted && status != kIOReturnNoDevice && ++ivars->writeErrorsInRow <= kMaxErrorsInRow)
        (void)ivars->outPipe->ClearStall(true);
    if (ivars->writeErrorsInRow > kMaxErrorsInRow) ivars->sentSeq = ivars->inFlightSeq;   /* give up on this one */
}

kern_return_t XPadGameSirKeys::submitRead(uint32_t index)
{
    /* No timeout, and never cancelled while the pad is in use. */
    return ivars->inPipe->AsyncIO(ivars->readBuffer[index], kReadSize, ivars->readAction[index], 0);
}

void IMPL(XPadGameSirKeys, ReadComplete)
{
    uint32_t *reference = action ? static_cast<uint32_t *>(action->GetReference()) : nullptr;
    uint32_t index = reference ? *reference : kReadCount;
    kern_return_t ret;

    (void)completionTimestamp;
    if (index >= kReadCount) return;
    if (ivars->stopping) {
        ivars->readsQueued--;
        return;
    }

    switch (status) {
    case kIOReturnSuccess: {
        const uint8_t *report = ivars->readMap[index].bytes;
        uint32_t length = actualByteCount < ivars->readMap[index].length ? actualByteCount
                                                                         : (uint32_t)ivars->readMap[index].length;

        ivars->readErrors = 0;
        /* Probe: what else the interface sends, the first few of each ID. */
        if (report && length && report[0] != kKeyboardReportID && ivars->otherReports[report[0]] < 5) {
            char hex[3 * kReadSize + 1] = "";
            size_t k = 0;

            ivars->otherReports[report[0]]++;
            for (uint32_t i = 0; i < length && k + 4 <= sizeof hex; i++)
                k += (size_t)snprintf(hex + k, sizeof hex - k, "%02x ", report[i]);
            XPadLog("GameSir keys: report %02x, %u bytes: %{public}s", report[0], length, hex);
        }
        if (report && length > kFirstKey && report[0] == kKeyboardReportID) {
            bool share = false;
            for (uint32_t i = kFirstKey; i < length; i++) {
                if (report[i] == kKeyShare) share = true;
            }
            if (share != ivars->share) {
                ivars->share = share;
                XPadShareSet(ivars->locationID, share);
                if (ivars->shareEvents++ < kLogEvents) XPadLog("GameSir keys: Share %s", share ? "down" : "up");
            }
        }
        break;
    }
    case kIOReturnNoDevice:
        ivars->readsQueued--;
        return;
    case kIOReturnAborted:
        /* Not a teardown (that sets stopping first): read again, counted. */
        if (++ivars->readErrors > kMaxErrorsInRow) {
            ivars->readsQueued--;
            return;
        }
        break;
    default:
        /* Any error but a timeout leaves the endpoint halted: clear it and
         * read on, a bounded number of times (as XPadGIPGamepad does). */
        if (ivars->failures++ < kLogEvents) XPadLog("GameSir keys: read %u failed: 0x%x", index, status);
        if (++ivars->readErrors > kMaxErrorsInRow) {
            ivars->readsQueued--;
            return;
        }
        ret = ivars->inPipe->ClearStall(true);
        if (ret != kIOReturnSuccess && ivars->failures < kLogEvents) XPadLog("GameSir keys: ClearStall: 0x%x", ret);
        break;
    }

    ret = submitRead(index);
    if (ret != kIOReturnSuccess) {
        ivars->readsQueued--;
        if (ivars->failures++ < kLogEvents) XPadLog("GameSir keys: read %u: AsyncIO: 0x%x", index, ret);
    }
}
