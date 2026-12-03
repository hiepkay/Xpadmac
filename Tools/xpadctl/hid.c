/*
 * xpadctl hid           — raw HID input reports plus the decoded xpad_state
 * xpadctl rumble-probe  — find the GameSir 3537:1022 rumble byte order
 *
 * Both go through IOHIDManager. Matching is limited to the gamepad /
 * joystick top-level collections: the GameSir 1022 is a composite device
 * whose second interface is a keyboard + mouse, and opening keyboards needs
 * the Input Monitoring permission (and would capture typing).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "xpadctl.h"

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/hid/IOHIDKeys.h>
#include <IOKit/hid/IOHIDManager.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* HID usages: Generic Desktop page, and the application collections a game
 * controller declares. */
#define USAGE_PAGE_GENERIC_DESKTOP 0x01
static const int controller_usages[] = { 0x04 /* Joystick */, 0x05 /* Game Pad */,
                                         0x08 /* Multi-axis Controller */ };

/* ---- shared IOHIDManager plumbing ------------------------------------------- */

typedef struct {
    uint16_t vid, pid;
    int any_pid;
} hid_filter;

static void dict_set_int(CFMutableDictionaryRef d, CFStringRef key, int v)
{
    CFNumberRef n = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &v);
    CFDictionarySetValue(d, key, n);
    CFRelease(n);
}

