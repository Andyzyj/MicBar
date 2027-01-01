import AppKit

@main
private enum OverlayTests {
    @MainActor static func main() {
        NSApplication.shared.setActivationPolicy(.accessory)
        let overlay = OverlayView()
        let content = overlay.makePanelContent()
        let panel = NSPanel(
            contentRect: content.bounds, styleMask: [.borderless, .nonactivatingPanel],
            backing: .buffered, defer: false
        )
        panel.contentView = content
        content.layoutSubtreeIfNeeded()

        let live = MuteControl.writable(device: 7, muted: false)
        let muted = MuteControl.writable(device: 7, muted: true)
        var clicks: [MuteControl] = []
        var closed = false
        overlay.onToggleMute = { clicks.append($0) }
        overlay.onClose = { closed = true }
        var state = MonitorState(reading: Reading(status: .quiet), deviceName: nil, otherInputActive: false, muteControl: live)
        overlay.update(state)
        guard let mic = content.hitTest(NSPoint(x: 19, y: 17)) as? NSButton,
              let close = content.hitTest(NSPoint(x: 231, y: 17)) as? NSButton else { preconditionFailure() }
        precondition(content.hitTest(NSPoint(x: 95, y: 17)) === overlay)
        precondition(mic.accessibilityLabel() == live.hint && mic.toolTip == live.hint)

        func mouse(_ type: NSEvent.EventType, x: CGFloat) -> NSEvent {
            guard let event = NSEvent.mouseEvent(
                with: type, location: NSPoint(x: x, y: 17), modifierFlags: [],
                timestamp: 0, windowNumber: panel.windowNumber, context: nil,
                eventNumber: 0, clickCount: 1, pressure: 0
            ) else { preconditionFailure() }
            return event
        }

        mic.mouseDown(with: mouse(.leftMouseDown, x: 19))
        mic.mouseUp(with: mouse(.leftMouseUp, x: 25))
        precondition(clicks.isEmpty)
        mic.mouseDown(with: mouse(.leftMouseDown, x: 19))
        mic.mouseUp(with: mouse(.leftMouseUp, x: 19))
        precondition(clicks == [live] && !closed)
        state = MonitorState(reading: Reading(status: .muted), deviceName: nil, otherInputActive: true, muteControl: muted)
        overlay.update(state)
        precondition(mic.accessibilityLabel() == muted.hint)
        precondition(mic.toolTip?.contains("其他应用正在使用麦克风") == true)
        mic.performClick(nil)
        close.performClick(nil)
        precondition(clicks == [live, muted] && closed)
    }
}
