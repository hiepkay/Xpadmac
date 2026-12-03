//
//  DriverView.swift
//  XPadMac
//
//  The Driver section: state of the DriverKit extension, its on/off switch,
//  Reinstall / update, the /Applications check and a shortcut to System
//  Settings. DriverToggle is the switch, also shown in the window toolbar.
//

import SwiftUI

struct DriverView: View {
    let manager: ExtensionManager

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 20) {
                SectionHeader(
                    title: "Trình điều khiển",
                    subtitle: "Driver XPadMac làm tay cầm Xbox One (GIP) và GameSir G7 Pro hiện ra trên macOS như một Xbox Wireless Controller.")

                statusCard

                if !manager.appLocation.isInApplicationsFolder || manager.appLocation.isTranslocated {
                    locationWarning
                }

                if let message = manager.message {
                    MessageBanner(message: message)
                }

                if manager.needsRestart {
                    MessageBanner(message: StatusMessage(
                        kind: .warning,
                        text: "Cần khởi động lại máy để hoàn tất thay đổi driver."))
                }

                actions
                steps
                details
            }
            .padding(24)
            .frame(maxWidth: 760, alignment: .leading)
            .frame(maxWidth: .infinity, alignment: .leading)
        }
        .navigationTitle("Trình điều khiển")
    }

    // MARK: Status

    private var statusCard: some View {
        Card(title: "Trạng thái") {
            HStack(spacing: 14) {
                if manager.status == .checking {
                    ProgressView().controlSize(.small).frame(width: 28)
                } else {
                    Image(systemName: manager.status.symbol)
                        .font(.system(size: 26))
                        .foregroundStyle(manager.status.tint)
                        .frame(width: 28)
                }
                VStack(alignment: .leading, spacing: 3) {
                    Text(manager.status.title).font(.title3.weight(.medium))
                    if let explanation = manager.status.explanation {
                        Text(explanation).foregroundStyle(.secondary)
                    }
                }
                Spacer(minLength: 0)
                if let operation = manager.operation {
                    HStack(spacing: 6) {
                        ProgressView().controlSize(.small)
                        Text(operation == .installing ? "Đang bật…" : "Đang tắt…").foregroundStyle(.secondary)
                    }
                }
                DriverToggle(manager: manager)
                    .controlSize(.large)
            }
        }
    }

    private var locationWarning: some View {
        Card(title: "Ứng dụng chưa nằm trong /Applications", systemImage: "exclamationmark.triangle.fill", tint: .orange) {
            Text(manager.appLocation.isTranslocated
                 ? "macOS đang chạy XPadMac từ một bản sao tạm (App Translocation). Hãy kéo XPadMac.app vào thư mục Applications bằng Finder rồi mở lại từ đó."
                 : "macOS chỉ cho cài driver khi XPadMac.app nằm trong thư mục /Applications. Hãy chép ứng dụng vào đó rồi mở lại.")
            Text(manager.appLocation.path)
                .font(.caption.monospaced())
                .foregroundStyle(.secondary)
                .textSelection(.enabled)
            HStack {
                Button("Hiện trong Finder") { manager.revealAppInFinder() }
                Button("Mở thư mục Applications") { manager.openApplicationsFolder() }
            }
        }
    }

    // MARK: Actions

    private var actions: some View {
        HStack(spacing: 10) {
            Button {
                manager.install()
            } label: {
                Label(isInstalled ? "Cài lại / cập nhật driver" : "Cài đặt driver",
                      systemImage: "arrow.down.circle")
            }
            .buttonStyle(.borderedProminent)
            .controlSize(.large)
            .disabled(manager.operation != nil)
            .help("Cài driver trong ứng dụng này lên máy, hoặc thay bản đang cài bằng nó")

            Button {
                manager.openSystemSettings()
            } label: {
                Label("Mở Cài đặt hệ thống", systemImage: "gearshape")
            }
            .controlSize(.large)

            Spacer(minLength: 0)

            Button {
                manager.refreshStatus()
            } label: {
                Label("Làm mới", systemImage: "arrow.clockwise")
            }
            .controlSize(.large)
            .help("Đọc lại trạng thái driver từ macOS")
        }
    }

    private var isInstalled: Bool {
        switch manager.status {
        case .enabled, .disabled, .awaitingApproval: true
        default: false
        }
    }

    // MARK: Guide

    private var steps: some View {
        Card(title: "Cách cài đặt", systemImage: "list.number") {
            VStack(alignment: .leading, spacing: 8) {
                step(1, "Chép XPadMac.app vào thư mục /Applications và mở ứng dụng từ đó.")
                step(2, "Bật công tắc driver (hoặc bấm \"Cài đặt driver\").")
                step(3, "Khi macOS hỏi, bấm \"Mở Cài đặt hệ thống\": vào Cài đặt chung › Mục đăng nhập & tiện ích mở rộng › Tiện ích mở rộng driver và bật XPadMac (cần mật khẩu quản trị).")
                step(4, "Rút ra và cắm lại tay cầm, rồi xem mục \"Tay cầm\": tay cầm phải hiện là Xbox Wireless Controller.")
            }
        }
    }

    private func step(_ number: Int, _ text: String) -> some View {
        HStack(alignment: .firstTextBaseline, spacing: 8) {
            Text("\(number).").monospacedDigit().foregroundStyle(.secondary)
            Text(text).fixedSize(horizontal: false, vertical: true)
        }
    }

    private var details: some View {
        Card(title: "Thông tin kỹ thuật", systemImage: "info.circle") {
            Grid(alignment: .leadingFirstTextBaseline, horizontalSpacing: 12, verticalSpacing: 6) {
                GridRow {
                    Text("Mã driver").foregroundStyle(.secondary)
                    Text(manager.extensionIdentifier).font(.body.monospaced()).textSelection(.enabled)
                }
                GridRow {
                    Text("Phiên bản trong ứng dụng").foregroundStyle(.secondary)
                    Text(manager.bundledVersion ?? "không đọc được").font(.body.monospaced()).textSelection(.enabled)
                }
                GridRow {
                    Text("Vị trí ứng dụng").foregroundStyle(.secondary)
                    Text(manager.appLocation.path).font(.body.monospaced()).textSelection(.enabled)
                }
            }
        }
    }
}

