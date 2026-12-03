/*
 * Motion (gyro and accelerometer) on its way from the driver to the app:
 * the value of the XPadMotion registry property, and what it means. Knows
 * nothing of who gets the motion (the DSU server's part is dsu.h).
 *
 * The property, XPAD_MOTION_LEN bytes, little-endian:
 *   [0] layout version, 1   [1] 1 while a session is open   [2..3] 0
 *   [4] u32 motion frames since the driver's service started
 *   [8] u64 when the frame arrived, mach_absolute_time ticks
 *   [16..75] the pad's frame, untouched: GameSir's GIP message 0x10
 *            (first byte E0): gyro x y z at 13, accel x y z at 19, s16 LE,
 *            charging at 28, battery percent at 29.
 * Raw, so that scales and signs can change without another driver.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef XPAD_MOTION_H
#define XPAD_MOTION_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define XPAD_MOTION_KEY "XPadMotion"
#define XPAD_MOTION_RAW 60
#define XPAD_MOTION_LEN (16 + XPAD_MOTION_RAW)

/* The pad's own axes, taken to be SDL's: X right, Y up, Z to the player,
 * right-handed. Accelerometer +1 g on the axis that points up. */
typedef struct {
    int on;
    uint32_t seq;
    uint64_t ticks;
    float gyro[3];              /* deg/s */
    float accel[3];             /* g */
    int charging;
    int battery;                /* percent; -1 before the first frame */
} xpad_motion;

void xpad_motion_put(uint8_t b[XPAD_MOTION_LEN], int on, uint32_t seq, uint64_t ticks,
                     const uint8_t raw[XPAD_MOTION_RAW]);

/* 0 if b is not a layout this code reads. */
int  xpad_motion_get(const uint8_t *b, size_t n, xpad_motion *m);

#ifdef __cplusplus
}
#endif

#endif
