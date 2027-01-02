import Foundation
import AVFoundation
import Combine

/// 使用 AVAudioEngine + AVAudioSourceNode 播放核心 NetAudioReceiver 解码出的
/// 48 kHz 交错立体声 float32 帧，支持后台播放、静音与音量调节、中断恢复。
final class NetworkAudioPlayer: ObservableObject {
    private let bridge = TEFDeckCoreBridge.shared()
    private let engine = AVAudioEngine()
    private var sourceNode: AVAudioSourceNode?
    private let scratchFrames = 8192
    private let scratch: UnsafeMutablePointer<Float>
    private var observers: [NSObjectProtocol] = []
    private var volume: Float = 0.8
    private var muted = false
    private var desiredRunning = false

    @Published private(set) var engineRunning = false
    @Published private(set) var interrupted = false
    @Published private(set) var lastError: String?

    init() {
        scratch = UnsafeMutablePointer<Float>.allocate(capacity: scratchFrames * 2)
        scratch.initialize(repeating: 0, count: scratchFrames * 2)
        registerObservers()
    }

    deinit {
        observers.forEach { NotificationCenter.default.removeObserver($0) }
        engine.stop()
        scratch.deallocate()
    }

    func start() -> Bool {
        desiredRunning = true
        guard configureSession() else {
            lastError = LocalizationManager.shared.t("audio_session_failed")
            engineRunning = false
            return false
        }
        if sourceNode == nil {
            setupEngine()
        }
        if !engine.isRunning {
            engine.prepare()
            do {
                try engine.start()
            } catch {
                lastError = String(format: LocalizationManager.shared.t("audio_engine_failed_fmt"), error.localizedDescription)
                engineRunning = false
                return false
            }
        }
        engineRunning = engine.isRunning
        lastError = nil
        applyVolume()
        return engineRunning
    }

    func stop() {
        desiredRunning = false
        interrupted = false
        engine.stop()
        engineRunning = false
        try? AVAudioSession.sharedInstance().setActive(false, options: .notifyOthersOnDeactivation)
    }

    func setVolume(_ value: Double) {
        volume = Float(min(max(value, 0), 1))
        applyVolume()
    }

    func setMuted(_ value: Bool) {
        muted = value
        applyVolume()
    }

    private func applyVolume() {
        engine.mainMixerNode.outputVolume = muted ? 0 : volume
    }

    private func configureSession() -> Bool {
        let session = AVAudioSession.sharedInstance()
        do {
            try session.setCategory(.playback, mode: .default, options: [])
            try session.setActive(true)
            return true
        } catch {
            lastError = String(format: LocalizationManager.shared.t("audio_session_config_failed"), error.localizedDescription)
            return false
        }
    }

    private func setupEngine() {
        guard let format = AVAudioFormat(commonFormat: .pcmFormatFloat32,
                                         sampleRate: 48000,
                                         channels: 2,
                                         interleaved: false) else {
            lastError = LocalizationManager.shared.t("audio_format_failed")
            return
        }
        let bridgeRef = bridge
        let scratchRef = scratch
        let maxFrames = scratchFrames
        let node = AVAudioSourceNode(format: format) { isSilence, _, frameCount, audioBufferList -> OSStatus in
            let abl = UnsafeMutableAudioBufferListPointer(audioBufferList)
            let total = Int(frameCount)
            let request = min(total, maxFrames)
            let got = bridgeRef.readNetAudioFrames(scratchRef, maxFrames: request)

            if abl.count >= 2 {
                let left = abl[0].mData?.assumingMemoryBound(to: Float.self)
                let right = abl[1].mData?.assumingMemoryBound(to: Float.self)
                for i in 0..<total {
                    if i < got {
                        left?[i] = scratchRef[i * 2]
                        right?[i] = scratchRef[i * 2 + 1]
                    } else {
                        left?[i] = 0
                        right?[i] = 0
                    }
                }
            } else if abl.count == 1 {
                let buffer = abl[0].mData?.assumingMemoryBound(to: Float.self)
                if abl[0].mNumberChannels >= 2 {
                    for i in 0..<total {
                        if i < got {
                            buffer?[i * 2] = scratchRef[i * 2]
                            buffer?[i * 2 + 1] = scratchRef[i * 2 + 1]
                        } else {
                            buffer?[i * 2] = 0
                            buffer?[i * 2 + 1] = 0
                        }
                    }
                } else {
                    for i in 0..<total {
                        buffer?[i] = i < got ? 0.5 * (scratchRef[i * 2] + scratchRef[i * 2 + 1]) : 0
                    }
                }
            }
            isSilence.pointee = ObjCBool(got == 0)
            return noErr
        }
        engine.attach(node)
        engine.connect(node, to: engine.mainMixerNode, format: format)
        sourceNode = node
        engine.mainMixerNode.outputVolume = muted ? 0 : volume
    }

    private func registerObservers() {
        let center = NotificationCenter.default
        observers.append(center.addObserver(forName: AVAudioSession.interruptionNotification,
                                            object: nil, queue: .main) { [weak self] note in
            self?.handleInterruption(note)
        })
        observers.append(center.addObserver(forName: AVAudioSession.routeChangeNotification,
                                            object: nil, queue: .main) { [weak self] note in
            self?.handleRouteChange(note)
        })
        observers.append(center.addObserver(forName: AVAudioSession.mediaServicesWereResetNotification,
                                            object: nil, queue: .main) { [weak self] _ in
            self?.rebuildAfterReset()
        })
    }

    private func handleInterruption(_ note: Notification) {
        guard let info = note.userInfo,
              let rawType = info[AVAudioSessionInterruptionTypeKey] as? UInt,
              let type = AVAudioSession.InterruptionType(rawValue: rawType) else { return }
        switch type {
        case .began:
            interrupted = true
            engineRunning = false
        case .ended:
            interrupted = false
            let rawOptions = info[AVAudioSessionInterruptionOptionKey] as? UInt ?? 0
            let options = AVAudioSession.InterruptionOptions(rawValue: rawOptions)
            if desiredRunning && options.contains(.shouldResume) {
                resumeAfterInterruption()
            }
        @unknown default:
            break
        }
    }

    private func resumeAfterInterruption() {
        do {
            try AVAudioSession.sharedInstance().setActive(true)
            if !engine.isRunning {
                engine.prepare()
                try engine.start()
            }
            engineRunning = engine.isRunning
        } catch {
            lastError = String(format: LocalizationManager.shared.t("audio_interruption_failed"), error.localizedDescription)
            engineRunning = false
        }
    }

    private func handleRouteChange(_ note: Notification) {
        guard let info = note.userInfo,
              let rawReason = info[AVAudioSessionRouteChangeReasonKey] as? UInt,
              let reason = AVAudioSession.RouteChangeReason(rawValue: rawReason) else { return }
        if reason == .oldDeviceUnavailable && desiredRunning {
            resumeAfterInterruption()
        }
    }

    private func rebuildAfterReset() {
        guard desiredRunning else { return }
        sourceNode = nil
        setupEngine()
        _ = start()
    }
}
