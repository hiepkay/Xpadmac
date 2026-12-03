/*
 * GameSir G7 Pro over Bluetooth Classic (3537:1022, "GameSir-G7 Pro"): the
 * reports bluetoothd hands over (report ID first), merged into one
 * xpad_state. The layout is in xpad.h; it comes from the pad's own
 * 284-byte report descriptor (Tests/test_gamesir_bt.c walks it).
 *
 * The pad splits its buttons over three reports: the gamepad (7), a
 * consumer-control report (2) whose AC Home is likely the Xbox button, and
 * a keyboard (1) that sends Print Screen for Share, as its USB interface 1
 * does. Each report only says what it carries, so the parser keeps what
 * the others said last.
 *
 * Pure C99 with no OS headers: it builds for DriverKit and for the host.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "xpad.h"

/* HID button i+1 (bit i of report 7's bytes 6..7, little endian) ->
 * XPAD_BTN_*, numbered as in USB mode (xpad_gamesir.c). Buttons 3 and 6 do
 * not exist; 9 and 10 are the digital LT/RT (the analog bytes carry the
 * triggers). 13 (Guide) and 16 (Share) are merged with the other reports
 * in merge(), so they are not in the table. */
#define BT_BTN_GUIDE_BIT 12u
#define BT_BTN_SHARE_BIT 15u

static const uint32_t button_map[16] = {
    XPAD_BTN_A, XPAD_BTN_B, 0, XPAD_BTN_X,
    XPAD_BTN_Y, 0, XPAD_BTN_LB, XPAD_BTN_RB,
    0 /* LT */, 0 /* RT */, XPAD_BTN_VIEW, XPAD_BTN_MENU,
    0 /* Guide */, XPAD_BTN_LS, XPAD_BTN_RS, 0 /* Share */,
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

void xpad_gamesir_bt_reset(xpad_gamesir_bt *c)
{
    if (!c) return;
    xpad_state_reset(&c->pad);
    c->pad_guide = 0;
    c->pad_share = 0;
    c->home = 0;
    c->key_share = 0;
}

static void parse_gamepad(xpad_gamesir_bt *c, const uint8_t *rep)
{
    unsigned raw, hat, i;
    uint32_t b = 0;

    raw = (unsigned)rep[6] | (unsigned)rep[7] << 8;
    for (i = 0; i < 16; i++)
        if (raw & (1u << i)) b |= button_map[i];
    hat = rep[5] & 0x0Fu;                       /* above 7: the null state, centred */
    if (hat < 8) b |= hat_map[hat];

    c->pad.buttons = b;
    c->pad.lx = xpad_axis_from_u8(rep[1]);      /* HID Y grows downwards, as ours does */
    c->pad.ly = xpad_axis_from_u8(rep[2]);
    c->pad.rx = xpad_axis_from_u8(rep[3]);      /* Z, Rz: the right stick */
    c->pad.ry = xpad_axis_from_u8(rep[4]);
    c->pad.rt = xpad_trigger_from_u8(rep[8]);   /* Accelerator */
    c->pad.lt = xpad_trigger_from_u8(rep[9]);   /* Brake */
    c->pad_guide = (uint8_t)((raw >> BT_BTN_GUIDE_BIT) & 1u);
    c->pad_share = (uint8_t)((raw >> BT_BTN_SHARE_BIT) & 1u);
}

static void parse_keyboard(xpad_gamesir_bt *c, const uint8_t *rep, size_t len)
{
    size_t i;

    if (len > XPAD_GAMESIR_BT_KEYBOARD_LEN) len = XPAD_GAMESIR_BT_KEYBOARD_LEN;
    c->key_share = 0;
    for (i = 3; i < len; i++)
        if (rep[i] == XPAD_GAMESIR_BT_KEY_SHARE) c->key_share = 1;
}

static void merge(const xpad_gamesir_bt *c, xpad_state *s)
{
    *s = c->pad;
    if (c->pad_guide || c->home) s->buttons |= XPAD_BTN_GUIDE;
    if (c->pad_share || c->key_share) s->buttons |= XPAD_BTN_SHARE;
}

int xpad_gamesir_bt_parse(xpad_gamesir_bt *c, const uint8_t *rep, size_t len, xpad_state *s)
{
    if (!c || !rep || !s || len < 1) return 0;

    switch (rep[0]) {
    case XPAD_GAMESIR_BT_GAMEPAD_ID:
        if (len < XPAD_GAMESIR_BT_GAMEPAD_LEN) return 0;
        parse_gamepad(c, rep);
        break;
    case XPAD_GAMESIR_BT_CONSUMER_ID: {
        unsigned bits;

        if (len < XPAD_GAMESIR_BT_CONSUMER_LEN) return 0;
        bits = (unsigned)rep[1] | (unsigned)rep[2] << 8;
        c->home = (bits & XPAD_GAMESIR_BT_CONSUMER_HOME) ? 1u : 0u;
        break;
    }
    case XPAD_GAMESIR_BT_KEYBOARD_ID:
        if (len < XPAD_GAMESIR_BT_KEYBOARD_MIN) return 0;
        parse_keyboard(c, rep, len);
        break;
    default:
        return 0;                               /* the mouse (6), or anything else */
    }
    merge(c, s);
    return 1;
}

size_t xpad_gamesir_bt_report_len(uint32_t id)
{
    switch (id) {
    case XPAD_GAMESIR_BT_GAMEPAD_ID:  return XPAD_GAMESIR_BT_GAMEPAD_LEN;
    case XPAD_GAMESIR_BT_CONSUMER_ID: return XPAD_GAMESIR_BT_CONSUMER_LEN;
    case XPAD_GAMESIR_BT_KEYBOARD_ID: return XPAD_GAMESIR_BT_KEYBOARD_LEN;
    case XPAD_GAMESIR_BT_MOUSE_ID:    return XPAD_GAMESIR_BT_MOUSE_LEN;
    default:                          return 0;
    }
}

int xpad_gamesir_bt_missing_id(uint32_t id, size_t len)
{
    size_t full = xpad_gamesir_bt_report_len(id);

    return full && len + 1 == full;
}
