/*
 * The XPadMotion property: written by the driver, read by the app. See
 * xpad_motion.h.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "xpad_motion.h"

#include <string.h>

/* Counts per deg/s. ASSUMED (the usual +-2000 deg/s of this class of
 * sensor): one session on a G7 Pro hinted at 12 to 15. To measure it: turn
 * the pad 360 degrees and compare with the app's accumulated angle. */
#define GYRO_LSB  16.0f
/* Counts per g: the same session fits 8192 with a constant offset of about
 * 0.8 g (the pad's calibration, probably). Not corrected here: the app
 * takes it off once the user has shown it the pad flat (MotionReader). */
#define ACCEL_LSB 8192.0f

static float s16(const uint8_t *p)
{
    int v = p[0] | p[1] << 8;

    return (float)(v >= 0x8000 ? v - 0x10000 : v);
}

void xpad_motion_put(uint8_t b[XPAD_MOTION_LEN], int on, uint32_t seq, uint64_t ticks,
                     const uint8_t raw[XPAD_MOTION_RAW])
{
    int i;

    memset(b, 0, 16);
    b[0] = 1;
    b[1] = on ? 1 : 0;
    for (i = 0; i < 4; i++) b[4 + i] = (uint8_t)(seq >> (8 * i));
    for (i = 0; i < 8; i++) b[8 + i] = (uint8_t)(ticks >> (8 * i));
    memcpy(b + 16, raw, XPAD_MOTION_RAW);
}

int xpad_motion_get(const uint8_t *b, size_t n, xpad_motion *m)
{
    const uint8_t *raw = b + 16;
    int i;

    if (n < XPAD_MOTION_LEN || b[0] != 1) return 0;
    memset(m, 0, sizeof *m);
    m->on = b[1];
    for (i = 0; i < 4; i++) m->seq |= (uint32_t)b[4 + i] << (8 * i);
    for (i = 0; i < 8; i++) m->ticks |= (uint64_t)b[8 + i] << (8 * i);
    for (i = 0; i < 3; i++) {
        m->gyro[i] = s16(raw + 13 + 2 * i) / GYRO_LSB;
        m->accel[i] = s16(raw + 19 + 2 * i) / ACCEL_LSB;
    }
    m->charging = raw[28] != 0;
    m->battery = raw[0] ? raw[29] : -1;
    return 1;
}
