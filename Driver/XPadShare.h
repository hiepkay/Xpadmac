/*
 * XPadMac driver: the GameSir's Share button, handed from one interface's
 * driver to the other's.
 *
 * In its HID mode (3537:1022) the GameSir G7 Pro reports its gamepad on
 * interface 0 but its Share (screenshot) button on interface 1, as the
 * keyboard key Print Screen (usage 0x46) in a report macOS cannot parse.
 * XPadGameSirKeys (interface 1) records the button here and XPadHIDGamepad
 * (interface 0) reads it into the Xbox report's Share bit, which macOS
 * takes for the Xbox Series Share button (a screenshot, by default).
 *
 * The two run in one process (IOUserServerOneProcess in Info.plist) but on
 * their own dispatch queues: the table is lock-free, atomics only. Entries
 * are keyed by the pad's USB locationID (0 = unknown, never stored).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef XPadShare_h
#define XPadShare_h

#include <stdint.h>

void XPadShareSet(uint64_t locationID, bool pressed);
bool XPadShareGet(uint64_t locationID);

/* Rumble, the other way: the GameSir in its HID mode takes no rumble on
 * interface 0 (its 4-byte "LED" output report does nothing, and it stalls
 * SET_REPORT on either interface); it takes GameSir's vendor command
 * A2 03 <low freq> <high freq> on interface 1's interrupt-OUT endpoint (as
 * SDL's GameSir driver sends it). XPadHIDGamepad, which gets the rumble
 * requests, posts the level here; XPadGameSirKeys, which owns interface 1,
 * sends it. Levels 0..255. Each post bumps a sequence number, so a repeat
 * of the same level is sent again too. */
void XPadRumblePost(uint64_t locationID, uint8_t lowFrequency, uint8_t highFrequency);
/* The latest posted level and its sequence number (0: nothing posted). */
uint32_t XPadRumbleRead(uint64_t locationID, uint8_t *lowFrequency, uint8_t *highFrequency);

#endif /* XPadShare_h */
