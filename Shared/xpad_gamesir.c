/*
 * GameSir G7 Pro in its HID mode (3537:1022, "Android support"): the
 * 9-byte input report it sends (some descriptors put a report ID first), and the 4-byte output report for rumble.
 * The layout is in xpad.h; it was captured from the pad on this Mac
 * (docs/DESIGN.md, "xpad_gamesir_parse").
 *
 * Pure C99 with no OS headers: it builds for DriverKit and for the host.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "xpad.h"

/* The output byte order. It is an assumption until `xpadctl rumble-probe`
 * confirms it: 0 = strong,weak,lt,rt  1 = weak,strong,lt,rt  2 = lt,rt,strong,weak. */
#ifndef XPAD_GAMESIR_RUMBLE_ORDER
#define XPAD_GAMESIR_RUMBLE_ORDER 0
#endif
#if XPAD_GAMESIR_RUMBLE_ORDER < 0 || XPAD_GAMESIR_RUMBLE_ORDER > 2
#error "XPAD_GAMESIR_RUMBLE_ORDER must be 0, 1 or 2"
#endif

/* HID button i+1 (bit i of bytes 0..1, little endian) -> XPAD_BTN_*.
 * Buttons 3, 6 and 16 do not exist on the pad; 9 and 10 are the digital
 * LT/RT, ignored because the analog bytes carry the triggers. */
static const uint32_t button_map[16] = {
    XPAD_BTN_A, XPAD_BTN_B, 0, XPAD_BTN_X,
    XPAD_BTN_Y, 0, XPAD_BTN_LB, XPAD_BTN_RB,
    0 /* LT */, 0 /* RT */, XPAD_BTN_VIEW, XPAD_BTN_MENU,
    XPAD_BTN_GUIDE, XPAD_BTN_LS, XPAD_BTN_RS, 0,
};

/* Hat 0..7, North and clockwise, -> D-pad bits. */
static const uint32_t hat_map[8] = {
    XPAD_BTN_DPAD_UP,
    XPAD_BTN_DPAD_UP | XPAD_BTN_DPAD_RIGHT,
    XPAD_BTN_DPAD_RIGHT,
    XPAD_BTN_DPAD_DOWN | XPAD_BTN_DPAD_RIGHT,
    XPAD_BTN_DPAD_DOWN,
    XPAD_BTN_DPAD_DOWN | XPAD_BTN_DPAD_LEFT,
    XPAD_BTN_DPAD_LEFT,
    XPAD_BTN_DPAD_UP | XPAD_BTN_DPAD_LEFT,
};

int xpad_gamesir_parse(const uint8_t *rep, size_t len, xpad_state *s)
{
    unsigned raw, hat, i;
    uint32_t b = 0;

    if (!rep || !s || len < XPAD_GAMESIR_HID_IN_LEN) return 0;
    if (len > XPAD_GAMESIR_HID_IN_LEN) {        /* report ID first: only the gamepad's */
        if (rep[0] != XPAD_GAMESIR_HID_IN_ID) return 0;
        rep++;
    }

    raw = (unsigned)rep[0] | (unsigned)rep[1] << 8;
    for (i = 0; i < 16; i++)
        if (raw & (1u << i)) b |= button_map[i];
    hat = rep[2] & 0x0Fu;                       /* 0x0F (anything above 7): centred */
    if (hat < 8) b |= hat_map[hat];

    s->buttons = b;
    s->lx = xpad_axis_from_u8(rep[3]);          /* HID Y grows downwards, as ours does */
    s->ly = xpad_axis_from_u8(rep[4]);
    s->rx = xpad_axis_from_u8(rep[5]);          /* Z, Rz: the right stick */
    s->ry = xpad_axis_from_u8(rep[6]);
    s->lt = xpad_trigger_from_u8(rep[7]);       /* Brake */
    s->rt = xpad_trigger_from_u8(rep[8]);       /* Accelerator */
    return 1;
}

/* 0..100 (GameController's scale) -> 0..255, rounded; above 100 is 100. */
static uint8_t motor_from_pct(uint8_t v)
{
    if (v >= 100u) return 0xFFu;
    return (uint8_t)(((unsigned)v * 255u + 50u) / 100u);
}

size_t xpad_gamesir_build_rumble(const xpad_rumble *r, uint8_t *out, size_t out_max)
{
    uint8_t strong, weak, lt, rt;

    if (!r || !out || out_max < XPAD_GAMESIR_HID_OUT_LEN) return 0;
    strong = motor_from_pct(r->strong);
    weak = motor_from_pct(r->weak);
    lt = motor_from_pct(r->lt);
    rt = motor_from_pct(r->rt);
#if XPAD_GAMESIR_RUMBLE_ORDER == 0
    out[0] = strong; out[1] = weak; out[2] = lt; out[3] = rt;
#elif XPAD_GAMESIR_RUMBLE_ORDER == 1
    out[0] = weak; out[1] = strong; out[2] = lt; out[3] = rt;
#else
    out[0] = lt; out[1] = rt; out[2] = strong; out[3] = weak;
#endif
    return XPAD_GAMESIR_HID_OUT_LEN;
}
