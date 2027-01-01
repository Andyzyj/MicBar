import Accelerate
import AudioToolbox
import AVFoundation
import CoreAudio
import Foundation

private enum InputRoute: Equatable {
    case device(AudioDeviceID)
    case missing
    case unavailable

    static var current: Self {
        guard let id = audioUInt32(AudioObjectID(kAudioObjectSystemObject), kAudioHardwarePropertyDefaultInputDevice) else {
            return .unavailable
        }
        return id == kAudioObjectUnknown ? .missing : .device(id)
    }
}

private func audioUInt32(
    _ id: AudioObjectID,
    _ selector: AudioObjectPropertySelector,
    scope: AudioObjectPropertyScope = kAudioObjectPropertyScopeGlobal
) -> UInt32? {
    var address = AudioObjectPropertyAddress(
        mSelector: selector, mScope: scope, mElement: kAudioObjectPropertyElementMain
    )
    var result: UInt32 = 0
    var size = UInt32(MemoryLayout.size(ofValue: result))
    guard AudioObjectGetPropertyData(id, &address, 0, nil, &size, &result) == noErr,
          size == MemoryLayout<UInt32>.size else { return nil }
    return result
}

private var inputMuteAddress: AudioObjectPropertyAddress {
    AudioObjectPropertyAddress(
        mSelector: kAudioDevicePropertyMute,
        mScope: kAudioDevicePropertyScopeInput,
        mElement: kAudioObjectPropertyElementMain
    )
}

private func muteControl(for device: AudioDeviceID) -> MuteControl {
    var address = inputMuteAddress
    guard AudioObjectHasProperty(device, &address) else { return .unsupported(muted: false) }
    guard let value = audioUInt32(device, address.mSelector, scope: address.mScope) else { return .unavailable }
    var writable: DarwinBoolean = false
    guard AudioObjectIsPropertySettable(device, &address, &writable) == noErr, writable.boolValue else {
        return .unsupported(muted: value != 0)
    }
    return .writable(device: device, muted: value != 0)
}

private func setDeviceMute(_ device: AudioDeviceID, _ muted: Bool) -> Bool {
    var address = inputMuteAddress
    var value: UInt32 = muted ? 1 : 0
    let size = UInt32(MemoryLayout.size(ofValue: value))
    guard InputRoute.current == .device(device) else { return false }
    return AudioObjectSetPropertyData(device, &address, 0, nil, size, &value) == noErr
}

private func otherInputActive() -> Bool {
    #if LEGACY_COREAUDIO_SDK
    return false
    #else
    guard #available(macOS 14.2, *) else { return false }
    let system = AudioObjectID(kAudioObjectSystemObject)
    var address = AudioObjectPropertyAddress(
        mSelector: kAudioHardwarePropertyProcessObjectList,
        mScope: kAudioObjectPropertyScopeGlobal,
        mElement: kAudioObjectPropertyElementMain
    )
    let stride = UInt32(MemoryLayout<AudioObjectID>.stride)
    var size: UInt32 = 0
    guard AudioObjectHasProperty(system, &address),
          AudioObjectGetPropertyDataSize(system, &address, 0, nil, &size) == noErr,
          size > 0, size.isMultiple(of: stride) else { return false }

    var objects = [AudioObjectID](repeating: 0, count: Int(size / stride))
    guard AudioObjectGetPropertyData(system, &address, 0, nil, &size, &objects) == noErr,
          size.isMultiple(of: stride), size / stride <= objects.count else { return false }
    return hasOtherInput(
        among: objects.prefix(Int(size / stride)),
        excluding: ProcessInfo.processInfo.processIdentifier,
        runningInput: { audioUInt32($0, kAudioProcessPropertyIsRunningInput) },
        processID: { audioUInt32($0, kAudioProcessPropertyPID) }
    )
    #endif
}

private func audioString(_ id: AudioDeviceID, _ selector: AudioObjectPropertySelector) -> CFString? {
    var address = AudioObjectPropertyAddress(
        mSelector: selector, mScope: kAudioObjectPropertyScopeGlobal, mElement: kAudioObjectPropertyElementMain
    )
    var result: Unmanaged<CFString>?
    var size = UInt32(MemoryLayout.size(ofValue: result))
    guard AudioObjectGetPropertyData(id, &address, 0, nil, &size, &result) == noErr else { return nil }
    return result?.takeRetainedValue()
}

