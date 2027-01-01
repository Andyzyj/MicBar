@main
enum MeterTests {
    static func main() {
        var meter = Meter()
        precondition(meter.update(peak: 0, at: 1) == Reading(status: .quiet))
        precondition(meter.update(peak: 0.0005, at: 1.1) == Reading(status: .quiet))

        let weak = meter.update(peak: 0.003, at: 1.2)
        precondition(weak.status == .weak && (1..<Meter.segments).contains(weak.bars))

        precondition(meter.update(peak: 1.2, at: 2) == Reading(status: .active, bars: Meter.segments))
        let decaying = meter.update(peak: 0, at: 2.1)
        precondition(decaying.status == .active && (1..<Meter.segments).contains(decaying.bars))
        precondition(meter.update(peak: 0, at: 2.45).status == .weak)
        precondition(meter.update(peak: 0, at: 2.7) == Reading(status: .quiet))
        precondition(meter.update(peak: .nan, at: 3) == Reading(status: .quiet))

        let speaking = meter.update(peak: 0.1, at: 4)
        precondition(speaking.status == .active && speaking.bars > weak.bars)
        meter = Meter()
        precondition(meter.update(peak: 0, at: 4.01) == Reading(status: .quiet))

        testOtherInput()
        testMute()
        testMuteFailures()
        testFixedTransparency()
        testAutomaticTransparency()
    }

    private static func input(_ status: MeterStatus, otherInputActive: Bool = false) -> MonitorState {
        MonitorState(reading: Reading(status: status), deviceName: "内建麦克风", otherInputActive: otherInputActive)
    }

    private static func testOtherInput() {
        let pids: [UInt32: UInt32] = [1: 123, 2: 456, 3: 789, 4: 0, 5: .max]
        var running: [UInt32: UInt32] = [1: 1, 2: 0, 4: 1, 5: 1, 6: 1]
        func detected() -> Bool {
            hasOtherInput(
                among: UInt32(1)...6, excluding: 123,
                runningInput: { running[$0] }, processID: { pids[$0] }
            )
        }
        precondition(!detected())
        running[2] = 1
        precondition(detected())
        running[3] = 1
        running[2] = 0
        precondition(detected())
        running[3] = nil
        precondition(!detected())

        let quiet = input(.quiet)
        let shared = input(.quiet, otherInputActive: true)
        precondition(quiet != shared && quiet.reading == shared.reading)
        precondition(quiet.detail == "内建麦克风 · 无输入")
        precondition(shared.detail == "内建麦克风 · 无输入 · 其他应用正在使用麦克风")
        let denied = MonitorState(reading: Reading(status: .denied), deviceName: nil, otherInputActive: true)
        precondition(denied.detail == "无权限 · 其他应用正在使用麦克风")
        precondition(!MonitorState.connecting.otherInputActive)
    }

    private static func testMute() {
        let live = MuteControl.writable(device: 7, muted: false)
        let muted = MuteControl.writable(device: 7, muted: true)
        var mute = InputMute()
        var writes: [MuteControl] = []
        func write(_ id: UInt32, _ value: Bool) -> Bool {
            writes.append(.writable(device: id, muted: value))
            return true
        }

        mute.observe(live, at: 0)
        mute.toggle(matching: live, at: 0, write: write)
        mute.observe(live, at: 0.1)
        mute.toggle(matching: live, at: 0.2, write: write)
        precondition(writes == [muted])
        precondition(mute.notice == .changing && !mute.control.isMuted)
        mute.observe(muted, at: 0.3)
        precondition(mute.notice == nil && mute.control.isMuted)
        precondition(mute.control.hint.contains("取消"))
        mute.toggle(matching: muted, at: 0.4, write: write)
        mute.observe(live, at: 0.5)
        precondition(writes == [muted, live])
        precondition(mute.notice == nil && !mute.control.isMuted)

        mute.observe(muted, at: 1)
        mute.toggle(matching: live, at: 1, write: write)
        precondition(mute.notice == .changed && mute.control.isMuted)
        mute.observe(.writable(device: 8, muted: true), at: 2)
        mute.toggle(matching: muted, at: 2, write: write)
        precondition(mute.notice == .changed && writes == [muted, live])
    }

