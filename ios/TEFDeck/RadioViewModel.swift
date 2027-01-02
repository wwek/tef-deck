import Foundation
import Combine
import CoreGraphics
import UIKit

@MainActor
final class RadioViewModel: ObservableObject {
    static let shared = RadioViewModel()

    private let bridge = TEFDeckCoreBridge.shared()
    let audio = NetworkAudioPlayer()

    @Published var snap = Snapshot()
    @Published var waterfallImageDark: CGImage?
    @Published var waterfallImageLight: CGImage?
    @Published var toast: String?
    @Published var localStepHz = 100000
    @Published var audioRunning = false
    @Published var audioMuted = false
    @Published var audioVolume: Double = 0.75
    @Published var audioEngineRunning = false
    @Published var snrDb: Int?

    // 扫频表单
    @Published var scanFromText = "87500"
    @Published var scanToText = "108000"
    @Published var scanStepText = "100"
    @Published var scanRepeat = false
    @Published var scanMaxHold = false

    private var pollTimer: Timer?
    private var snrTimer: Timer?
    private var toastWork: DispatchWorkItem?
    private var audioRunSink: AnyCancellable?
    private let connectQueue = DispatchQueue(label: "io.tefdeck.connect", qos: .userInitiated)
    private let netQueue = DispatchQueue(label: "io.tefdeck.netaudio", qos: .userInitiated)
    private var lastBandSeen = ""
    private var lastTouchedProfileId = ""
    private var lastWaterfallSignature = -1
    private var autoConnectDone = false
    private var lastAudioProfile: ServerProfile?
    private var lastAutoIqAt: TimeInterval = 0
    private var snrFetchInFlight = false

    private var loc: LocalizationManager { LocalizationManager.shared }

    private let isSimulator: Bool = {
        #if targetEnvironment(simulator)
        return true
        #else
        return false
        #endif
    }()

    private init() {
        audioRunSink = audio.$engineRunning
            .receive(on: RunLoop.main)
            .sink { [weak self] value in
                self?.audioEngineRunning = value
            }
        poll()
        let timer = Timer(timeInterval: 0.15, repeats: true) { [weak self] _ in
            Task { @MainActor in self?.poll() }
        }
        RunLoop.main.add(timer, forMode: .common)
        pollTimer = timer

        let snr = Timer(timeInterval: 1.8, repeats: true) { [weak self] _ in
            Task { @MainActor in self?.pollSnr() }
        }
        RunLoop.main.add(snr, forMode: .common)
        snrTimer = snr

        DispatchQueue.main.async { [weak self] in
            self?.autoConnectOnLaunch()
        }
    }

    private func autoConnectOnLaunch() {
        guard !autoConnectDone else { return }
        autoConnectDone = true
        guard let profile = defaultProfile() else { return }
        connect(profile: profile, autoAudio: true)
    }

    // MARK: - 轮询

    func poll() {
        let jsonString = bridge.snapshotJSON()
        guard let data = jsonString.data(using: .utf8),
              let object = try? JSONSerialization.jsonObject(with: data) as? [String: Any] else {
            return
        }
        let next = Snapshot(object)

        if next.band != lastBandSeen {
            lastBandSeen = next.band
            localStepHz = Snapshot.adaptiveStep(for: next.band)
            applyScanDefaults(for: next.band)
        }

        if next.isReady && !next.activeProfileId.isEmpty && next.activeProfileId != lastTouchedProfileId {
            lastTouchedProfileId = next.activeProfileId
            bridge.touchServerProfileId(next.activeProfileId, rttMs: next.rttMs)
        }

        var updatedDark = waterfallImageDark
        var updatedLight = waterfallImageLight
        if next.dspSpec.hasFrame && next.dspSpec.waterfallCols > 0 {
            let signature = next.dspSpec.blocksAnalyzed * 1000 + next.dspSpec.gapRows
            if signature != lastWaterfallSignature || waterfallImageDark == nil || waterfallImageLight == nil {
                let raw = bridge.dspWaterfallData() as Data
                let cols = next.dspSpec.waterfallCols
                let rows = next.dspSpec.waterfallRows
                let floats = Self.floatArray(from: raw)
                if floats.count >= rows * cols && rows > 0 {
                    let minDb = next.dspSpec.autoMinDb
                    let maxDb = next.dspSpec.autoMaxDb
                    updatedDark = Self.makeWaterfallImage(floats: floats, rows: rows, cols: cols,
                                                          minDb: minDb, maxDb: maxDb,
                                                          gapFlags: next.dspSpec.gapFlags, dark: true)
                    updatedLight = Self.makeWaterfallImage(floats: floats, rows: rows, cols: cols,
                                                           minDb: minDb, maxDb: maxDb,
                                                           gapFlags: next.dspSpec.gapFlags, dark: false)
                    lastWaterfallSignature = signature
                }
            }
        }

        snap = next
        if let image = updatedDark { waterfallImageDark = image }
        if let image = updatedLight { waterfallImageLight = image }

        if next.netAudio.running && !audioRunning {
            audioRunning = true
        }

        // 自动化截图辅助：仅在显式传入 -ui-iq-auto 时主动读取 DSP Ring IQ
        if LaunchConfig.autoIq && next.canControl {
            let now = Date().timeIntervalSince1970
            if next.dspSpec.blocksAnalyzed < 56 && !next.dsp.streamActive &&
                now - lastAutoIqAt > 1.0 {
                lastAutoIqAt = now
                if next.dspSpec.blocksAnalyzed == 0 {
                    _ = bridge.requestIqRead(128)
                } else {
                    _ = bridge.requestIqStream(64)
                }
            }
        }
    }

