/*
 * xpadctl — diagnostics for XPadMac: what macOS sees of an Xbox / GameSir
 * controller, raw HID reports, rumble byte order, the GameController view,
 * and (built WITH_LIBUSB=1) a userspace GIP host.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "xpadctl.h"

#include <stdio.h>
#include <string.h>

static void usage(FILE *f)
{
    fprintf(f,
        "xpadctl %s — công cụ chẩn đoán tay cầm cho XPadMac\n"
        "\n"
        "Cách dùng: xpadctl <lệnh> [tuỳ chọn]\n"
        "\n"
        "Lệnh:\n"
        "  doctor                 Kiểm tra toàn bộ: macOS, SIP, thiết bị USB, HID,\n"
        "                         GameController, driver XPadMac và ứng dụng.\n"
        "  hid [--vid V --pid P]  In từng báo cáo HID thô và trạng thái đã giải mã.\n"
        "                         Mặc định: GameSir 3537:1022 và thiết bị XPad 045E:0B13.\n"
        "        --all            In mọi báo cáo (mặc định chỉ in khi có thay đổi).\n"
        "        --seconds N      Tự thoát sau N giây.\n"
        "  rumble-probe           Gửi lần lượt từng byte rung tới 3537:1022 để tìm\n"
        "                         thứ tự motor (mỗi mẫu 1 giây, rồi tắt rung).\n"
        "  gc [--seconds N]       Xem trực tiếp tay cầm qua GameController (10 lần/giây).\n"
#ifdef XPADCTL_WITH_LIBUSB
        "  gip [tuỳ chọn]         Chạy thử máy chủ GIP trong userspace (libusb) và in\n"
        "                         trạng thái đã giải mã. Xem: xpadctl gip --help\n"
#else
        "  gip                    (không có: build lại với `make WITH_LIBUSB=1`)\n"
#endif
        "  help                   Hiện hướng dẫn này.\n"
        "\n"
        "VID/PID viết bằng hệ 16 (vd. 3537, 0x1022). Ctrl-C để thoát các lệnh chạy liên tục.\n",
        XPADCTL_VERSION);
}

int main(int argc, char **argv)
{
    const char *cmd;

    /* Line-buffer stdout even when piped, so live output appears promptly. */
    setvbuf(stdout, NULL, _IOLBF, 0);

    if (argc < 2) {
        usage(stderr);
        return 2;
    }
    cmd = argv[1];
    if (!strcmp(cmd, "help") || !strcmp(cmd, "--help") || !strcmp(cmd, "-h")) {
        usage(stdout);
        return 0;
    }
    if (!strcmp(cmd, "--version") || !strcmp(cmd, "version")) {
        printf("xpadctl %s\n", XPADCTL_VERSION);
        return 0;
    }

    xpadctl_signals_install();

    /* Each command sees its own arguments as argv[1..argc). */
    if (!strcmp(cmd, "doctor")) return xpadctl_cmd_doctor(argc - 1, argv + 1);
    if (!strcmp(cmd, "hid")) return xpadctl_cmd_hid(argc - 1, argv + 1);
    if (!strcmp(cmd, "rumble-probe")) return xpadctl_cmd_rumble_probe(argc - 1, argv + 1);
    if (!strcmp(cmd, "gc")) return xpadctl_cmd_gc(argc - 1, argv + 1);
    if (!strcmp(cmd, "gip")) {
#ifdef XPADCTL_WITH_LIBUSB
        return xpadctl_cmd_gip(argc - 1, argv + 1);
#else
        fprintf(stderr, "xpadctl gip: bản này được build không có libusb.\n"
                        "Build lại: make -C Tools/xpadctl WITH_LIBUSB=1 (cần Homebrew libusb ở /opt/homebrew)\n");
        return 2;
#endif
    }

    fprintf(stderr, "xpadctl: không có lệnh \"%s\".\n\n", cmd);
    usage(stderr);
    return 2;
}
