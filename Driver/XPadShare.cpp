/*
 * XPadMac driver: Share-button state per pad. See XPadShare.h.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "XPadShare.h"

namespace {

constexpr int kSlots = 16;          /* pads plugged in at once, far more than needed */

struct Slot {
    uint64_t location;              /* 0 = free; claimed once, then kept */
    uint32_t pressed;
    uint32_t rumble;                /* sequence << 16 | low << 8 | high: one atomic word */
};

Slot slots[kSlots];

Slot *find(uint64_t location, bool claim)
{
    for (int i = 0; i < kSlots; i++) {
        if (__atomic_load_n(&slots[i].location, __ATOMIC_ACQUIRE) == location) return &slots[i];
    }
    if (!claim) return nullptr;
    for (int i = 0; i < kSlots; i++) {
        uint64_t expected = 0;
        if (__atomic_compare_exchange_n(&slots[i].location, &expected, location, false, __ATOMIC_ACQ_REL,
                                        __ATOMIC_ACQUIRE))
            return &slots[i];
        if (expected == location) return &slots[i];     /* claimed by someone else meanwhile */
    }
    return nullptr;
}

} // namespace

void XPadShareSet(uint64_t locationID, bool pressed)
{
    Slot *slot;

    if (!locationID) return;
    slot = find(locationID, pressed);       /* a release needs no new slot */
    if (slot) __atomic_store_n(&slot->pressed, pressed ? 1u : 0u, __ATOMIC_RELEASE);
}

bool XPadShareGet(uint64_t locationID)
{
    Slot *slot;

    if (!locationID) return false;
    slot = find(locationID, false);
    return slot && __atomic_load_n(&slot->pressed, __ATOMIC_ACQUIRE) != 0;
}

void XPadRumblePost(uint64_t locationID, uint8_t lowFrequency, uint8_t highFrequency)
{
    Slot *slot;
    uint32_t old, value;

    if (!locationID) return;
    slot = find(locationID, true);
    if (!slot) return;
    old = __atomic_load_n(&slot->rumble, __ATOMIC_ACQUIRE);
    do {
        uint32_t seq = ((old >> 16) + 1u) & 0xFFFFu;
        if (!seq) seq = 1;
        value = seq << 16 | (uint32_t)lowFrequency << 8 | highFrequency;
    } while (!__atomic_compare_exchange_n(&slot->rumble, &old, value, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE));
}

uint32_t XPadRumbleRead(uint64_t locationID, uint8_t *lowFrequency, uint8_t *highFrequency)
{
    Slot *slot;
    uint32_t value;

    *lowFrequency = *highFrequency = 0;
    if (!locationID) return 0;
    slot = find(locationID, false);
    if (!slot) return 0;
    value = __atomic_load_n(&slot->rumble, __ATOMIC_ACQUIRE);
    *lowFrequency = (uint8_t)(value >> 8);
    *highFrequency = (uint8_t)value;
    return value >> 16;
}
