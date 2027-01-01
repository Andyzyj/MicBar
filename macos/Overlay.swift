import AppKit

private func rgb(_ hex: UInt32) -> NSColor {
    NSColor(
        srgbRed: CGFloat((hex >> 16) & 0xff) / 255,
        green: CGFloat((hex >> 8) & 0xff) / 255,
        blue: CGFloat(hex & 0xff) / 255,
        alpha: 1
    )
}

private enum Palette {
    static let sheen = NSGradient(
        starting: NSColor.white.withAlphaComponent(0.02), ending: NSColor.white.withAlphaComponent(0.18)
    )
    static let idle = rgb(0x34475f).withAlphaComponent(0.22)
    static let weak = rgb(0x498e87)
    static let mint = rgb(0x00897d)
    static let error = rgb(0xba3045)
    static let orange = rgb(0xff9500)
    static let text = rgb(0x19232f)
    static let quiet = rgb(0x435264)
    static let active = (0..<Meter.segments).map { index in
        switch index {
        case 21: return rgb(0xd63842)
        case 19...20: return rgb(0xbf8300)
        default: return mint
        }
    }

    static func accent(_ status: MeterStatus) -> NSColor {
        switch status {
        case .active: return text
        case .quiet, .weak, .connecting: return quiet
        case .muted, .missing, .denied, .unavailable: return error
        }
    }
}

private final class MicrophoneButton: NSButton {
    var muteControl = MuteControl.unavailable
    private var press: (event: NSEvent, control: MuteControl)?

    override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }

    override func mouseDown(with event: NSEvent) {
        press = (event, muteControl)
        highlight(true)
    }

    override func mouseDragged(with event: NSEvent) {
        guard let press, moved(from: press.event, to: event) else { return }
        self.press = nil
        highlight(false)
        window?.performDrag(with: press.event)
    }

    override func mouseUp(with event: NSEvent) {
        guard let press else { return }
        self.press = nil
        highlight(false)
        guard press.control == muteControl, !moved(from: press.event, to: event),
              bounds.contains(convert(event.locationInWindow, from: nil)) else { return }
        performClick(nil)
    }

    private func moved(from start: NSEvent, to end: NSEvent) -> Bool {
        let a = start.locationInWindow
        let b = end.locationInWindow
        return hypot(b.x - a.x, b.y - a.y) > 3
    }
}

private final class SegmentsView: NSView {
    var reading = Reading(status: .connecting) {
        didSet { if oldValue != reading { needsDisplay = true } }
    }

    override func draw(_ dirtyRect: NSRect) {
        for index in 0..<Meter.segments {
            let color: NSColor
            if index < reading.bars {
                color = reading.status == .weak ? Palette.weak : Palette.active[index]
            } else {
                color = Palette.idle
            }
            color.setFill()
            let rect = NSRect(x: CGFloat(index * 6), y: 0, width: 4, height: 12)
            NSBezierPath(roundedRect: rect, xRadius: 2, yRadius: 2).fill()
        }
    }
}

final class OverlayView: NSView {
    static let size = NSSize(width: 248, height: 34)

    var onClose: (() -> Void)?
    var onToggleMute: ((MuteControl) -> Void)?
    var onHoverChanged: (() -> Void)?

    var isPointerOver: Bool {
        guard let window else { return false }
        return visibleRect.contains(convert(window.mouseLocationOutsideOfEventStream, from: nil))
    }

    private let microphone = MicrophoneButton(frame: NSRect(x: 6, y: 4, width: 26, height: 26))
    private let indicator = NSView(frame: NSRect(x: 25.5, y: 19.5, width: 9, height: 9))
    private let label = NSTextField(labelWithString: "")
    private let segments = SegmentsView(frame: NSRect(x: 84, y: 11, width: 130, height: 12))
    private let close = NSButton(frame: NSRect(x: 218, y: 4, width: 26, height: 26))
    private var hoverArea: NSTrackingArea?

    init() {
        super.init(frame: NSRect(origin: .zero, size: Self.size))
        wantsLayer = true

        microphone.isBordered = false
        microphone.imagePosition = .imageOnly
        microphone.target = self
        microphone.action = #selector(toggleMute)
        addSubview(microphone)

        indicator.wantsLayer = true
        indicator.layer?.backgroundColor = Palette.orange.cgColor
        indicator.layer?.cornerRadius = 4.5
        indicator.layer?.borderWidth = 1
        indicator.layer?.borderColor = NSColor.white.cgColor
        indicator.setAccessibilityRole(.image)
        indicator.setAccessibilityLabel(MonitorState.otherInputMessage)
        addSubview(indicator)

        label.frame = NSRect(x: 36, y: 8, width: 44, height: 17)
        label.alignment = .center
        label.font = .systemFont(ofSize: 12, weight: .medium)
        addSubview(label)
        addSubview(segments)

        close.isBordered = false
        close.imagePosition = .imageOnly
        close.image = NSImage(systemSymbolName: "xmark", accessibilityDescription: "关闭音量条")?
            .withSymbolConfiguration(.init(pointSize: 9, weight: .medium))
        close.contentTintColor = Palette.text
        close.target = self
        close.action = #selector(closeOverlay)
        close.toolTip = "关闭音量条并停止监测"
        close.setAccessibilityLabel("关闭音量条并停止监测")
        addSubview(close)
        update(.connecting)
    }

