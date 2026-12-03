//
//  MotionView.swift
//  XPadMac
//
//  The Motion section: the switch of the DSU server that gives the pad's
//  gyro and accelerometer to emulators, its status, and the live numbers,
//  as the emulator gets them, to check the axes with.
//

import SwiftUI

struct MotionView: View {
    @Bindable var output: MotionOutput

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 20) {
                SectionHeader(
                    title: "Cảm biến chuyển động",
                    subtitle: "Đưa gyro và gia tốc của GameSir G7 Pro (chế độ Xbox/GIP: cáp 3537:1003; dongle hoặc dock 3537:1004 đang thử) tới giả lập qua giao thức DSU (cemuhook). Nút và cần analog vẫn đi theo Xbox Wireless Controller như cũ.")

                if let message = output.message {
                    MessageBanner(message: message)
                }

                serverCard
                valuesCard
                steps
            }
            .padding(24)
        }
        .navigationTitle("Cảm biến chuyển động")
        // The numbers are read only while the section is on screen; the
        // server goes on without it.
        .onAppear { output.activate() }
        .onDisappear { output.deactivate() }
    }

    // MARK: Server

    private var serverCard: some View {
        Card(title: "Máy chủ DSU", systemImage: "antenna.radiowaves.left.and.right", tint: output.isServing ? .green : nil) {
            Toggle("Gửi chuyển động tới giả lập (chỉ trong máy này, 127.0.0.1:\(String(DSU_PORT)))", isOn: $output.isEnabled)
                .toggleStyle(.switch)
            Grid(alignment: .leadingFirstTextBaseline, horizontalSpacing: 12, verticalSpacing: 6) {
                GridRow {
                    Text("Chuyển động của tay cầm").foregroundStyle(.secondary)
                    Text(padStatus)
                }
                GridRow {
                    Text("Giả lập").foregroundStyle(.secondary)
                    Text(clientStatus)
                }
                GridRow {
                    Text("Lỗi gần nhất").foregroundStyle(.secondary)
                    Text(lastError)
                }
            }
        }
    }

    private var padStatus: String {
        if output.snapshot.isFlowing { return "Đang bật, có dữ liệu" }
        return output.snapshot.hasPad
            ? "Đang tắt. Giữ L3 + R3 hơn 2 giây rồi thả. Qua dongle có thể phải đợi đến 20 giây, đừng giữ lại trong lúc đó. Nếu vẫn không bật được, rút ra, cắm lại, đợi 10 giây rồi thử lại."
            : "Chưa có. Nối tay cầm, đợi 10 giây rồi giữ L3 + R3 hơn 2 giây và thả. Qua dongle có thể phải đợi đến 20 giây, đừng giữ lại trong lúc đó. Nếu vẫn chưa có, cập nhật driver trong mục Trình điều khiển rồi rút và cắm lại."
    }

    private var clientStatus: String {
        guard output.isServing else { return "Máy chủ đang tắt" }
        return output.snapshot.clients == 0 ? "Chưa có chương trình nào kết nối" : "\(output.snapshot.clients) chương trình đang nhận"
    }

    private var lastError: String {
        if let message = output.message { return message.detail ?? message.text }
        if let code = output.snapshot.sendError { return "Không gửi được: \(String(cString: strerror(code)))" }
        return "Không có"
    }

    // MARK: Live numbers

    private var valuesCard: some View {
        Card(title: "Số đo trực tiếp (đúng như giả lập nhận)", systemImage: "gyroscope", tint: .accentColor) {
            Grid(alignment: .leadingFirstTextBaseline, horizontalSpacing: 18, verticalSpacing: 6) {
                GridRow {
                    Text("Gyro")
                    Text("°/giây").gridColumnAlignment(.trailing)
                    Text("Góc đã xoay").gridColumnAlignment(.trailing)
                    Text("Chiều đúng")
                }
                .foregroundStyle(.secondary)
                gyroRow("Pitch", 0, "ngẩng mũi lên: dương")
                gyroRow("Yaw", 1, "xoay sang phải: dương (chưa đo trên máy thật)")
                gyroRow("Roll", 2, "nghiêng sang phải: dương")
                Divider()
                GridRow {
                    Text("Gia tốc")
                    Text("g")
                    Text("")
                    Text("Giá trị mong đợi")
                }
                .foregroundStyle(.secondary)
                accelRow("X", 0, "nghiêng phải 90°: khoảng +1")
                accelRow("Y", 1, "để phẳng: khoảng −1")
                accelRow("Z", 2, "ngẩng mũi 90°: khoảng +1")
                GridRow {
                    Text("Độ lớn")
                    number(magnitude, digits: 2)
                    Text("")
                    Text("để yên ở mọi tư thế: 0.85 đến 1.15; nếu ngoài khoảng đó, gia tốc kế đang lệch").foregroundStyle(.secondary)
                }
            }
            HStack(spacing: 12) {
                Button("Đặt góc về 0") { output.resetTurn() }
                    .help("Đặt về 0, xoay tay cầm đúng 360° rồi xem góc: lệch bao nhiêu là tỉ lệ gyro lệch bấy nhiêu")
                Button("Cân gia tốc") { output.setFlat() }
                    .disabled(!output.snapshot.isFlowing)
                    .help("Đặt tay cầm phẳng và yên trên bàn rồi bấm: tư thế đó thành mốc nằm phẳng, và được nhớ")
                Text("Khung bị lỡ: \(output.snapshot.missed)").foregroundStyle(.secondary)
            }
        }
        .opacity(output.snapshot.isFlowing ? 1 : 0.5)
    }

    private var magnitude: Float {
        output.snapshot.values[..<3].reduce(0) { $0 + $1 * $1 }.squareRoot()
    }

    private func gyroRow(_ name: String, _ index: Int, _ expected: String) -> some View {
        GridRow {
            Text(name)
            number(output.snapshot.values[3 + index], digits: 1)
            number(output.snapshot.turn[index], digits: 0)
            Text(expected).foregroundStyle(.secondary)
        }
    }

    private func accelRow(_ name: String, _ index: Int, _ expected: String) -> some View {
        GridRow {
            Text(name)
            number(output.snapshot.values[index], digits: 2)
            Text("")
            Text(expected).foregroundStyle(.secondary)
        }
    }

    private func number(_ value: Float, digits: Int) -> some View {
        Text(String(format: "%+.\(digits)f", value))
            .font(.body.monospaced())
            .frame(minWidth: 70, alignment: .trailing)
    }

    // MARK: Guide

    private var steps: some View {
        Card(title: "Cách dùng với Eden", systemImage: "list.number") {
            VStack(alignment: .leading, spacing: 8) {
                step(1, "Nối tay cầm ở chế độ Xbox (cáp, hoặc dongle), đợi khoảng 10 giây, rồi giữ L3 + R3 hơn 2 giây và thả. Qua dongle có thể phải đợi đến 20 giây. Giữ lại lần nữa để tắt; nhớ tắt khi chơi xong, cảm biến không tự tắt.")
                step(2, "Lần đầu: đặt tay cầm phẳng và yên trên bàn rồi bấm \"Cân gia tốc\". Chưa cân thì độ nghiêng trong giả lập có thể sai.")
                step(3, "Bật công tắc ở trên. Giữ XPadMac mở trong lúc chơi (thu nhỏ cửa sổ cũng được).")
                step(4, "Trong Eden: nhấn ⌘, (Settings hoặc Preferences trong menu của Eden) › Controls › Player 1, bấm nút \"Motion 1\" rồi lắc mạnh tay cầm trong 4 giây, không chạm nút hay cần.")
                step(5, "Nếu một chiều bị ngược, xem cột \"Chiều đúng\" để biết trục nào.")
            }
        }
    }

    private func step(_ number: Int, _ text: String) -> some View {
        HStack(alignment: .firstTextBaseline, spacing: 8) {
            Text("\(number).").monospacedDigit().foregroundStyle(.secondary)
            Text(text).fixedSize(horizontal: false, vertical: true)
        }
    }
}
