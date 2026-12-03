/*
 * GameSir G7 Pro HID mode (3537:1022): the captures from docs/DESIGN.md,
 * every button and hat value, the scaling helpers' edges, and the rumble
 * output in the byte order this build was compiled for
 * (XPAD_GAMESIR_RUMBLE_ORDER; the Makefile builds 0, 1 and 2).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "test.h"
#include "xpad.h"

#ifndef XPAD_GAMESIR_RUMBLE_ORDER
#define XPAD_GAMESIR_RUMBLE_ORDER 0
#endif

static void test_scaling(void)
{
    unsigned v;
    long i;

    TEST("scale u8 axis");
    CHECK_EQ(xpad_axis_from_u8(0x00), 0x0000);
    CHECK_EQ(xpad_axis_from_u8(0x80), 0x8000);
    CHECK_EQ(xpad_axis_from_u8(0xFF), 0xFFFF);
    CHECK_EQ(xpad_axis_from_u8(0x7F), 0x7F00);
    CHECK_EQ(xpad_axis_from_u8(0x81), 0x8102);
    for (v = 1; v < 256; v++) CHECK(xpad_axis_from_u8((uint8_t)v) > xpad_axis_from_u8((uint8_t)(v - 1)));

    TEST("scale u8 trigger");
    CHECK_EQ(xpad_trigger_from_u8(0x00), 0);
    CHECK_EQ(xpad_trigger_from_u8(0x80), 514);
    CHECK_EQ(xpad_trigger_from_u8(0xFF), XPAD_TRIGGER_MAX);
    for (v = 1; v < 256; v++) CHECK(xpad_trigger_from_u8((uint8_t)v) > xpad_trigger_from_u8((uint8_t)(v - 1)));

    TEST("scale s16 axis");
    CHECK_EQ(xpad_axis_from_s16(-32768), 0x0000);
    CHECK_EQ(xpad_axis_from_s16(0), 0x8000);
    CHECK_EQ(xpad_axis_from_s16(32767), 0xFFFF);
    CHECK_EQ(xpad_axis_from_s16(-1), 0x7FFF);
    for (i = -32767; i <= 32767; i++)
        if (xpad_axis_from_s16((int16_t)i) != xpad_axis_from_s16((int16_t)(i - 1)) + 1) {
            CHECK_EQ(xpad_axis_from_s16((int16_t)i), xpad_axis_from_s16((int16_t)(i - 1)) + 1);
            break;
        }

    TEST("scale s16 axis inverted");
    CHECK_EQ(xpad_axis_from_s16_inverted(32767), 0x0000);     /* full up */
    CHECK_EQ(xpad_axis_from_s16_inverted(0), 0x8000);         /* centre, exactly */
    CHECK_EQ(xpad_axis_from_s16_inverted(-32768), 0xFFFF);    /* full down */
    CHECK_EQ(xpad_axis_from_s16_inverted(1), 0x7FFF);
    CHECK_EQ(xpad_axis_from_s16_inverted(-1), 0x8001);
    for (i = -32767; i <= 32767; i++)
        if (xpad_axis_from_s16_inverted((int16_t)i) > xpad_axis_from_s16_inverted((int16_t)(i - 1))) {
            CHECK(!"inverted axis not monotonic");
            break;
        }
    /* Symmetric about the centre to within two steps (the halves differ by
     * one value: 32767 above zero, 32768 below). */
    for (i = 1; i <= 32767; i++) {
        long up = 0x8000 - (long)xpad_axis_from_s16_inverted((int16_t)i);
        long down = (long)xpad_axis_from_s16_inverted((int16_t)-i) - 0x8000;
        if (up - down > 2 || down - up > 2) {
            CHECK_EQ(up, down);
            break;
        }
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

static void test_captures(void)
{
    /* Captured from the pad on this Mac (docs/DESIGN.md). */
    static const uint8_t idle[9] = { 0x00, 0x00, 0x0f, 0x80, 0x80, 0x80, 0x80, 0x00, 0x00 };
    static const uint8_t rt[9] = { 0x00, 0x02, 0x0f, 0x80, 0x80, 0x80, 0x80, 0x00, 0xf9 };
    static const uint8_t stick[9] = { 0x00, 0x00, 0x0f, 0x8a, 0x7d, 0x80, 0x80, 0x00, 0x00 };
    static const uint8_t idle_xbox[17] = { 0x01, 0x00, 0x80, 0x00, 0x80, 0x00, 0x80, 0x00, 0x80,
                                           0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };
    xpad_state s;
    uint8_t r[17];

    TEST("gamesir idle capture");
    memset(&s, 0x5A, sizeof s);
    CHECK_EQ(xpad_gamesir_parse(idle, sizeof idle, &s), 1);
    expect_state(&s, 0, 0x8000, 0x8000, 0x8000, 0x8000, 0, 0);
    CHECK_EQ(xpad_xbox_build_input(&s, r, sizeof r), 17);
    CHECK_MEM(r, idle_xbox, 17);                     /* idle in, the idle Xbox report out */

    TEST("gamesir RT capture");
    CHECK_EQ(xpad_gamesir_parse(rt, sizeof rt, &s), 1);
    /* b9 (the digital RT) is ignored: the trigger comes from byte 8 only. */
    expect_state(&s, 0, 0x8000, 0x8000, 0x8000, 0x8000, 0, xpad_trigger_from_u8(0xF9));
    CHECK_EQ(s.rt, 999);
    xpad_xbox_build_input(&s, r, sizeof r);
    CHECK_EQ(r[11], 0xE7);
    CHECK_EQ(r[12], 0x03);
    CHECK_EQ(r[14] | r[15] | r[16], 0);

    TEST("gamesir stick capture");
    CHECK_EQ(xpad_gamesir_parse(stick, sizeof stick, &s), 1);
    expect_state(&s, 0, 0x8A14, 0x7D00, 0x8000, 0x8000, 0, 0);
    CHECK(s.lx > XPAD_AXIS_CENTER);                  /* slightly right */
    CHECK(s.ly < XPAD_AXIS_CENTER);                  /* and up: 0 = up, as HID */

    TEST("gamesir edges");
    {
        const uint8_t lo[9] = { 0, 0, 0x0f, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };
        const uint8_t hi[9] = { 0, 0, 0x0f, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
        CHECK_EQ(xpad_gamesir_parse(lo, 9, &s), 1);
        expect_state(&s, 0, 0, 0, 0, 0, 0, 0);
        CHECK_EQ(xpad_gamesir_parse(hi, 9, &s), 1);
        expect_state(&s, 0, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 1023, 1023);
    }

    TEST("gamesir short report");
    memset(&s, 0x5A, sizeof s);
    CHECK_EQ(xpad_gamesir_parse(idle, 8, &s), 0);
    CHECK_EQ(s.buttons, 0x5A5A5A5Au);                /* untouched */
    CHECK_EQ(xpad_gamesir_parse(NULL, 9, &s), 0);
    CHECK_EQ(xpad_gamesir_parse(idle, 9, NULL), 0);
    {
        /* The vendor report of the descriptor with IDs: not the gamepad's. */
        const uint8_t vendor[37] = { 0x43, 0x01, 0x00, 0x0f, 0x80, 0x80, 0x80, 0x80, 0x00, 0x00 };
        memset(&s, 0x5A, sizeof s);
        CHECK_EQ(xpad_gamesir_parse(vendor, sizeof vendor, &s), 0);
        CHECK_EQ(s.buttons, 0x5A5A5A5Au);
    }

    TEST("gamesir with a report ID (the descriptor read on 2026-12-03)");
    {
        const uint8_t idle_id[10] = { 0x01, 0x00, 0x00, 0x0f, 0x80, 0x80, 0x80, 0x80, 0x00, 0x00 };
        const uint8_t all_id[12] = { 0x01, 0x01, 0x08, 0x02, 0x8a, 0x7d, 0x10, 0xf0, 0x40, 0xf9, 0xAA, 0xBB };
        CHECK_EQ(xpad_gamesir_parse(idle_id, sizeof idle_id, &s), 1);
        expect_state(&s, 0, 0x8000, 0x8000, 0x8000, 0x8000, 0, 0);
        CHECK_EQ(xpad_xbox_build_input(&s, r, sizeof r), 17);
        CHECK_MEM(r, idle_xbox, 17);
        CHECK_EQ(xpad_gamesir_parse(all_id, sizeof all_id, &s), 1);
        expect_state(&s, XPAD_BTN_A | XPAD_BTN_MENU | XPAD_BTN_DPAD_RIGHT, 0x8A14, 0x7D00,
                     xpad_axis_from_u8(0x10), xpad_axis_from_u8(0xf0), xpad_trigger_from_u8(0x40),
                     xpad_trigger_from_u8(0xf9));
    }
}

static void test_buttons_and_hat(void)
{
    /* xpad.h: bit i = HID button i+1. */
    static const uint32_t want[16] = {
        XPAD_BTN_A, XPAD_BTN_B, 0, XPAD_BTN_X, XPAD_BTN_Y, 0, XPAD_BTN_LB, XPAD_BTN_RB,
        0 /* LT digital */, 0 /* RT digital */, XPAD_BTN_VIEW, XPAD_BTN_MENU, XPAD_BTN_GUIDE,
        XPAD_BTN_LS, XPAD_BTN_RS, 0,
    };
    static const uint32_t hat[16] = {
        XPAD_BTN_DPAD_UP, XPAD_BTN_DPAD_UP | XPAD_BTN_DPAD_RIGHT, XPAD_BTN_DPAD_RIGHT,
        XPAD_BTN_DPAD_DOWN | XPAD_BTN_DPAD_RIGHT, XPAD_BTN_DPAD_DOWN, XPAD_BTN_DPAD_DOWN | XPAD_BTN_DPAD_LEFT,
        XPAD_BTN_DPAD_LEFT, XPAD_BTN_DPAD_UP | XPAD_BTN_DPAD_LEFT,
        0, 0, 0, 0, 0, 0, 0, 0,                      /* 8..15: centred (the pad sends 0x0F) */
    };
    uint8_t rep[9] = { 0, 0, 0x0f, 0x80, 0x80, 0x80, 0x80, 0, 0 };
    xpad_state s;
    unsigned i, all = 0;

    TEST("gamesir each button");
    for (i = 0; i < 16; i++) {
        rep[0] = (uint8_t)((1u << i) & 0xFF);
        rep[1] = (uint8_t)((1u << i) >> 8);
        CHECK_EQ(xpad_gamesir_parse(rep, 9, &s), 1);
        CHECK_EQ(s.buttons, want[i]);
        all |= want[i];
    }
    rep[0] = rep[1] = 0xFF;
    xpad_gamesir_parse(rep, 9, &s);
    CHECK_EQ(s.buttons, all);
    CHECK_EQ(s.buttons & (XPAD_BTN_SHARE | XPAD_BTN_DPAD_UP | XPAD_BTN_DPAD_DOWN | XPAD_BTN_DPAD_LEFT |
                          XPAD_BTN_DPAD_RIGHT), 0);

    TEST("gamesir hat");
    rep[0] = rep[1] = 0;
    for (i = 0; i < 16; i++) {
        rep[2] = (uint8_t)i;
        xpad_gamesir_parse(rep, 9, &s);
        CHECK_EQ(s.buttons, hat[i]);
        rep[2] = (uint8_t)(0xF0 | i);                /* only the low nibble counts */
        xpad_gamesir_parse(rep, 9, &s);
        CHECK_EQ(s.buttons, hat[i]);
    }

    TEST("gamesir hat to xbox hat");
    for (i = 0; i < 9; i++) {
        uint8_t r[17];
        rep[2] = (uint8_t)(i < 8 ? i : 0x0F);
        xpad_gamesir_parse(rep, 9, &s);
        xpad_xbox_build_input(&s, r, sizeof r);
        CHECK_EQ(r[13], i < 8 ? i + 1 : 0);          /* 0 N clockwise -> 1 N clockwise; none -> 0 */
    }
}

static void test_rumble(void)
{
    xpad_rumble m;
    uint8_t out[8];
    const uint8_t zero[4] = { 0, 0, 0, 0 };

    TEST("gamesir rumble scale");
    memset(&m, 0, sizeof m);
    memset(out, 0xEE, sizeof out);
    CHECK_EQ(xpad_gamesir_build_rumble(&m, out, sizeof out), 4);
    CHECK_MEM(out, zero, 4);
    CHECK_EQ(out[4], 0xEE);

    /* Distinct values, to see where each motor lands. */
    m.strong = 100; m.weak = 50; m.lt = 1; m.rt = 200;
    CHECK_EQ(xpad_gamesir_build_rumble(&m, out, 4), 4);
    {
        /* 100 -> 255, 50 -> 128, 1 -> 3, above 100 -> 255. */
#if XPAD_GAMESIR_RUMBLE_ORDER == 0
        const uint8_t want[4] = { 255, 128, 3, 255 };            /* strong weak lt rt */
#elif XPAD_GAMESIR_RUMBLE_ORDER == 1
        const uint8_t want[4] = { 128, 255, 3, 255 };            /* weak strong lt rt */
#else
        const uint8_t want[4] = { 3, 255, 255, 128 };            /* lt rt strong weak */
#endif
        TEST("gamesir rumble order");
        CHECK_MEM(out, want, 4);
    }
    {
        unsigned v, prev = 0;
        TEST("gamesir rumble monotonic");
        for (v = 0; v <= 100; v++) {
            m.strong = (uint8_t)v; m.weak = 0; m.lt = 0; m.rt = 0;
            xpad_gamesir_build_rumble(&m, out, 4);
#if XPAD_GAMESIR_RUMBLE_ORDER == 2
            CHECK(v == 0 || out[2] > prev);
            prev = out[2];
#else
            CHECK(v == 0 || out[XPAD_GAMESIR_RUMBLE_ORDER == 0 ? 0 : 1] > prev);
            prev = out[XPAD_GAMESIR_RUMBLE_ORDER == 0 ? 0 : 1];
#endif
        }
        CHECK_EQ(prev, 255);
    }

    TEST("gamesir rumble bounds");
    CHECK_EQ(xpad_gamesir_build_rumble(&m, out, 3), 0);
    CHECK_EQ(xpad_gamesir_build_rumble(NULL, out, 4), 0);
    CHECK_EQ(xpad_gamesir_build_rumble(&m, NULL, 4), 0);

    /* The whole path: GameController's rumble report -> GameSir output. */
    {
        static const uint8_t gc[9] = { 0x03, 0x0F, 0x00, 0x00, 0x64, 0x00, 0x0A, 0x00, 0x00 };
        TEST("gamesir rumble from xbox report");
        CHECK_EQ(xpad_xbox_parse_rumble(3, gc, sizeof gc, &m), 1);
        CHECK_EQ(xpad_gamesir_build_rumble(&m, out, 4), 4);
        CHECK_EQ(out[XPAD_GAMESIR_RUMBLE_ORDER == 0 ? 0 : XPAD_GAMESIR_RUMBLE_ORDER == 1 ? 1 : 2], 255);
        CHECK_EQ(out[0] + out[1] + out[2] + out[3], 255);
    }
}

int main(void)
{
    char name[32];

    test_scaling();
    test_captures();
    test_buttons_and_hat();
    test_rumble();
    snprintf(name, sizeof name, "gamesir/order%d", XPAD_GAMESIR_RUMBLE_ORDER);
    return test_done(name);
}