    private static func testMuteFailures() {
        var mute = InputMute()
        for control in [MuteControl.unavailable, .unsupported(muted: false), .unsupported(muted: true)] {
            mute.observe(control, at: 0)
            mute.toggle(matching: control, at: 0) { _, _ in preconditionFailure() }
            precondition(mute.notice == (control == .unavailable ? .unavailable : .unsupported))
            precondition(mute.control == control)
        }
        let live = MuteControl.writable(device: 7, muted: false)
        mute.observe(live, at: 1)
        mute.toggle(matching: live, at: 1) { _, _ in false }
        precondition(mute.notice == .failed && !mute.control.isMuted)
        mute.toggle(matching: live, at: 2) { _, _ in true }
        mute.observe(live, at: 3)
        precondition(mute.notice == .unconfirmed && !mute.control.isMuted)
        mute.observe(live, at: 5)
        precondition(mute.notice == nil)
    }

    private static func testFixedTransparency() {
        precondition(TransparencyMode(savedValue: nil) == .opaque)
        precondition(TransparencyMode(savedValue: "invalid") == .opaque)
        precondition(TransparencyMode(savedValue: 50) == .opaque)
        precondition(TransparencyMode(savedValue: "auto") == .automatic)

        let now = ContinuousClock().now
        let settings: [(String, Double)] = [("0", 1), ("25", 0.75), ("50", 0.5), ("75", 0.25)]
        for (savedValue, expectedOpacity) in settings {
            let mode = TransparencyMode(savedValue: savedValue)
            precondition(mode.rawValue == savedValue)
            var transparency = OverlayTransparency(mode: mode)
            transparency.setInput(input(.quiet), at: now)
            precondition(transparency.opacity(at: now + .seconds(3)) == expectedOpacity)
            transparency.setInput(input(.quiet, otherInputActive: true), at: now + .seconds(3))
            precondition(transparency.opacity(at: now + .seconds(3)) == expectedOpacity)
            transparency.setInput(input(.active), at: now + .seconds(4))
            precondition(transparency.opacity(at: now + .seconds(4), hovering: true) == expectedOpacity)
        }
    }

    private static func testAutomaticTransparency() {
        let now = ContinuousClock().now
        var transparency = OverlayTransparency(mode: .opaque)
        transparency.setInput(input(.quiet), at: now)
        let selectedAt = now + .seconds(4)
        transparency.setMode(.automatic, at: selectedAt)
        transparency.setMode(.automatic, at: selectedAt + .seconds(1))
        transparency.setInput(input(.quiet), at: selectedAt + .seconds(2))
        precondition(transparency.opacity(at: selectedAt + .milliseconds(2999)) == 1)
        precondition(transparency.opacity(at: selectedAt + .seconds(3), hovering: true) == 1)
        precondition(transparency.opacity(at: selectedAt + .seconds(3)) == 0.35)

        var muteFailure = input(.quiet)
        muteFailure.muteNotice = .failed
        for state in [
            input(.weak), input(.active), MonitorState.connecting, input(.muted), input(.missing),
            input(.denied), input(.unavailable), input(.quiet, otherInputActive: true), muteFailure
        ] {
            var interrupted = transparency
            let interruptedAt = selectedAt + .seconds(4)
            interrupted.setInput(state, at: interruptedAt)
            precondition(interrupted.opacity(at: interruptedAt) == 1)
            precondition(interrupted.opacity(at: interruptedAt + .seconds(3)) == 1)
            let quietAgainAt = interruptedAt + .seconds(4)
            interrupted.setInput(input(.quiet), at: quietAgainAt)
            precondition(interrupted.opacity(at: quietAgainAt + .milliseconds(2999)) == 1)
            precondition(interrupted.opacity(at: quietAgainAt + .seconds(3)) == 0.35)
        }

        transparency.setMode(.half, at: selectedAt + .seconds(4))
        precondition(transparency.opacity(at: selectedAt + .seconds(4)) == 0.5)
    }
}