    private static func floatArray(from data: Data) -> [Float] {
        let count = data.count / MemoryLayout<Float>.size
        guard count > 0 else { return [] }
        var values = [Float](repeating: 0, count: count)
        data.withUnsafeBytes { src in
            values.withUnsafeMutableBytes { dst in
                guard let srcBase = src.baseAddress, let dstBase = dst.baseAddress else { return }
                dstBase.copyMemory(from: srcBase,
                                   byteCount: min(src.count, count * MemoryLayout<Float>.size))
            }
        }
        return values
    }

    private static func makeWaterfallImage(floats: [Float], rows: Int, cols: Int,
                                           minDb: Double, maxDb: Double,
                                           gapFlags: [Int], dark: Bool) -> CGImage? {
        let count = rows * cols
        guard count > 0, floats.count >= count else { return nil }
        let lo = Float(minDb)
        let hi = Float(maxDb > minDb + 6 ? maxDb : minDb + 40)
        let span = max(hi - lo, 1)
        let stops = Theme.waterfallStops(dark: dark)

        var bytes = [UInt8](repeating: 255, count: count * 4)
        for i in 0..<count {
            let row = i / cols
            let isGap = row < gapFlags.count && gapFlags[row] != 0
            let idx = i * 4
            if isGap {
                // 不连续块之间的 gap 行以低对比中性色带呈现，避免误当作连续采样
                let beat = row % 2
                if dark {
                    bytes[idx] = beat == 0 ? 10 : 13
                    bytes[idx + 1] = beat == 0 ? 15 : 20
                    bytes[idx + 2] = beat == 0 ? 24 : 31
                } else {
                    bytes[idx] = beat == 0 ? 232 : 237
                    bytes[idx + 1] = beat == 0 ? 238 : 242
                    bytes[idx + 2] = beat == 0 ? 245 : 248
                }
                bytes[idx + 3] = 255
                continue
            }
            var t = (floats[i] - lo) / span
            if !t.isFinite { t = 0 }
            t = min(max(t, 0), 1)
            var k = 0
            while k < stops.count - 2 && t > stops[k + 1].0 { k += 1 }
            let a = stops[k]
            let b = stops[k + 1]
            let f = (t - a.0) / max(b.0 - a.0, 0.0001)
            let r = UInt8(max(0, min(255, a.1 + (b.1 - a.1) * f)))
            let g = UInt8(max(0, min(255, a.2 + (b.2 - a.2) * f)))
            let bl = UInt8(max(0, min(255, a.3 + (b.3 - a.3) * f)))
            bytes[idx] = r
            bytes[idx + 1] = g
            bytes[idx + 2] = bl
            bytes[idx + 3] = 255
        }

        let provider = CGDataProvider(data: Data(bytes) as CFData)
        guard let provider else { return nil }
        return CGImage(width: cols,
                       height: rows,
                       bitsPerComponent: 8,
                       bitsPerPixel: 32,
                       bytesPerRow: cols * 4,
                       space: CGColorSpaceCreateDeviceRGB(),
                       bitmapInfo: CGBitmapInfo(rawValue: CGImageAlphaInfo.noneSkipLast.rawValue),
                       provider: provider,
                       decode: nil,
                       shouldInterpolate: false,
                       intent: .defaultIntent)
    }

