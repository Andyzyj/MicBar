import Foundation

enum MeterStatus: String {
    case connecting = "连接中"
    case quiet = "无输入"
    case weak = "音量低"
    case active = "有输入"
    case muted = "已静音"
    case missing = "未连接"
    case denied = "无权限"
    case unavailable = "不可用"
}

struct Reading: Equatable {
    let status: MeterStatus
    var bars = 0
}

struct Meter {
    static let segments = 22

    private var previousLevel = 0.0
    private var lastUpdate: TimeInterval?
    private var activeUntil = 0.0
    private var visibleUntil = 0.0

    mutating func update(peak: Float, at time: TimeInterval) -> Reading {
        let amplitude = peak.isFinite ? min(1, max(0, Double(peak))) : 0
        let decibels = amplitude > 0.001 ? 20 * log10(amplitude) : -60
        let target = (decibels + 60) * Double(Self.segments) / 60
        let elapsed = max(0, time - (lastUpdate ?? time))
        previousLevel = max(target, previousLevel - elapsed / 0.026)
        lastUpdate = time

        if decibels >= -42 { activeUntil = time + 0.42 }
        if decibels > -60 { visibleUntil = time + 0.23 }

        let bars = max(Int(previousLevel.rounded(.up)), time < visibleUntil ? 1 : 0)
        guard bars > 0 else {
            activeUntil = 0
            return Reading(status: .quiet)
        }
        return Reading(status: time < activeUntil ? .active : .weak, bars: bars)
    }
}
