/*
 * GameSir G7 Pro over Bluetooth Classic (3537:1022, Shared/xpad_gamesir_bt.c):
 * the pad's own report descriptor (read from this Mac's IORegistry) walked
 * with hid_walk to check the offsets the parser assumes, then synthetic
 * reports: idle, every button, hat value and axis, how the three reports
 * merge, and short, unknown and mouse reports.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "test.h"
#include "hid_walk.h"
#include "xpad.h"

/* The 284-byte descriptor bluetoothd publishes for the pad. */
static const uint8_t bt_desc[] = {
    0x05, 0x0c, 0x09, 0x01, 0xa1, 0x01, 0x85, 0x02, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x0c,
    0x09, 0xea, 0x09, 0xcd, 0x09, 0xb6, 0x09, 0xb5, 0x09, 0xe9, 0x09, 0xb8, 0x09, 0x95, 0x0a, 0x23,
    0x02, 0x0a, 0x24, 0x02, 0x09, 0x40, 0x09, 0xb7, 0x09, 0xe2, 0x81, 0x02, 0x95, 0x01, 0x75, 0x04,
    0x81, 0x03, 0xc0, 0x05, 0x01, 0x09, 0x05, 0xa1, 0x01, 0x85, 0x07, 0x09, 0x01, 0xa1, 0x00, 0x09,
    0x30, 0x09, 0x31, 0x09, 0x32, 0x09, 0x35, 0x15, 0x00, 0x26, 0xff, 0x00, 0x75, 0x08, 0x95, 0x04,
    0x81, 0x02, 0xc0, 0x09, 0x39, 0x15, 0x00, 0x25, 0x07, 0x35, 0x00, 0x46, 0x3b, 0x01, 0x65, 0x14,
    0x75, 0x04, 0x95, 0x01, 0x81, 0x42, 0x75, 0x04, 0x95, 0x01, 0x81, 0x01, 0x05, 0x09, 0x19, 0x01,
    0x29, 0x10, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x10, 0x81, 0x02, 0x05, 0x02, 0x15, 0x00,
    0x26, 0xff, 0x00, 0x09, 0xc4, 0x09, 0xc5, 0x95, 0x02, 0x75, 0x08, 0x81, 0x02, 0x75, 0x08, 0x95,
    0x01, 0x81, 0x01, 0xc0, 0x05, 0x01, 0x09, 0x06, 0xa1, 0x01, 0x85, 0x01, 0x75, 0x01, 0x95, 0x08,
    0x05, 0x07, 0x19, 0xe0, 0x29, 0xe7, 0x15, 0x00, 0x25, 0x01, 0x81, 0x02, 0x95, 0x01, 0x75, 0x08,
    0x81, 0x03, 0x95, 0x05, 0x75, 0x01, 0x05, 0x08, 0x19, 0x01, 0x29, 0x05, 0x91, 0x02, 0x95, 0x01,
    0x75, 0x03, 0x91, 0x03, 0x95, 0x0a, 0x75, 0x08, 0x15, 0x00, 0x26, 0xff, 0x00, 0x05, 0x07, 0x19,
    0x00, 0x29, 0xff, 0x81, 0x00, 0xc0, 0x05, 0x01, 0x09, 0x02, 0xa1, 0x01, 0x85, 0x06, 0x09, 0x01,
    0xa1, 0x00, 0x05, 0x09, 0x19, 0x01, 0x29, 0x05, 0x15, 0x00, 0x25, 0x01, 0x95, 0x05, 0x75, 0x01,
    0x81, 0x02, 0x95, 0x01, 0x75, 0x03, 0x81, 0x01, 0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x16, 0x01,
    0x80, 0x26, 0xff, 0x7f, 0x75, 0x10, 0x95, 0x02, 0x81, 0x06, 0x09, 0x38, 0x15, 0x81, 0x25, 0x7f,
    0x75, 0x08, 0x95, 0x01, 0x81, 0x06, 0x95, 0x01, 0x81, 0x03, 0xc0, 0xc0,
};

