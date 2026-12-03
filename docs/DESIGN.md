# XPadMac — design

Make Xbox One (GIP) controllers that macOS ignores, and the GameSir G7 Pro, show up on macOS 27 (Apple Silicon, SIP on) as an **Xbox Wireless Controller**. Then GameController-framework games, System Settings › Game Controllers, Safari and IOHID apps all see a standard Xbox pad.

## Why macOS ignores these pads (measured on this Mac)

- Apple's `/System/Library/DriverExtensions/XboxGamepad.dext` matches only `045E:028E/02EA/0B00/0B12`. A GIP pad with another VID or PID gets no driver, no configuration and no interfaces.
- How the GameSir G7 Pro behaves:
  - Plugged in, it enumerates as GIP (`3537:1003` on the cable, `3537:1004` through the dock or receiver).
  - It then falls back to a plain HID gamepad, `3537:1022`, and stays there until it is power-cycled:
    - over the cable, after about 1 s on its own, because macOS doesn't enumerate it the way Windows does;
    - on the dock, about 0.1–2 s after a host configures it and runs a GIP bring-up.
  - In HID mode `AppleUserHIDDrivers` takes it, but **GameController never lists it**. It isn't one of Apple's known controllers.
- Virtual HID (`IOHIDUserDevice`) needs the restricted entitlement `com.apple.developer.hid.virtual.device`. Apple must approve it. An unentitled or ad-hoc binary gets SIGKILLed.
- **DriverKit "Development" entitlements are free** for any paid team. A development-signed dext activates with SIP on, provided:
  - the app is in /Applications;
  - the profile lists this Mac's provisioning UDID `<PROVISIONING_UDID>`;
  - the user approves it.
- In the kernel, `AppleGCHIDUserEventDriver::probe` lets a non-Apple dext's HID device match only personalities with `GCIOMatchVirtual=true`. Those are the Bluetooth Xbox IDs: `045E:0B13/0B23/0B4F`, `02E0/02FD/0B20`, and the Elite BT IDs.
- Apple's `XboxOneHIDServicePlugin` parses the report at fixed offsets. It requires `VendorID == 0x045E`, a `Transport` other than `"USB"`, and a PID in its list.
- **So the driver publishes `045E:0B13`, Transport `BluetoothLowEnergy`, the real 283-byte BLE descriptor, 17-byte input report 1 and 9-byte rumble output report 3.**

The evidence is in `docs/research/`. Sources: kernelcache disassembly, Apple DTS forum threads, Linux xpad/xone, SDL, and GameSir's FAQ.

## Layout and ownership

```
XPadMac/
  project.yml              xcodegen spec: app + dext (+ embeds dext in app)        [build agent]
  Config.xcconfig          DEVELOPMENT_TEAM, BUNDLE_ID_PREFIX, versions            [build agent]
  Makefile                 test / tool / project / build-unsigned / build / install / uninstall
  README.md                Vietnamese user guide                                    [build agent]
  LICENSE                  GPL-3.0 (gip.c derives from AnyPad's GPL-3 code)
  docs/DESIGN.md           this file;  docs/research/  evidence
  Shared/                  pure C99, builds for DriverKit and host                  [core agent]
    xpad.h  gip.h          CONTRACT (written by the lead; do not change signatures)
    xpad_core.c            state reset, scaling, xpad_xbox_build_input, xpad_xbox_parse_rumble
    xpad_xbox_desc.c       const uint8_t xpad_xbox_desc[283] (verbatim from docs/research/xbox_series_ble_0b13_descriptor.bin)
    xpad_gamesir.c         xpad_gamesir_parse / xpad_gamesir_build_rumble
    xpad_gamesir_bt.c      xpad_gamesir_bt_parse: the GameSir's Bluetooth Classic reports
    xpad_x360.c            xpad_x360_parse / _build_rumble / _build_led: Xbox 360 wired (XInput) messages
    gip.c                  adapted from docs/research/anypad_gip.c.orig
    gip_auth.c/.h          GIP authentication, the host's side (from xone's auth/auth.c, GPL-2.0-or-later)
    gip_crypto.c/.h        SHA-256, HMAC, xone's PRF, RSA PKCS#1 v1.5, P-256 ECDH (pure C99)
  Driver/                  DriverKit extension "XPadDriver"                         [driver agent]
    XPadHIDGamepad.iig/.cpp   IOUserUSBHostHIDDevice subclass: GameSir 3537:1022 iface 0
    XPadGIPDevice.iig/.cpp    IOService on IOUSBHostDevice: sets configuration for GIP pads
    XPadGIPGamepad.iig/.cpp   IOUserHIDDevice on IOUSBHostInterface FF/47/D0: GIP host
    XPadBTGamepad.iig/.cpp    IOUserHIDDevice on the IOHIDInterface of the GameSir over Bluetooth
    XPad360Gamepad.iig/.cpp   IOUserHIDDevice on IOUSBHostInterface FF/5D/01: Xbox 360 (XInput) pads
    XPadLog.cpp               xpad_log() -> os_log; xpad_random() -> arc4random_buf
    Info.plist                IOKitPersonalities (below)
    XPadDriver.entitlements   development entitlements (below)
    XPadDriver-noBT.entitlements  the same without transport.hid (`make build XPAD_BT=0`)
  App/                     SwiftUI host app "XPadMac"                               [app agent]
  Tools/xpadctl/           C + one Objective-C file, built by the Makefile          [tool agent]
  Tests/                   host unit tests in C, `make test`                         [core agent]
```

Bundle IDs: app `$(BUNDLE_ID_PREFIX)xpadmac`, dext `$(BUNDLE_ID_PREFIX)xpadmac.driver`. `BUNDLE_ID_PREFIX` defaults to `com.example.` and `DEVELOPMENT_TEAM` to `ABCDE12345`. Both can be overridden: `make build TEAM=... PREFIX=...`.

## Shared core (C99)