    required init?(coder: NSCoder) { nil }

    func makePanelContent() -> NSView {
        let frost = NSVisualEffectView(frame: bounds)
        frost.appearance = NSAppearance(named: .aqua)
        frost.blendingMode = .behindWindow
        frost.material = .popover
        frost.state = .active
        frost.maskImage = NSImage(size: bounds.size, flipped: false) { rect in
            NSColor.white.setFill()
            NSBezierPath(roundedRect: rect, xRadius: 17, yRadius: 17).fill()
            return true
        }
        #if LIQUID_GLASS_SDK
        if #available(macOS 26.0, *) {
            let glass = NSGlassEffectView(frame: bounds)
            glass.style = .clear
            glass.cornerRadius = 17
            glass.tintColor = NSColor.white.withAlphaComponent(0.16)
            glass.contentView = self
            frost.addSubview(glass)
            return frost
        }
        #endif
        frost.addSubview(self)
        return frost
    }

    override func draw(_ dirtyRect: NSRect) {
        let pill = NSBezierPath(roundedRect: bounds.insetBy(dx: 0.5, dy: 0.5), xRadius: 16.5, yRadius: 16.5)
        if NSWorkspace.shared.accessibilityDisplayShouldReduceTransparency {
            rgb(0xf0f4f8).setFill()
            pill.fill()
        } else {
            Palette.sheen?.draw(in: pill, angle: 90)
        }
        NSColor.white.withAlphaComponent(0.75).setStroke()
        pill.stroke()
        NSColor.white.withAlphaComponent(0.32).setFill()
        NSBezierPath(ovalIn: microphone.frame.insetBy(dx: 2, dy: 2)).fill()
        NSColor.white.withAlphaComponent(0.62).setFill()
        NSBezierPath(ovalIn: close.frame.insetBy(dx: 2, dy: 2)).fill()
    }

    func setHoverTracking(_ enabled: Bool) {
        guard enabled != (hoverArea != nil) else { return }
        if let hoverArea {
            removeTrackingArea(hoverArea)
            self.hoverArea = nil
        } else {
            let area = NSTrackingArea(
                rect: .zero,
                options: [.activeAlways, .inVisibleRect, .mouseEnteredAndExited, .enabledDuringMouseDrag],
                owner: self,
                userInfo: nil
            )
            addTrackingArea(area)
            hoverArea = area
        }
    }

    override func mouseEntered(with event: NSEvent) { onHoverChanged?() }
    override func mouseExited(with event: NSEvent) { onHoverChanged?() }

    func update(_ state: MonitorState) {
        let status = state.reading.status
        let text = state.muteNotice?.rawValue ?? status.rawValue
        if label.stringValue != text {
            label.stringValue = text
            label.textColor = state.muteNotice == nil ? Palette.accent(status) : Palette.error
        }
        if microphone.image == nil || microphone.muteControl != state.muteControl {
            microphone.muteControl = state.muteControl
            let symbol = state.muteControl.isMuted ? "mic.slash.fill" : "mic.fill"
            microphone.image = NSImage(systemSymbolName: symbol, accessibilityDescription: nil)?
                .withSymbolConfiguration(.init(pointSize: 15, weight: .medium))
            microphone.contentTintColor = state.muteControl.isMuted ? Palette.error : Palette.text
            microphone.setAccessibilityLabel(state.muteControl.hint)
        }
        let hint = state.muteNotice?.message ?? state.muteControl.hint
        let tip = state.otherInputActive ? "\(hint) · \(MonitorState.otherInputMessage)" : hint
        if microphone.toolTip != tip {
            microphone.toolTip = tip
            microphone.setAccessibilityHelp(tip)
        }
        let hideIndicator = !state.otherInputActive
        if indicator.isHidden != hideIndicator {
            indicator.isHidden = hideIndicator
            indicator.setAccessibilityElement(state.otherInputActive)
        }
        segments.reading = state.reading
    }

    override func hitTest(_ point: NSPoint) -> NSView? {
        guard let hit = super.hitTest(point) else { return nil }
        return hit === close || hit === microphone ? hit : self
    }

    override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }

    override func mouseDown(with event: NSEvent) {
        window?.performDrag(with: event)
    }

    @objc private func toggleMute() { onToggleMute?(microphone.muteControl) }
    @objc private func closeOverlay() { onClose?() }
}
