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

        testFixedTransparency()
        testAutomaticTransparency()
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
            transparency.setStatus(.quiet, at: now)
            precondition(transparency.opacity(at: now + .seconds(3)) == expectedOpacity)
            transparency.setStatus(.active, at: now + .seconds(4))
            precondition(transparency.opacity(at: now + .seconds(4), hovering: true) == expectedOpacity)
        }
    }

    private static func testAutomaticTransparency() {
        let now = ContinuousClock().now
        var transparency = OverlayTransparency(mode: .opaque)
        transparency.setStatus(.quiet, at: now)
        let selectedAt = now + .seconds(4)
        transparency.setMode(.automatic, at: selectedAt)
        transparency.setMode(.automatic, at: selectedAt + .seconds(1))
        transparency.setStatus(.quiet, at: selectedAt + .seconds(2))
        precondition(transparency.opacity(at: selectedAt + .milliseconds(2999)) == 1)
        precondition(transparency.opacity(at: selectedAt + .seconds(3), hovering: true) == 1)
        precondition(transparency.opacity(at: selectedAt + .seconds(3)) == 0.35)

        for status in [MeterStatus.weak, .active, .connecting, .muted, .missing, .denied, .unavailable] {
            var interrupted = transparency
            let interruptedAt = selectedAt + .seconds(4)
            interrupted.setStatus(status, at: interruptedAt)
            precondition(interrupted.opacity(at: interruptedAt) == 1)
            let quietAgainAt = interruptedAt + .seconds(1)
            interrupted.setStatus(.quiet, at: quietAgainAt)
            precondition(interrupted.opacity(at: quietAgainAt + .milliseconds(2999)) == 1)
            precondition(interrupted.opacity(at: quietAgainAt + .seconds(3)) == 0.35)
        }

        transparency.setMode(.half, at: selectedAt + .seconds(4))
        precondition(transparency.opacity(at: selectedAt + .seconds(4)) == 0.5)
    }
}