    private func pollSnr() {
        guard snap.isReady, !snrFetchInFlight else { return }
        let host = activeProfile()?.host ?? ""
        guard !host.isEmpty else { return }
        snrFetchInFlight = true
        fetchSnr(host: host)
    }

    private func fetchSnr(host: String) {
        guard let url = URL(string: "http://\(host)/api/state") else {
            snrFetchInFlight = false
            return
        }
        var request = URLRequest(url: url)
        // 音频流占用板端 HTTP 时 /api/state 可能排队，放宽超时并仅在成功时刷新
        request.timeoutInterval = 4.0
        request.cachePolicy = .reloadIgnoringLocalCacheData
        URLSession.shared.dataTask(with: request) { [weak self] data, _, _ in
            var value: Int?
            if let data,
               let object = try? JSONSerialization.jsonObject(with: data) as? [String: Any] {
                let quality = object["quality"] as? [String: Any] ?? [:]
                let status = object["status"] as? [String: Any] ?? [:]
                value = (quality["snr"] as? NSNumber)?.intValue ??
                    (status["snr"] as? NSNumber)?.intValue
            }
            Task { @MainActor in
                self?.snrFetchInFlight = false
                if let value { self?.snrDb = value }
            }
        }.resume()
    }

    // MARK: - Toast

    func showToast(_ message: String) {
        toast = message
        toastWork?.cancel()
        let work = DispatchWorkItem { [weak self] in
            Task { @MainActor in self?.toast = nil }
        }
        toastWork = work
        DispatchQueue.main.asyncAfter(deadline: .now() + 2.6, execute: work)
    }

    // MARK: - 连接

    func defaultProfile() -> ServerProfile? {
        if let preferred = snap.servers.first(where: { $0.id == "srv_default_esp32" }) {
            return preferred
        }
        return snap.servers.first
    }

    func activeProfile() -> ServerProfile? {
        if !snap.activeProfileId.isEmpty,
           let found = snap.servers.first(where: { $0.id == snap.activeProfileId }) {
            return found
        }
        if let last = lastAudioProfile,
           let found = snap.servers.first(where: { $0.id == last.id }) {
            return found
        }
        return defaultProfile()
    }

    func connect(profile: ServerProfile, autoAudio: Bool = true) {
        let host = profile.host.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !host.isEmpty else {
            showToast(loc.t("toast_host_empty"))
            return
        }
        lastTouchedProfileId = ""
        let bridge = self.bridge
        connectQueue.async { [weak self] in
            let ok = bridge.connectHost(host,
                                        port: profile.port,
                                        password: profile.password,
                                        guestOnly: profile.guestOnly,
                                        autoReconnect: profile.autoReconnect,
                                        profileId: profile.id,
                                        profileName: profile.name)
            if !ok {
                Task { @MainActor in
                    self?.showToast(String(format: LocalizationManager.shared.t("toast_connect_failed"),
                                           host, profile.port))
                }
            }
        }
        if autoAudio && profile.audioMode != "none" {
            startAudio(profile: profile)
        } else if autoAudio {
            stopAudio()
        }
        showToast(String(format: loc.t("toast_connecting"), host, profile.port))
    }

    func disconnect() {
        stopAudio()
        let bridge = self.bridge
        connectQueue.async {
            bridge.cancelReconnect()
            bridge.disconnect()
        }
        showToast(loc.t("toast_disconnected"))
    }

    func reconnectNow() {
        let bridge = self.bridge
        connectQueue.async { bridge.reconnectNow() }
        showToast(loc.t("toast_reconnecting"))
    }

    // MARK: - 网络音频

