/*
 * DSU packets: see dsu.h. Layouts after the cemuhook-protocol description
 * and what Eden, Dolphin and Cemu check.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "dsu.h"

#include <string.h>

#define VERSION    1001
#define HEADER       16
#define T_VERSION  0x100000u
#define T_INFO     0x100001u
#define T_DATA     0x100002u

/* The pad in slot 0, so that "subscribe by MAC" works: locally administered. */
static const uint8_t mac[6] = { 0x02, 0x00, 0x00, 0x00, 0x00, 0x01 };

/* Which way round DSU has the pad's axes: the ONE place to change if a
 * movement goes the wrong way in the emulator (flip that line's sign).
 * The pad's axes are in xpad_motion.h; SDL's motion through this table
 * gives Eden the axes and signs its own SDL input does, but not the size:
 * Eden divides DSU's deg/s by 312, not 360, and so turns 15% further. Do
 * not make up for that in GYRO_LSB: Dolphin and Cemu take true deg/s.
 * Axis: 0 x, 1 y, 2 z.
 *
 *                 axis   sign    expected                          known from
 *  accel x         x      -      about +1 with the right side down  one pad, unobserved session
 *  accel y         y      -      about -1 flat on the table         the same
 *  accel z         z      -      about +1 with the nose up          the same
 *  pitch           x      +      + while the nose goes up           the same
 *  yaw             y      -      + while turning right              NOT MEASURED
 *  roll            z      -      + while rolling to the right       one pad, unobserved session */
static const struct { int axis; float sign; } accel_map[3] = {
    { 0, -1.0f },       /* accel x */
    { 1, -1.0f },       /* accel y */
    { 2, -1.0f },       /* accel z */
}, gyro_map[3] = {
    { 0, +1.0f },       /* pitch */
    { 1, -1.0f },       /* yaw */
    { 2, -1.0f },       /* roll */
};

void dsu_axes(const xpad_motion *m, float v[6])
{
    int i;

    for (i = 0; i < 3; i++) {
        v[i] = accel_map[i].sign * m->accel[accel_map[i].axis] + 0.0f;         /* + 0: never -0 */
        v[3 + i] = gyro_map[i].sign * m->gyro[gyro_map[i].axis] + 0.0f;
    }
}

/* ---- bytes -------------------------------------------------------------------- */

/* zlib's CRC-32, taking bytes 8..11 (the CRC field) as zero. */
static uint32_t crc32_of(const uint8_t *p, size_t n)
{
    uint32_t c = 0xFFFFFFFFu;
    size_t i;
    int k;

    for (i = 0; i < n; i++) {
        c ^= i >= 8 && i < 12 ? 0u : p[i];
        for (k = 0; k < 8; k++) c = (c >> 1) ^ (c & 1u ? 0xEDB88320u : 0u);
    }
    return ~c;
}

static void put(uint8_t *b, uint64_t v, int bytes)
{
    int i;

    for (i = 0; i < bytes; i++) b[i] = (uint8_t)(v >> (8 * i));
}

static uint32_t get(const uint8_t *b, int bytes)
{
    uint32_t v = 0;

    while (bytes--) v = v << 8 | b[bytes];
    return v;
}

static int finish(uint8_t *b, int len, uint32_t server, uint32_t type)
{
    memcpy(b, "DSUS", 4);
    put(b + 4, VERSION, 2);
    put(b + 6, (uint64_t)(len - HEADER), 2);
    put(b + 12, server, 4);
    put(b + 16, type, 4);
    put(b + 8, crc32_of(b, (size_t)len), 4);
    return len;
}

/* ---- what clients ask ------------------------------------------------------------ */

int dsu_parse(const uint8_t *p, size_t n, dsu_request *r)
{
    size_t len;
    uint32_t i, count, flags;

    memset(r, 0, sizeof *r);
    if (n < HEADER + 4 || memcmp(p, "DSUC", 4) || get(p + 4, 2) > VERSION) return DSU_INVALID;
    len = HEADER + (size_t)get(p + 6, 2);
    if (len < HEADER + 4 || len > n || crc32_of(p, len) != get(p + 8, 4)) return DSU_INVALID;
    switch (get(p + 16, 4)) {
    case T_VERSION:
        return DSU_VERSION;
    case T_INFO:                /* i32 count, then the slots */
        if (len < 24) return DSU_INVALID;
        count = get(p + 20, 4);
        if (count > DSU_SLOTS || 24 + count > len) return DSU_INVALID;
        for (i = 0; i < count; i++) {
            if (p[24 + i] >= DSU_SLOTS) return DSU_INVALID;
            r->slot[i] = p[24 + i];
        }
        r->slots = (int)count;
        return DSU_INFO;
    case T_DATA:                /* flags: 0 every pad, 1 by slot, 2 by MAC; slot; MAC */
        if (len < 28) return DSU_INVALID;
        flags = p[20];
        if (flags == 0 || ((flags & 1) && p[21] == 0) || ((flags & 2) && !memcmp(p + 22, mac, 6))) return DSU_DATA;
        return DSU_INVALID;
    default:
        return DSU_INVALID;
    }
}

/* ---- what the server sends --------------------------------------------------------- */

/* 24 bytes, as Cemu (the one that asks) takes it; the protocol's text says 22. */
int dsu_version(uint8_t b[DSU_MAX], uint32_t server)
{
    memset(b, 0, 24);
    put(b + 20, VERSION, 2);
    return finish(b, 24, server, T_VERSION);
}

static uint8_t battery(const xpad_motion *m)
{
    if (m->battery < 0) return 0;                               /* not known */
    if (m->charging) return m->battery >= 100 ? 0xEF : 0xEE;    /* charged, charging */
    return (uint8_t)(m->battery > 80 ? 5 : m->battery > 60 ? 4 : m->battery > 40 ? 3 : m->battery > 20 ? 2 : 1);
}

/* Bytes 20..30: the slot, connected, full gyro, USB, MAC, battery. */
static void put_pad(uint8_t *b, uint8_t slot, const xpad_motion *pad)
{
    b[20] = slot;
    if (!pad || slot != 0) return;
    b[21] = 2;
    b[22] = 2;
    b[23] = 1;
    memcpy(b + 24, mac, 6);
    b[30] = battery(pad);
}

int dsu_info(uint8_t b[DSU_MAX], uint32_t server, uint8_t slot, const xpad_motion *pad)
{
    memset(b, 0, 32);
    put_pad(b, slot, pad);
    return finish(b, 32, server, T_INFO);
}

int dsu_data(uint8_t b[DSU_MAX], uint32_t server, uint32_t n, uint64_t us, const xpad_motion *pad)
{
    float v[6];
    uint32_t bits;
    int i;

    memset(b, 0, 100);
    put_pad(b, 0, pad);
    b[31] = 1;                  /* active */
    put(b + 32, n, 4);
    memset(b + 40, 128, 4);     /* the sticks' centre; no button, no touch (36..39, 44..67) */
    put(b + 68, us, 8);
    dsu_axes(pad, v);
    for (i = 0; i < 6; i++) {
        memcpy(&bits, &v[i], 4);
        put(b + 76 + 4 * i, bits, 4);
    }
    return finish(b, 100, server, T_DATA);
}
