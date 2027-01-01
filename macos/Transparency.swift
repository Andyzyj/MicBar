enum TransparencyMode: String, CaseIterable {
    case automatic = "auto"
    case opaque = "0"
    case quarter = "25"
    case half = "50"
    case threeQuarters = "75"

    init(savedValue: Any?) {
        self = (savedValue as? String).flatMap(Self.init(rawValue:)) ?? .opaque
    }

    var fixedOpacity: Double? { Double(rawValue).map { 1 - $0 / 100 } }
}

struct OverlayTransparency {
    private(set) var mode: TransparencyMode
    private(set) var quietDeadline: ContinuousClock.Instant?
    private var isIdle = false

    init(mode: TransparencyMode) {
        self.mode = mode
    }

    mutating func setMode(
        _ mode: TransparencyMode, at now: @autoclosure () -> ContinuousClock.Instant = ContinuousClock().now
    ) {
        update(mode: mode, isIdle: isIdle, at: now)
    }

    mutating func setInput(
        _ state: MonitorState, at now: @autoclosure () -> ContinuousClock.Instant = ContinuousClock().now
    ) {
        let idle = state.reading.status == .quiet && !state.otherInputActive && state.muteNotice == nil
        update(mode: mode, isIdle: idle, at: now)
    }

    private mutating func update(mode: TransparencyMode, isIdle: Bool, at now: () -> ContinuousClock.Instant) {
        guard mode != self.mode || isIdle != self.isIdle else { return }
        self.mode = mode
        self.isIdle = isIdle
        quietDeadline = mode == .automatic && isIdle ? now() + .seconds(3) : nil
    }

    func opacity(
        at now: @autoclosure () -> ContinuousClock.Instant = ContinuousClock().now,
        hovering: @autoclosure () -> Bool = false
    ) -> Double {
        if let fixedOpacity = mode.fixedOpacity { return fixedOpacity }
        guard let quietDeadline, now() >= quietDeadline, !hovering() else { return 1 }
        return 0.35
    }
}