private func inputFormat(_ id: AudioDeviceID) -> AudioStreamBasicDescription? {
    var address = AudioObjectPropertyAddress(
        mSelector: kAudioDevicePropertyNominalSampleRate,
        mScope: kAudioObjectPropertyScopeGlobal,
        mElement: kAudioObjectPropertyElementMain
    )
    var rate: Float64 = 0
    var size = UInt32(MemoryLayout.size(ofValue: rate))
    guard AudioObjectGetPropertyData(id, &address, 0, nil, &size, &rate) == noErr,
          rate.isFinite, (1...1_000_000).contains(rate) else { return nil }

    address.mSelector = kAudioDevicePropertyStreamConfiguration
    address.mScope = kAudioDevicePropertyScopeInput
    guard AudioObjectGetPropertyDataSize(id, &address, 0, nil, &size) == noErr,
          size >= UInt32(MemoryLayout<AudioBufferList>.size) else { return nil }

    let storage = UnsafeMutableRawPointer.allocate(
        byteCount: Int(size), alignment: MemoryLayout<AudioBufferList>.alignment
    )
    defer { storage.deallocate() }

    guard AudioObjectGetPropertyData(id, &address, 0, nil, &size, storage) == noErr else { return nil }
    let buffers = UnsafeMutableAudioBufferListPointer(storage.assumingMemoryBound(to: AudioBufferList.self))
    let channels = buffers.reduce(0) { $0 + Int($1.mNumberChannels) }
    guard (1...256).contains(channels) else { return nil }

    let bytesPerFrame = UInt32(channels * MemoryLayout<Float>.size)
    return AudioStreamBasicDescription(
        mSampleRate: rate,
        mFormatID: kAudioFormatLinearPCM,
        mFormatFlags: kAudioFormatFlagsNativeFloatPacked,
        mBytesPerPacket: bytesPerFrame,
        mFramesPerPacket: 1,
        mBytesPerFrame: bytesPerFrame,
        mChannelsPerFrame: UInt32(channels),
        mBitsPerChannel: UInt32(MemoryLayout<Float>.size * 8),
        mReserved: 0
    )
}

private final class AudioCapture {
    struct Samples {
        var peak: Float = 0
        var receivedAt: TimeInterval?
        var enqueueFailed = false
    }

    private static let callbacks = DispatchQueue(label: "MicBar.AudioBuffers", qos: .userInitiated)
    private let lock = NSLock()
    private var samples = Samples()
    private var queue: AudioQueueRef?

    init?(device: AudioDeviceID) {
        guard let uid = audioString(device, kAudioDevicePropertyDeviceUID),
              var format = inputFormat(device) else { return nil }

        var reference: AudioQueueRef?
        let created = AudioQueueNewInputWithDispatchQueue(&reference, &format, 0, Self.callbacks) {
            [weak self] queue, buffer, _, _, _ in
            self?.receive(queue, buffer: buffer)
        }
        guard created == noErr, let reference else { return nil }

        var started = false
        defer { if !started { AudioQueueDispose(reference, true) } }

        var deviceUID = Unmanaged.passUnretained(uid)
        let uidSize = UInt32(MemoryLayout.size(ofValue: deviceUID))
        let configured = withExtendedLifetime(uid) {
            AudioQueueSetProperty(reference, kAudioQueueProperty_CurrentDevice, &deviceUID, uidSize)
        }
        guard configured == noErr else { return nil }

        let bytes = max(1, UInt32(format.mSampleRate / 32)) * format.mBytesPerFrame
        for _ in 0..<3 {
            var buffer: AudioQueueBufferRef?
            guard AudioQueueAllocateBuffer(reference, bytes, &buffer) == noErr,
                  let buffer, AudioQueueEnqueueBuffer(reference, buffer, 0, nil) == noErr else { return nil }
        }

        guard AudioQueueStart(reference, nil) == noErr else { return nil }
        started = true
        queue = reference
    }

    func stop() {
        guard let queue else { return }
        self.queue = nil
        AudioQueueDispose(queue, true)
    }

    func drainSamples() -> Samples {
        lock.lock()
        defer { lock.unlock() }
        let result = samples
        samples.peak = 0
        return result
    }

    private func receive(_ queue: AudioQueueRef, buffer: AudioQueueBufferRef) {
        let data = buffer.pointee
        let count = Int(data.mAudioDataByteSize) / MemoryLayout<Float>.size
        var peak: Float = 0
        if count > 0 {
            let pcm = data.mAudioData.assumingMemoryBound(to: Float.self)
            vDSP_maxmgv(pcm, 1, &peak, vDSP_Length(count))
        }
        let enqueued = AudioQueueEnqueueBuffer(queue, buffer, 0, nil) == noErr

        lock.lock()
        if count > 0 {
            samples.receivedAt = ProcessInfo.processInfo.systemUptime
            if peak.isFinite { samples.peak = max(samples.peak, peak) }
        }
        samples.enqueueFailed = samples.enqueueFailed || !enqueued
        lock.unlock()
    }
}

final class MicrophoneMonitor {
    typealias Update = (MonitorState) -> Void

    private let worker = DispatchQueue(label: "MicBar.Monitor", qos: .userInitiated)
    private var timer: DispatchSourceTimer?
    private var onUpdate: Update?
    private var lastState: MonitorState?
    private var route: InputRoute?
    private var deviceName: String?
    private var capture: AudioCapture?
    private var captureStartedAt = 0.0
    private var mute = InputMute()
    private var muteListener: (device: AudioDeviceID, block: AudioObjectPropertyListenerBlock)?
    private var permission: AVAuthorizationStatus = .notDetermined
    private var nextProbe = 0.0
    private var nextRetry = 0.0
    private var meter = Meter()