    func startAudio(profile: ServerProfile) {
        let mode: Int
        switch profile.audioMode {
        case "http_pull": mode = 1
        case "rtp_push": mode = 2
        default:
            stopAudio()
            return
        }
        var url = profile.audioStreamURL.trimmingCharacters(in: .whitespacesAndNewlines)
        if mode == 1 && url.isEmpty {
            url = "http://\(profile.host)/audio"
        }
        let rtpPort = profile.rtpPort > 0 ? profile.rtpPort : 5004
        lastAudioProfile = profile
        let bridge = self.bridge
        netQueue.async {
            _ = bridge.startNetAudioMode(mode, url: url, rtpPort: rtpPort)
        }
        audio.setMuted(audioMuted)
        audio.setVolume(audioVolume)
        if audio.start() {
            audioRunning = true
        } else if isSimulator {
            // 模拟器没有 CoreAudio 输出设备，但网络音频接收链路仍可工作，保留真实 /audio 连通状态
            audio.stop()
            audioRunning = true
        } else {
            audioRunning = false
            stopAudio()
            showToast(audio.lastError ?? loc.t("toast_audio_engine_failed"))
        }
    }

    func stopAudio() {
        audio.stop()
        audioRunning = false
        let bridge = self.bridge
        netQueue.async {
            bridge.requestStopNetAudio()
            bridge.stopNetAudio()
        }
    }

    func toggleAudio() {
        if audioRunning {
            stopAudio()
        } else if let profile = activeProfile() {
            if profile.audioMode == "none" {
                showToast(loc.t("toast_no_audio_endpoint"))
            } else {
                startAudio(profile: profile)
            }
        } else {
            showToast(loc.t("toast_host_required"))
        }
    }

    func toggleMute() {
        audioMuted.toggle()
        audio.setMuted(audioMuted)
    }

    func setAudioVolume(_ value: Double) {
        audioVolume = value
        audio.setVolume(value)
    }

    // MARK: - 调谐控制

    private func requireControl() -> Bool {
        if snap.canControl { return true }
        showToast(snap.isGuest ? loc.t("toast_guest_readonly") : loc.t("toast_not_connected"))
        return false
    }

    func tuneHz(_ hz: Int) {
        guard hz > 0 else { return }
        guard requireControl() else { return }
        _ = bridge.tuneHz(Int64(hz))
    }

    func tuneInput(_ text: String) {
        let clean = text.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !clean.isEmpty else {
            showToast(loc.t("toast_enter_freq"))
            return
        }
        let hz = bridge.parseFrequencyInput(clean, band: snap.band, extended: snap.isExtended)
        guard hz > 0 else {
            showToast(loc.t("toast_invalid_freq"))
            return
        }
        tuneHz(Int(hz))
    }

    func stepTune(_ direction: Int) {
        let current = snap.effectiveFreqHz
        guard current > 0 else { return }
        let target = Snapshot.clampFrequency(current + direction * localStepHz,
                                             band: snap.band,
                                             extended: snap.isExtended)
        tuneHz(target)
    }

    func tuneToFrequency(_ targetHz: Int, fromHz: Int) {
        guard targetHz > 0 else { return }
        let clamped = Snapshot.clampFrequency(targetHz, band: snap.band, extended: snap.isExtended)
        guard clamped != fromHz else { return }
        tuneHz(clamped)
    }

    func setLocalStep(_ hz: Int) {
        localStepHz = hz
    }

    func setBand(_ band: String) {
        guard requireControl() else { return }
        localStepHz = Snapshot.adaptiveStep(for: band)
        applyScanDefaults(for: band)
        _ = bridge.setBandName(band)
    }

    func setDemod(_ demod: String) {
        guard requireControl() else { return }
        _ = bridge.setDemodName(demod.lowercased())
    }

    func setBandwidth(_ hz: Int) {
        guard requireControl() else { return }
        _ = bridge.setBandwidthHz(hz)
    }

    func toggleForceMono() {
        guard requireControl() else { return }
        let target = snap.outputMode == 1 ? 0 : 1
        _ = bridge.setOutputMode(target)
    }

    func setDeemphasis(_ value: Int) {
        guard requireControl() else { return }
        _ = bridge.setDeemphasis(value)
    }

    func toggleAutoSquelch() {
        guard requireControl() else { return }
        _ = bridge.setAutoSquelch(!snap.autoSquelch)
    }

    func setSsbAgcFast(_ fast: Bool) {
        guard requireControl() else { return }
        _ = bridge.setSsbAgcFast(fast)
    }

    func seek(_ direction: Int) {
        guard requireControl() else { return }
        _ = bridge.seekDirection(direction)
    }

    // MARK: - 扫频

