enum MuteControl: Equatable {
    case unavailable
    case unsupported(muted: Bool)
    case writable(device: UInt32, muted: Bool)

    var isMuted: Bool {
        switch self {
        case .unavailable: return false
        case .unsupported(let muted), .writable(_, let muted): return muted
        }
    }

    var hint: String {
        switch self {
        case .unavailable: return MuteNotice.unavailable.message
        case .unsupported: return MuteNotice.unsupported.message
        case .writable: return isMuted ? "取消默认麦克风的系统静音" : "将默认麦克风设为系统静音"
        }
    }
}

enum MuteNotice: String {
    case changing = "切换中"
    case unsupported = "不支持"
    case unavailable = "不可用"
    case changed = "请重试"
    case failed = "未更改"
    case unconfirmed = "未确认"

    var message: String {
        switch self {
        case .changing: return "正在切换默认麦克风的系统静音"
        case .unsupported: return "此麦克风不支持通过系统切换静音"
        case .unavailable: return "无法读取默认麦克风的静音状态"
        case .changed: return "默认麦克风或静音状态已变化，请重试"
        case .failed: return "未能更改默认麦克风的系统静音"
        case .unconfirmed: return "未能确认静音是否生效，请检查系统设置"
        }
    }
}

struct InputMute {
    private(set) var control: MuteControl = .unavailable
    private(set) var notice: MuteNotice?
    private var deadline = 0.0

    mutating func observe(_ current: MuteControl, at now: Double) {
        defer { control = current }
        if notice == .changing {
            if case .writable(let id, let muted) = control, current == .writable(device: id, muted: !muted) {
                notice = nil
            } else if current != control || now >= deadline {
                show(.unconfirmed, at: now)
            }
        } else if current != control || now >= deadline {
            notice = nil
        }
    }

    mutating func toggle(
        matching displayed: MuteControl, at now: Double, write: (UInt32, Bool) -> Bool
    ) {
        guard notice != .changing else { return }
        guard displayed == control else { return show(.changed, at: now) }
        switch control {
        case .unavailable: show(.unavailable, at: now)
        case .unsupported: show(.unsupported, at: now)
        case .writable(let id, let muted):
            show(write(id, !muted) ? .changing : .failed, at: now)
        }
    }

    private mutating func show(_ notice: MuteNotice, at now: Double) {
        self.notice = notice
        deadline = now + (notice == .changing ? 1 : 2)
    }
}