// MARK: - Presentation of DriverStatus

extension DriverStatus {
    var title: String {
        switch self {
        case .checking: "Đang kiểm tra…"
        case .notInstalled: "Chưa cài đặt"
        case .awaitingApproval: "Đang chờ bạn cho phép"
        case .enabled: "Đã cài đặt và đang chạy"
        case .disabled: "Đã cài đặt nhưng đang tắt"
        case .uninstalling: "Đang gỡ cài đặt"
        case .unknown: "Không đọc được trạng thái"
        }
    }

    var explanation: String? {
        switch self {
        case .checking:
            nil
        case .notInstalled:
            "Bật công tắc bên phải (hoặc bấm \"Cài đặt driver\") để bắt đầu."
        case .awaitingApproval:
            "Mở Cài đặt hệ thống › Cài đặt chung › Mục đăng nhập & tiện ích mở rộng › Tiện ích mở rộng driver và bật XPadMac."
        case .enabled(let version):
            "Phiên bản \(version). Cắm tay cầm vào là dùng được."
        case .disabled(let version):
            "Phiên bản \(version). Bật lại XPadMac trong Cài đặt hệ thống › Mục đăng nhập & tiện ích mở rộng."
        case .uninstalling:
            "Driver sẽ được gỡ hẳn sau khi khởi động lại máy."
        case .unknown(let reason):
            reason
        }
    }

    var symbol: String {
        switch self {
        case .checking: "hourglass"
        case .notInstalled: "xmark.circle"
        case .awaitingApproval: "hand.raised.circle.fill"
        case .enabled: "checkmark.circle.fill"
        case .disabled: "pause.circle.fill"
        case .uninstalling: "trash.circle"
        case .unknown: "questionmark.circle"
        }
    }

    var tint: Color {
        switch self {
        case .checking, .uninstalling: .secondary
        case .notInstalled: .secondary
        case .awaitingApproval, .disabled: .orange
        case .enabled: .green
        case .unknown: .red
        }
    }
}

// MARK: - The on/off switch

/// The driver's on/off switch. On activates the driver; off deactivates it
/// (macOS removes it, at once or at the next restart), after a confirmation.
struct DriverToggle: View {
    let manager: ExtensionManager
    /// Shows "Driver" next to the switch (the toolbar) or nothing (the card).
    var showsLabel = false

    @State private var confirmingOff = false

    var body: some View {
        Toggle(isOn: Binding(
            get: { manager.isOn },
            set: { on in
                if on {
                    manager.turnOn()
                } else {
                    confirmingOff = true
                }
            })) {
            Text("Driver")
        }
        .toggleStyle(.switch)
        .labelsHidden(!showsLabel)
        .disabled(!manager.canToggle)
        .help(manager.isOn ? "Driver XPadMac đang bật. Gạt để tắt." : "Driver XPadMac đang tắt. Gạt để bật.")
        .confirmationDialog("Tắt driver XPadMac?", isPresented: $confirmingOff) {
            Button("Tắt driver", role: .destructive) { manager.turnOff() }
            Button("Hủy", role: .cancel) {}
        } message: {
            Text("Để tắt ngay mà không phải khởi động lại máy, hãy rút dock hoặc tay cầm ra trước: macOS chỉ gỡ được driver khi không thiết bị nào đang dùng nó.\n\nTay cầm sẽ trở về cách macOS tự xử lý và không còn hiện ra như Xbox Wireless Controller. Bật lại bất cứ lúc nào (macOS có thể hỏi cho phép lại).")
        }
    }
}

private extension View {
    /// labelsHidden() only when asked.
    @ViewBuilder
    func labelsHidden(_ hidden: Bool) -> some View {
        if hidden { labelsHidden() } else { self }
    }
}