- No OS headers beyond `<stdint.h> <stddef.h> <string.h> <stdarg.h> <stdio.h>`. `stdio` is used only for `snprintf`/`vsnprintf` in the log helpers. Check that these exist in the DriverKit SDK (`DriverKit.sdk/System/DriverKit/usr/include`). If they don't, fall back to a tiny hex formatter.
- No heap, no globals except const tables.
- Two hooks are implemented per platform: `xpad_log` and `xpad_random` (the driver and xpadctl: `arc4random_buf`, which DriverKit's libSystem exports; the tests: a deterministic source). `Tests/driverkit_check.sh` allows exactly these two undefined symbols beyond libSystem.
- `xpad_xbox_build_input`: the layout is in `xpad.h`. The hat comes from the D-pad bits: U=1, U+R=2, R=3, D+R=4, D=5, D+L=6, L=7, U+L=8, none=0. Opposing bits cancel per axis (as Linux xpad's hat axes do): U+D and L+R give 0, U+D+L gives W=7.
- `xpad_gamesir_parse` takes two forms. The pad's descriptor read on 2026-12-03 (166 bytes) puts a report ID 1 before the same 9 bytes, and adds a vendor report 0x43 that is dropped; read as the old form, every field was one byte off. Sample captures from this pad in the old form (9 bytes, no report ID):
  - `00 00 0f 80 80 80 80 00 00`: idle (hat 0x0f = none, sticks centred).
  - `00 02 0f 80 80 80 80 00 f9`: RT pressed. The digital bit is b9 (byte 1 bit 1) and RT analog is 0xF9.
  - `00 00 0f 8a 7d 80 80 00 00`: left stick slightly right and up.
  - The digital LT/RT bits (b8/b9) are ignored. Triggers come from the analog bytes [7]/[8].
- `xpad_gamesir_build_rumble`: four bytes `strong, weak, lt, rt`, each 0..100 scaled to 0..255. `XPAD_GAMESIR_RUMBLE_ORDER` selects other orders: 1 = weak,strong,lt,rt; 2 = lt,rt,strong,weak. `xpadctl rumble-probe` finds the real order.
- `gip.c`: port the AnyPad state machine. Keep:
  - the bring-up order and vendor quirks;
  - the acks and chunking;
  - `waits_for_hello` for VID 0x3537;
  - module filtering.

  Change:
  - **Identify before the bring-up.** A Hello is answered with `04 20 SS 00` (seq_sys), as SDL (`UpdateInitState`: ANNOUNCED → IDENTIFYING, `CONTROLLER_IDENTIFY_TIMEOUT_MS` 100), xone and Windows do; AnyPad and Linux xpad skip it, and the capture shows the GameSir dock 3537:1004 leaving GIP 1.35 s after AnyPad's bring-up alone. The burst (START, LED, security, rumble stop, unchanged and in the same order) follows the end of the pad's 0x04 metadata reply (a whole frame, or the empty chunk that closes a chunked one), 100 ms without any part of it, or 500 ms after the request. While identifying the state is `GIP_WAIT_UP` with `bursts == 0`; status, Guide and input are taken in but don't make the pad ACTIVE before the burst has gone out. Blind bring-ups (no Hello) don't identify. The dock still left GIP (3537:1022) about 1.2 s after ACTIVE with identify + fake "security complete", while xone (real authentication) keeps it; hence the next item.
  - **Authentication (0x06), as xone does it** (`gip_auth.c`; xone `auth/auth.c`, `auth/crypto.c`, framing from `bus/protocol.c`). For GameSir pads (VID 0x3537) and with `GIP_OPT_AUTH`; `GIP_OPT_FAKE_AUTH` turns it off. The v1 Host Hello (`06 30 SS 3A` + 58 bytes) takes the place of the fake `06 20 SS 02 01 00` in the burst (after the LED, before the rumble stop, as xone's probe). The rest is driven by the pad:
    - v1: ack → request 02 → Client Hello → request 03 → Certificate (the first DER RSAPublicKey with a 2048-bit modulus in it) → Host Secret 05 (PKCS#1 v1.5 of a random 48-byte PMS, 274 bytes, chunked) → ack → Host Finish 07 → ack → request 08 → Client Finish, checked → `06 20 SS 02 01 00`.
    - v2 (the pad answers request 02 with another data command): transcript reset, Host Hello 21, request 22, 23, 24, Host Public Key 25 (P-256, 82 bytes, chunked), Host Finish 26, request 27, Client Finish 27, checked → complete.
    - Master secret = PRF(PMS, or SHA-256 of the ECDH X, "Master Secret", random_host ‖ random_client, 48); PRF = TLS 1.2 P_SHA256; Host/Device Finished = PRF(master, "Host Finished"/"Device Finished", transcript snapshot, 32). The transcript is SHA-256 over every host handshake message from byte 6 to the end of its payload (no 8-byte trailer) and every accepted pad data message from byte 6 on; requests, acks and "complete" are not hashed; a pad message is hashed before the reply to it is built. The session key ("EXPORTER DAWN ...") is not derived: xone's wired transport never uses it.
    - Framing: host messages over 58 bytes go as xone's `gip_send_pkt`: `06 F0 SS 3A <total>`, then on the pad's ack (`01 20 .. 09 | 00 06 20 got..`) the rest from `got` (≤ 5 chunks, last `B0`), then on the ack of the whole an empty `06 A0 SS 00 <total>`; every chunk keeps the first one's sequence (`seq_sec`). Pad messages are reassembled (at most 1088 bytes; larger or out-of-range chunks dropped). Chunked 0x06 frames are acked by xone's rule (asked, or the last chunk with data; never the empty one); other commands keep the old rule.
    - Fallback: on any failure (error byte, refusal, no key, point off the curve, Finished mismatch) or 2 s without a word on the handshake (a pad that had answered something in it gets a new Host Hello first, twice at most per identification), it logs why and sends the plain `06 20 SS 02 01 00`; the pad then gets a whole `T_UP` (2 s) from that frame before another bring-up, and the bring-ups after a fallback send the plain "complete" at once (`auth_skip`) until the pad identifies itself again (a Hello in wait-hello or silent, or a re-announce while active, which try the handshake afresh; so does `motion_retry`). A pad message that is not the one last asked for is ignored, unhashed: a late answer to a handshake that was started over. The cost for a pad that passes with fake auth but ignores the handshake is the 2 s wait for its "complete", once. A Hello again while the handshake moves on is logged and left alone (xone answers a repeated announce with an identify request only and never restarts the handshake); a bring-up after `T_UP` with the handshake stale, or a re-announce while active, starts it over; the keepalive never sends 06 in its middle. RSA and ECDH run inline (≈0.5 ms and ≈1 ms at -O2 on Apple silicon).
    - Known differences from xone's wire order, to try if the dock still leaves GIP: (1) xone sends the serial-number request `1E 20 SS 01 04` (`gip_init_input` → `gip_send_get_serial_number`) between the Host Hello and the rumble stop; gip.c sends it only with `GIP_OPT_SERIAL` (`xpadctl gip --serial`), off by default because the bring-up that reached ACTIVE on the dock did not have it; (2) xone uses one sequence counter per client for every command, gip.c separate ones (system 05/0A/04/1E, security 06, vendor 09/4D); (3) xone registers the client 700 ms after the metadata (`bus/bus.c` `gip_register_client`: `msleep(700)`, a workaround for pads unresponsive after wakeup), so its probe (START, LED, Host Hello, ...) comes that much later; gip.c brings the pad up as soon as the metadata reply ends.
  - **Input 0x20** into `xpad_state`, full precision. Payload `p`:
    - p0 b2 Menu, b3 View, b4 A, b5 B, b6 X, b7 Y;
    - p1 b0 Up, b1 Down, b2 Left, b3 Right, b4 LB, b5 RB, b6 LS, b7 RS;
    - p2..3 LT and p4..5 RT, 10 bits;
    - p6..13 LX LY RX RY as s16 LE, Y up-positive: use `xpad_axis_from_s16_inverted` for LY/RY (32767 → 0, 0 → exactly 0x8000, -32768 → 0xFFFF, so an idle pad gives the idle report);
    - Share bit0 at p[n-18] if n >= 32 and VID != 0x045E (Series layout; set `g->has_share`), as Linux xpad (`data[len-18]`, header included) and xone (`GIP_GP_BTN_SHARE_OFFSET`) read it: p14 for the GameSir's 32-byte payload, p18 for 36. A 44-byte payload is the DLI firmware layout (xone's offset 26, SDL's fw 5.5 case): Share at p18. Microsoft's own pads that reach us (02D1/02DD/02E3) have no Share.
  - **Guide (0x07)** p0 & 0x03 → `XPAD_BTN_GUIDE` (AnyPad and Linux xpad: the Adaptive Controller sends 2).
  - **Rumble frame**: `09 00 SS 09 00 0F LT RT strong weak FF 00 FF` (values 0..100, same scale as GameController). An all-zero rumble sends the same frame with zero magnitudes.
  - **Logging**: `log_line` becomes `xpad_log` (declared in gip.h).
- Tests (`Tests/`, plain C with a tiny assert macro, `make test` builds them with host clang and runs them):
  1. Descriptor: length 283 and CRC-16/ARC == 0x931D. A mini HID item walker computes report 1 input size = 16 bytes plus ID, and report 3 output size = 8 bytes plus ID.
  2. Every button and hat combination maps to the right bit and offset in the Xbox report. The idle report is `01 00 80 00 80 00 80 00 80 00 00 00 00 00 00 00 00`.
  3. The GameSir captures above decode as expected, with scaling edges 0x00/0x80/0xFF.
  3b. GameSir over Bluetooth (`test_gamesir_bt`): the pad's 284-byte descriptor walked against the parser's offsets; idle gives the exact idle report; every button, hat value and axis; the Guide/Share merge across reports 7, 2 and 1; short, mouse and unknown reports leave the state alone; a stripped report ID is detected from the length only (`xpad_gamesir_bt_missing_id`), also when the first data byte equals the ID; a fuzz run.
  4. GIP, from the real capture in `docs/research/capture_gip_async_plain.log`:
     - the hello frame `02 20 02 1c 00 11 22 33 44 55 00 00 37 35 04 10 01 00 02 00 49 02 02 00 02 0e 01 00 01 00 01 00` triggers the identification request `04 20 01 00`, then (the reply's end, or 100 ms) a bring-up whose first frame is `05 20 02 01 00`; the capture's own frames replayed on its timeline give exactly the captured bring-up 100 ms later, its 05/0A sequence numbers one further on;
     - status `03 20 00 04 87 00 00 00` goes to ACTIVE;
     - a synthetic input frame with known values decodes exactly;
     - ack frames are produced for flags & 0x10;
     - chunked frames don't crash; fuzz with random bytes for 10k iterations.
  5. Rumble parse: an active report → values; a stop report → zeros; GIP rumble frame bytes. The enable nibble uses xpadneo's bits (0x01 weak, 0x02 strong, 0x04 RT, 0x08 LT); motors not enabled are zero; 0xFF or an empty nibble is a stop; duration, delay and loop are not forwarded (GameController sends only 0x0F or 0xFF). `xpad_xbox_rumble_play_ms` gives how long a real pad plays a report on its own: (on + off) × (loop + 1) × 10 ms from bytes [6], [7], [8] (GameController's `0A 00 00` = 100 ms), 0 for a stop.
  6. Authentication: `test_crypto` (SHA-256 FIPS 180-2 and every length 0..200, HMAC RFC 4231, the TLS 1.2 PRF vector, RSA ciphertexts that OpenSSL decrypts, DER key parsing incl. a self-signed certificate with an empty subject, P-256 multiples of G and OpenSSL's ECDH secret) and `test_auth` (a simulated pad drives gip.c through the v1 and v2 handshakes; every 0x06 frame equals the model's byte for byte; then each failure, the switches, the keepalive, a fuzz run). The vectors are `Tests/auth_vectors.h`, written by `Tests/gen_auth_vectors.py` from the committed test keys in `Tests/vectors/` (Python's hashlib/hmac and integer arithmetic, cross-checked with `openssl pkeyutl -decrypt/-derive`); `make -C Tests` regenerates and compares it when python3 and openssl are there.
  7. Personalities (`Tests/check_personalities.py`): every USB personality in `Driver/Info.plist` uses a key combination IOUSBHostFamily matches (below), and the XPadMac ones match what this design asks. `Tests/check_entitlements.py`: `XPadDriver-noBT.entitlements` is `XPadDriver.entitlements` less `transport.hid`, and the full one has it because `Info.plist` matches an `IOHIDInterface`.
  8. After `make build` (not `make test`): `make check-product` runs `check_personalities.py` on the built dext's Info.plist (`--no-bt` for `XPAD_BT=0`: no `XPadGameSirBT` there), and `make check-profiles` runs `Tests/check_profiles.py` on the app and the dext: each embedded profile must list this Mac's Provisioning UDID and grant every restricted entitlement the bundle is signed with (`codesign -d --entitlements - --xml` against the profile's `Entitlements`; `com.apple.security.*` are not restricted; the profile's `*` and `TEAM.*` match any value). Either failing fails `make build`.

## Driver (DriverKit, C++ with .iig)

Common rules:
- Log with `os_log(OS_LOG_DEFAULT, "XPad: ...")`.
- Allocate in `init` or `Start`, release in `free` or `Stop`.
- Follow the ivars pattern: `struct X_IVars` allocated with `IONewZero`.
- No blocking in completion handlers.

**XPadHIDGamepad : IOUserUSBHostHIDDevice** (GameSir HID mode). The superclass opens the interface, reads the device's own descriptor and runs the interrupt-IN loop. Override these:
- `handleStart`: call super, then create a 17-byte `IOBufferMemoryDescriptor` for translated reports and an output buffer for rumble.
- `newDeviceDescription`: take super's dictionary (copy it into a new `OSDictionary`), then set:
  - `VendorID` = 0x045E;
  - `ProductID` = 0x0B13;
  - `VersionNumber` = 0x0517;
  - `Transport` = "BluetoothLowEnergy";
  - `Product` = "Xbox Wireless Controller";
  - `Manufacturer` = "Microsoft";
  - `SerialNumber`: keep the device's, or use "XPAD-" + locationID hex;
  - `ReportInterval`: keep.

  Also add a custom property `XPadSource` = "GameSir 3537:1022" for diagnostics.
- `newReportDescriptor`: `OSData::withBytes(xpad_xbox_desc, 283)`.
- `handleReport(timestamp, report, reportLength, reportType, options)`:
  - for input reports, map `report` (`CreateMapping`, cache it while the same descriptor pointer comes back);
  - `xpad_gamesir_parse` → `xpad_xbox_build_input` → write into the 17-byte buffer → `super::handleReport(timestamp, buf, 17, kIOHIDReportTypeInput, options)`;
  - drop reports that don't parse; pass other report types through unchanged.
- `setReport(report, reportType, options, completionTimeout, action)`:
  - if it is an output report with ID 3 (the ID is `options & 0xFF`, or the first byte), parse it with `xpad_xbox_parse_rumble`, build the 4-byte GameSir output, and call `super::setReport(ourBuffer, kIOHIDReportTypeOutput, 0 /* report ID 0 */, completionTimeout, action)`;
  - anything else: return `kIOReturnUnsupported` and complete the action with `CompleteReport`. HIDDriverKit's dispatcher (`IOHIDDevice::_ProcessReport_Impl`, disassembled) only logs a failed `setReport`/`getReport`; it never completes the action, so every override either passes the action to super (whose `IOUserUSBHostHIDDevice::setReport` completes it on every path) or completes it itself.
- `getReport`: `kIOReturnUnsupported` for feature/input reports the Xbox descriptor doesn't have.

**XPadGIPDevice : IOService** (provider `IOUSBHostDevice`), mirroring Apple's `XboxUSBDevice`:
- `Start`:
  - super;
  - `Open`;
  - `CopyConfigurationDescriptor(0)`; walk the interfaces; if none is FF/47/D0, log and return `kIOReturnUnsupported` (declines non-GIP class-255 devices);
  - `SetConfiguration(bConfigurationValue, true)` to match the interfaces;
  - `Close`;
  - `RegisterService()`.
- `Stop`: super.

Optional, behind the personality property `XPadWindowsDescriptors` = true (default false): before `SetConfiguration`, send the Windows probes:
- `GET_DESCRIPTOR(STRING, 0xEE)`, len 18;
- if it answers "MSFT100", the vendor request `0xC0 bVendorCode wIndex 4` for the compat ID.

**XPadGIPGamepad : IOUserHIDDevice** (provider `IOUSBHostInterface` FF/47/D0, `bInterfaceNumber` 0), the GIP host:
- `handleStart`:
  - `Open` the interface;
  - find the interrupt IN and OUT endpoints from the interface descriptor (helpers `IOUSBGetNextEndpointDescriptor` etc.);
  - `CopyPipe` both;
  - create 2 IN buffers of 64 bytes, each with its own `OSAction` (`CreateActionReadComplete`, declared `TYPE(IOUSBHostPipe::CompleteAsyncIO)`), and `AsyncIO` both. **Never cancel or time out the reads.** macOS clears the endpoint halt on cancelled transfers, and that upsets pads; verified with libusb;
  - create an OUT FIFO of 16 × 64-byte frames, one in flight at a time (`CreateActionWriteComplete`);
  - create an `IOTimerDispatchSource` firing every 20 ms → `gip_tick`. Get time from `mach_absolute_time` scaled, or `clock_gettime_nsec_np`; check what DriverKit offers;
  - call `gip_init(vid, pid from the interface's device)`;
  - set `g.reads = 1` after the first `AsyncIO`.
- `ReadComplete`:
  - on success, `gip_receive`; if `GIP_RX_STATE`, build the Xbox report and `handleReport`; resubmit;
  - while stopping (teardown), or on `kIOReturnNoDevice`: stop resubmitting;
  - on `kIOReturnAborted` while not stopping (our own `ClearStall` aborts every read queued on the endpoint, or the interface is going away and the resubmit fails): resubmit, without a clear;
  - on any other error, `kIOReturnNotResponding` (xHCI's transaction error on a pad still attached) and `kIOReturnOffline` included: the endpoint is now halted (IOUSBHostPipe.iig: every IO error but a timeout halts a bulk or interrupt endpoint), so `ClearStall(true)` and resubmit, as Apple's `IOUserUSBHostHIDDevice` retries. At most 8 non-success completions in a row (errors and aborts, both reads together), then a read stops. The OUT pipe is cleared the same way after a failed write (`NoDevice` and `Aborted` excepted). A pipe that works is never cleared or cancelled.
- `newDeviceDescription`: as for XPadHIDGamepad, with `XPadSource` = "GIP vvvv:pppp".
- `newReportDescriptor`: the Xbox descriptor.
- `setReport` with output ID 3 → `xpad_xbox_parse_rumble` → `gip_rumble` → enqueue; complete the action. The latest request always replaces an unsent one, also while the pad is not up (a stop then cancels a held-back start; a start is sent once the pad is up).
- **Rumble expiry (both HID classes).** The GIP frame (`FF 00 FF`) and the GameSir report hold a level for minutes or until told otherwise; a real Xbox Wireless Controller stops after the report's own play time, and GameController relies on that: it re-sends its 100 ms report every 100 ms while a haptic plays and does not send a stop when the client dies. So each start sets a deadline `now + xpad_xbox_rumble_play_ms + kXPadRumbleSlackMs` (200 ms), each stop clears it, and when it passes with no new report the driver stops the motors itself: XPadGIPGamepad checks it in its 20 ms timer and queues a zero rumble; XPadHIDGamepad arms a one-shot `IOTimerDispatchSource` (re-armed by every start) whose handler sends the zero GameSir report through `super::setReport` with its own `TYPE(IOHIDDevice::CompleteReport)` action. A lost stop must not leave the pad rumbling either: XPadGIPGamepad sends the latest request again on the next tick when a rumble frame's write fails (at most 8 in a row); XPadHIDGamepad, which does not see whether the client's own stop reached the pad, sends one backup stop 200 ms after a client stop, and resends a stop of its own that failed (100 ms later, at most 5 in a row). Any client report moves the deadline, so a backup or retried stop never overrides a newer start.
- `Stop`/`free`: cancel the timer, abort the pipes (only at teardown), close the interface, release.

**XPadBTGamepad : IOUserHIDDevice** (provider `IOHIDInterface`): the GameSir G7 Pro over Bluetooth Classic.
- What the pad is there (measured on this Mac): `3537:1022` "GameSir-G7 Pro", Transport `Bluetooth`, VersionNumber 283, MaxInputReportSize 13, MaxOutputReportSize 2, no feature reports. bluetoothd publishes it as an `IOHIDUserDevice`; Apple's `AppleUserHIDEventService`/`AppleUserHIDEventDriver` match its `IOHIDInterface` (probe score about 1201), and GameController ignores it, as it ignores the USB HID mode.
- The pad's 284-byte descriptor (walked in `Tests/test_gamesir_bt.c`) has four input reports, each buffer starting with its ID: 7 gamepad (11 bytes: X Y Z Rz u8, hat nibble, 16 buttons numbered as in USB mode, Accelerator = RT, Brake = LT, a pad byte), 2 consumer (12 bits: b7 AC Home, b8 AC Back, b9 Menu), 1 keyboard (Print Screen 0x46 = Share, as on USB interface 1) and 6 mouse (ignored). The only output report is the keyboard's LEDs, so **there is no rumble over Bluetooth**; SDL's vendor command `A2 03` was ignored over USB too.
- `xpad_gamesir_bt_parse` keeps a context per pad: Guide = report 7 b12 OR report 2 AC Home, Share = report 7 b15 OR Print Screen in report 1, View/Menu from report 7 only. Not yet confirmed on the pad: which report the Xbox and Share buttons really use (b12/b15 or the consumer/keyboard reports) and whether the numbering matches USB mode. The driver logs the first 40 raw reports that differ from the last of their ID and then 200 whose buttons changed (`XPad: GameSir BT raw #n id i ... -> parsed buttons 0x....`), so a `log stream` while pressing each button settles it without Input Monitoring.
- How it uses the interface (HIDDriverKit's own `IOUserHIDEventService`, disassembled from the DriverKit runtime: `createReportPool`, `Start`, `ReportAvailable`, `Stop`; API in `IOHIDInterface.iig`): `handleStart` creates 4 buffers of max(MaxInputReportSize, 64) bytes with `XPadCreateBuffer` and gives them to `AddReportToPool` **before** `Open(this, 0, action)` (action `TYPE(IOHIDInterface::ReportAvailable)`). Each report arrives in one of those buffers, its report ID first. Should a stack ever strip the ID, the driver puts it back, deciding from the length alone (`xpad_gamesir_bt_missing_id`: the descriptor's length for that ID less one; 10 for report 7, 2 for 2, 12 for 1, 7 for 6), never from the first byte, which is data then and can equal the ID (report 7's X axis at 0x07). It is parsed, published (`xpad_xbox_build_input` → `handleReport`), and the buffer goes back with `AddReportToPool`, or the pool runs dry. `Stop` closes the interface, then cancels the action (`XPadCancelAction`). `Start` calls `RegisterService()` after super.
- `newDeviceDescription`: `XPadCreateXboxDescription` with `XPadSource` = "GameSir BT 3537:1022", the interface's `SerialNumber` (the Bluetooth address), `LocationID` and `ReportInterval`. `getReport` serves the last report; `setReport` takes rumble report 3, completes it with success and drops it (logged once); anything else is `kIOReturnUnsupported`.
- Personality `XPadGameSirBT` (table below). Matching an `IOHIDInterface` needs `com.apple.developer.driverkit.transport.hid`. **If the dext's provisioning profile lacks it, AMFI refuses the whole dext**, USB and GIP included. The development profile installed so far (`DriverKit Team Provisioning Profile: com.example.xpadmac.driver`) has only `driverkit`, `family.hid.device` and `transport.usb`. Two safeguards:
  - `make build` ends with `make check-profiles`, which compares the dext's signed entitlements with its embedded profile's and fails, naming the key, when the profile lacks one (see Tests, 8). The fix is to turn on "DriverKit Transport HID (development)" for the dext's App ID in the developer portal and rebuild.
  - Until then, `make build XPAD_BT=0` builds the USB/GIP driver without Bluetooth: `Config.xcconfig` signs the dext with `Driver/XPadDriver-noBT.entitlements` (`XPAD_DEXT_ENTITLEMENTS`), and a script phase of the dext target (`project.yml`, after the Info.plist is processed, before signing) deletes `XPadGameSirBT` from the built Info.plist. Going back to `XPAD_BT=1` on the same build folder may keep the stripped Info.plist; the script phase then fails and asks for `make clean`.

**XPad360Gamepad : IOUserHIDDevice** (provider `IOUSBHostInterface` FF/5D/01, `bInterfaceNumber` 0): Xbox 360 wired (XInput) pads.
- What it is for: the GameSir G7 Pro's XInput mode, entered with Xbox + Share held about 3 s on the cable, and stable from then on. Read on this Mac with libusb: `3537:100A` bcdDevice 0x0249, "Xbox 360 Controller for Windows", `bDeviceClass` 0 (composite, so Apple's `AppleUSBHostCompositeDevice` configures it), configuration 1 with 5 interfaces: 0 = FF/5D/01 with the XInput class descriptor 0x21, interrupt IN 0x82 (32 bytes, 1 ms) and OUT 0x02 (32 bytes, 8 ms), no driver; 1 = HID 03/00/00 whose 214-byte descriptor is the one of `1022`'s interface 1 (Share = keyboard Print Screen, report ID 3); 2-4 = USB audio (Apple's). Third-party 360 pads of the GIP vendors have the same interface 0. Apple's `XboxGamepad.dext` drives only `045E:028E`, so Microsoft's VID is never matched.
- Protocol (`Shared/xpad_x360.c`, from Linux `xpad.c` XTYPE_XBOX360 and `SDL_hidapi_xbox360.c`): input message `00 14` + 18 bytes, [2] D-pad up/down/left/right, Start, Back, LS, RS; [3] LB, RB, Guide, -, A, B, X, Y; [4] [5] LT RT 0..255; [6..13] LX LY RX RY s16 LE, Y up positive (so `xpad_axis_from_s16_inverted`; 0 maps to exactly 0x8000, and an idle pad gives the idle Xbox report). Other messages (`01 03` LED state, `02 03`, `03 03` rumble state, `08 03` headset) are ignored (the first ten are logged). Out: rumble `00 08 00 <strong> <weak> 00 00 00` (0..100 scaled to 0..255; the pad has no trigger motors), LED `01 03 <n>`.
- Transport is XPadGIPGamepad's: 2 interrupt-IN reads (`CreateIOBuffer(In)` + `XPadMappingGet`) always queued and never cancelled; `ClearStall` only after a failed completion, at most 8 non-success completions in a row; one OUT transfer at a time from a dext-owned `XPadCreateBuffer`, behind an 8-message FIFO. `handleStart` queues the LED message `01 03 02` (player 1, as Linux's xpad sends at probe; some third-party pads report nothing until an OUT transfer).
- Every parsed input message is published (`xpad_x360_parse` → Share from `XPadShareGet(locationID)` → `xpad_xbox_build_input` → `handleReport`). The GameSir's Share button comes from interface 1 through `XPadGameSirKeys` (personality `XPadGameSirKeys_XInput`, PID 4106), keyed by the USB locationID as in HID mode; the 20 ms timer republishes the report when the Share bit changed since the last one, so it is not held back until the pad's next message.
- Rumble: `setReport` report 3 → the latest request replaces an unsent one; expiry as for the other HID classes (deadline `now + playMs + kXPadRumbleSlackMs`, checked by the 20 ms timer, which queues a zero rumble); a failed rumble write is resent from the timer, at most 8 in a row.
- `newDeviceDescription`: `XPadCreateXboxDescription` with `XPadSource` = "X360 vvvv:pppp", the pad's serial and locationID, `ReportInterval` from the IN endpoint (1000 µs on the G7 Pro). `Start`: super, then `RegisterService`. Teardown (once, from `Stop` or a failed `Start` at any point): `XPadCancelTimer`, abort both pipes, close the interface, `XPadCancelAction` on every action.
- Not covered: a 360 pad whose device is vendor class (`bDeviceClass` 255, as Microsoft's own) is not configured by anyone, since `XPadGIPDevice` declines devices without a GIP interface; only composite devices like the G7 Pro get their interfaces. Wireless 360 receivers (FF/5D/81) and the 360's security interface (FF/FD/13) are not matched.

**Info.plist personalities.** Every personality carries:
- `CFBundleIdentifier` = `$(PRODUCT_BUNDLE_IDENTIFIER)`;
- `CFBundleIdentifierKernel` = `com.apple.kpi.iokit`;
- `IOUserServerName` = `$(PRODUCT_BUNDLE_IDENTIFIER)`;
- `IOProviderClass`, `IOClass`, `IOUserClass`, and the matching keys.

IOUSBHostFamily matches only the USB key combinations of Apple's QA1076; any other combination silently never matches. Measured on this Mac with `IOServiceGetMatchingServices` (the same `matchPropertyTable`): `idVendor + bDeviceClass 255` matches nothing (not even the live GameSir 1004), and on an interface `bInterfaceNumber` counts only together with `idVendor + idProduct + bConfigurationValue`. `"*"` (a string) matches any value, as Apple's own personalities use it. Hence:

| Personality | Provider / IOClass / IOUserClass | Match | IOProbeScore |
|---|---|---|---|
| `XPadGameSirHID` | IOUSBHostInterface / AppleUserHIDDevice / XPadHIDGamepad | idVendor 13623, idProduct 4130, bConfigurationValue 1, bInterfaceNumber 0 | 100000 |
| `XPadGIPDevice_<Vendor>` | IOUSBHostDevice / IOUserService / XPadGIPDevice | idVendor V, bDeviceClass 255, bDeviceSubClass "*", bDeviceProtocol "*" (the GameSir dock is FF/FF/FF, MS-GIPUSB pads FF/47/D0) | default |
| `XPadGIPGamepad_<Vendor>` | IOUSBHostInterface / AppleUserHIDDevice / XPadGIPGamepad | idVendor V, idProduct "*", bConfigurationValue "*", bInterfaceNumber 0, bInterfaceClass 255, bInterfaceSubClass 71, bInterfaceProtocol 208 | default |
| `XPad360Gamepad_<Vendor>` | IOUSBHostInterface / AppleUserHIDDevice / XPad360Gamepad | idVendor V (the GIP vendors below, never Microsoft), idProduct "*", bConfigurationValue "*", bInterfaceNumber 0, bInterfaceClass 255, bInterfaceSubClass 93, bInterfaceProtocol 1 | 100000 |
| `XPadGameSirKeys`, `XPadGameSirKeys_XInput` | IOUSBHostInterface / IOUserService / XPadGameSirKeys | idVendor 13623, idProduct 4130 (HID mode) or 4106 (XInput mode), bConfigurationValue 1, bInterfaceNumber 1 | 100000 |
| `XPadGameSirBT` | IOHIDInterface / AppleUserHIDDevice / XPadBTGamepad | VendorID 13623, ProductID 4130, Transport "Bluetooth" (HID keys, not USB ones) | 100000 (Apple's event driver: about 1201) |

GIP vendors (decimal):
- GameSir 13623 (0x3537)
- PDP 3695 (0x0E6F)
- PowerA 9414 (0x24C6) and 8406 (0x20D6)
- Hori 3853 (0x0F0D)
- Razer 5426 (0x1532)
- 8BitDo 11720 (0x2DC8)
- Turtle Beach 4341 (0x10F5)
- Hyperkin 11812 (0x2E24)
- Mad Catz 1848 (0x0738)

Microsoft 1118 uses `idProductArray` = [721, 733, 739] (0x02D1, 0x02DD, 0x02E3: Xbox One 2013/2015 and Elite 1, which Apple doesn't drive) in place of the wildcards: `idVendor + idProductArray + bDeviceClass 255` for the device, `idVendor + idProductArray + bConfigurationValue "*" + bInterfaceNumber 0` + FF/47/D0 for the interface. Never match Apple's PIDs 654/746/2816/2834.

**XPadDriver.entitlements (development):**
- `com.apple.developer.driverkit` = true
- `com.apple.developer.driverkit.transport.usb` = [{`idVendor` = "*"}]
- `com.apple.developer.driverkit.family.hid.device` = true
- `com.apple.developer.driverkit.transport.hid` = true (XPadBTGamepad's IOHIDInterface; it must be in the profile, see XPadBTGamepad). `XPadDriver-noBT.entitlements`, for `make build XPAD_BT=0`, is the same file without it.
- `com.apple.security.app-sandbox` = true

`OSBundleUsageDescription`: "Makes Xbox One and GameSir controllers work as an Xbox Wireless Controller."

## App (SwiftUI, macOS 14+ deployment, built with the macOS 27 SDK)

**Driver section:**
- shows the state;
- Install button: `OSSystemExtensionRequest.activationRequest(forExtensionWithIdentifier: "<dext id>", queue: .main)` and a delegate that handles `needsUserApproval`, `didFinishWithResult`, `didFailWithError`, and `actionForReplacingExtension` (return `.replace`);
- Uninstall button: deactivation request;
- warns if the app isn't in /Applications;
- "Open System Settings" button: `x-apple.systempreferences:com.apple.LoginItems-Settings.extension`.

**Controllers section:**
- live list of `GCController.controllers()` (connect/disconnect notifications, `GCController.shouldMonitorBackgroundEvents = true`);
- for each controller: vendorName, productCategory, and a live view of `extendedGamepad`: every button lights when pressed, two stick dots, two trigger bars, the D-pad;
- a "Rumble test" button: `controller.haptics?.createEngine(withLocality: .default)`, then a 0.6 s continuous haptic.

**Motion section:** gyro and accelerometer of a GameSir G7 Pro in GIP mode for emulators. Measured on the cable (3537:1003); through the dock or receiver (3537:1004) not confirmed.
- Source: `gip.c` with `GIP_OPT_MOTION` keeps the pad's vendor message 0x10 while a session is open (both stick buttons held for 2 s, the only switch); the driver sets the latest frame, raw, as the `XPadMotion` property of its service (`Shared/xpad_motion.h` has the layout). No new entitlement, user client or HID device.
- `MotionReader` polls that property (4 ms while frames come, 500 ms otherwise) and calls frames that stopped for 250 ms stale. It knows nothing of who gets the motion. "Cân gia tốc" (the pad flat and still) stores what the accelerometer is off by in UserDefaults; the reader takes it off every frame.
- `DSUServer` (packets: `Shared/dsu.c`) serves DSU 1001 on 127.0.0.1:26760, one packet per frame, off by default. The signs of the axes are one table in `Shared/dsu.c`; the scales are in `Shared/xpad_motion.c`.
- Not settled: the yaw sign, the gyro scale (16 counts per deg/s assumed), the accelerometer's offset (about 0.8 g in one session; corrected from one pose, with 8192 counts per g assumed).
- Not authenticated (the dock on firmware 1.2.593.2 lost or damaged the pad's answer in two of three logged handshakes; the third ended with the device leaving): a hold opens the session all the same; no frame in 5 s, and the handshake is tried again up to 3 times (`motion_retry`), half a second after the last one was given up. A hold meanwhile changes nothing.
- A session does not end by itself while frames come: another hold, or unplugging, ends it, whether or not the app is open.

**Diagnostics section:**
- IOKit-matched `IOUSBHostDevice` entries with VID 0x3537 or 0x045E (VID:PID, product name);
- which driver class is attached to each (walk the children for `IOUserClass`: XPadHIDGamepad / XPadGIPGamepad / Apple's);
- a Refresh button.

**App.entitlements:** `com.apple.developer.system-extension.install` = true. No sandbox.

**Info.plist:** `NSSystemExtensionUsageDescription` = "Installs the XPadMac driver for Xbox One / GameSir controllers."

## xpadctl (C, plus `gc.m` in Objective-C)

Built by `make tool` with host clang. It links IOKit, CoreFoundation, Foundation and GameController, and libusb only when `WITH_LIBUSB=1` (Homebrew at /opt/homebrew).

| Command | What it does |
|---|---|
| `xpadctl doctor` | Prints, with ✅/⚠️/❌ verdicts and Vietnamese hints: macOS version and arch; `csrutil status`; USB devices with VID 0x3537/0x045E (VID:PID, configuration, attached driver classes); HID gamepads (IOHIDManager: VID:PID, Transport, Product, and whether it is an XPad device via the `XPadSource` property); `GCController` list (gc.m); `systemextensionsctl list` lines containing `xpadmac`; whether XPadMac.app is in /Applications, embeds the dext, and is signed so sysextd will install it (app: `com.apple.developer.system-extension.install`, dext: `com.apple.developer.driverkit`, neither ad hoc, both with `embedded.provisionprofile`). |
| `xpadctl hid [--vid V --pid P]` | Default 3537:1022. Opens the HID device and prints each raw report plus the decoded `xpad_state`, using `Shared/xpad_gamesir.c`. Also handles a 045E:0B13 XPad device by decoding the Xbox report. |
| `xpadctl rumble-probe` | On 3537:1022, sends output reports with `IOHIDDeviceSetReport`: patterns one byte at a time (`FF 00 00 00`, `00 FF 00 00`, `00 00 FF 00`, `00 00 00 FF`), 1 s each, then zeros. Says which is being sent so the user can report which motor buzzed. |
| `xpadctl gc` | Live GameController view in the terminal: name, buttons pressed, stick values, triggers, refreshed 10×/s. Ctrl-C quits. |
| `xpadctl gip` | Only with `WITH_LIBUSB=1`. The userspace GIP test of `docs/research/probe4_userspace_gip.c`, using `Shared/gip.c` and printing the decoded state. A failed read (stall, overflow, error) parks the transfer; the main loop clears the IN halt (`libusb_clear_halt`, which also aborts the other reads) and queues them again, at most 8 times in a row, as the driver does. `--auth` / `--fake-auth` / `--serial` set `GIP_OPT_AUTH` / `GIP_OPT_FAKE_AUTH` / `GIP_OPT_SERIAL`. |

## Build

- `project.yml` (xcodegen 2.46):
  - target `XPadMac`: `type: application`, platform macOS, sources `App`;
  - target `XPadDriver`: `type: driver-extension`, platform driverkit if xcodegen needs it, `SDKROOT=driverkit`, sources `Driver` + `Shared/*.c`;
  - the app depends on the dext with `embed: true`, so it lands in `Contents/Library/SystemExtensions`.
- Settings:
  - `CODE_SIGN_STYLE=Automatic`;
  - `DEVELOPMENT_TEAM` from Config.xcconfig;
  - `CODE_SIGN_ENTITLEMENTS` per target;
  - `ENABLE_HARDENED_RUNTIME=NO` for Debug;
  - `MACOSX_DEPLOYMENT_TARGET=14.0`;
  - DriverKit deployment target 21.0 or whatever the APIs used need.
- Makefile targets:
  - `make test`
  - `make tool`
  - `make project` (xcodegen)
  - `make build-unsigned`: `xcodebuild ... CODE_SIGNING_ALLOWED=NO`. It must compile with zero errors even with no account.
  - `make build`: `-allowProvisioningUpdates -allowProvisioningDeviceRegistration`, and `CURRENT_PROJECT_VERSION=$(BUILD_NUMBER)` (default: the UTC time as DAYS.HOUR.MINUTE, days from 2020-01-01; a dext's `CFBundleVersion` must be a kext version, at most 9999.99.99, and kernelmanagerd refuses the dext otherwise, so seconds since 1970 cannot be used; `make check-product` checks it). sysextd replaces an installed extension only when its version differs ("found existing entry of same version" otherwise, reported as success), so every build gets its own `CFBundleVersion`; the app also warns when the bundled dext's version equals the installed one.
  - `make install`: copy to /Applications, open the app; warn when the app or dext has no `embedded.provisionprofile` (a build-unsigned build, whose driver sysextd refuses).
  - `make uninstall`
  - `make clean`

## Acceptance

1. `make test` passes (unit tests, the DriverKit build check of Shared/, the descriptor generator check, the authentication vector check and the personality check).
2. `make tool` builds `xpadctl`; `xpadctl doctor` runs.
3. `make project && make build-unsigned` builds the app and the dext with zero errors, and the dext Info.plist has the personalities.
4. When an Xcode account exists: `make build` → `make install` → Install → approve → plug in the pad. Then `xpadctl doctor` shows the pad at `045E:0B13` with `XPadSource`, and `xpadctl gc` lists an Xbox controller that tracks the pad.
