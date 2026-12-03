//
//  PollingRateView.swift
//  XPadMac
//
//  The Polling rate section: pick a HID gamepad, start a measurement and
//  watch how many input reports per second reach macOS, with the interval
//  statistics and a rolling chart.
//

import Charts
import SwiftUI

struct PollingRateView: View {
    let meter: PollingRateMeter

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 20) {
                SectionHeader(
                    title: "Tần số báo cáo (polling rate)",
                    subtitle: "Số báo cáo đầu vào (input report) mỗi giây mà một thiết bị HID gửi tới macOS. Với thiết bị có nhãn XPadMac, đây là tần số sau driver: đúng con số game và GameController nhận được. Thiết bị không có nhãn là tần số thô, trước driver (hoặc tay cầm không qua XPadMac).")

                if let message = meter.message {
                    MessageBanner(message: message)
                }

                HowToMeasureCard()

                DeviceListCard(meter: meter)

                if let device = meter.selectedDevice {
                    MeasurementCard(meter: meter, device: device)
                }
            }
            .padding(24)
        }
        .navigationTitle("Tần số báo cáo")
        // Listing and measuring only while the section is on screen; leaving
        // it stops the measurement and closes the device.
        .onAppear { meter.activate() }
        .onDisappear { meter.deactivate() }
    }
}

// MARK: - How to measure

private struct HowToMeasureCard: View {
    var body: some View {
        Card(title: "Cách đo cho đúng", systemImage: "info.circle", tint: .blue) {
            VStack(alignment: .leading, spacing: 6) {
                bullet("Bấm \"Bắt đầu đo\" rồi **xoay liên tục cả hai cần analog** trong vài giây. Tay cầm để yên thì có thể không gửi gì, con số sẽ thấp hoặc bằng 0.")
                bullet("Tay cầm GIP (qua dock / bộ thu 2.4G, hoặc cáp ở chế độ GIP) chỉ gửi báo cáo khi trạng thái thay đổi; khoảng lặng trên \(Int(PollingAccumulator.pauseThreshold)) ms được tính là \"khoảng nghỉ\", không tính vào khoảng cách giữa các báo cáo.")
                bullet("GameSir G7 Pro ở chế độ HID (cáp USB, 3537:1022): chưa có số đo; XPadMac giữ nguyên ReportInterval tay cầm khai báo (ô \"Khai báo\"). Đo để biết tần số thật.")
                bullet("Bluetooth: XPadMac khai báo ReportInterval của tay cầm, hoặc 8000 µs (125 Hz) nếu tay cầm không khai báo. Tần số thật do kết nối Bluetooth quyết định; đo để biết.")
                bullet("Thiết bị có nhãn **XPadMac** là tay cầm Xbox driver tạo ra: con số đo được là tần số tới game sau driver. Thiết bị không có nhãn (ví dụ GameSir-G7 Pro 3537:1022 qua Bluetooth mà driver dựa vào, hoặc tay cầm khác) cho tần số thô trước driver.")
                bullet("Con số đo được là tần số tới macOS, không phải tần số tối đa tay cầm hỗ trợ. Thiết bị được mở chung (không chiếm riêng), game vẫn dùng tay cầm bình thường trong lúc đo.")
            }
            .font(.callout)
        }
    }

    private func bullet(_ text: LocalizedStringKey) -> some View {
        HStack(alignment: .firstTextBaseline, spacing: 6) {
            Text("•").foregroundStyle(.secondary)
            Text(text).fixedSize(horizontal: false, vertical: true)
        }
    }
}

// MARK: - Device list

private struct DeviceListCard: View {
    let meter: PollingRateMeter

    var body: some View {
        Card(title: "Thiết bị", systemImage: "gamecontroller", tint: .accentColor) {
            if meter.devices.isEmpty {
                Text(meter.isListing
                     ? "Không thấy gamepad / joystick HID nào. Cắm hoặc kết nối tay cầm; danh sách tự cập nhật."
                     : "Đang chuẩn bị danh sách thiết bị HID…")
                    .foregroundStyle(.secondary)
            } else {
                VStack(spacing: 6) {
                    ForEach(meter.devices) { device in
                        DeviceRow(device: device, isSelected: device.id == meter.selectedID) {
                            meter.selectedID = device.id
                        }
                    }
                }
            }
        }
    }
}

private struct DeviceRow: View {
    let device: HIDGamepadInfo
    let isSelected: Bool
    let select: () -> Void