static const uint8_t idle_xbox[XPAD_XBOX_INPUT_LEN] = {
    0x01, 0x00, 0x80, 0x00, 0x80, 0x00, 0x80, 0x00, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

/* A report 7 with the sticks centred, nothing pressed, hat null. */
static void idle_pad(uint8_t r[XPAD_GAMESIR_BT_GAMEPAD_LEN])
{
    static const uint8_t idle[XPAD_GAMESIR_BT_GAMEPAD_LEN] = {
        0x07, 0x80, 0x80, 0x80, 0x80, 0x0f, 0x00, 0x00, 0x00, 0x00, 0x00,
    };
    memcpy(r, idle, sizeof idle);
}

static void pad_buttons(uint8_t r[XPAD_GAMESIR_BT_GAMEPAD_LEN], unsigned bits)
{
    r[6] = (uint8_t)(bits & 0xFF);
    r[7] = (uint8_t)(bits >> 8);
}

static void consumer(uint8_t r[XPAD_GAMESIR_BT_CONSUMER_LEN], unsigned bits)
{
    r[0] = XPAD_GAMESIR_BT_CONSUMER_ID;
    r[1] = (uint8_t)(bits & 0xFF);
    r[2] = (uint8_t)(bits >> 8);
}

static void keyboard(uint8_t r[XPAD_GAMESIR_BT_KEYBOARD_LEN], unsigned slot, uint8_t key)
{
    memset(r, 0, XPAD_GAMESIR_BT_KEYBOARD_LEN);
    r[0] = XPAD_GAMESIR_BT_KEYBOARD_ID;
    if (slot < 10) r[3 + slot] = key;
}

/* The field of that report, page and usage, or NULL. */
static const hid_field *field(const hid_layout *l, int type, uint8_t id, uint16_t page, uint16_t usage)
{
    size_t i;

    for (i = 0; i < l->nfields; i++) {
        const hid_field *f = &l->fields[i];
        if (f->type == type && f->report_id == id && f->page == page && f->usage == usage) return f;
    }
    return NULL;
}

/* The field's bit offset from the report's first byte (its ID), or -1. */
static long bit_at(const hid_layout *l, uint8_t id, uint16_t page, uint16_t usage, unsigned size)
{
    const hid_field *f = field(l, HID_INPUT, id, page, usage);

    if (!f) return -1;
    CHECK_EQ(f->size, size);
    return 8 + (long)f->offset;
}

static void test_descriptor(void)
{
    static hid_layout l;
    const hid_report *r;
    unsigned b;
    size_t i;

    TEST("bt descriptor walks");
    CHECK_EQ(sizeof bt_desc, XPAD_GAMESIR_BT_DESC_LEN);
    CHECK_EQ(hid_walk(bt_desc, sizeof bt_desc, &l), 0);
    CHECK_EQ(l.collections_open, 0);

    TEST("bt report lengths (ID included)");
    r = hid_find_report(&l, HID_INPUT, XPAD_GAMESIR_BT_GAMEPAD_ID);
    CHECK(r && 1 + r->bits / 8 == XPAD_GAMESIR_BT_GAMEPAD_LEN);
    r = hid_find_report(&l, HID_INPUT, XPAD_GAMESIR_BT_CONSUMER_ID);
    CHECK(r && 1 + r->bits / 8 == XPAD_GAMESIR_BT_CONSUMER_LEN);
    r = hid_find_report(&l, HID_INPUT, XPAD_GAMESIR_BT_KEYBOARD_ID);
    CHECK(r && 1 + r->bits / 8 == XPAD_GAMESIR_BT_KEYBOARD_LEN);    /* MaxInputReportSize 13 */
    r = hid_find_report(&l, HID_INPUT, XPAD_GAMESIR_BT_MOUSE_ID);
    CHECK(r && 1 + r->bits / 8 == 8);
    for (i = 0; i < l.nreports; i++) {
        CHECK(l.reports[i].bits % 8 == 0);
        CHECK(l.reports[i].type != HID_FEATURE);
        /* The only output report is the keyboard's LEDs: no rumble. */
        if (l.reports[i].type == HID_OUTPUT) CHECK_EQ(l.reports[i].report_id, XPAD_GAMESIR_BT_KEYBOARD_ID);
    }
    CHECK(hid_find_report(&l, HID_OUTPUT, XPAD_GAMESIR_BT_KEYBOARD_ID) != NULL);
    CHECK_EQ(l.nreports, 5);

    TEST("bt gamepad offsets");
    CHECK_EQ(bit_at(&l, 7, 0x01, 0x30, 8), 1 * 8);    /* X */
    CHECK_EQ(bit_at(&l, 7, 0x01, 0x31, 8), 2 * 8);    /* Y */
    CHECK_EQ(bit_at(&l, 7, 0x01, 0x32, 8), 3 * 8);    /* Z: right X */
    CHECK_EQ(bit_at(&l, 7, 0x01, 0x35, 8), 4 * 8);    /* Rz: right Y */
    CHECK_EQ(bit_at(&l, 7, 0x01, 0x39, 4), 5 * 8);    /* hat, low nibble */
    {
        const hid_field *hat = field(&l, HID_INPUT, 7, 0x01, 0x39);
        CHECK(hat && (hat->flags & 0x40) && hat->logical_min == 0 && hat->logical_max == 7);
    }
    for (b = 1; b <= 16; b++) CHECK_EQ(bit_at(&l, 7, 0x09, (uint16_t)b, 1), 6 * 8 + (long)b - 1);
    CHECK_EQ(bit_at(&l, 7, 0x02, 0xC4, 8), 8 * 8);    /* Accelerator: RT */
    CHECK_EQ(bit_at(&l, 7, 0x02, 0xC5, 8), 9 * 8);    /* Brake: LT */

    TEST("bt consumer offsets");
    CHECK_EQ(bit_at(&l, 2, 0x0C, 0x223, 1), 8 + 7);   /* AC Home */
    CHECK_EQ(bit_at(&l, 2, 0x0C, 0x224, 1), 8 + 8);   /* AC Back */
    CHECK_EQ(bit_at(&l, 2, 0x0C, 0x040, 1), 8 + 9);   /* Menu */

    TEST("bt keyboard layout");
    CHECK_EQ(bit_at(&l, 1, 0x07, 0xE0, 1), 8);        /* modifiers from byte 1 */
    {
        /* The key array: ten 8-bit indices from byte 3 (no usage per field). */
        unsigned keys = 0;
        for (i = 0; i < l.nfields; i++) {
            const hid_field *f = &l.fields[i];
            if (f->type == HID_INPUT && f->report_id == 1 && !(f->flags & 0x03) && f->size == 8) {
                CHECK_EQ(f->offset, 16 + keys * 8);
                keys++;
            }
        }
        CHECK_EQ(keys, 10);
    }
}

static void expect_state(const xpad_state *s, uint32_t buttons, unsigned lx, unsigned ly, unsigned rx,
                         unsigned ry, unsigned lt, unsigned rt)
{
    CHECK_EQ(s->buttons, buttons);
    CHECK_EQ(s->lx, lx);
    CHECK_EQ(s->ly, ly);
    CHECK_EQ(s->rx, rx);
    CHECK_EQ(s->ry, ry);
    CHECK_EQ(s->lt, lt);
    CHECK_EQ(s->rt, rt);
}

static void test_idle(void)
{
    xpad_gamesir_bt c;
    xpad_state s;
    uint8_t r[XPAD_GAMESIR_BT_GAMEPAD_LEN], out[XPAD_XBOX_INPUT_LEN];

    TEST("bt reset is idle");
    xpad_gamesir_bt_reset(&c);
    expect_state(&c.pad, 0, 0x8000, 0x8000, 0x8000, 0x8000, 0, 0);
    CHECK_EQ(c.pad_guide | c.pad_share | c.home | c.key_share, 0);
    xpad_gamesir_bt_reset(NULL);                    /* no crash */

    TEST("bt idle -> exact idle xbox report");
    idle_pad(r);
    memset(&s, 0xA5, sizeof s);
    CHECK_EQ(xpad_gamesir_bt_parse(&c, r, sizeof r, &s), 1);
    expect_state(&s, 0, 0x8000, 0x8000, 0x8000, 0x8000, 0, 0);
    CHECK_EQ(xpad_xbox_build_input(&s, out, sizeof out), XPAD_XBOX_INPUT_LEN);
    CHECK_MEM(out, idle_xbox, XPAD_XBOX_INPUT_LEN);

    TEST("bt idle with hat 8 and padding set");
    r[5] = 0xF8;                                    /* 8: null too; the high nibble is padding */
    r[10] = 0xFF;                                   /* the pad byte */
    CHECK_EQ(xpad_gamesir_bt_parse(&c, r, sizeof r, &s), 1);
    CHECK_EQ(xpad_xbox_build_input(&s, out, sizeof out), XPAD_XBOX_INPUT_LEN);
    CHECK_MEM(out, idle_xbox, XPAD_XBOX_INPUT_LEN);
}

static void test_gamepad(void)
{
    static const uint32_t want[16] = {
        XPAD_BTN_A, XPAD_BTN_B, 0, XPAD_BTN_X, XPAD_BTN_Y, 0, XPAD_BTN_LB, XPAD_BTN_RB,
        0, 0, XPAD_BTN_VIEW, XPAD_BTN_MENU, XPAD_BTN_GUIDE, XPAD_BTN_LS, XPAD_BTN_RS, XPAD_BTN_SHARE,
    };
    static const uint32_t hats[8] = {
        XPAD_BTN_DPAD_UP, XPAD_BTN_DPAD_UP | XPAD_BTN_DPAD_RIGHT, XPAD_BTN_DPAD_RIGHT,
        XPAD_BTN_DPAD_DOWN | XPAD_BTN_DPAD_RIGHT, XPAD_BTN_DPAD_DOWN, XPAD_BTN_DPAD_DOWN | XPAD_BTN_DPAD_LEFT,
        XPAD_BTN_DPAD_LEFT, XPAD_BTN_DPAD_UP | XPAD_BTN_DPAD_LEFT,
    };
    static const uint8_t xbox_hat[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
    xpad_gamesir_bt c;
    xpad_state s;
    uint8_t r[XPAD_GAMESIR_BT_GAMEPAD_LEN], out[XPAD_XBOX_INPUT_LEN];
    unsigned i;
    uint32_t all = 0;

    xpad_gamesir_bt_reset(&c);

    TEST("bt every button alone");
    for (i = 0; i < 16; i++) {
        idle_pad(r);
        pad_buttons(r, 1u << i);
        CHECK_EQ(xpad_gamesir_bt_parse(&c, r, sizeof r, &s), 1);
        CHECK_EQ(s.buttons, want[i]);
        all |= want[i];
    }
    TEST("bt all buttons");
    idle_pad(r);
    pad_buttons(r, 0xFFFF);
    CHECK_EQ(xpad_gamesir_bt_parse(&c, r, sizeof r, &s), 1);
    CHECK_EQ(s.buttons, all);
    CHECK_EQ(xpad_xbox_build_input(&s, out, sizeof out), XPAD_XBOX_INPUT_LEN);
    CHECK_EQ(out[14], 0x01 | 0x02 | 0x08 | 0x10 | 0x40 | 0x80);
    CHECK_EQ(out[15], 0x04 | 0x08 | 0x10 | 0x20 | 0x40);
    CHECK_EQ(out[16], 0x01);
    CHECK_EQ(out[13], 0);

    TEST("bt release");
    idle_pad(r);
    CHECK_EQ(xpad_gamesir_bt_parse(&c, r, sizeof r, &s), 1);
    CHECK_EQ(s.buttons, 0);

    TEST("bt hat");
    for (i = 0; i < 16; i++) {
        idle_pad(r);
        r[5] = (uint8_t)(0xA0 | i);                 /* the padding nibble never counts */
        CHECK_EQ(xpad_gamesir_bt_parse(&c, r, sizeof r, &s), 1);
        CHECK_EQ(s.buttons, i < 8 ? hats[i] : 0);
        CHECK_EQ(xpad_xbox_build_input(&s, out, sizeof out), XPAD_XBOX_INPUT_LEN);
        CHECK_EQ(out[13], i < 8 ? xbox_hat[i] : 0);
    }

    TEST("bt sticks and triggers");
    idle_pad(r);
    r[1] = 0x00; r[2] = 0xFF; r[3] = 0x8a; r[4] = 0x7d; r[8] = 0xFF; r[9] = 0x80;
    CHECK_EQ(xpad_gamesir_bt_parse(&c, r, sizeof r, &s), 1);
    expect_state(&s, 0, 0x0000, 0xFFFF, xpad_axis_from_u8(0x8a), xpad_axis_from_u8(0x7d), xpad_trigger_from_u8(0x80),
                 XPAD_TRIGGER_MAX);
    r[1] = 0xFF; r[2] = 0x00; r[3] = 0x00; r[4] = 0xFF; r[8] = 0x00; r[9] = 0xFF;
    CHECK_EQ(xpad_gamesir_bt_parse(&c, r, sizeof r, &s), 1);
    expect_state(&s, 0, 0xFFFF, 0x0000, 0x0000, 0xFFFF, XPAD_TRIGGER_MAX, 0);
    CHECK_EQ(xpad_xbox_build_input(&s, out, sizeof out), XPAD_XBOX_INPUT_LEN);
    CHECK_EQ(out[9] | out[10] << 8, XPAD_TRIGGER_MAX);  /* LT from Brake */
    CHECK_EQ(out[11] | out[12] << 8, 0);                /* RT from Accelerator */

    TEST("bt digital triggers ignored");
    idle_pad(r);
    pad_buttons(r, 1u << 8 | 1u << 9);
    r[8] = 0x40;
    CHECK_EQ(xpad_gamesir_bt_parse(&c, r, sizeof r, &s), 1);
    expect_state(&s, 0, 0x8000, 0x8000, 0x8000, 0x8000, 0, xpad_trigger_from_u8(0x40));

    TEST("bt longer report 7 accepted");
    {
        uint8_t big[16] = { 0 };
        idle_pad(big);
        pad_buttons(big, 1u);
        CHECK_EQ(xpad_gamesir_bt_parse(&c, big, sizeof big, &s), 1);
        CHECK_EQ(s.buttons, XPAD_BTN_A);
    }
}

static void test_merge(void)
{
    xpad_gamesir_bt c;
    xpad_state s;
    uint8_t g[XPAD_GAMESIR_BT_GAMEPAD_LEN], cc[XPAD_GAMESIR_BT_CONSUMER_LEN], k[XPAD_GAMESIR_BT_KEYBOARD_LEN];
    unsigned i;

    xpad_gamesir_bt_reset(&c);

    TEST("bt consumer before any gamepad report");
    consumer(cc, XPAD_GAMESIR_BT_CONSUMER_HOME);
    CHECK_EQ(xpad_gamesir_bt_parse(&c, cc, sizeof cc, &s), 1);
    expect_state(&s, XPAD_BTN_GUIDE, 0x8000, 0x8000, 0x8000, 0x8000, 0, 0);

    TEST("bt AC Home held across gamepad reports");
    idle_pad(g);
    g[1] = 0x10;
    pad_buttons(g, 1u);                             /* A */
    CHECK_EQ(xpad_gamesir_bt_parse(&c, g, sizeof g, &s), 1);
    CHECK_EQ(s.buttons, XPAD_BTN_A | XPAD_BTN_GUIDE);
    CHECK_EQ(s.lx, xpad_axis_from_u8(0x10));

    TEST("bt consumer keeps the sticks and buttons");
    consumer(cc, 0);
    CHECK_EQ(xpad_gamesir_bt_parse(&c, cc, sizeof cc, &s), 1);
    CHECK_EQ(s.buttons, XPAD_BTN_A);
    CHECK_EQ(s.lx, xpad_axis_from_u8(0x10));

    TEST("bt Guide from either report");
    pad_buttons(g, 1u << 12);
    CHECK_EQ(xpad_gamesir_bt_parse(&c, g, sizeof g, &s), 1);
    CHECK_EQ(s.buttons, XPAD_BTN_GUIDE);
    consumer(cc, XPAD_GAMESIR_BT_CONSUMER_HOME);
    CHECK_EQ(xpad_gamesir_bt_parse(&c, cc, sizeof cc, &s), 1);
    CHECK_EQ(s.buttons, XPAD_BTN_GUIDE);
    pad_buttons(g, 0);                              /* report 7 lets go, AC Home still down */
    CHECK_EQ(xpad_gamesir_bt_parse(&c, g, sizeof g, &s), 1);
    CHECK_EQ(s.buttons, XPAD_BTN_GUIDE);
    consumer(cc, 0);
    CHECK_EQ(xpad_gamesir_bt_parse(&c, cc, sizeof cc, &s), 1);
    CHECK_EQ(s.buttons, 0);

    TEST("bt other consumer bits do nothing");
    for (i = 0; i < 16; i++) {
        if ((1u << i) == XPAD_GAMESIR_BT_CONSUMER_HOME) continue;
        consumer(cc, 1u << i);                      /* incl. AC Back (b8), Menu (b9): View/Menu are report 7's */
        CHECK_EQ(xpad_gamesir_bt_parse(&c, cc, sizeof cc, &s), 1);
        CHECK_EQ(s.buttons, 0);
    }
    consumer(cc, 0);
    CHECK_EQ(xpad_gamesir_bt_parse(&c, cc, sizeof cc, &s), 1);

    TEST("bt Share from Print Screen in every key slot");
    for (i = 0; i < 10; i++) {
        keyboard(k, i, XPAD_GAMESIR_BT_KEY_SHARE);
        CHECK_EQ(xpad_gamesir_bt_parse(&c, k, sizeof k, &s), 1);
        CHECK_EQ(s.buttons, XPAD_BTN_SHARE);
        keyboard(k, 10, 0);
        CHECK_EQ(xpad_gamesir_bt_parse(&c, k, sizeof k, &s), 1);
        CHECK_EQ(s.buttons, 0);
    }

    TEST("bt Share not from modifiers, reserved byte or other keys");
    keyboard(k, 0, 0x04);
    k[1] = XPAD_GAMESIR_BT_KEY_SHARE;
    k[2] = XPAD_GAMESIR_BT_KEY_SHARE;
    CHECK_EQ(xpad_gamesir_bt_parse(&c, k, sizeof k, &s), 1);
    CHECK_EQ(s.buttons, 0);

    TEST("bt Share key with the gamepad");
    keyboard(k, 1, XPAD_GAMESIR_BT_KEY_SHARE);
    CHECK_EQ(xpad_gamesir_bt_parse(&c, k, sizeof k, &s), 1);
    pad_buttons(g, 1u << 1);                        /* B */
    CHECK_EQ(xpad_gamesir_bt_parse(&c, g, sizeof g, &s), 1);
    CHECK_EQ(s.buttons, XPAD_BTN_B | XPAD_BTN_SHARE);
    pad_buttons(g, 1u << 15);                       /* report 7's own Share too */
    CHECK_EQ(xpad_gamesir_bt_parse(&c, g, sizeof g, &s), 1);
    keyboard(k, 10, 0);                             /* key up: b15 still down */
    CHECK_EQ(xpad_gamesir_bt_parse(&c, k, sizeof k, &s), 1);
    CHECK_EQ(s.buttons, XPAD_BTN_SHARE);
    pad_buttons(g, 0);
    CHECK_EQ(xpad_gamesir_bt_parse(&c, g, sizeof g, &s), 1);
    CHECK_EQ(s.buttons, 0);

    TEST("bt short keyboard report");
    {
        uint8_t k4[4] = { XPAD_GAMESIR_BT_KEYBOARD_ID, 0, 0, XPAD_GAMESIR_BT_KEY_SHARE };
        uint8_t k20[20] = { XPAD_GAMESIR_BT_KEYBOARD_ID };
        CHECK_EQ(xpad_gamesir_bt_parse(&c, k4, sizeof k4, &s), 1);
        CHECK_EQ(s.buttons, XPAD_BTN_SHARE);
        k20[13] = XPAD_GAMESIR_BT_KEY_SHARE;        /* past the ten key slots: not a key */
        CHECK_EQ(xpad_gamesir_bt_parse(&c, k20, sizeof k20, &s), 1);
        CHECK_EQ(s.buttons, 0);
    }
}

static void test_rejected(void)
{
    xpad_gamesir_bt c, before;
    xpad_state s, sentinel;
    uint8_t g[XPAD_GAMESIR_BT_GAMEPAD_LEN], cc[XPAD_GAMESIR_BT_CONSUMER_LEN], k[XPAD_GAMESIR_BT_KEYBOARD_LEN];
    static const uint8_t mouse[8] = { XPAD_GAMESIR_BT_MOUSE_ID, 0x01, 0x10, 0x00, 0xF0, 0xFF, 0x01, 0x00 };
    unsigned id;

    xpad_gamesir_bt_reset(&c);
    idle_pad(g);
    pad_buttons(g, 1u);
    CHECK_EQ(xpad_gamesir_bt_parse(&c, g, sizeof g, &s), 1);
    before = c;
    memset(&sentinel, 0x5A, sizeof sentinel);

#define REJECT(buf, len)                                                    \
    do {                                                                    \
        s = sentinel;                                                       \
        CHECK_EQ(xpad_gamesir_bt_parse(&c, (buf), (len), &s), 0);           \
        CHECK_MEM(&s, &sentinel, sizeof s);                                 \
        CHECK_MEM(&c, &before, sizeof c);                                   \
    } while (0)

    TEST("bt null and empty");
    REJECT(g, 0);
    REJECT(NULL, sizeof g);
    CHECK_EQ(xpad_gamesir_bt_parse(NULL, g, sizeof g, &s), 0);
    CHECK_EQ(xpad_gamesir_bt_parse(&c, g, sizeof g, NULL), 0);
    CHECK_MEM(&c, &before, sizeof c);

    TEST("bt short reports");
    idle_pad(g);
    REJECT(g, XPAD_GAMESIR_BT_GAMEPAD_LEN - 1);
    REJECT(g, 1);
    consumer(cc, XPAD_GAMESIR_BT_CONSUMER_HOME);
    REJECT(cc, XPAD_GAMESIR_BT_CONSUMER_LEN - 1);
    keyboard(k, 0, XPAD_GAMESIR_BT_KEY_SHARE);
    REJECT(k, XPAD_GAMESIR_BT_KEYBOARD_MIN - 1);

    TEST("bt mouse and unknown reports");
    REJECT(mouse, sizeof mouse);
    for (id = 0; id < 256; id++) {
        uint8_t r[XPAD_GAMESIR_BT_KEYBOARD_LEN];
        if (id == XPAD_GAMESIR_BT_GAMEPAD_ID || id == XPAD_GAMESIR_BT_CONSUMER_ID || id == XPAD_GAMESIR_BT_KEYBOARD_ID)
            continue;
        memset(r, 0xFF, sizeof r);
        r[0] = (uint8_t)id;
        REJECT(r, sizeof r);
    }

    TEST("bt report without its ID is not taken for report 7");
    {
        /* A 10-byte payload with the ID stripped starts with the X axis. */
        uint8_t stripped[XPAD_GAMESIR_BT_GAMEPAD_LEN - 1] = { 0x80, 0x80, 0x80, 0x80, 0x0f, 0, 0, 0, 0, 0 };
        REJECT(stripped, sizeof stripped);
    }
#undef REJECT

    TEST("bt fuzz");
    {
        uint32_t x = 0x12345678u;
        unsigned n;
        xpad_state_reset(&s);
        for (n = 0; n < 20000; n++) {
            uint8_t r[16];
            size_t len, j;
            x = x * 1103515245u + 12345u;
            len = (x >> 16) % (sizeof r + 1);
            for (j = 0; j < sizeof r; j++) {
                x = x * 1103515245u + 12345u;
                r[j] = (uint8_t)(x >> 24);
            }
            if (len && (x & 3u) == 0) r[0] = (uint8_t)(1u + (x >> 8) % 7u);
            if (!xpad_gamesir_bt_parse(&c, r, len, &s)) continue;
            CHECK((s.buttons & ~0xFFFFu) == 0);
            CHECK(s.lt <= XPAD_TRIGGER_MAX && s.rt <= XPAD_TRIGGER_MAX);
        }
    }
}

/* What XPadBTGamepad::InterfaceReport does with a report the stack hands
 * it: put the ID back when xpad_gamesir_bt_missing_id says it is missing. */
static int deliver(xpad_gamesir_bt *c, uint32_t id, const uint8_t *rep, size_t len, xpad_state *s)
{
    uint8_t copy[64];

    if (xpad_gamesir_bt_missing_id(id, len) && len < sizeof copy) {
        copy[0] = (uint8_t)id;
        memcpy(copy + 1, rep, len);
        return xpad_gamesir_bt_parse(c, copy, len + 1, s);
    }
    return xpad_gamesir_bt_parse(c, rep, len, s);
}

static void test_missing_id(void)
{
    static const struct { uint32_t id; size_t len; } reports[] = {
        { XPAD_GAMESIR_BT_GAMEPAD_ID, XPAD_GAMESIR_BT_GAMEPAD_LEN },
        { XPAD_GAMESIR_BT_CONSUMER_ID, XPAD_GAMESIR_BT_CONSUMER_LEN },
        { XPAD_GAMESIR_BT_KEYBOARD_ID, XPAD_GAMESIR_BT_KEYBOARD_LEN },
        { XPAD_GAMESIR_BT_MOUSE_ID, XPAD_GAMESIR_BT_MOUSE_LEN },
    };
    static hid_layout l;
    xpad_gamesir_bt c;
    xpad_state s;
    uint8_t g[XPAD_GAMESIR_BT_GAMEPAD_LEN];
    size_t i, len;
    uint32_t id;

    TEST("bt report lengths match the descriptor");
    CHECK_EQ(hid_walk(bt_desc, sizeof bt_desc, &l), 0);
    for (i = 0; i < sizeof reports / sizeof reports[0]; i++) {
        const hid_report *r = hid_find_report(&l, HID_INPUT, (uint8_t)reports[i].id);
        CHECK(r != NULL);
        if (r) CHECK_EQ(1 + r->bits / 8, reports[i].len);
        CHECK_EQ(xpad_gamesir_bt_report_len(reports[i].id), reports[i].len);
    }
    for (id = 0; id < 300; id++) {
        int known = id == 1 || id == 2 || id == 6 || id == 7;
        if (!known) CHECK_EQ(xpad_gamesir_bt_report_len(id), 0);
    }
    CHECK_EQ(xpad_gamesir_bt_report_len(0x107), 0);        /* not truncated to 7 */

    TEST("bt missing ID decided from the length");
    for (i = 0; i < sizeof reports / sizeof reports[0]; i++) {
        for (len = 0; len < 40; len++)
            CHECK_EQ(xpad_gamesir_bt_missing_id(reports[i].id, len), len + 1 == reports[i].len);
    }
    for (id = 0; id < 300; id++) {
        if (xpad_gamesir_bt_report_len(id)) continue;
        for (len = 0; len < 40; len++) CHECK_EQ(xpad_gamesir_bt_missing_id(id, len), 0);
    }
    CHECK_EQ(xpad_gamesir_bt_missing_id(0x107, XPAD_GAMESIR_BT_GAMEPAD_LEN - 1), 0);

    TEST("bt stripped report 7 whose X equals its ID");
    xpad_gamesir_bt_reset(&c);
    idle_pad(g);
    g[1] = XPAD_GAMESIR_BT_GAMEPAD_ID;              /* left stick near full left: X = 0x07 */
    pad_buttons(g, 1u);                             /* A */
    CHECK_EQ(deliver(&c, XPAD_GAMESIR_BT_GAMEPAD_ID, g + 1, sizeof g - 1, &s), 1);
    CHECK_EQ(s.buttons, XPAD_BTN_A);
    CHECK_EQ(s.lx, xpad_axis_from_u8(0x07));
    CHECK_EQ(s.ly, 0x8000);

    TEST("bt report 7 with its ID, X equal to the ID, left alone");
    g[1] = XPAD_GAMESIR_BT_GAMEPAD_ID;
    pad_buttons(g, 1u << 1);                        /* B */
    CHECK_EQ(deliver(&c, XPAD_GAMESIR_BT_GAMEPAD_ID, g, sizeof g, &s), 1);
    CHECK_EQ(s.buttons, XPAD_BTN_B);
    CHECK_EQ(s.lx, xpad_axis_from_u8(0x07));

    TEST("bt stripped consumer and keyboard reports");
    {
        uint8_t cc[XPAD_GAMESIR_BT_CONSUMER_LEN], k[XPAD_GAMESIR_BT_KEYBOARD_LEN];
        pad_buttons(g, 0);
        CHECK_EQ(deliver(&c, XPAD_GAMESIR_BT_GAMEPAD_ID, g, sizeof g, &s), 1);
        consumer(cc, XPAD_GAMESIR_BT_CONSUMER_HOME | 0x02);     /* byte 1 = 0x82 */
        CHECK_EQ(deliver(&c, XPAD_GAMESIR_BT_CONSUMER_ID, cc + 1, sizeof cc - 1, &s), 1);
        CHECK_EQ(s.buttons, XPAD_BTN_GUIDE);
        consumer(cc, 0x02);                         /* first data byte 0x02 = the ID */
        CHECK_EQ(deliver(&c, XPAD_GAMESIR_BT_CONSUMER_ID, cc + 1, sizeof cc - 1, &s), 1);
        CHECK_EQ(s.buttons, 0);
        keyboard(k, 0, XPAD_GAMESIR_BT_KEY_SHARE);
        k[1] = XPAD_GAMESIR_BT_KEYBOARD_ID;         /* modifiers byte = the ID (Left Control) */
        CHECK_EQ(deliver(&c, XPAD_GAMESIR_BT_KEYBOARD_ID, k + 1, sizeof k - 1, &s), 1);
        CHECK_EQ(s.buttons, XPAD_BTN_SHARE);
        keyboard(k, 10, 0);
        CHECK_EQ(deliver(&c, XPAD_GAMESIR_BT_KEYBOARD_ID, k, sizeof k, &s), 1);
        CHECK_EQ(s.buttons, 0);
    }
}

int main(void)
{
    test_descriptor();
    test_idle();
    test_gamepad();
    test_merge();
    test_rejected();
    test_missing_id();
    return test_done("gamesir_bt");
}
