/*
 * The DSU ("cemuhook") protocol, version 1001, as emulators (Eden, Dolphin,
 * Cemu) speak it over UDP: the packets a server sends and the requests it
 * gets, for one motion-only pad in slot 0. Pure: the caller has the socket,
 * the clients and the clock. Not part of the driver.
 *
 * Every packet: magic (DSUS from the server, DSUC from a client), u16
 * version, u16 length of what follows the 16-byte header, u32 CRC-32 of the
 * packet with this field zero, u32 sender's id, then u32 type and the body;
 * little-endian. Buttons and sticks are sent neutral: the emulator reads
 * those from the Xbox Wireless Controller.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef XPAD_DSU_H
#define XPAD_DSU_H

#include "xpad_motion.h"

#ifdef __cplusplus
extern "C" {
#endif

#define DSU_PORT     26760
#define DSU_SLOTS    4
#define DSU_MAX      100        /* the longest packet below */

enum { DSU_INVALID, DSU_VERSION, DSU_INFO, DSU_DATA };

typedef struct {
    int slots;                  /* DSU_INFO: how many slots it asks for, and which */
    uint8_t slot[DSU_SLOTS];
} dsu_request;

/* DSU_VERSION, DSU_INFO, DSU_DATA (subscribes to our pad; one that asks for
 * another pad is DSU_INVALID), or DSU_INVALID: not to be answered. */
int dsu_parse(const uint8_t *p, size_t n, dsu_request *r);

/* Each returns the packet's length. `pad` is the pad in slot 0, NULL if
 * there is none. */
int dsu_version(uint8_t b[DSU_MAX], uint32_t server);
int dsu_info(uint8_t b[DSU_MAX], uint32_t server, uint8_t slot, const xpad_motion *pad);

/* n: this client's packet number, from 1 up (Eden drops a repeated one, and
 * 0 first). us: microseconds, strictly increasing (Cemu integrates by it). */
int dsu_data(uint8_t b[DSU_MAX], uint32_t server, uint32_t n, uint64_t us, const xpad_motion *pad);

/* accel x y z in g, then gyro pitch yaw roll in deg/s, as DSU has them. */
void dsu_axes(const xpad_motion *m, float v[6]);

#ifdef __cplusplus
}
#endif

#endif