    var body: some View {
        Button(action: select) {
            HStack(spacing: 10) {
                Image(systemName: isSelected ? "largecircle.fill.circle" : "circle")
                    .foregroundStyle(isSelected ? Color.accentColor : Color.secondary)
                VStack(alignment: .leading, spacing: 2) {
                    HStack(spacing: 6) {
                        Text(device.name).fontWeight(.medium)
                        if device.isXPad {
                            Text("XPadMac")
                                .font(.caption2.weight(.semibold))
                                .padding(.horizontal, 6)
                                .padding(.vertical, 1)
                                .foregroundStyle(.white)
                                .background(Color.accentColor, in: Capsule())
                        }
                    }
                    Text(subtitle)
                        .font(.caption)
                        .foregroundStyle(.secondary)
                }
                Spacer(minLength: 0)
            }
            .padding(.horizontal, 10)
            .padding(.vertical, 6)
            .contentShape(Rectangle())
            .background(isSelected ? Color.accentColor.opacity(0.12) : Color.clear,
                        in: RoundedRectangle(cornerRadius: 8, style: .continuous))
        }
        .buttonStyle(.plain)
    }

    private var subtitle: String {
        var parts = [device.vidPid, device.kind]
        if let transport = device.transport { parts.append(transport) }
        if let source = device.xpadSource { parts.append("nguồn: \(source)") }
        return parts.joined(separator: " · ")
    }
}

// MARK: - Measurement

private struct MeasurementCard: View {
    let meter: PollingRateMeter
    let device: HIDGamepadInfo

    private var stats: PollingStats { meter.stats }
    private var isMeasuring: Bool { meter.state == .measuring }
    private var isDisconnected: Bool { meter.isSelectedDisconnected }

    var body: some View {
        Card(title: isDisconnected ? "\(device.name) (đã ngắt kết nối)" : device.name,
             systemImage: "speedometer", tint: isMeasuring ? .green : (isDisconnected ? .orange : nil)) {
            controls

            if isDisconnected {
                Label("Tay cầm này đã ngắt kết nối. Đây là kết quả cuối cùng của lần đo; bấm \"Đặt lại\" hoặc chọn thiết bị khác để đo tiếp.",
                      systemImage: "exclamationmark.triangle")
                    .font(.callout)
                    .foregroundStyle(.orange)
                    .fixedSize(horizontal: false, vertical: true)
            }

            identity

            HStack(spacing: 12) {
                StatTile(title: "Hiện tại (1 giây)", value: PollingFormat.hz(isMeasuring || stats.totalReports > 0 ? stats.currentHz : nil),
                         emphasized: true)
                StatTile(title: "Trung bình", value: PollingFormat.hz(stats.averageHz),
                         note: "1000 / khoảng cách trung bình")
                StatTile(title: "Cao nhất", value: PollingFormat.hz(stats.peakHz),
                         note: "cửa sổ 1 giây cao nhất")
                StatTile(title: "Khai báo", value: PollingFormat.hz(device.declaredHz),
                         note: device.reportIntervalMicroseconds.map { "ReportInterval \($0) µs" } ?? "không có ReportInterval")
            }

            intervals

            RateChart(history: meter.history, declaredHz: device.declaredHz, peakHz: stats.peakHz)
        }
    }

    private var controls: some View {
        HStack(spacing: 12) {
            if isMeasuring {
                Button {
                    meter.stop()
                } label: {
                    Label("Dừng", systemImage: "stop.fill")
                }
                .keyboardShortcut(.cancelAction)
            } else {
                Button {
                    meter.start()
                } label: {
                    Label("Bắt đầu đo", systemImage: "play.fill")
                }
                .keyboardShortcut(.defaultAction)
                .disabled(isDisconnected)
            }
            Button {
                meter.reset()
            } label: {
                Label("Đặt lại", systemImage: "arrow.counterclockwise")
            }
            .disabled(stats.totalReports == 0 && meter.history.isEmpty)

            if isMeasuring {
                ProgressView().controlSize(.small)
                Text("Đang đo… xoay liên tục cả hai cần analog.").foregroundStyle(.secondary)
            }
            Spacer(minLength: 0)
            Text("\(stats.totalReports) báo cáo · \(PollingFormat.duration(stats.elapsed))")
                .font(.callout.monospacedDigit())
                .foregroundStyle(.secondary)
        }
        .controlSize(.large)
    }

    private var identity: some View {
        Grid(alignment: .leadingFirstTextBaseline, horizontalSpacing: 12, verticalSpacing: 4) {
            row("VID:PID", device.vidPid)
            row("Transport", device.transport ?? "—")
            row("XPadSource", device.xpadSource ?? "— (không qua XPadMac)")
            if !stats.reportIDs.isEmpty {
                row("Report ID", stats.reportIDs.map { "\($0.id): \($0.count)" }.joined(separator: ", "))
            }
            if stats.usedFallbackClock {
                row("Đồng hồ", "một số báo cáo không có dấu thời gian IOKit; dùng mach_absolute_time() lúc nhận")
            }
        }
        .font(.callout)
    }