    func start(onUpdate: @escaping Update) {
        worker.async {
            self.reset()
            self.onUpdate = onUpdate
            let timer = DispatchSource.makeTimerSource(queue: self.worker)
            timer.setEventHandler { [weak self] in self?.poll() }
            self.timer = timer
            timer.schedule(deadline: .now())
            timer.resume()
        }
    }

    func stop(wait: Bool = false) {
        if wait {
            worker.sync { reset() }
        } else {
            worker.async { self.reset() }
        }
    }

    func toggleMute(matching displayed: MuteControl) {
        worker.async {
            guard self.timer != nil else { return }
            let now = ProcessInfo.processInfo.systemUptime
            self.refreshRoute(at: now)
            self.mute.toggle(matching: displayed, at: now, write: setDeviceMute)
            self.nextProbe = 0
            self.poll()
        }
    }

    private func listenForMute(on device: AudioDeviceID?) {
        var address = inputMuteAddress
        if let muteListener {
            AudioObjectRemovePropertyListenerBlock(muteListener.device, &address, worker, muteListener.block)
            self.muteListener = nil
        }
        guard let device, AudioObjectHasProperty(device, &address) else { return }
        let block: AudioObjectPropertyListenerBlock = { [weak self] _, _ in
            guard let self, self.muteListener?.device == device else { return }
            self.nextProbe = 0
            self.poll()
        }
        if AudioObjectAddPropertyListenerBlock(device, &address, worker, block) == noErr {
            muteListener = (device, block)
        }
    }

    private func reset() {
        timer?.cancel()
        timer = nil
        onUpdate = nil
        lastState = nil
        route = nil
        deviceName = nil
        permission = .notDetermined
        listenForMute(on: nil)
        mute = InputMute()
        nextProbe = 0
        nextRetry = 0
        closeCapture()
    }

    private func closeCapture() {
        capture?.stop()
        capture = nil
        meter = Meter()
    }

    private func poll() {
        guard let timer else { return }
        let now = ProcessInfo.processInfo.systemUptime
        let hasOtherInput: Bool
        if now >= nextProbe {
            nextProbe = now + 0.5
            refreshRoute(at: now)
            hasOtherInput = otherInputActive()
        } else {
            hasOtherInput = lastState?.otherInputActive ?? false
        }
        let reading = currentReading(at: now)

        let delay: Int
        switch reading.status {
        case .active, .weak: delay = 32
        case .connecting: delay = capture == nil ? 250 : 32
        case .quiet: delay = 90
        case .muted, .missing, .denied, .unavailable: delay = 250
        }
        timer.schedule(deadline: .now() + .milliseconds(delay), leeway: .milliseconds(delay / 8))

        let state = MonitorState(
            reading: reading, deviceName: deviceName, otherInputActive: hasOtherInput,
            muteControl: mute.control, muteNotice: mute.notice
        )
        guard state != lastState, let onUpdate else { return }
        lastState = state
        DispatchQueue.main.async { onUpdate(state) }
    }

    private func refreshRoute(at now: TimeInterval) {
        permission = AVCaptureDevice.authorizationStatus(for: .audio)
        let nextRoute = InputRoute.current
        if nextRoute != route {
            closeCapture()
            route = nextRoute
            deviceName = nil
            nextRetry = 0
            if case .device(let id) = nextRoute {
                listenForMute(on: id)
            } else {
                listenForMute(on: nil)
            }
        }
        guard case .device(let id) = route else {
            mute.observe(.unavailable, at: now)
            return
        }
        mute.observe(muteControl(for: id), at: now)
        guard permission == .authorized else {
            if capture != nil { closeCapture() }
            deviceName = nil
            return
        }
        if deviceName == nil, let name = audioString(id, kAudioObjectPropertyName) {
            deviceName = name as String
        }
    }

    private func currentReading(at now: TimeInterval) -> Reading {
        switch permission {
        case .notDetermined: return Reading(status: .connecting)
        case .authorized: break
        default: return Reading(status: .denied)
        }

        guard case .device(let id) = route else {
            return Reading(status: route == .missing ? .missing : .unavailable)
        }
        if mute.control.isMuted {
            if capture != nil { closeCapture() }
            nextRetry = 0
            return Reading(status: .muted)
        }

        if capture == nil, now >= nextRetry {
            capture = AudioCapture(device: id)
            captureStartedAt = ProcessInfo.processInfo.systemUptime
            nextRetry = captureStartedAt + 1
        }
        guard let capture else { return Reading(status: .unavailable) }

        let samples = capture.drainSamples()
        if samples.enqueueFailed || now - (samples.receivedAt ?? captureStartedAt) > 1.25 {
            closeCapture()
            nextRetry = now + 1
            return Reading(status: .unavailable)
        }
        guard samples.receivedAt != nil else { return Reading(status: .connecting) }
        return meter.update(peak: samples.peak, at: now)
    }
}