    private func applyScanDefaults(for band: String) {
        switch band.uppercased() {
        case "LW":
            scanFromText = "144"; scanToText = "519"; scanStepText = "9"
        case "MW":
            scanFromText = "520"; scanToText = "1710"; scanStepText = "9"
        case "SW":
            scanFromText = "2300"; scanToText = "26100"; scanStepText = "5"
        case "OIRT":
            scanFromText = "65000"; scanToText = "74000"; scanStepText = "100"
        case "AIR":
            scanFromText = "108000"; scanToText = "137000"; scanStepText = "25"
        default:
            scanFromText = "87500"; scanToText = "108000"; scanStepText = "100"
        }
    }

    func startScan() {
        guard requireControl() else { return }
        guard let from = Int(scanFromText), let to = Int(scanToText), let step = Int(scanStepText),
              from > 0, to > from, step > 0 else {
            showToast(loc.t("toast_scan_invalid"))
            return
        }
        let bridge = self.bridge
        bridge.setScanMaxHold(scanMaxHold)
        let ok = bridge.startScan(from: Int32(from), to: Int32(to), step: Int32(step),
                                  bandwidthHz: 0, repeat: scanRepeat)
        showToast(loc.t(ok ? "toast_scan_started" : "toast_scan_failed"))
    }

    func stopScan() {
        _ = bridge.stopScan()
    }

    func clearScan() {
        bridge.clearScanData()
    }

    func tuneFromScan(freqKhz: Int) {
        guard freqKhz > 0 else { return }
        guard requireControl() else { return }
        _ = bridge.tune(toScanFrequency: Int32(freqKhz))
        showToast(String(format: loc.t("toast_tuned_to"), "\(freqKhz) kHz"))
    }

    // MARK: - DSP Ring IQ

    func requestIqRead() {
        guard requireControl() else { return }
        _ = bridge.requestIqRead(128)
    }

    func requestIqStream() {
        guard requireControl() else { return }
        _ = bridge.requestIqStream(16)
    }

    func requestIqStop() {
        _ = bridge.requestIqStop()
    }

    // MARK: - 收藏与主机

    func addCurrentFavorite() {
        guard snap.freqKhz > 0 else {
            showToast(loc.t("toast_no_freq_to_fav"))
            return
        }
        let ps = snap.rds.ps.trimmingCharacters(in: .whitespacesAndNewlines)
        let name = ps.isEmpty ? "\(snap.modeBadgeText) \(snap.frequencyCompactText)" : ps
        let ok = bridge.addFavoriteName(name,
                                        freqKhz: Int32(snap.freqKhz),
                                        demod: snap.demodAtom,
                                        bandwidth: snap.bandwidth)
        showToast(ok ? String(format: loc.t("toast_fav_added"), name) : loc.t("toast_fav_failed"))
        poll()
    }

    func removeFavorite(id: String) {
        _ = bridge.removeFavoriteId(id)
        poll()
    }

    func tuneFavorite(_ fav: FavoriteItem) {
        guard requireControl() else { return }
        let hz = fav.freqKhz * 1000
        let band = Snapshot.inferBand(for: hz)
        localStepHz = Snapshot.adaptiveStep(for: band)
        _ = bridge.setBandName(band)
        _ = bridge.setDemodName(fav.demod)
        _ = bridge.tuneHz(Int64(hz))
        showToast(String(format: loc.t("toast_tuned_to"), fav.name))
        poll()
    }

    @discardableResult
    func saveServer(id: String, name: String, host: String, port: Int, password: String,
                    guestOnly: Bool, autoReconnect: Bool, note: String,
                    audioMode: String, audioURL: String, rtpPort: Int) -> Bool {
        let trimmedHost = host.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmedHost.isEmpty else {
            showToast(loc.t("toast_host_empty"))
            return false
        }
        let savedId = bridge.saveServerProfileId(id, name: name, host: trimmedHost, port: port,
                                                 password: password, guestOnly: guestOnly,
                                                 autoReconnect: autoReconnect, note: note,
                                                 audioMode: audioMode, audioUrl: audioURL,
                                                 rtpPort: rtpPort)
        if savedId.isEmpty {
            showToast(loc.t("toast_save_host_failed"))
            return false
        }
        showToast(loc.t("toast_host_saved"))
        poll()
        return true
    }

    func removeServer(id: String) {
        if snap.activeProfileId == id {
            disconnect()
        }
        _ = bridge.removeServerProfileId(id)
        showToast(loc.t("toast_host_deleted"))
        poll()
    }
}
