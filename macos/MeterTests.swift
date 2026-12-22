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
    }
}
