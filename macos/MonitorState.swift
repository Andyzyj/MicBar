struct MonitorState: Equatable {
    static let connecting = MonitorState(reading: Reading(status: .connecting), deviceName: nil, otherInputActive: false)
    static let otherInputMessage = "其他应用正在使用麦克风"

    let reading: Reading
    let deviceName: String?
    let otherInputActive: Bool
    var muteControl: MuteControl = .unavailable
    var muteNotice: MuteNotice?

    var detail: String {
        let status = reading.status.rawValue
        var input = deviceName.map { "\($0) · \(status)" } ?? status
        if let muteNotice { input += " · \(muteNotice.message)" }
        return otherInputActive ? "\(input) · \(Self.otherInputMessage)" : input
    }
}

func hasOtherInput(
    among processes: some Sequence<UInt32>,
    excluding ownPID: Int32,
    runningInput: (UInt32) -> UInt32?,
    processID: (UInt32) -> UInt32?
) -> Bool {
    processes.contains { object in
        guard runningInput(object) == 1, let rawPID = processID(object),
              let pid = Int32(exactly: rawPID) else { return false }
        return pid > 0 && pid != ownPID
    }
}
