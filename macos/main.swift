import AppKit
import AVFoundation
import ServiceManagement

@MainActor
private final class AppDelegate: NSObject, NSApplicationDelegate, NSMenuDelegate {
    private static let transparencyKey = "overlayTransparency"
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
    private var idleDimmingTask: Task<Void, Never>?
    private lazy var transparency = OverlayTransparency(
        mode: TransparencyMode(savedValue: defaults.object(forKey: Self.transparencyKey))
    )

    private lazy var transparencyItem: NSMenuItem = {
        let item = NSMenuItem(title: "透明度", action: nil, keyEquivalent: "")
        let submenu = NSMenu(title: item.title)
        for mode in TransparencyMode.allCases {
            let title: String
            switch mode {
            case .automatic: title = "自动（空闲 3 秒后变淡）"
            case .opaque: title = "0%（原始玻璃效果）"
            default: title = "\(mode.rawValue)%"
            }
            let option = NSMenuItem(title: title, action: #selector(selectTransparency(_:)), keyEquivalent: "")
            option.target = self
            option.representedObject = mode.rawValue
            option.state = mode == transparency.mode ? .on : .off
            submenu.addItem(option)
            if mode == .automatic { submenu.addItem(.separator()) }
        }
        item.submenu = submenu
        return item
    }()

    private lazy var panel: NSPanel = {
        let panel = NSPanel(
            contentRect: NSRect(origin: .zero, size: OverlayView.size),
            styleMask: [.borderless, .nonactivatingPanel],
            backing: .buffered,
            defer: false
        )
        panel.title = "MicBar"
        panel.contentView = overlay.makePanelContent()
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
        overlay.onToggleMute = { [weak self] control in
            guard let self, self.enabled else { return }
            self.monitor.toggleMute(matching: control)
        }
        overlay.onHoverChanged = { [weak self] in self?.applyTransparency() }
        NSWorkspace.shared.notificationCenter.addObserver(
            self, selector: #selector(displayOptionsChanged(_:)),
            name: NSWorkspace.accessibilityDisplayOptionsDidChangeNotification, object: nil
        )

        let button = statusItem.button
        button?.image = NSImage(systemSymbolName: "mic", accessibilityDescription: "MicBar")
        button?.image?.isTemplate = true
        button?.setAccessibilityLabel("MicBar")

        let menu = NSMenu()
        menu.delegate = self
        let quitItem = NSMenuItem(title: "退出 MicBar", action: #selector(quit), keyEquivalent: "q")
        for item in [inputItem, .separator(), monitorItem, transparencyItem, loginItem, privacyItem, .separator(), quitItem] {
            item.target = self
            menu.addItem(item)
        }
        statusItem.menu = menu
        setMonitoring(defaults.object(forKey: "monitoring") as? Bool ?? true)
    }

    func applicationDidChangeScreenParameters(_ notification: Notification) {
        if enabled {
            panel.setFrameOrigin(fittedOrigin(for: panel.frame.origin))
            applyTransparency()
        }
    }

    func applicationShouldHandleReopen(_ sender: NSApplication, hasVisibleWindows flag: Bool) -> Bool {
        if !enabled { setMonitoring(true) }
        return false
    }

    func applicationWillTerminate(_ notification: Notification) {
        NSWorkspace.shared.notificationCenter.removeObserver(self)
        enabled = false
        generation &+= 1
        idleDimmingTask?.cancel()
        monitor.stop(wait: true)
    }

    func menuWillOpen(_ menu: NSMenu) { refreshLoginItem() }

    @objc private func toggleOverlay() { setMonitoring(!enabled) }

    @objc private func displayOptionsChanged(_ notification: Notification) {
        overlay.needsDisplay = true
        applyTransparency()
    }

    @objc private func selectTransparency(_ sender: NSMenuItem) {
        guard let value = sender.representedObject as? String,
              let mode = TransparencyMode(rawValue: value), mode != transparency.mode else { return }
        transparency.setMode(mode)
        defaults.set(mode.rawValue, forKey: Self.transparencyKey)
        for item in transparencyItem.submenu?.items ?? [] where !item.isSeparatorItem {
            item.state = item === sender ? .on : .off
        }
        overlay.setHoverTracking(enabled && mode == .automatic)
        scheduleIdleDimming()
        applyTransparency()
    }

    private func setMonitoring(_ value: Bool) {
        enabled = value
        generation &+= 1
        let currentGeneration = generation
        defaults.set(value, forKey: "monitoring")
        monitorItem.state = value ? .on : .off
        overlay.setHoverTracking(value && transparency.mode == .automatic)

        guard value else {
            updateTransparency(for: .connecting)
            monitor.stop()
            panel.orderOut(nil)
            inputItem.title = "监测已暂停"
            privacyItem.isHidden = true
            statusItem.button?.toolTip = "MicBar · 监测已暂停"
            return
        }

        update(.connecting)
        applyTransparency()
        panel.setFrameOrigin(fittedOrigin(for: panel.frame.origin))
        panel.orderFrontRegardless()
        monitor.start { [weak self] state in
            guard let self, self.generation == currentGeneration else { return }
            self.update(state)
        }

        if AVCaptureDevice.authorizationStatus(for: .audio) == .notDetermined {
            AVCaptureDevice.requestAccess(for: .audio) { _ in }
        }
    }

    private func update(_ state: MonitorState) {
        overlay.update(state)
        updateTransparency(for: state)
        let detail = state.detail
        let title = "默认输入 · \(detail)"
        if inputItem.title != title {
            inputItem.title = title
            statusItem.button?.toolTip = "MicBar · \(detail)"
            overlay.toolTip = title
        }
        privacyItem.isHidden = state.reading.status != .denied
    }

    private func updateTransparency(for state: MonitorState) {
        let previousDeadline = transparency.quietDeadline
        transparency.setInput(state)
        if transparency.quietDeadline != previousDeadline {
            scheduleIdleDimming()
            applyTransparency()
        }
    }

    private func scheduleIdleDimming() {
        idleDimmingTask?.cancel()
        guard let deadline = transparency.quietDeadline else {
            idleDimmingTask = nil
            return
        }
        idleDimmingTask = Task { [weak self] in
            do {
                try await Task.sleep(until: deadline, clock: .continuous)
            } catch {
                return
            }
            guard !Task.isCancelled else { return }
            self?.applyTransparency()
        }
    }

    private func applyTransparency() {
        guard enabled else { return }
        let keepVisible = transparency.mode == .automatic && NSWorkspace.shared.accessibilityDisplayShouldReduceTransparency
        let opacity = keepVisible ? 1 : CGFloat(transparency.opacity(hovering: overlay.isPointerOver))
        if panel.alphaValue != opacity { panel.alphaValue = opacity }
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