    private var intervals: some View {
        VStack(alignment: .leading, spacing: 6) {
            Text("Khoảng cách giữa các báo cáo").font(.subheadline.weight(.semibold))
            Grid(alignment: .leadingFirstTextBaseline, horizontalSpacing: 18, verticalSpacing: 4) {
                GridRow {
                    ForEach(["Nhỏ nhất", "Trung bình", "Trung vị", "p99", "Lớn nhất", "Độ lệch (jitter)"], id: \.self) {
                        Text($0).foregroundStyle(.secondary)
                    }
                }
                .font(.caption)
                GridRow {
                    Text(PollingFormat.ms(stats.minInterval))
                    Text(PollingFormat.ms(stats.meanInterval))
                    Text(PollingFormat.ms(stats.medianInterval))
                    Text(PollingFormat.ms(stats.p99Interval))
                    Text(PollingFormat.ms(stats.maxInterval))
                    Text(PollingFormat.ms(stats.jitter))
                }
                .font(.body.monospacedDigit())
            }
            Text("\(stats.intervalCount) khoảng cách · \(stats.pauses) khoảng nghỉ trên \(Int(PollingAccumulator.pauseThreshold)) ms (không tính). Trung vị và p99 lấy theo ô 0,01 ms (dưới 20 ms), 1 ms (trên 20 ms).")
                .font(.caption)
                .foregroundStyle(.secondary)
        }
    }

    private func row(_ label: String, _ value: String) -> some View {
        GridRow {
            Text(label).foregroundStyle(.secondary)
            Text(value).textSelection(.enabled)
        }
    }
}

private struct StatTile: View {
    let title: String
    let value: String
    var note: String?
    var emphasized = false

    var body: some View {
        VStack(alignment: .leading, spacing: 4) {
            Text(title).font(.caption).foregroundStyle(.secondary)
            Text(value)
                .font(emphasized ? .title.weight(.semibold).monospacedDigit() : .title2.monospacedDigit())
                .foregroundStyle(emphasized ? Color.accentColor : Color.primary)
                .lineLimit(1)
                .minimumScaleFactor(0.6)
            if let note {
                Text(note).font(.caption2).foregroundStyle(.tertiary).lineLimit(2)
            }
        }
        .padding(12)
        .frame(maxWidth: .infinity, alignment: .leading)
        .background(.background, in: RoundedRectangle(cornerRadius: 10, style: .continuous))
        .overlay(RoundedRectangle(cornerRadius: 10, style: .continuous).strokeBorder(.separator))
    }
}

/// Current Hz over the last 30 s, with the declared rate as a dashed line.
private struct RateChart: View {
    let history: [RateSample]
    let declaredHz: Double?
    let peakHz: Double?

    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            Text("Hz theo thời gian (30 giây gần nhất)").font(.subheadline.weight(.semibold))
            Chart {
                ForEach(history) { sample in
                    LineMark(x: .value("Thời gian", sample.time), y: .value("Hz", sample.hz))
                        .interpolationMethod(.linear)
                }
                if let declaredHz {
                    RuleMark(y: .value("Khai báo", declaredHz))
                        .lineStyle(StrokeStyle(lineWidth: 1, dash: [4, 4]))
                        .foregroundStyle(.secondary)
                        .annotation(position: .top, alignment: .leading) {
                            Text("khai báo \(PollingFormat.hz(declaredHz))")
                                .font(.caption2)
                                .foregroundStyle(.secondary)
                        }
                }
            }
            .chartXScale(domain: xDomain)
            .chartYScale(domain: 0...yMax)
            .chartXAxisLabel("giây")
            .chartYAxisLabel("Hz")
            .frame(height: 180)
        }
    }

    private var xDomain: ClosedRange<Double> {
        let end = max(history.last?.time ?? 0, PollingRateMeter.historyDuration)
        return (end - PollingRateMeter.historyDuration)...end
    }

    private var yMax: Double {
        let top = max(history.map(\.hz).max() ?? 0, peakHz ?? 0, declaredHz ?? 0, 10)
        // A round ceiling a little above the highest value.
        let step: Double = top > 200 ? 100 : 10
        return ((top * 1.1) / step).rounded(.up) * step
    }
}

// MARK: - Formatting

private enum PollingFormat {
    static func hz(_ value: Double?) -> String {
        guard let value, value.isFinite else { return "—" }
        return value >= 100 ? String(format: "%.0f Hz", value) : String(format: "%.1f Hz", value)
    }

    static func ms(_ value: Double?) -> String {
        guard let value, value.isFinite else { return "—" }
        return String(format: "%.2f ms", value)
    }

    static func duration(_ seconds: Double) -> String {
        String(format: "%.1f s", seconds)
    }
}
