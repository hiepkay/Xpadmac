/*
 * Motion on its way to emulators: the XPadMotion property (xpad_motion.c)
 * and the DSU packets (dsu.c), against packets made by an independent
 * encoder (Python's struct and zlib.crc32), the requests as Eden sends
 * them, and the axis table.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "dsu.h"
#include "test.h"

#include <stdlib.h>

#define SERVER 0x01020304u

static size_t unhex(const char *s, uint8_t *out)
{
    size_t n = 0;
    unsigned v;

    while (sscanf(s + 2 * n, "%2x", &v) == 1) out[n++] = (uint8_t)v;
    return n;
}

static void check_packet(const uint8_t *b, int n, const char *want)
{
    uint8_t w[DSU_MAX];
    size_t len = unhex(want, w);

    CHECK_EQ(n, len);
    if ((size_t)n == len) CHECK_MEM(b, w, len);
}

/* Through a buffer of exactly n bytes, for the address sanitizer. */
static int parse(const uint8_t *p, size_t n, dsu_request *r)
{
    uint8_t *copy = (uint8_t *)malloc(n ? n : 1);
    int ret;

    memcpy(copy, p, n);
    ret = dsu_parse(copy, n, r);
    free(copy);
    return ret;
}

static xpad_motion flat(void)
{
    xpad_motion m;

    memset(&m, 0, sizeof m);
    m.accel[1] = 1.0f;
    m.battery = 99;
    return m;
}

static void test_property(void)
{
    /* The first frame of a real session (GameSir G7 Pro, wired, 3537:1003). */
    static const char *const real =
        "e08b8390b20fc0000000000000feff0c00f8ffe7fab1259006000000016300009999009999009999009999"
        "c080d652918591b60fc000000000000000";
    uint8_t raw[XPAD_MOTION_RAW], b[XPAD_MOTION_LEN];
    xpad_motion m;

    TEST("motion property: a real frame, there and back");
    CHECK_EQ(unhex(real, raw), XPAD_MOTION_RAW);
    xpad_motion_put(b, 1, 0xA1B2C3D4u, 0x0102030405060708ull, raw);
    CHECK_EQ(b[0], 1);
    CHECK_EQ(b[1], 1);
    CHECK_EQ(b[4], 0xD4);
    CHECK_EQ(b[8], 0x08);
    CHECK_MEM(b + 16, raw, XPAD_MOTION_RAW);
    CHECK_EQ(xpad_motion_get(b, sizeof b, &m), 1);
    CHECK_EQ(m.on, 1);
    CHECK_EQ(m.seq, 0xA1B2C3D4u);
    CHECK(m.ticks == 0x0102030405060708ull);
    CHECK(m.gyro[0] == -2 / 16.0f && m.gyro[1] == 12 / 16.0f && m.gyro[2] == -8 / 16.0f);
    CHECK(m.accel[0] == -1305 / 8192.0f && m.accel[1] == 9649 / 8192.0f && m.accel[2] == 1680 / 8192.0f);
    CHECK_EQ(m.charging, 1);
    CHECK_EQ(m.battery, 99);

    TEST("motion property: no frame yet, short, another version");
    memset(raw, 0, sizeof raw);
    xpad_motion_put(b, 0, 0, 0, raw);
    CHECK_EQ(xpad_motion_get(b, sizeof b, &m), 1);
    CHECK_EQ(m.on, 0);
    CHECK_EQ(m.battery, -1);
    CHECK_EQ(xpad_motion_get(b, sizeof b - 1, &m), 0);
    b[0] = 2;
    CHECK_EQ(xpad_motion_get(b, sizeof b, &m), 0);
}

static void test_packets(void)
{
    uint8_t b[DSU_MAX];
    xpad_motion m = flat();

    TEST("dsu: version, port info and data as the reference encoder makes them");
    check_packet(b, dsu_version(b, SERVER), "44535553e90308002315ae590403020100001000e9030000");
    check_packet(b, dsu_info(b, SERVER, 0, &m), "44535553e90310000c8897590403020101001000000202010200000000010500");
    check_packet(b, dsu_info(b, SERVER, 1, &m), "44535553e9031000d32040b70403020101001000010000000000000000000000");
    check_packet(b, dsu_info(b, SERVER, 1, NULL), "44535553e9031000d32040b70403020101001000010000000000000000000000");
    CHECK_EQ(dsu_info(b, SERVER, 0, NULL), 32);
    CHECK_EQ(b[21], 0);
    check_packet(b, dsu_data(b, SERVER, 1, 16000, &m),
                 "44535553e90354001a0820c10403020102001000000202010200000000010501010000000000000080808080"
                 "000000000000000000000000000000000000000000000000803e00000000000000000000000080bf00000000"
                 "000000000000000000000000");

    TEST("dsu: battery");
    m.battery = 20;  dsu_info(b, SERVER, 0, &m); CHECK_EQ(b[30], 1);
    m.battery = 100; dsu_info(b, SERVER, 0, &m); CHECK_EQ(b[30], 5);
    m.charging = 1;  dsu_info(b, SERVER, 0, &m); CHECK_EQ(b[30], 0xEF);
    m.battery = 40;  dsu_info(b, SERVER, 0, &m); CHECK_EQ(b[30], 0xEE);
    m.battery = -1;  dsu_info(b, SERVER, 0, &m); CHECK_EQ(b[30], 0);
}

