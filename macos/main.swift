import AppKit
import AVFoundation
import ServiceManagement

@MainActor
private final class AppDelegate: NSObject, NSApplicationDelegate, NSMenuDelegate {
    private let monitor = MicrophoneMonitor()
    private let overlay = OverlayView()
    private let statusItem = NSStatusBar.system.statusItem(withLength: NSStatusItem.squareLength)
    private let inputItem = NSMenuItem(title: "默认输入", action: nil, keyEquivalent: "")
    private let monitorItem = NSMenuItem(title: "显示音量条", action: #selector(toggleOverlay), keyEquivalent: "")
    private let loginItem = NSMenuItem(title: "登录时启动", action: #selector(toggleLogin), keyEquivalent: "")
    private let privacyItem = NSMenuItem(
        title: "打开麦克风权限设置", action: #selector(openPrivacySettings), keyEquivalent: ""
    )
    private let defaults = UserDefaults.standard
    private var enabled = false
    private var generation: UInt64 = 0

    private lazy var panel: NSPanel = {
        let panel = NSPanel(
            contentRect: NSRect(origin: .zero, size: OverlayView.size),
            styleMask: [.borderless, .nonactivatingPanel],
            backing: .buffered,
            defer: false
        )
        panel.title = "MicBar"
        panel.contentView = overlay
        panel.isOpaque = false
        panel.backgroundColor = .clear
        panel.hasShadow = true
        panel.level = .floating
        panel.collectionBehavior = [.canJoinAllSpaces, .fullScreenAuxiliary, .ignoresCycle]
        panel.hidesOnDeactivate = false
        panel.isMovable = true
        panel.minSize = OverlayView.size
        panel.maxSize = OverlayView.size
        if !panel.setFrameUsingName("MicBar.Overlay", force: true) {
            panel.setFrameOrigin(fittedOrigin(for: nil))
        }
        _ = panel.setFrameAutosaveName("MicBar.Overlay")
        return panel
    }()

    func applicationDidFinishLaunching(_ notification: Notification) {
        overlay.onClose = { [weak self] in self?.setMonitoring(false) }

        let button = statusItem.button
        button?.image = NSImage(systemSymbolName: "mic", accessibilityDescription: "MicBar")
        button?.image?.isTemplate = true
        button?.setAccessibilityLabel("MicBar")

        let menu = NSMenu()
        menu.delegate = self
        let quitItem = NSMenuItem(title: "退出 MicBar", action: #selector(quit), keyEquivalent: "q")
        for item in [inputItem, .separator(), monitorItem, loginItem, privacyItem, .separator(), quitItem] {
            item.target = self
            menu.addItem(item)
        }
        statusItem.menu = menu
        setMonitoring(defaults.object(forKey: "monitoring") as? Bool ?? true)
    }

    func applicationDidChangeScreenParameters(_ notification: Notification) {
        if enabled { panel.setFrameOrigin(fittedOrigin(for: panel.frame.origin)) }
    }

    func applicationShouldHandleReopen(_ sender: NSApplication, hasVisibleWindows flag: Bool) -> Bool {
        if !enabled { setMonitoring(true) }
        return false
    }

    func applicationWillTerminate(_ notification: Notification) { monitor.stop(wait: true) }

    func menuWillOpen(_ menu: NSMenu) { refreshLoginItem() }

    @objc private func toggleOverlay() { setMonitoring(!enabled) }

    private func setMonitoring(_ value: Bool) {
        enabled = value
        generation &+= 1
        let currentGeneration = generation
        defaults.set(value, forKey: "monitoring")
        monitorItem.state = value ? .on : .off

        guard value else {
            monitor.stop()
            panel.orderOut(nil)
            inputItem.title = "监测已暂停"
            privacyItem.isHidden = true
            statusItem.button?.toolTip = "MicBar · 监测已暂停"
            return
        }

        update(Reading(status: .connecting), device: nil)
        panel.setFrameOrigin(fittedOrigin(for: panel.frame.origin))
        panel.orderFrontRegardless()
        monitor.start { [weak self] reading, device in
            guard let self, self.generation == currentGeneration else { return }
            self.update(reading, device: device)
        }

        if AVCaptureDevice.authorizationStatus(for: .audio) == .notDetermined {
            AVCaptureDevice.requestAccess(for: .audio) { _ in }
        }
    }

    private func update(_ reading: Reading, device: String?) {
        overlay.update(reading)
        let status = reading.status.rawValue
        let detail = device.map { "\($0) · \(status)" } ?? status
        let title = "默认输入 · \(detail)"
        if inputItem.title != title {
            inputItem.title = title
            statusItem.button?.toolTip = "MicBar · \(detail)"
            overlay.toolTip = title
        }
        privacyItem.isHidden = reading.status != .denied
    }

    private func fittedOrigin(for origin: NSPoint?) -> NSPoint {
        guard let fallback = NSScreen.main ?? NSScreen.screens.first else { return origin ?? .zero }
        let size = OverlayView.size
        let frame = fallback.visibleFrame
        let preferred = origin ?? NSPoint(x: frame.maxX - size.width - 16, y: frame.maxY - size.height - 10)
        let desired = NSRect(origin: preferred, size: size)
        let screen = NSScreen.screens.max { first, second in
            let firstOverlap = first.visibleFrame.intersection(desired)
            let secondOverlap = second.visibleFrame.intersection(desired)
            return firstOverlap.width * firstOverlap.height < secondOverlap.width * secondOverlap.height
        }
        let visible = screen.flatMap { $0.visibleFrame.intersects(desired) ? $0.visibleFrame : nil } ?? frame
        return NSPoint(
            x: max(visible.minX, min(preferred.x, visible.maxX - size.width)),
            y: max(visible.minY, min(preferred.y, visible.maxY - size.height))
        )
    }

    private func refreshLoginItem() {
        let status = SMAppService.mainApp.status
        loginItem.title = status == .requiresApproval ? "登录时启动（待批准）" : "登录时启动"
        switch status {
        case .requiresApproval: loginItem.state = .mixed
        case .enabled: loginItem.state = .on
        default: loginItem.state = .off
        }
    }

    @objc private func toggleLogin() {
        let service = SMAppService.mainApp
        let registered = service.status == .enabled || service.status == .requiresApproval
        do {
            if registered {
                try service.unregister()
            } else {
                try service.register()
            }
        } catch {
            if registered || service.status != .requiresApproval {
                let alert = NSAlert()
                alert.messageText = "无法更改登录启动"
                alert.informativeText = error.localizedDescription
                NSApp.activate(ignoringOtherApps: true)
                alert.runModal()
            }
        }
        refreshLoginItem()
        if !registered, service.status == .requiresApproval { SMAppService.openSystemSettingsLoginItems() }
    }

    @objc private func openPrivacySettings() {
        if let url = URL(string: "x-apple.systempreferences:com.apple.preference.security?Privacy_Microphone") {
            NSWorkspace.shared.open(url)
        }
    }

    @objc private func quit() { NSApp.terminate(nil) }
}

@main
private enum MicBarApp {
    @MainActor static func main() {
        let app = NSApplication.shared
        app.setActivationPolicy(.accessory)
        let delegate = AppDelegate()
        app.delegate = delegate
        withExtendedLifetime(delegate) { app.run() }
    }
}
