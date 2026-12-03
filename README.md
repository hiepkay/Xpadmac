# XPadMac

XPadMac là một driver DriverKit cho macOS. Nó làm cho **tay cầm Xbox One có dây (giao thức GIP)** mà macOS bỏ qua, và tay cầm **GameSir G7 Pro**, hiện ra như một **Xbox Wireless Controller** (`045E:0B13`). Từ đó các game dùng GameController framework, System Settings › Game Controllers, Safari (Gamepad API) và các ứng dụng IOHID đều thấy một tay cầm Xbox chuẩn, có cả rung.

XPadMac không phải kext và không cần tắt SIP. Phiên bản hiện tại là 0.1.0, bản thử nghiệm.

Đọc nhanh: [Cài đặt](#cài-đặt) · [Kiểm tra](#kiểm-tra) · [Xử lý sự cố](#xử-lý-sự-cố) · [Gỡ cài đặt](#gỡ-cài-đặt) · [Giới hạn](#giới-hạn)

## Vấn đề

**macOS chỉ điều khiển 4 tay cầm Xbox có dây.** Driver có sẵn của Apple, `/System/Library/DriverExtensions/XboxGamepad.dext`, chỉ khớp 4 mã sản phẩm của Microsoft: `045E:028E` (Xbox 360 có dây), `045E:02EA` (Xbox One S), `045E:0B00` (Elite Series 2) và `045E:0B12` (Xbox Series X|S). Không driver nào nhận các tay cầm GIP còn lại: Xbox One đời đầu, Elite Series 1, PDP, PowerA, Hori, Razer, 8BitDo, GameSir… macOS không đặt configuration USB cho chúng nên chúng không có interface nào. Với game, tay cầm như chưa được cắm.

**GameSir G7 Pro tự rơi về chế độ HID, và GameController bỏ qua chế độ này.** Lúc mới cắm, G7 Pro nhận dạng là thiết bị GIP: `3537:1003` qua cáp, `3537:1004` qua dock sạc hoặc receiver (các phiên bản khác dùng PID khác, xem [bảng](#tay-cầm-được-hỗ-trợ)). Qua cáp, vì không có máy chủ GIP nào bắt tay, sau khoảng 1 giây nó chuyển sang tay cầm HID thường `3537:1022`. Qua dock, nó thường nằm yên ở `1004`: chưa được cấu hình, không có interface, macOS bỏ qua. Nó cũng có thể chuyển sang `1022`, ví dụ sau khi một chương trình cấu hình nó mà không bắt tay GIP kịp. Đã vào `1022` thì nó ở đó cho tới khi mất điện. Ở `1022`, macOS gắn driver HID chung (`AppleUserHIDDrivers`). Game SDL hay IOHID có bảng ánh xạ cho tay cầm này vẫn dùng được, nhưng **GameController không bao giờ liệt kê nó**: `+[GCController supportsHIDDevice:]` trả về YES trong khi `GCController.controllers()` vẫn rỗng (đã tái hiện trên macOS 27.0.1 và 27.2). Game Mac, Apple Arcade và Safari đều đọc tay cầm qua GameController.

**Vì sao không làm tay cầm ảo trong userspace.** Cách dễ nhất là đọc tay cầm thật bằng IOUSBHost hoặc libusb, rồi tạo một thiết bị HID ảo (`IOHIDUserDevice`, hoặc `HIDVirtualDevice` của CoreHID). Nhưng API đó cần entitlement hạn chế `com.apple.developer.hid.virtual.device`:

- phải xin Apple duyệt: Account Holder của team gửi một "Capability Request", và có yêu cầu đã chờ nhiều tháng;
- không có bản "Development";
- kernel từ chối chương trình không có entitlement, chạy bằng root cũng vậy. Cách lách duy nhất là tắt AMFI, tức là tắt SIP.

Ngược lại, **mọi entitlement DriverKit đều có bản "Development"**: team Apple Developer trả phí nào cũng dùng được mà không cần Apple duyệt, và một dext ký development vẫn chạy khi SIP bật. Vì thế XPadMac là một DriverKit extension.

**Vì sao phải giả làm tay cầm Xbox Bluetooth.** Với thiết bị HID do một dext không phải của Apple tạo ra, kernel chỉ cho khớp các personality GameController có `GCIOMatchVirtual=true`. Đó là các mã Xbox Bluetooth (`045E:0B13`, `0B20`…). Plugin `XboxOneHIDServicePlugin` của Apple còn đòi `VendorID` 0x045E, `Transport` khác `"USB"` và PID nằm trong danh sách của nó. Vì vậy driver mang danh tính của một Xbox Wireless Controller qua Bluetooth LE. Bằng chứng (disassembly, thread Apple DTS, mã Linux và SDL) nằm trong `docs/research/`, thiết kế chi tiết nằm trong `docs/DESIGN.md`.

## XPadMac làm gì

```text
GameSir 3537:1022 (HID)  ─► XPadHIDGamepad ──────────────────────┐
                                                                 ├─► HID "Xbox Wireless Controller" 045E:0B13
Tay cầm GIP (FF/47/D0)   ─► XPadGIPDevice ─► XPadGIPGamepad ─────┘   Transport BluetoothLowEnergy
                                                                                 │
                                                                                 ▼
                                                          GameController · Safari · ứng dụng IOHID
```

XPadMac gồm ba phần:

- **XPadDriver**: DriverKit extension `com.example.xpadmac.driver.dext`, nằm trong ứng dụng ở `Contents/Library/SystemExtensions`. Nó có ba lớp:
  - **`XPadHIDGamepad`** nhận GameSir `3537:1022` (interface 0) và dịch nó. Mỗi báo cáo HID 9 byte của GameSir được giải mã (`Shared/xpad_gamesir.c`) rồi đóng lại thành báo cáo Xbox số 1, dài 17 byte. Lệnh rung (báo cáo ra số 3) thành báo cáo rung 4 byte của GameSir.
  - **`XPadGIPDevice`** làm việc ở cấp thiết bị USB, giống `XboxUSBDevice` của Apple. Nó đọc configuration descriptor; nếu có interface GIP (`FF/47/D0`) thì đặt configuration để các interface hiện ra, nếu không có thì từ chối thiết bị (ví dụ tay cầm Xbox 360/XInput).
  - **`XPadGIPGamepad`** là máy chủ GIP trên interface 0 (`FF/47/D0`). Nó lo khởi động tay cầm, ack, ghép frame bị chia nhỏ và keep-alive; máy trạng thái lấy từ AnyPad, nằm trong `Shared/gip.c`. Nó đọc input `0x20` với độ chính xác đầy đủ (cần analog 16 bit, cò 10 bit), nút Guide và nút Share (bố cục Series), và gửi lệnh rung GIP cho cả 4 motor: hai motor chính và hai motor ở cò.
- **XPadMac.app**: ứng dụng SwiftUI, gồm các mục chính:
  - **Trình điều khiển**: cài, gỡ và xem trạng thái driver.
  - **Tay cầm**: những tay cầm GameController đang thấy, xem trực tiếp, nút **Thử rung**.
  - **Cảm biến chuyển động**: gửi gyro và gia tốc của GameSir G7 Pro (cáp, `3537:1003`; qua dock hoặc receiver `3537:1004` đang thử, chưa xác nhận) tới giả lập như Eden qua DSU (`127.0.0.1:26760`, mặc định tắt). Giữ L3 + R3 hơn 2 giây để bật hoặc tắt cảm biến. Chiều yaw và tỉ lệ gyro chưa được đo.
  - **Chẩn đoán USB**: thiết bị USB của GameSir và Microsoft, và driver nào đang nhận từng thiết bị.
- **xpadctl**: công cụ dòng lệnh để chẩn đoán (`doctor`, `hid`, `rumble-probe`, `gc`, `gip`).

Driver công bố danh tính sau:

- `VendorID` 0x045E, `ProductID` 0x0B13, `VersionNumber` 0x0517;
- `Transport` `"BluetoothLowEnergy"`, `Product` `"Xbox Wireless Controller"`, `Manufacturer` `"Microsoft"`;
- report descriptor dùng nguyên 283 byte của một tay cầm thật qua BLE;
- thuộc tính `XPadSource` để chẩn đoán, có giá trị `"GameSir 3537:1022"` hoặc `"GIP vvvv:pppp"`.

### Tay cầm được hỗ trợ

Danh sách này lấy từ `IOKitPersonalities` trong `Driver/Info.plist`, gồm 47 personality.

| Tay cầm | VID | Điều kiện khớp | Personality |
| --- | --- | --- | --- |
| GameSir, chế độ HID ("Android") | `3537` | đúng `3537:1022`, configuration 1, interface 0 | `XPadGameSirHID` → `XPadHIDGamepad` |
| GameSir, chế độ Xbox (GIP) | `3537` | mọi PID GIP | `XPadGIPDevice_GameSir`, `XPadGIPGamepad_GameSir` |
| GameSir và các hãng bên dưới, chế độ Xbox 360 (XInput, ví dụ G7 Pro `3537:100a`) | như hàng của hãng | interface 0 `FF/5D/01` (255/93/1), thiết bị đã được cấu hình (composite) | `XPad360Gamepad_<Hãng>` → `XPad360Gamepad`; nút Share của GameSir qua `XPadGameSirKeys_XInput` (interface 1) |
| PDP | `0E6F` | mọi PID GIP | `…_PDP` |
| PowerA | `24C6`, `20D6` | mọi PID GIP | `…_PowerA`, `…_PowerA_BDA` |
| Hori | `0F0D` | mọi PID GIP | `…_Hori` |
| Razer | `1532` | mọi PID GIP | `…_Razer` |
| 8BitDo | `2DC8` | mọi PID GIP | `…_8BitDo` |
| Turtle Beach | `10F5` | mọi PID GIP | `…_TurtleBeach` |
| Hyperkin | `2E24` | mọi PID GIP | `…_Hyperkin` |
| Mad Catz | `0738` | mọi PID GIP | `…_MadCatz` |
| Microsoft Xbox One (2013, 2015), Elite Series 1 | `045E` | chỉ `02D1`, `02DD`, `02E3` | `…_Microsoft` |

"Mọi PID GIP" nghĩa là: `XPadGIPDevice_<Hãng>` khớp thiết bị có `bDeviceClass` 255 (vendor-specific) của hãng đó, và `XPadGIPGamepad_<Hãng>` khớp interface 0 có class/subclass/protocol `FF/47/D0` (255/71/208). Thiết bị class 255 nào không có interface GIP sẽ bị `XPadGIPDevice` từ chối.

Các mã đã biết của GameSir G7 Pro, tất cả đều VID `3537`:

| Phiên bản | Cáp | Dock / receiver |
| --- | --- | --- |
| White Tri-Mode | `1003` | `1004` |
| Shadow Ember | `109b` | `109c` |
| Amazon | `10ba` | `10bb` |
| Zenless Zone Zero | `105d` | `105e` |
| Wuchang | `10a7` | `10a8` |
| Chế độ HID, mọi phiên bản | `1022` | `1022` |

`100a` là chế độ Xbox 360 (XInput) của G7 Pro ("Xbox 360 Controller for Windows", vào bằng Xbox + Share giữ khoảng 3 giây khi cắm cáp); `XPad360Gamepad` nhận nó.

XPadMac cố ý không đụng tới:

- 4 PID mà Apple đã hỗ trợ (`045E:028E`, `02EA`, `0B00`, `0B12`): driver của Apple vẫn điều khiển chúng;
- tay cầm Xbox 360 của Microsoft (`045E:028E`): Apple đã hỗ trợ (`XPad360Gamepad` chỉ khớp các hãng khác);
- tay cầm Bluetooth: Apple đã tự hỗ trợ Xbox Series và One S qua Bluetooth.

GameSir G7 Pro là tay cầm dùng để phát triển. Các hãng khác được khớp theo VID và interface GIP như Linux xpad và xone làm, nhưng **chưa được thử trên phần cứng thật**.

## Yêu cầu

- Mac Apple silicon. XPadMac được phát triển trên macOS 27.2 (Mac mini M2). Ứng dụng khai báo tối thiểu macOS 14, nhưng các bản trước 27 chưa được thử. Driver được build cho cả x86_64, nhưng máy Intel chưa được thử.
- SIP **bật**, như bình thường. XPadMac không cần tắt SIP.
- Xcode 27, có DriverKit SDK, và Command Line Tools (cung cấp `clang` và `python3`).
- [xcodegen](https://github.com/yonaskolb/XcodeGen) 2.46 trở lên: `brew install xcodegen`.
- Một team **Apple Developer Program trả phí**, đăng nhập trong Xcode. Team cá nhân miễn phí không có entitlement DriverKit. Để `make build` tự đăng ký máy Mac và tạo App ID cùng profile, tài khoản cần quyền Admin hoặc Account Holder. Nếu không có quyền đó, nhờ Admin thêm Provisioning UDID của máy (xem [Bước 2](#bước-2-build-có-ký)).
- Mật khẩu quản trị của máy, để cho phép driver.
- Tuỳ chọn: `brew install libusb` để có lệnh `xpadctl gip`.

## Cài đặt

Chạy mọi lệnh dưới đây trong thư mục gốc của mã nguồn (thư mục có `Makefile`). `make help` liệt kê các target. Có thể chạy `make test` trước để kiểm tra phần lõi C và các personality.

### Bước 1: Đăng nhập Xcode và chọn team

1. Mở **Xcode › Settings… › Accounts**, bấm **+**, chọn **Apple ID** và đăng nhập bằng tài khoản thuộc team trả phí.
2. Lấy Team ID: [developer.apple.com/account](https://developer.apple.com/account) › Membership details.
3. Đặt team và tiền tố bundle ID. Mặc định là team `ABCDE12345` với tiền tố `com.example.`, cho ra hai bundle ID:
   - ứng dụng: `com.example.xpadmac`;
   - driver: `com.example.xpadmac.driver`.

   Mỗi App ID chỉ thuộc về một team. Nếu bạn dùng team khác, hãy dùng tiền tố riêng của bạn (kết thúc bằng dấu chấm):

   ```sh
   export TEAM=ABCDE12345 PREFIX=com.example.
   ```

   `Makefile` đọc `TEAM`, `PREFIX` và `CONFIG` (`Debug`, mặc định, hoặc `Release`) từ biến môi trường hoặc từ dòng lệnh (`make build TEAM=… PREFIX=…`). Export như trên thì mọi lệnh `make` sau dùng cùng giá trị.

> Lưu ý: khi build bằng `make`, `DEVELOPMENT_TEAM` và `BUNDLE_ID_PREFIX` luôn được truyền trên dòng lệnh `xcodebuild`, nên đặt chúng trong `Config.local.xcconfig` **không có tác dụng**. `Config.local.xcconfig` chỉ dùng cho các thiết lập khác (xem phần [Rung](#rung-sai-motor-ở-chế-độ-hid)), hoặc khi build thẳng trong Xcode.

### Bước 2: Build có ký

```sh
make build
```

Lệnh này làm ba việc:

1. tạo `XPadMac.xcodeproj` từ `project.yml` (xcodegen);
2. chạy `xcodebuild … -allowProvisioningUpdates -allowProvisioningDeviceRegistration`. Lệnh này đăng ký máy Mac (theo Provisioning UDID) vào team, tạo App ID và profile development có các entitlement `DriverKit`, `DriverKit USB Transport` và `DriverKit Family HID Device` (bản Development);
3. kiểm tra driver nằm trong gói ứng dụng và các personality của nó (`make check-product`).

Lần đầu, macOS có thể hỏi quyền cho `codesign` dùng khoá trong Keychain; chọn **Always Allow**. Build thành công thì dòng cuối là:

```text
Built (signed for team …): build/DerivedData/Build/Products/Debug/XPadMac.app
```

Nếu muốn, kiểm tra xem profile của driver có UDID của máy này không:

```sh
UDID=$(system_profiler SPHardwareDataType | awk '/Provisioning UDID/ {print $3}')
DEXT=build/DerivedData/Build/Products/${CONFIG:-Debug}/XPadMac.app/Contents/Library/SystemExtensions/${PREFIX:-com.example.}xpadmac.driver.dext
security cms -D -i "$DEXT/embedded.provisionprofile" | grep -q "$UDID" && echo "Profile có UDID $UDID" || echo "Profile THIẾU UDID $UDID"
```

`make build-unsigned` build cùng mã nhưng không ký, nên không cần tài khoản. Bản đó chỉ để kiểm tra biên dịch và **không cài được**.

### Bước 3: Cài ứng dụng vào /Applications

```sh
make install
```

Lệnh này xoá bản cũ `/Applications/XPadMac.app`, chép bản vừa build vào đó bằng `ditto`, rồi mở ứng dụng. macOS chỉ kích hoạt system extension từ ứng dụng nằm trong `/Applications`. Nếu chạy ứng dụng từ chỗ khác, mục **Trình điều khiển** sẽ cảnh báo "Ứng dụng chưa nằm trong /Applications".

### Bước 4: Bấm "Cài đặt driver"

Trong XPadMac, mở mục **Trình điều khiển** và bấm **Cài đặt driver**. Nếu driver đã có sẵn, nút này tên là **Cài lại / cập nhật driver**. Trạng thái sẽ chuyển sang **Đang chờ bạn cho phép**.

### Bước 5: Cho phép driver trong System Settings

Bấm **Mở Cài đặt hệ thống**, vào **System Settings › General › Login Items & Extensions › Driver Extensions**. Trên macOS tiếng Việt, đường dẫn là **Cài đặt hệ thống › Cài đặt chung › Mục đăng nhập & tiện ích mở rộng › Tiện ích mở rộng driver**. Bật **XPadMac** và nhập mật khẩu quản trị.

Quay lại ứng dụng. Trạng thái phải là **Đã cài đặt và đang chạy**, kèm thông báo "Đã cài đặt driver. Hãy rút ra và cắm lại tay cầm." Nếu ứng dụng báo "Cần khởi động lại máy để hoàn tất thay đổi driver", hãy khởi động lại.

### Bước 6: Cắm lại tay cầm

1. Thoát các ứng dụng có thể đang giữ thiết bị USB của tay cầm, nhất là **Google Chrome** (Gamepad API/WebUSB). Mỗi thiết bị USB chỉ một chương trình mở được tại một lúc. Nếu Chrome đang giữ tay cầm, driver không mở được nó.
2. Rút cáp USB ra (cáp của tay cầm, hoặc cáp của dock hay receiver) rồi cắm lại. **Không giữ nút nào** trong lúc cắm.
3. GameSir: bấm nhanh nút Xbox để bật tay cầm. Receiver của GameSir chỉ báo có tay cầm khi tay cầm đã kết nối.

Không cần bấm tổ hợp nút nào: driver nhận cả chế độ GIP lẫn chế độ HID `1022`.

## Kiểm tra

```sh
make tool                          # build Tools/xpadctl/xpadctl (thêm WITH_LIBUSB=1 để có lệnh gip)
Tools/xpadctl/xpadctl doctor       # kiểm tra toàn bộ, kèm gợi ý; chỉ đọc, không gửi gì tới tay cầm
Tools/xpadctl/xpadctl gc           # xem tay cầm qua GameController, 10 lần/giây (Ctrl-C để thoát)
```

`xpadctl doctor` in một kết luận ✅/⚠️/❌ cho mỗi mục: Hệ thống, SIP, Thiết bị USB, Tay cầm HID, GameController, Driver XPadMac, Ứng dụng. Nó thoát với mã 1 nếu có mục ❌. Khi mọi thứ chạy đúng, các dòng chính trông như sau (rút gọn, GameSir trên dock):

```text
== Thiết bị USB (tay cầm Xbox/GIP và GameSir) ==
✅ 3537:1004 "GameSir-G7 Pro" — GIP, driver XPadGIPDevice, XPadGIPGamepad đang chạy

== Tay cầm HID (IOHIDManager) ==
✅ 045e:0b13 "Xbox Wireless Controller" transport BluetoothLowEnergy — thiết bị XPad
     XPadSource = "GIP 3537:1004", driver XPadGIPGamepad

== GameController ==
✅ "Xbox Wireless Controller" — loại "…", extendedGamepad

== Driver XPadMac (System Extension) ==
✅ Driver đã được bật (activated enabled).

== Ứng dụng ==
✅ /Applications/XPadMac.app 0.1.0 (1794120678) (có driver đi kèm, đã ký)
```

Mục Ứng dụng đọc cả chữ ký của ứng dụng và driver. Nếu nó ghi "là bản chưa ký đúng: macOS sẽ không cài driver của nó", thì `/Applications/XPadMac.app` là bản `make build-unsigned` (hoặc thiếu entitlement hay provisioning profile): build lại bằng `make build` rồi `make install`.

Nếu GameSir đang ở chế độ HID, mục USB sẽ ghi "GameSir chế độ HID, driver XPadHIDGamepad đang chạy" và `XPadSource = "GameSir 3537:1022"`. Như vậy cũng đúng.

Những cách kiểm tra khác:

- `xpadctl gc` phải liệt kê một tay cầm Xbox. Nút, cần analog và cò trên màn hình phải chạy theo tay cầm thật. `xpadctl gc --seconds 10` tự thoát sau 10 giây.
- Trong ứng dụng, mục **Tay cầm** phải hiện **Xbox Wireless Controller** và xem trực tiếp được. Nút **Thử rung** rung tay cầm 0,6 giây. Mục **Chẩn đoán USB** cho biết driver nào đang gắn vào từng thiết bị và tự làm mới khi cắm hoặc rút.
- System Settings › Game Controllers phải thấy tay cầm.
- `xpadctl hid` in từng báo cáo HID thô kèm trạng thái đã giải mã, cho cả thiết bị XPad `045E:0B13` lẫn GameSir `3537:1022`. Thêm `--all` để in mọi báo cáo, `--vid V --pid P` để chọn thiết bị khác.

## Xử lý sự cố

Luôn bắt đầu bằng `Tools/xpadctl/xpadctl doctor`: nó cho biết macOS đang thấy tay cầm ở mã nào, driver nào đang nhận nó và chương trình nào đang giữ nó.

> Trong zsh (shell mặc định của macOS), `log` là một lệnh có sẵn của shell. Vì vậy các lệnh dưới đây gọi `/usr/bin/log`; gõ `log stream …` sẽ báo lỗi `too many arguments`.

### Tổ hợp nút GameSir "không có tác dụng"

**Với XPadMac thì không cần tổ hợp nào.** Chế độ GIP (`1003`, `1004`, `109b`…) do `XPadGIPDevice` và `XPadGIPGamepad` nhận, chế độ HID `1022` do `XPadHIDGamepad` nhận.

Khi driver chưa chạy, **không tổ hợp nào làm tay cầm hiện ra trong GameController**, nên thấy tổ hợp nào cũng "không hoạt động" là bình thường. Mọi chế độ của G7 Pro đều có VID `3537`, mà cả driver Xbox lẫn GameController của Apple đều không nhận VID này. Tổ hợp chỉ đổi qua lại giữa những danh tính mà GameController bỏ qua.

Các tổ hợp trong FAQ của GameSir, để tham khảo:

| Tổ hợp | Tác dụng | Ghi chú |
| --- | --- | --- |
| Share + Menu, giữ khoảng 4 giây (đèn Xbox nháy 2 lần) | bật hoặc tắt chế độ HID "Android" (`1022`) | Chế độ này được giữ cả sau khi tắt nguồn. Theo gamesir-linux-tools, nó còn **xoá các nút đã gán lại** trên profile đang dùng và trên lớp Shift. |
| Xbox + M (nút Mode), giữ khoảng 4 giây (đèn Xbox nháy 2 lần) | "reset PID": FAQ gợi ý dùng tổ hợp này khi tay cầm kẹt ở chế độ HID | |
| Xbox + Share, giữ 3 giây | đổi giữa GIP và XInput ("Xbox 360 Controller for Windows", `3537:100a`) | `XPad360Gamepad` nhận chế độ XInput. |
| **Tránh:** giữ Xbox + Menu, hoặc View + Xbox + Menu, **trong lúc cắm** | vào chế độ cập nhật firmware (DFU) hoặc hiệu chỉnh | |

Cách đúng là cắm mà không giữ nút nào, bấm nhanh nút Xbox, rồi chạy `xpadctl doctor` để xem mã hiện tại. Nếu doctor ghi "GameSir chế độ Xbox 360 (XInput)" (`100a`), tay cầm đang ở chế độ XInput, do `XPad360Gamepad` nhận.

### Tay cầm kẹt ở 3537:1022

Khi driver đang chạy, `1022` vẫn dùng được: `XPadHIDGamepad` biến nó thành Xbox Wireless Controller, có đủ nút, cần analog, nút Xbox và nút Share. Nhưng **ở chế độ HID tay cầm không rung**. Đã thử report LED 4 byte, SET_REPORT và lệnh vendor `A2 03` của SDL; tay cầm bỏ qua hoặc từ chối tất cả. Cần analog và cò cũng chỉ có 8 bit.

**Muốn có rung, hãy dùng chế độ Xbox (GIP) qua dock 2.4G.** Đã kiểm chứng trên G7 Pro trắng (dock `3537:1004`, firmware tay cầm 1.2.585.2):

1. Bật tay cầm ở chế độ 2.4G, kết nối với dock, dock cắm vào Mac.
2. Giữ **Share + Menu khoảng 4 giây** cho tới khi đèn Xbox nháy 2 lần. Nếu chế độ HID đang bật, thao tác này tắt nó. Chế độ được lưu lại sau khi tắt nguồn. Nhớ rằng thao tác này có thể xoá các nút đã gán lại trên profile đang dùng.
3. Rút cáp USB của dock rồi cắm lại.

Khi chế độ HID còn bật, dock vẫn ghé qua `1004` khoảng 2 giây rồi tự chuyển sang `1022`, dù máy chủ làm gì. Khi đã tắt, dock ở hẳn `1004`. Driver làm xác thực GIP thật như Windows và Linux xone (RSA-2048 với chứng chỉ "Xbox Accessories Class Prod", mất khoảng 2 giây). Sau đó có rung (cả hai motor chính và hai motor cò), nút Xbox và nút Share.

Log xác nhận (`/usr/bin/log stream --predicate 'eventMessage CONTAINS "XPad:"'`): `auth v1: client finish verified`, rồi `tx auth complete`.

**Cáp cắm thẳng vào tay cầm (`3537:1003`) không dùng được chế độ Xbox trên macOS.** Tay cầm đọc cách máy chủ lấy configuration descriptor lúc nhận diện. macOS lấy 64 byte, khác Windows (255 byte). Tay cầm ngắt ngay trong lúc macOS nhận diện, trước khi driver nào kịp chạy, nên driver không sửa được; Linux cũng phải dùng quirk `r` cho chuyện này. Qua cáp, tay cầm chạy ở chế độ HID `1022`, không có rung.

Nếu doctor ghi "GameSir chế độ HID (Android): macOS chỉ thấy HID thường, GameController không liệt kê", thì driver chưa nhận tay cầm. Xem hai mục ngay dưới đây.

### Chương trình khác đang giữ tay cầm

Mục USB của doctor có dòng "chương trình đang dùng thiết bị USB này: … (pid N)". Thủ phạm hay gặp là Google Chrome. Ngoài ra là bất kỳ chương trình nào mở thẳng thiết bị USB (libusb, WebUSB), kể cả `xpadctl gip`. Thoát chương trình đó rồi rút ra cắm lại tay cầm.

### Driver không nạp

1. **Trạng thái.** Xem mục **Trình điều khiển** trong ứng dụng, hoặc chạy:

   ```sh
   systemextensionsctl list | grep -i xpadmac
   ```

   - `[activated enabled]`: driver đang chạy.
   - `[activated waiting for user]`: chưa cho phép, làm lại [Bước 5](#bước-5-cho-phép-driver-trong-system-settings).
   - Không có dòng nào: chưa cài, làm lại [Bước 4](#bước-4-bấm-cài-đặt-driver).
2. **Vị trí ứng dụng.** Ứng dụng phải chạy từ `/Applications/XPadMac.app`. Nếu macOS chạy nó từ một bản sao tạm (App Translocation), ứng dụng sẽ cảnh báo. Chạy `make install` lại.
3. **Chữ ký và profile.** Các thông báo sau đều do bản build không đúng:
   - "Ứng dụng thiếu quyền cài system extension": bản build không ký (`make build-unsigned`).
   - "Chữ ký mã của driver không hợp lệ…" hoặc "macOS từ chối driver khi kiểm tra…": profile không có máy này, hoặc ứng dụng và driver không cùng một team.

   Kiểm tra bằng các lệnh sau:

   ```sh
   DEXT=/Applications/XPadMac.app/Contents/Library/SystemExtensions/${PREFIX:-com.example.}xpadmac.driver.dext
   system_profiler SPHardwareDataType | grep 'Provisioning UDID'       # UDID của máy này
   security cms -D -i "$DEXT/embedded.provisionprofile" | plutil -p - | grep -A3 -E '"ProvisionedDevices"|"TeamIdentifier"'
   codesign -d --entitlements - "$DEXT"                                # phải có driverkit, transport.usb, family.hid.device
   codesign -dv "$DEXT" 2>&1 | grep -E 'Authority|TeamIdentifier'     # Apple Development, cùng team với ứng dụng
   ```

   Profile thiếu UDID thì thêm máy vào team (Certificates, Identifiers & Profiles › Devices, hoặc nhờ Admin), rồi `make build && make install` và cài lại.
4. **Log kích hoạt.** Mở lệnh này trong một cửa sổ Terminal rồi bấm **Cài đặt driver**:

   ```sh
   /usr/bin/log stream --style compact --predicate 'process == "sysextd" OR process == "kernelmanagerd" OR eventMessage CONTAINS[c] "dext"'
   ```

### Driver đang chạy nhưng tay cầm không hiện ra

- Đọc mục **Thiết bị USB** của doctor:
  - "tay cầm GIP chưa có driver… (chưa cấu hình, không có giao diện)": không personality nào khớp. Hãng của tay cầm không có trong [bảng](#tay-cầm-được-hỗ-trợ), hoặc driver chưa được bật.
  - "XPadGIPDevice đã cấu hình nhưng XPadGIPGamepad chưa nhận giao diện 0": xem log driver bên dưới.
  - "đã cấu hình nhưng không có driver XPad": một chương trình hoặc driver khác đang giữ interface. Xem [mục trên](#chương-trình-khác-đang-giữ-tay-cầm).
- Log của driver: mọi dòng log của driver đều bắt đầu bằng `XPad:`. Chạy lệnh dưới đây rồi rút ra cắm lại tay cầm. Log cho thấy tay cầm được nhận ở mã nào, quá trình bắt tay GIP và lỗi pipe USB, nếu có.

  ```sh
  /usr/bin/log stream --predicate 'eventMessage BEGINSWITH "XPad:"'
  ```

- Nếu doctor báo ❌ "Driver XPad đã tạo thiết bị HID nhưng GameController không liệt kê tay cầm nào": rút ra cắm lại. Nếu vẫn vậy, gửi kết quả `xpadctl doctor` và log ở trên cho người phát triển.

### Rung sai motor ở chế độ HID

Ở chế độ GIP, lệnh rung là frame GIP chuẩn cho 4 motor, nên không có gì phải chỉnh. Ở chế độ HID, thứ tự 4 byte của báo cáo rung GameSir chỉ là giả định: mặc định `XPAD_GAMESIR_RUMBLE_ORDER=0` = mạnh, nhẹ, LT, RT. Để tìm thứ tự thật:

1. Chạy lệnh này khi tay cầm đang ở `3537:1022` và **driver XPadMac chưa nhận nó**, ví dụ trước khi cài hoặc sau khi gỡ driver. Khi driver đang chạy, tay cầm hiện thành `045E:0B13` nên lệnh không tìm thấy nó; lúc đó hãy dùng nút **Thử rung** trong ứng dụng.

   ```sh
   Tools/xpadctl/xpadctl rumble-probe
   ```

   Lệnh gửi lần lượt `FF 00 00 00`, `00 FF 00 00`, `00 00 FF 00` và `00 00 00 FF`, mỗi mẫu 1 giây, rồi tắt rung. Ghi lại motor nào rung ở từng mẫu. Cuối cùng lệnh in bảng đối chiếu sang `XPAD_GAMESIR_RUMBLE_ORDER` 0, 1 hoặc 2.
2. Nếu kết quả không phải 0, tạo file `Config.local.xcconfig` ở thư mục gốc (file này không được đưa vào git):

   ```text
   GCC_PREPROCESSOR_DEFINITIONS = $(inherited) XPAD_GAMESIR_RUMBLE_ORDER=1
   ```

3. Chạy `make test && make build && make install` (các bài kiểm thử chạy cả ba thứ tự), rồi bấm **Cài lại / cập nhật driver**.

Nếu thứ tự không khớp với cả ba lựa chọn, ghi lại đủ 4 kết quả và báo cho người phát triển.

## Cập nhật driver

Sau khi sửa mã hoặc kéo bản mới về:

1. Chạy `make build && make install`. Mỗi lần `make build` tự đặt một số build mới (`CFBundleVersion`, là số giây kể từ 1970), nên macOS thấy đây là phiên bản driver mới và thay bản cũ. macOS chỉ thay driver khi phiên bản khác: nếu cùng phiên bản, nó giữ nguyên driver đang chạy mà vẫn báo thành công.
2. Bấm **Cài lại / cập nhật driver**, rồi rút ra cắm lại tay cầm. Nếu ứng dụng báo "Driver phiên bản … đã được cài sẵn nên macOS giữ nguyên bản đang chạy", thì bản trong ứng dụng có cùng phiên bản với bản đã cài (ví dụ khi build thẳng trong Xcode, không qua `make build`): hãy tăng `CURRENT_PROJECT_VERSION` hoặc build lại bằng `make build`. Mục **Thông tin kỹ thuật** cho biết phiên bản driver trong ứng dụng.

Nếu ứng dụng báo cần khởi động lại, hãy khởi động lại máy.

## Gỡ cài đặt

1. Trong XPadMac, mở mục **Trình điều khiển**, bấm **Gỡ cài đặt** rồi **Gỡ driver**. Nếu ứng dụng báo "Driver sẽ được gỡ hẳn sau khi bạn khởi động lại máy", hãy khởi động lại.
2. Chạy `make uninstall` để xoá `/Applications/XPadMac.app`.
3. Tuỳ chọn:
   - `make clean` xoá các sản phẩm build;
   - xoá `Config.local.xcconfig`;
   - App ID, profile và máy đã đăng ký vẫn nằm trong tài khoản developer; xoá chúng ở [Certificates, Identifiers & Profiles](https://developer.apple.com/account/resources/) nếu muốn.

**Thứ tự quan trọng.** Xoá ứng dụng trước sẽ để driver lại trong hệ thống, và khi SIP bật thì `systemextensionsctl uninstall` không chạy được. Nếu lỡ xoá ứng dụng trước, hãy `make install` lại rồi bấm **Gỡ cài đặt**.

## Giới hạn

- **Ký development chỉ chạy trên Mac đã đăng ký với team.** Driver chỉ được kích hoạt trên máy có Provisioning UDID nằm trong profile development của team. Vì vậy không thể đưa file `.app` đã build cho người khác dùng. Mỗi người tự build với team của mình, hoặc team phải đăng ký thêm máy của họ. Chứng chỉ và profile development có hạn; khi hết hạn thì `make build` lại.
- **Phát hành rộng cần Apple duyệt.** Để ký Developer ID và notarize, Account Holder phải xin các entitlement DriverKit bản phân phối:
  - `com.apple.developer.driverkit`;
  - `com.apple.developer.driverkit.transport.usb`, ghi VID dạng thập phân, ví dụ 13623 cho GameSir;
  - `com.apple.developer.driverkit.family.hid.device`.

  Gửi yêu cầu tại [developer.apple.com/contact/request/system-extension](https://developer.apple.com/contact/request/system-extension/), hoặc ở tab Capability Requests của App ID ([hướng dẫn](https://developer.apple.com/help/account/capabilities/capability-requests/)). Năm 2026, việc duyệt mất từ vài tuần trở lên. XPadMac chưa có các entitlement này.
- **Danh tính Microsoft là giả.** Driver công bố `045E:0B13` "Xbox Wireless Controller", Manufacturer "Microsoft", Transport `BluetoothLowEnergy`, dù tay cầm thật cắm USB và không phải của Microsoft. Hệ quả:
  - game hiện tên và biểu tượng nút Xbox;
  - công cụ nào cần danh tính thật (cập nhật firmware, phần mềm cấu hình của hãng) sẽ không nhận ra tay cầm;
  - ứng dụng có thể coi tay cầm là không dây;
  - không có mức pin, vì descriptor 283 byte không có báo cáo pin.

  Apple chưa công bố chính sách nào về việc dext công bố VID/PID của hãng khác; khi xin entitlement phân phối thì nên hỏi DTS.
- **Kết nối**: cáp, dock hoặc receiver của GameSir, và Bluetooth cho GameSir G7 Pro (`XPadBTGamepad`). Tay cầm Xbox 360 / XInput có dây qua `XPad360Gamepad` (chỉ thiết bị composite mà macOS tự cấu hình). Không hỗ trợ tai nghe hay âm thanh qua tay cầm, đèn LED, hay đổi profile và gán lại nút của GameSir.
- **Chế độ HID của GameSir (`1022`, cáp hoặc Bluetooth) kém chế độ GIP qua dock**:
  - **không rung**: tay cầm bỏ qua hoặc từ chối mọi lệnh rung đã thử;
  - cần analog và cò chỉ 8 bit;
  - **nút Share chỉ là một cú chạm**: firmware gửi phím Print Screen nhấn rồi nhả sau khoảng 45 ms, lúc vừa nhấn, và không báo gì khi giữ hay khi thả. Ứng dụng thấy Share nháy một lần, không giữ được. Qua dock (GIP), Share là nút thật, giữ được.
- **Bluetooth** (đã thử trên G7 Pro, firmware Bluetooth 1.1.11): có đủ nút, D-pad, cần analog, cò, nút Xbox và Share (dạng cú chạm), nhưng **không rung**. Bản Bluetooth cần quyền `com.apple.developer.driverkit.transport.hid` trong profile của driver: `make build` kiểm tra quyền này, và `make build XPAD_BT=0` build bản không có Bluetooth.
- **Mới thử với một tay cầm**: chỉ GameSir G7 Pro trên Apple silicon. Các hãng khác trong bảng chưa được thử.
- XPadMac **không liên kết với, không được Microsoft hay GameSir bảo trợ hoặc chứng nhận**. Xbox và Xbox Wireless Controller là nhãn hiệu của Microsoft. GameSir là nhãn hiệu của Guangzhou Chicken Run Network Technology Co., Ltd.

## Mã nguồn và kiểm thử

| Thư mục | Nội dung |
| --- | --- |
| `Shared/` | lõi C99 dùng chung cho driver và xpadctl: `xpad.h` và `gip.h` (hợp đồng giữa các phần), bộ dịch GameSir, bộ dựng báo cáo Xbox, descriptor 283 byte, máy chủ GIP `gip.c` |
| `Driver/` | DriverKit extension (`XPadHIDGamepad`, `XPadGIPDevice`, `XPadGIPGamepad`), `Info.plist` (personality), entitlement |
| `App/` | ứng dụng SwiftUI XPadMac |
| `Tools/xpadctl/` | công cụ chẩn đoán |
| `Tests/` | kiểm thử phần lõi và kiểm tra personality (`check_personalities.py`) |
| `docs/` | `DESIGN.md` và bằng chứng nghiên cứu (`research/`) |

Các lệnh `make`:

```sh
make test             # kiểm thử lõi C, kiểm tra Shared/ build cho DriverKit, descriptor và personality
make tool             # build Tools/xpadctl/xpadctl  (make tool WITH_LIBUSB=1: thêm lệnh gip)
make project          # tạo XPadMac.xcodeproj từ project.yml
make build-unsigned   # build ứng dụng và driver không ký (máy nào cũng được, không cần tài khoản)
make build            # build có ký (Apple Development)
make check-product    # kiểm tra driver trong gói ứng dụng và các personality của nó
make install          # chép vào /Applications/XPadMac.app và mở
make uninstall        # xoá /Applications/XPadMac.app
make clean            # xoá sản phẩm build
```

`xpadctl gip` (cần `make tool WITH_LIBUSB=1`) chạy máy chủ GIP trong userspace bằng libusb, để thử giao thức mà không cần driver. Lệnh này chiếm thiết bị USB và gửi lưu lượng GIP tới tay cầm, nên **đừng chạy nó khi driver đang nhận tay cầm**.

## Ghi công

- **[AnyPad PS5](https://codeberg.org/elmonomalva0/Any-Pad-ps5)** của **elmonomalvad0**, và bản port **AnyPad PS4** của nó: `Shared/gip.c` lấy từ mã GIP của AnyPad, gồm máy trạng thái khởi động tay cầm, các ngoại lệ theo hãng, ack, ghép frame và lọc module. Bản gốc được giữ nguyên trong `docs/research/anypad_gip.c.orig`.
- **[Linux xpad](https://github.com/torvalds/linux/blob/master/drivers/input/joystick/xpad.c)** và **[xone](https://github.com/dlundqvist/xone)**: giao thức GIP, bố cục input, vị trí nút Share, danh sách hãng GIP.
- **[SDL](https://github.com/libsdl-org/SDL)**: driver HIDAPI Xbox One (bố cục input theo firmware), danh sách VID/PID.
- **[xpadneo](https://github.com/atar-axis/xpadneo)**: report descriptor BLE 283 byte "unified" của Xbox Wireless Controller và định dạng báo cáo rung (các bit bật motor).
- **[gamesir-linux-tools](https://github.com/broroeror/gamesir-linux-tools)** và FAQ của GameSir: các chế độ USB, các mã PID và các tổ hợp nút của G7 Pro.
- Các bài trả lời của Apple DTS trên [Developer Forums](https://developer.apple.com/forums/thread/809202) về entitlement DriverKit bản Development.

## Giấy phép

XPadMac phát hành theo **GPL-3.0-or-later** (xem [`LICENSE`](LICENSE)), vì `Shared/gip.c` phái sinh từ mã GPL-3.0-or-later của AnyPad PS4 / AnyPad PS5. Nếu bạn phát hành phiên bản riêng, hãy giữ các thông báo bản quyền, phát hành các thay đổi theo cùng giấy phép, và ghi công elmonomalvad0 cùng dự án gốc.