static void test_axes(void)
{
    /* Each motion in the pad's axes (X right, Y up, Z to the player), and
     * where it must come out: accel x y z, pitch, yaw, roll. */
    static const struct { const char *what; float accel[3], gyro[3], want[6]; } t[] = {
        { "flat",               { 0, 1, 0 },  { 0, 0, 0 },   { 0, -1, 0, 0, 0, 0 } },
        { "right side down",    { -1, 0, 0 }, { 0, 0, 0 },   { 1, 0, 0, 0, 0, 0 } },
        { "nose up 90 degrees", { 0, 0, -1 }, { 0, 0, 0 },   { 0, 0, 1, 0, 0, 0 } },
        { "pitching up",        { 0, 0, 0 },  { 50, 0, 0 },  { 0, 0, 0, 50, 0, 0 } },
        { "turning right",      { 0, 0, 0 },  { 0, -50, 0 }, { 0, 0, 0, 0, 50, 0 } },
        { "rolling right",      { 0, 0, 0 },  { 0, 0, -50 }, { 0, 0, 0, 0, 0, 50 } },
    };
    size_t i;
    int k;

    for (i = 0; i < sizeof t / sizeof t[0]; i++) {
        xpad_motion m = flat();
        float v[6];

        TEST(t[i].what);
        memcpy(m.accel, t[i].accel, sizeof m.accel);
        memcpy(m.gyro, t[i].gyro, sizeof m.gyro);
        dsu_axes(&m, v);
        for (k = 0; k < 6; k++) CHECK(v[k] == t[i].want[k]);
    }
}

static void test_requests(void)
{
    uint8_t list[64], data[64], bad[64];
    dsu_request r;
    size_t n, i;

    TEST("dsu: requests as Eden sends them");
    n = unhex("44535543e9030c006ac4742c44332211010010000400000000010203", list);
    CHECK_EQ(parse(list, n, &r), DSU_INFO);
    CHECK_EQ(r.slots, 4);
    CHECK_EQ(r.slot[3], 3);
    CHECK_EQ(n, 28);
    unhex("44535543e9030c006f415d7544332211020010000000000000000000", data);
    CHECK_EQ(parse(data, n, &r), DSU_DATA);
    memcpy(bad, list, n);
    bad[n] = 0xFF;                              /* more than the length says: left out */
    CHECK_EQ(parse(bad, n + 1, &r), DSU_INFO);

    TEST("dsu: any byte changed, or cut short: not answered");
    for (i = 0; i < n; i++) {
        memcpy(bad, list, n);
        bad[i] ^= 0x41;
        CHECK_EQ(parse(bad, n, &r), DSU_INVALID);
        CHECK_EQ(parse(list, i, &r), DSU_INVALID);
        CHECK_EQ(parse(data, i, &r), DSU_INVALID);
    }

    TEST("dsu: valid CRCs, requests that are not");
    {
        /* Five slots; slot 4; data of slot 1, of slot 0, of another MAC, of
         * ours; version; from a newer client; an unknown type; -1 slots. */
        static const struct { const char *hex; int want; } t[] = {
            { "44535543e9030d00500d54634433221101001000050000000000000000", DSU_INVALID },
            { "44535543e9030c0056040b4144332211010010000100000004000000", DSU_INVALID },
            { "44535543e9030c00454a801f44332211020010000101000000000000", DSU_INVALID },
            { "44535543e9030c00f141f7b944332211020010000100000000000000", DSU_DATA },
            { "44535543e9030c00bd5f6c0344332211020010000200020000000009", DSU_INVALID },
            { "44535543e9030c0012cd5f3c44332211020010000203020000000001", DSU_DATA },
            { "44535543e9030400ef02b82e4433221100001000", DSU_VERSION },
            { "44535543ea0304001db670074433221100001000", DSU_INVALID },
            { "44535543e9030c00000df8ee44332211030010000000000000000000", DSU_INVALID },
            { "44535543e9030c0009b31e984433221101001000ffffffff00000000", DSU_INVALID },
        };
        for (i = 0; i < sizeof t / sizeof t[0]; i++) {
            n = unhex(t[i].hex, bad);
            CHECK_EQ(parse(bad, n, &r), t[i].want);
        }
    }
}

int main(void)
{
    test_property();
    test_packets();
    test_axes();
    test_requests();
    return test_done("dsu");
}