/* One matching dictionary per (filter, controller usage). */
static CFArrayRef matching_for(const hid_filter *filters, size_t nfilters)
{
    CFMutableArrayRef arr = CFArrayCreateMutable(kCFAllocatorDefault, 0, &kCFTypeArrayCallBacks);
    size_t i, u;

    for (i = 0; i < nfilters; i++) {
        for (u = 0; u < sizeof controller_usages / sizeof controller_usages[0]; u++) {
            CFMutableDictionaryRef d = CFDictionaryCreateMutable(
                kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
            dict_set_int(d, CFSTR(kIOHIDVendorIDKey), filters[i].vid);
            if (!filters[i].any_pid) dict_set_int(d, CFSTR(kIOHIDProductIDKey), filters[i].pid);
            dict_set_int(d, CFSTR(kIOHIDDeviceUsagePageKey), USAGE_PAGE_GENERIC_DESKTOP);
            dict_set_int(d, CFSTR(kIOHIDDeviceUsageKey), controller_usages[u]);
            CFArrayAppendValue(arr, d);
            CFRelease(d);
        }
    }
    return arr;
}

static long long dev_int(IOHIDDeviceRef dev, CFStringRef key, long long fallback)
{
    long long v;
    return xpadctl_cf_number(IOHIDDeviceGetProperty(dev, key), &v) ? v : fallback;
}

static void dev_str(IOHIDDeviceRef dev, CFStringRef key, char *out, size_t out_max)
{
    if (!xpadctl_cf_string(IOHIDDeviceGetProperty(dev, key), out, out_max)) out[0] = '\0';
}

/* Parses --vid/--pid (and the flags each command adds) out of argv. */
typedef struct {
    int have_vid, have_pid;
    uint16_t vid, pid;
    int all;
    double seconds;
} hid_args;

static int parse_hid_args(const char *cmd, int argc, char **argv, hid_args *a, int allow_extra)
{
    int i;

    memset(a, 0, sizeof *a);
    for (i = 1; i < argc; i++) {
        const char *s = argv[i];
        if (!strcmp(s, "--vid") || !strcmp(s, "--pid")) {
            uint16_t v;
            if (i + 1 >= argc) return xpadctl_usage_error(cmd, "%s cần một giá trị (hệ 16, vd. 3537)", s);
            if (!xpadctl_parse_hex16(argv[++i], &v))
                return xpadctl_usage_error(cmd, "giá trị không hợp lệ cho %s: \"%s\" (hệ 16, 0..FFFF)", s, argv[i]);
            if (s[2] == 'v') { a->vid = v; a->have_vid = 1; }
            else { a->pid = v; a->have_pid = 1; }
        } else if (allow_extra && !strcmp(s, "--all")) {
            a->all = 1;
        } else if (allow_extra && !strcmp(s, "--seconds")) {
            if (i + 1 >= argc || !xpadctl_parse_seconds(argv[i + 1], &a->seconds))
                return xpadctl_usage_error(cmd, "--seconds cần một số giây không âm");
            i++;
        } else {
            return xpadctl_usage_error(cmd, "tuỳ chọn không rõ: %s", s);
        }
    }
    if (a->have_pid && !a->have_vid)
        return xpadctl_usage_error(cmd, "--pid cần đi kèm --vid");
    return 0;
}

/* ---- xpadctl hid -------------------------------------------------------------- */

typedef enum { DECODE_RAW, DECODE_GAMESIR, DECODE_XBOX } decoder_kind;

typedef struct {
    IOHIDDeviceRef dev;
    int index;                  /* #n in the output */
    uint16_t vid, pid;
    decoder_kind kind;
    uint8_t *buf;               /* IOHIDManager writes reports here */
    CFIndex buf_len;
    uint8_t last[256];
    size_t last_len;
    int have_last;
    unsigned long reports, printed, undecoded;
} hid_dev;

#define HID_MAX_DEVS 8

static struct {
    hid_dev *devs[HID_MAX_DEVS];
    int next_index;
    int print_all;
    unsigned long total_reports;
    int ever_seen;
} H;

static const char *decoder_name(decoder_kind k)
{
    switch (k) {
    case DECODE_GAMESIR: return "GameSir HID (Shared/xpad_gamesir.c)";
    case DECODE_XBOX:    return "Xbox Wireless Controller, báo cáo 1";
    default:             return "không giải mã (chỉ in byte thô)";
    }
}

static void on_input(void *ctx, IOReturn result, void *sender, IOHIDReportType type, uint32_t report_id,
                     uint8_t *report, CFIndex len)
{
    hid_dev *d = ctx;
    char hex[3 * 64 + 8], decoded[160];
    xpad_state st;
    size_t n = len > 0 ? (size_t)len : 0;
    int changed;

    (void)sender; (void)type; (void)report_id;
    if (result != kIOReturnSuccess || !d) return;
    d->reports++;
    H.total_reports++;

    if (n > sizeof d->last) {
        changed = 1;                    /* too long to remember: always shown */
    } else {
        changed = !d->have_last || n != d->last_len || memcmp(report, d->last, n) != 0;
        memcpy(d->last, report, n);
        d->last_len = n;
        d->have_last = 1;
    }
    if (!changed && !H.print_all) return;
    d->printed++;

    xpadctl_hex(hex, sizeof hex, report, n);
    decoded[0] = '\0';
    xpad_state_reset(&st);
    if (d->kind == DECODE_GAMESIR) {
        if (xpad_gamesir_parse(report, n, &st)) xpadctl_format_state(&st, decoded, sizeof decoded);
        else { d->undecoded++; snprintf(decoded, sizeof decoded, "(không giải mã được: cần %u byte)", XPAD_GAMESIR_HID_IN_LEN); }
    } else if (d->kind == DECODE_XBOX) {
        if (xpadctl_xbox_decode(report, n, &st)) xpadctl_format_state(&st, decoded, sizeof decoded);
        else { d->undecoded++; snprintf(decoded, sizeof decoded, "(không phải báo cáo 1, %u byte)", XPAD_XBOX_INPUT_LEN); }
    }

    printf("[%7.3f] #%d %04x:%04x (%2zu B) %s\n", xpadctl_now_ms() / 1000.0, d->index, d->vid, d->pid, n, hex);
    if (decoded[0]) printf("          %s\n", decoded);
}

static void on_matched(void *ctx, IOReturn result, void *sender, IOHIDDeviceRef dev)
{
    char product[128], transport[64], source[128];
    hid_dev *d;
    long long max_in;
    int slot;

    (void)ctx; (void)result; (void)sender;
    for (slot = 0; slot < HID_MAX_DEVS; slot++)
        if (H.devs[slot] && H.devs[slot]->dev == dev) return;   /* already known (matched by two usages) */
    for (slot = 0; slot < HID_MAX_DEVS && H.devs[slot]; slot++) {}  /* first free slot */
    if (slot == HID_MAX_DEVS) {
        fprintf(stderr, "xpadctl hid: quá nhiều thiết bị, bỏ qua một thiết bị.\n");
        return;
    }

    d = calloc(1, sizeof *d);
    if (!d) return;
    d->dev = dev;
    d->index = ++H.next_index;
    d->vid = (uint16_t)dev_int(dev, CFSTR(kIOHIDVendorIDKey), 0);
    d->pid = (uint16_t)dev_int(dev, CFSTR(kIOHIDProductIDKey), 0);
    dev_str(dev, CFSTR(kIOHIDProductKey), product, sizeof product);
    dev_str(dev, CFSTR(kIOHIDTransportKey), transport, sizeof transport);
    dev_str(dev, CFSTR("XPadSource"), source, sizeof source);

    if (source[0] || (d->vid == XPAD_XBOX_VID && d->pid == XPAD_XBOX_PID)) d->kind = DECODE_XBOX;
    else if (d->vid == XPAD_GAMESIR_VID && d->pid == XPAD_GAMESIR_HID_PID) d->kind = DECODE_GAMESIR;
    else d->kind = DECODE_RAW;

    max_in = dev_int(dev, CFSTR(kIOHIDMaxInputReportSizeKey), 64);
    d->buf_len = max_in > 0 && max_in <= 4096 ? (CFIndex)max_in : 64;
    d->buf = calloc(1, (size_t)d->buf_len);
    if (!d->buf) { free(d); return; }
    H.devs[slot] = d;
    H.ever_seen = 1;

    printf("[%7.3f] #%d đã kết nối: %04x:%04x \"%s\" transport=%s%s%s%s, báo cáo vào tối đa %ld B\n",
           xpadctl_now_ms() / 1000.0, d->index, d->vid, d->pid, product[0] ? product : "?",
           transport[0] ? transport : "?", source[0] ? ", XPadSource=\"" : "", source, source[0] ? "\"" : "",
           (long)d->buf_len);
    printf("          giải mã: %s\n", decoder_name(d->kind));
    IOHIDDeviceRegisterInputReportCallback(dev, d->buf, d->buf_len, on_input, d);
}

static void on_removed(void *ctx, IOReturn result, void *sender, IOHIDDeviceRef dev)
{
    int slot;

    (void)ctx; (void)result; (void)sender;
    for (slot = 0; slot < HID_MAX_DEVS; slot++) {
        hid_dev *d = H.devs[slot];
        if (!d || d->dev != dev) continue;
        printf("[%7.3f] #%d đã ngắt kết nối (%lu báo cáo)\n", xpadctl_now_ms() / 1000.0, d->index, d->reports);
        IOHIDDeviceRegisterInputReportCallback(dev, d->buf, d->buf_len, NULL, NULL);
        free(d->buf);
        free(d);
        H.devs[slot] = NULL;
    }
}

int xpadctl_cmd_hid(int argc, char **argv)
{
    hid_args a;
    hid_filter filters[2];
    size_t nfilters;
    IOHIDManagerRef mgr;
    CFArrayRef match;
    IOReturn r;
    int rc, hinted = 0, slot;

    if ((rc = parse_hid_args("hid", argc, argv, &a, 1))) return rc;
    if (a.have_vid) {
        filters[0].vid = a.vid;
        filters[0].pid = a.pid;
        filters[0].any_pid = !a.have_pid;
        nfilters = 1;
    } else {
        /* GameSir HID mode, and what the XPad driver publishes. */
        filters[0].vid = XPAD_GAMESIR_VID; filters[0].pid = XPAD_GAMESIR_HID_PID; filters[0].any_pid = 0;
        filters[1].vid = XPAD_XBOX_VID;    filters[1].pid = XPAD_XBOX_PID;        filters[1].any_pid = 0;
        nfilters = 2;
    }
    H.print_all = a.all;

    mgr = IOHIDManagerCreate(kCFAllocatorDefault, kIOHIDOptionsTypeNone);
    if (!mgr) { fprintf(stderr, "xpadctl hid: không tạo được IOHIDManager.\n"); return 1; }
    match = matching_for(filters, nfilters);
    IOHIDManagerSetDeviceMatchingMultiple(mgr, match);
    CFRelease(match);
    IOHIDManagerRegisterDeviceMatchingCallback(mgr, on_matched, NULL);
    IOHIDManagerRegisterDeviceRemovalCallback(mgr, on_removed, NULL);
    IOHIDManagerScheduleWithRunLoop(mgr, CFRunLoopGetCurrent(), kCFRunLoopDefaultMode);

    /* Opens every matching device now and later (hot-plug). */
    r = IOHIDManagerOpen(mgr, kIOHIDOptionsTypeNone);
    if (r != kIOReturnSuccess) {
        fprintf(stderr, "xpadctl hid: IOHIDManagerOpen lỗi 0x%08x.\n", r);
        if (r == kIOReturnNotPermitted)
            fprintf(stderr, "  → Cấp quyền \"Theo dõi đầu vào\" (Input Monitoring) cho Terminal trong "
                            "System Settings › Privacy & Security, rồi chạy lại.\n");
    }

    if (a.have_vid) {
        if (a.have_pid) printf("Đang nghe HID %04x:%04x", a.vid, a.pid);
        else printf("Đang nghe HID của hãng %04x (mọi PID)", a.vid);
    } else {
        printf("Đang nghe HID 3537:1022 (GameSir) và 045e:0b13 (XPad / Xbox Wireless Controller)");
    }
    printf("%s. Ctrl-C để thoát.\n", a.all ? ", in mọi báo cáo" : ", chỉ in khi báo cáo thay đổi (--all để in tất cả)");

    xpadctl_set_deadline(a.seconds);
    while (!xpadctl_should_stop()) {
        xpadctl_run_loop_for(0.25);
        if (!hinted && !H.ever_seen && xpadctl_now_ms() > 3000) {
            hinted = 1;
            printf("Chưa thấy thiết bị nào. Ở chế độ GIP (vd. 3537:1003/1004) tay cầm không phải là HID:\n"
                   "  chạy `xpadctl doctor` để xem macOS đang thấy gì.\n");
        }
    }

    printf("\nĐã nhận %lu báo cáo.\n", H.total_reports);
    for (slot = 0; slot < HID_MAX_DEVS; slot++) {
        hid_dev *d = H.devs[slot];
        if (!d) continue;
        printf("  #%d %04x:%04x: %lu báo cáo, in %lu%s\n", d->index, d->vid, d->pid, d->reports, d->printed,
               d->undecoded ? ", có báo cáo không giải mã được" : "");
        IOHIDDeviceRegisterInputReportCallback(d->dev, d->buf, d->buf_len, NULL, NULL);
    }
    IOHIDManagerUnscheduleFromRunLoop(mgr, CFRunLoopGetCurrent(), kCFRunLoopDefaultMode);
    IOHIDManagerClose(mgr, kIOHIDOptionsTypeNone);
    CFRelease(mgr);
    for (slot = 0; slot < HID_MAX_DEVS; slot++) {
        if (!H.devs[slot]) continue;
        free(H.devs[slot]->buf);
        free(H.devs[slot]);
        H.devs[slot] = NULL;
    }
    return 0;
}

/* ---- xpadctl rumble-probe ------------------------------------------------------- */

#define PROBE_ON_MS      1000   /* each pattern */
#define PROBE_GAP_MS      700   /* silence between patterns, to tell them apart */
#define PROBE_REFRESH_MS  250   /* re-send while on, in case the pad times rumble out */
#define PROBE_BYTES       ((int)XPAD_GAMESIR_HID_OUT_LEN)

static IOReturn send_rumble(IOHIDDeviceRef dev, const uint8_t bytes[XPAD_GAMESIR_HID_OUT_LEN])
{
    /* Report ID 0: the GameSir 1022 output report has no report ID. */
    return IOHIDDeviceSetReport(dev, kIOHIDReportTypeOutput, 0, bytes, XPAD_GAMESIR_HID_OUT_LEN);
}

static void rumble_off(IOHIDDeviceRef dev)
{
    static const uint8_t zeros[XPAD_GAMESIR_HID_OUT_LEN] = { 0 };
    IOReturn r = send_rumble(dev, zeros);

    if (r != kIOReturnSuccess) fprintf(stderr, "xpadctl rumble-probe: tắt rung lỗi 0x%08x\n", r);
}

int xpadctl_cmd_rumble_probe(int argc, char **argv)
{
    static const hid_filter gamesir = { XPAD_GAMESIR_VID, XPAD_GAMESIR_HID_PID, 0 };
    IOHIDManagerRef mgr;
    CFArrayRef match;
    CFSetRef set;
    IOHIDDeviceRef dev = NULL;
    IOReturn r;
    long long max_out;
    char product[128];
    int i, rc = 0, interrupted = 0;

    if (argc > 1) {
        if (!strcmp(argv[1], "--help") || !strcmp(argv[1], "-h")) {
            printf("xpadctl rumble-probe: gửi 4 mẫu rung (mỗi mẫu một byte = FF) tới GameSir 3537:1022,\n"
                   "mỗi mẫu 1 giây, rồi tắt rung. Ghi lại motor nào rung ở từng mẫu.\n");
            return 0;
        }
        return xpadctl_usage_error("rumble-probe", "lệnh này không có tuỳ chọn: %s", argv[1]);
    }

    mgr = IOHIDManagerCreate(kCFAllocatorDefault, kIOHIDOptionsTypeNone);
    if (!mgr) { fprintf(stderr, "xpadctl rumble-probe: không tạo được IOHIDManager.\n"); return 1; }
    match = matching_for(&gamesir, 1);
    IOHIDManagerSetDeviceMatchingMultiple(mgr, match);
    CFRelease(match);
    set = IOHIDManagerCopyDevices(mgr);
    if (set && CFSetGetCount(set) > 0) {
        CFIndex n = CFSetGetCount(set);
        const void **all = calloc((size_t)n, sizeof *all);

        if (n > 1) printf("Có %ld thiết bị 3537:1022, dùng thiết bị đầu tiên.\n", (long)n);
        if (all) {
            CFSetGetValues(set, all);
            dev = (IOHIDDeviceRef)CFRetain(all[0]);
            free(all);
        }
    }
    if (set) CFRelease(set);

    if (!dev) {
        fprintf(stderr,
                "\xe2\x9d\x8c Không thấy tay cầm GameSir ở chế độ HID (3537:1022, gamepad).\n"
                "   → Cắm lại tay cầm và đợi vài giây: trên macOS G7 Pro tự chuyển sang 3537:1022.\n"
                "   → Nếu driver XPadMac đang chạy, tay cầm hiện thành 045E:0B13 — khi đó thử rung bằng\n"
                "     ứng dụng XPadMac (mục \"Tay cầm\", nút \"Thử rung\"), không dùng lệnh này.\n"
                "   → `xpadctl doctor` cho biết macOS đang thấy thiết bị nào.\n");
        CFRelease(mgr);
        return 1;
    }

    dev_str(dev, CFSTR(kIOHIDProductKey), product, sizeof product);
    max_out = dev_int(dev, CFSTR(kIOHIDMaxOutputReportSizeKey), -1);
    printf("Thiết bị: 3537:1022 \"%s\", báo cáo ra tối đa %lld B\n", product[0] ? product : "?", max_out);
    if (max_out == 0) {
        fprintf(stderr, "\xe2\x9d\x8c Thiết bị không khai báo báo cáo ra (output report): không gửi được lệnh rung.\n");
        CFRelease(dev);
        CFRelease(mgr);
        return 1;
    }
    if (max_out > 0 && max_out != XPAD_GAMESIR_HID_OUT_LEN)
        printf("\xe2\x9a\xa0\xef\xb8\x8f  Báo cáo ra dài %lld B, không phải %u B như dự kiến: vẫn thử gửi %u B.\n",
               max_out, XPAD_GAMESIR_HID_OUT_LEN, XPAD_GAMESIR_HID_OUT_LEN);

    r = IOHIDDeviceOpen(dev, kIOHIDOptionsTypeNone);
    if (r != kIOReturnSuccess) {
        fprintf(stderr, "\xe2\x9d\x8c Không mở được thiết bị (lỗi 0x%08x).\n", r);
        CFRelease(dev);
        CFRelease(mgr);
        return 1;
    }

    printf("Cầm tay cầm lên. Mỗi mẫu rung %d ms, nghỉ %d ms. Ctrl-C để dừng (rung sẽ được tắt).\n\n",
           PROBE_ON_MS, PROBE_GAP_MS);
    for (i = 0; i < PROBE_BYTES && !interrupted; i++) {
        uint8_t pat[XPAD_GAMESIR_HID_OUT_LEN] = { 0 };
        long start;

        pat[i] = 0xFF;
        printf("[%d/%d] Đang gửi %02X %02X %02X %02X (byte %d = FF) — motor nào đang rung?\n",
               i + 1, PROBE_BYTES, pat[0], pat[1], pat[2], pat[3], i);
        start = xpadctl_now_ms();
        while (xpadctl_now_ms() - start < PROBE_ON_MS) {
            r = send_rumble(dev, pat);
            if (r != kIOReturnSuccess) {
                fprintf(stderr, "      gửi lỗi 0x%08x\n", r);
                if (i == 0) { rc = 1; interrupted = 1; }   /* nothing gets through: stop */
                break;
            }
            if (!xpadctl_sleep_ms(PROBE_REFRESH_MS)) { interrupted = 1; break; }
        }
        rumble_off(dev);
        if (!interrupted && i + 1 < PROBE_BYTES && !xpadctl_sleep_ms(PROBE_GAP_MS)) interrupted = 1;
    }
    rumble_off(dev);
    printf("\nĐã gửi 00 00 00 00 (tắt rung).\n");

    if (!rc && !interrupted) {
        printf("\nĐọc kết quả (motor trái = nặng/tần số thấp, phải = nhẹ/tần số cao, cò = rung ở LT/RT):\n"
               "  byte0 trái, byte1 phải, byte2 cò LT, byte3 cò RT  → XPAD_GAMESIR_RUMBLE_ORDER=0 (mặc định)\n"
               "  byte0 phải, byte1 trái, byte2 cò LT, byte3 cò RT  → XPAD_GAMESIR_RUMBLE_ORDER=1\n"
               "  byte0 cò LT, byte1 cò RT, byte2 trái, byte3 phải  → XPAD_GAMESIR_RUMBLE_ORDER=2\n"
               "Thứ tự khác: hãy ghi lại cả 4 kết quả và báo cho người phát triển.\n");
    } else if (interrupted && !rc) {
        printf("Đã dừng giữa chừng.\n");
    }

    IOHIDDeviceClose(dev, kIOHIDOptionsTypeNone);
    CFRelease(dev);
    CFRelease(mgr);
    return rc;
}
