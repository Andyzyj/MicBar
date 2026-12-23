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
    static let background = rgb(0x171d26)
    static let outline = rgb(0x47515f)
    static let idle = rgb(0x39434f)
    static let muted = rgb(0xff747c)
    static let mint = rgb(0x53ebc0)
    static let amber = rgb(0xffc267)
    static let text = rgb(0xb8c4d3)
    static let active = (0..<Meter.segments).map { index in
        switch index {
        case 21: return rgb(0xff767b)
        case 19...20: return rgb(0xffc35c)
        case 16...18: return rgb(0xaff17a)
        default: return mint
        }
    }

    static func accent(_ status: MeterStatus) -> NSColor {
        switch status {
        case .active: return mint
        case .connecting: return text
        case .quiet, .weak: return amber
        case .muted, .missing, .denied, .unavailable: return muted
        }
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
                color = reading.status == .weak ? Palette.amber : Palette.active[index]
            } else {
                color = Palette.idle
            }
            color.setFill()
            let rect = NSRect(x: CGFloat(index * 6), y: 0, width: 4, height: 12)
            NSBezierPath(roundedRect: rect, xRadius: 1.5, yRadius: 1.5).fill()
        }
    }
}

final class OverlayView: NSView {
    static let size = NSSize(width: 248, height: 34)

    var onClose: (() -> Void)?
    var onHoverChanged: (() -> Void)?

    var isPointerOver: Bool {
        guard let window else { return false }
        return visibleRect.contains(convert(window.mouseLocationOutsideOfEventStream, from: nil))
    }

    private let microphone = NSImageView(frame: NSRect(x: 11, y: 8, width: 17, height: 18))
    private let label = NSTextField(labelWithString: "")
    private let segments = SegmentsView(frame: NSRect(x: 82, y: 11, width: 130, height: 12))
    private let close = NSButton(frame: NSRect(x: 221, y: 4, width: 24, height: 26))
    private var hoverArea: NSTrackingArea?

    init() {
        super.init(frame: NSRect(origin: .zero, size: Self.size))
        wantsLayer = true
        layer?.backgroundColor = Palette.background.cgColor
        layer?.borderColor = Palette.outline.cgColor
        layer?.borderWidth = 1
        layer?.cornerRadius = 16

        microphone.image = NSImage(systemSymbolName: "mic.fill", accessibilityDescription: nil)
        microphone.imageScaling = .scaleProportionallyDown
        addSubview(microphone)

        label.frame = NSRect(x: 30, y: 8, width: 51, height: 17)
        label.font = .systemFont(ofSize: 12, weight: .medium)
        addSubview(label)
        addSubview(segments)

        close.isBordered = false
        close.image = NSImage(systemSymbolName: "xmark", accessibilityDescription: "关闭音量条")?
            .withSymbolConfiguration(.init(pointSize: 9, weight: .semibold))
        close.contentTintColor = Palette.text
        close.target = self
        close.action = #selector(closeOverlay)
        close.toolTip = "关闭音量条并停止监测"
        close.setAccessibilityLabel("关闭音量条并停止监测")
        addSubview(close)
        update(Reading(status: .connecting))
    }

    required init?(coder: NSCoder) { nil }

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

    func update(_ reading: Reading) {
        if label.stringValue != reading.status.rawValue {
            let accent = Palette.accent(reading.status)
            label.stringValue = reading.status.rawValue
            label.textColor = accent
            microphone.contentTintColor = accent
        }
        segments.reading = reading
    }

    override func hitTest(_ point: NSPoint) -> NSView? {
        guard let hit = super.hitTest(point) else { return nil }
        return hit === close ? close : self
    }

    override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }

    override func mouseDown(with event: NSEvent) {
        window?.performDrag(with: event)
    }

    @objc private func closeOverlay() { onClose?() }
}
