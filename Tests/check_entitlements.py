#!/usr/bin/env python3
"""Checks the dext's two entitlements files against each other.

`make build` signs the dext with Driver/XPadDriver.entitlements;
`make build XPAD_BT=0` with Driver/XPadDriver-noBT.entitlements (and drops
the XPadGameSirBT personality), for a profile that does not grant
com.apple.developer.driverkit.transport.hid yet. The second must be the
first without that key, so the two builds differ in Bluetooth only, and
the first must have it, since Driver/Info.plist matches an IOHIDInterface.

    check_entitlements.py Driver/XPadDriver.entitlements Driver/XPadDriver-noBT.entitlements Driver/Info.plist

SPDX-License-Identifier: GPL-3.0-or-later
"""
import plistlib
import sys

HID = "com.apple.developer.driverkit.transport.hid"


def load(path):
    with open(path, "rb") as f:
        return plistlib.load(f)


def main(args):
    if len(args) != 3:
        sys.exit(__doc__)
    full, nobt, info = (load(p) for p in args)
    errors = []
    hid_personalities = sorted(n for n, p in (info.get("IOKitPersonalities") or {}).items()
                               if p.get("IOProviderClass") == "IOHIDInterface")
    if full.get(HID) is not True:
        errors.append(f"{args[0]}: no {HID} = true, but {args[2]} matches an IOHIDInterface "
                      f"({', '.join(hid_personalities) or 'none'})")
    if not hid_personalities:
        errors.append(f"{args[2]}: no IOHIDInterface personality (XPadGameSirBT)")
    if HID in nobt:
        errors.append(f"{args[1]}: has {HID}")
    want = {k: v for k, v in full.items() if k != HID}
    if nobt != want:
        diff = sorted(set(want) ^ set(nobt) | {k for k in want.keys() & nobt.keys() if want[k] != nobt[k]})
        errors.append(f"{args[1]}: differs from {args[0]} by more than {HID}: {diff}")
    if errors:
        for line in errors:
            print("entitlements: " + line, file=sys.stderr)
        return 1
    print(f"entitlements: XPAD_BT=0 drops only {HID} ({len(want)} other keys the same)")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
