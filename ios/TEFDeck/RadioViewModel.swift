import Foundation
import Combine
import CoreGraphics
import SwiftUI
import UIKit

@MainActor
final class RadioViewModel: ObservableObject {
    static let shared = RadioViewModel()

    private let bridge = TEFDeckCoreBridge.shared()
    let audio = NetworkAudioPlayer()

    @Published var snap = Snapshot()
    @Published var waterfallImageDark: CGImage?
    @Published var waterfallImageLight: CGImage?
    @Published var audioWaterfallImageDark: CGImage?
    @Published var audioWaterfallImageLight: CGImage?
    @Published private(set) var waterfallDataRows = 0
    @Published private(set) var waterfallGapRows = 0
    @Published private(set) var iqLiveRunning = false
    @Published private(set) var iqPendingActive = false
    @Published private(set) var iqStreamActive = false
    @Published private(set) var iqSnapshotActive = false
    @Published private(set) var iqShowGapRows: Bool
    @Published var toast: String?
    @Published var localStepHz = 100000
    @Published var audioRunning = false
    @Published var audioMuted = false
    @Published var audioVolume: Double = 0.75
    @Published var audioEngineRunning = false
    @Published var autoPlayAudioOnConnect: Bool {
        didSet {
            UserDefaults.standard.set(autoPlayAudioOnConnect, forKey: Self.autoPlayAudioKey)
        }
    }
    @Published var snrDb: Int?
    @Published var homePanel: HomePanel = .iq
    @Published var iqTunePreviewHz: Int?

    // 扫频表单
    @Published var scanFromText = "87500"
    @Published var scanToText = "108000"
    @Published var scanStepText = "100"
    @Published var scanRepeat = false
    @Published var scanMaxHold = false

    private static let autoPlayAudioKey = "auto_play_audio"
    private static let snrFallbackInterval: TimeInterval = 5.0

    private var pollTimer: Timer?
    private var snrTimer: Timer?
    private var toastWork: DispatchWorkItem?
    private var audioRunSink: AnyCancellable?
    private let connectQueue = DispatchQueue(label: "io.tefdeck.connect", qos: .userInitiated)
    private let netQueue = DispatchQueue(label: "io.tefdeck.netaudio", qos: .userInitiated)
    private var lastBandSeen = ""
    private var lastTouchedProfileId = ""
    private let iqWaterfallSlots = 120
    private var compactRows: [[Float]] = []
    private var lastBlocksAnalyzed = -1
    private var compactNormRows: [[UInt8]] = []
    private var lastNormBlocksAnalyzed = -1
    private var cachedRawFloats: [Float] = []
    private var cachedRawRows = 0
    private var cachedRawCols = 0
    private var cachedGapFlags: [Int] = []
    private var cachedMinDb = -110.0
    private var cachedMaxDb = 0.0
    private var audioCompactRows: [[Float]] = []
    private var audioLastBlocksAnalyzed = -1
    private var cachedAudioRawFloats: [Float] = []
    private var cachedAudioRawRows = 0
    private var cachedAudioRawCols = 0
    private var cachedAudioMinDb = 1.5
    private var cachedAudioMaxDb = 36.0
    private var lastEffectiveSource = ""
    private var spectrumSelection: String = UserDefaults.standard.string(forKey: "spectrum_source_selection") ?? "auto"
    private var autoIqStarted = false
    private var iqTuneWork: DispatchWorkItem?
    private var pendingIqTuneHz: Int?
    private var iqPreviewClearWork: DispatchWorkItem?
    private var lastIqLiveRequestAt: TimeInterval = 0
    private var lastIqLiveProgressAt: TimeInterval = 0
    private var lastIqLiveBlockCount = 0
    private var iqSingleRequestBaseBlocks = 0
    private var iqSingleRequestAt: TimeInterval = 0
    private var iqSingleIsStream = false
    private var autoConnectDone = false
    private var lastAudioProfile: ServerProfile?
    private var lastAudioTakenOver = false
    private var lastNetAudioRunning = false
    private var snrFetchInFlight = false
    private var snrTask: URLSessionDataTask?
    private var snrRequestGen = 0
    private var protocolSnrAvailable = false
    private var isAppForeground = true
    private var activeTab = LaunchConfig.initialTab

    private var loc: LocalizationManager { LocalizationManager.shared }

    private let isSimulator: Bool = {
        #if targetEnvironment(simulator)
        return true
        #else
        return false
        #endif
    }()

    private init() {
        homePanel = LaunchConfig.initialHomePanel
        bridge.setSpectrumSourceSelection(spectrumSelection)
        autoPlayAudioOnConnect = UserDefaults.standard.bool(forKey: Self.autoPlayAudioKey)
        iqShowGapRows = UserDefaults.standard.bool(forKey: "iq_show_gap_rows")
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

        DispatchQueue.main.async { [weak self] in
            self?.autoConnectOnLaunch()
        }
    }

    private func autoConnectOnLaunch() {
        guard !autoConnectDone else { return }
        autoConnectDone = true
        guard !LaunchConfig.noAutoConnect else { return }
        guard let profile = defaultProfile() else { return }
        connect(profile: profile)
    }

    // MARK: - 轮询

    func poll() {
        let jsonString = bridge.snapshotJSON()
        guard let data = jsonString.data(using: .utf8),
              let object = try? JSONSerialization.jsonObject(with: data) as? [String: Any] else {
            return
        }
        let next = Snapshot(object)

        // 自动/手动切源：立即清空历史瀑布与坐标轴缓存，切离机内直采时释放板端 @IQ 带宽。
        let routeChanged = next.spectrumRoute.effectiveSource != lastEffectiveSource
        if routeChanged {
            let leavingDirect = (lastEffectiveSource == "direct_if_40k" ||
                                 snap.spectrumRoute.effectiveSource == "direct_if_40k")
            lastEffectiveSource = next.spectrumRoute.effectiveSource
            compactRows.removeAll()
            lastBlocksAnalyzed = -1
            compactNormRows.removeAll()
            lastNormBlocksAnalyzed = -1
            cachedRawFloats = []
            cachedRawRows = 0
            cachedRawCols = 0
            waterfallImageDark = nil
            waterfallImageLight = nil
            audioCompactRows.removeAll()
            audioLastBlocksAnalyzed = -1
            cachedAudioRawFloats = []
            cachedAudioRawRows = 0
            cachedAudioRawCols = 0
            audioWaterfallImageDark = nil
            audioWaterfallImageLight = nil
            bridge.clearSpectrumHistory()
            if leavingDirect || !next.spectrumRoute.isDirectIf {
                if iqLiveRunning || iqPendingActive || iqStreamActive ||
                    snap.dsp.streamActive || snap.dsp.requestPending ||
                    next.dsp.streamActive || next.dsp.requestPending {
                    stopIqLiveAndRelease()
                }
            }
        }

        if next.band != lastBandSeen {
            lastBandSeen = next.band
            localStepHz = Snapshot.adaptiveStep(for: next.band)
            applyScanDefaults(for: next.band)
        }

        if next.isReady && !next.activeProfileId.isEmpty && next.activeProfileId != lastTouchedProfileId {
            lastTouchedProfileId = next.activeProfileId
            bridge.touchServerProfileId(next.activeProfileId, rttMs: next.rttMs)
        }

        if next.spectrumRoute.isDirectIf && next.dspSpec.hasFrame &&
            next.dspSpec.dspRingIq && next.dspSpec.profilePoints == 501 {
            let blocks = Int(next.dspSpec.blocksAnalyzed)
            if lastNormBlocksAnalyzed >= 0 && blocks < lastNormBlocksAnalyzed {
                compactNormRows.removeAll()
                lastNormBlocksAnalyzed = -1
            }
            let delta: Int
            if lastNormBlocksAnalyzed < 0 {
                delta = min(blocks, iqWaterfallSlots)
            } else {
                delta = blocks - lastNormBlocksAnalyzed
            }
            var dirty = waterfallImageDark == nil || waterfallImageLight == nil
            if delta > 0 {
                let raw = bridge.dspWaterfallNormData() as Data
                let cols = next.dspSpec.profilePoints
                let rows = next.dspSpec.waterfallRows
                let bytes = [UInt8](raw)
                if bytes.count >= rows * cols && rows > 0 && cols > 0 {
                    let gapFlags = next.dspSpec.gapFlags
                    let wanted = min(delta, iqWaterfallSlots)
                    var newRows: [[UInt8]] = []
                    newRows.reserveCapacity(wanted)
                    var r = rows - 1
                    while r >= 0 && newRows.count < wanted {
                        let isGap = r < gapFlags.count && gapFlags[r] != 0
                        if !isGap {
                            let start = r * cols
                            newRows.append(Array(bytes[start..<(start + cols)]))
                        }
                        r -= 1
                    }
                    if !newRows.isEmpty {
                        compactNormRows.insert(contentsOf: newRows, at: 0)
                        if compactNormRows.count > iqWaterfallSlots {
                            compactNormRows.removeLast(compactNormRows.count - iqWaterfallSlots)
                        }
                    }
                    lastNormBlocksAnalyzed = blocks
                    dirty = true
                }
            } else if lastNormBlocksAnalyzed < 0 {
                lastNormBlocksAnalyzed = blocks
            }
            if dirty && !compactNormRows.isEmpty {
                rebuildNormWaterfallImages()
            }
            if iqShowGapRows {
                let slots = min(next.dspSpec.waterfallRows, iqWaterfallSlots)
                var gaps = 0
                let gapFlags = next.dspSpec.gapFlags
                for k in 0..<slots {
                    let rawRow = next.dspSpec.waterfallRows - 1 - k
                    if rawRow < gapFlags.count && gapFlags[rawRow] != 0 { gaps += 1 }
                }
                waterfallDataRows = slots - gaps
                waterfallGapRows = gaps
            } else {
                waterfallDataRows = min(compactNormRows.count, iqWaterfallSlots)
                waterfallGapRows = 0
            }
        } else if next.dspSpec.hasFrame && next.dspSpec.waterfallCols > 0 {
            let blocks = Int(next.dspSpec.blocksAnalyzed)
            if lastBlocksAnalyzed >= 0 && blocks < lastBlocksAnalyzed {
                compactRows.removeAll()
                lastBlocksAnalyzed = -1
            }
            let delta: Int
            if lastBlocksAnalyzed < 0 {
                delta = min(blocks, iqWaterfallSlots)
            } else {
                delta = blocks - lastBlocksAnalyzed
            }
            var dirty = waterfallImageDark == nil || waterfallImageLight == nil
            if delta > 0 {
                let raw = bridge.dspWaterfallData() as Data
                let cols = next.dspSpec.waterfallCols
                let rows = next.dspSpec.waterfallRows
                let floats = Self.floatArray(from: raw)
                if floats.count >= rows * cols && rows > 0 && cols > 0 {
                    cachedRawFloats = floats
                    cachedRawRows = rows
                    cachedRawCols = cols
                    cachedGapFlags = next.dspSpec.gapFlags
                    cachedMinDb = next.dspSpec.snrMinDb
                    cachedMaxDb = next.dspSpec.snrMaxDb
                    // 只提取非 gap 的真实数据行，最新行在前，用于紧凑连续瀑布
                    let wanted = min(delta, iqWaterfallSlots)
                    var newRows: [[Float]] = []
                    newRows.reserveCapacity(wanted)
                    var r = rows - 1
                    while r >= 0 && newRows.count < wanted {
                        let isGap = r < cachedGapFlags.count && cachedGapFlags[r] != 0
                        if !isGap {
                            let start = r * cols
                            newRows.append(Array(floats[start..<(start + cols)]))
                        }
                        r -= 1
                    }
                    if !newRows.isEmpty {
                        compactRows.insert(contentsOf: newRows, at: 0)
                        if compactRows.count > iqWaterfallSlots {
                            compactRows.removeLast(compactRows.count - iqWaterfallSlots)
                        }
                    }
                    lastBlocksAnalyzed = blocks
                    dirty = true
                }
            } else if lastBlocksAnalyzed < 0 {
                lastBlocksAnalyzed = blocks
            }
            if dirty && cachedRawCols > 0 {
                rebuildWaterfallImages()
            }
        }

        if next.spectrumRoute.isAudioFft && next.audioSpec.hasFrame && next.audioSpec.waterfallCols > 0 {
            let blocks = Int(next.audioSpec.blocksAnalyzed)
            if audioLastBlocksAnalyzed >= 0 && blocks < audioLastBlocksAnalyzed {
                audioCompactRows.removeAll()
                audioLastBlocksAnalyzed = -1
            }
            let delta: Int
            if audioLastBlocksAnalyzed < 0 {
                delta = min(blocks, iqWaterfallSlots)
            } else {
                delta = blocks - audioLastBlocksAnalyzed
            }
            var dirty = audioWaterfallImageDark == nil || audioWaterfallImageLight == nil
            if delta > 0 {
                let raw = bridge.audioWaterfallData() as Data
                let cols = next.audioSpec.waterfallCols
                let rows = next.audioSpec.waterfallRows
                let floats = Self.floatArray(from: raw)
                if floats.count >= rows * cols && rows > 0 && cols > 0 {
                    cachedAudioRawFloats = floats
                    cachedAudioRawRows = rows
                    cachedAudioRawCols = cols
                    cachedAudioMinDb = next.audioSpec.snrMinDb
                    cachedAudioMaxDb = next.audioSpec.snrMaxDb
                    let wanted = min(delta, iqWaterfallSlots)
                    var newRows: [[Float]] = []
                    newRows.reserveCapacity(wanted)
                    var r = rows - 1
                    while r >= 0 && newRows.count < wanted {
                        let start = r * cols
                        newRows.append(Array(floats[start..<(start + cols)]))
                        r -= 1
                    }
                    if !newRows.isEmpty {
                        audioCompactRows.insert(contentsOf: newRows, at: 0)
                        if audioCompactRows.count > iqWaterfallSlots {
                            audioCompactRows.removeLast(audioCompactRows.count - iqWaterfallSlots)
                        }
                    }
                    audioLastBlocksAnalyzed = blocks
                    dirty = true
                }
            } else if audioLastBlocksAnalyzed < 0 {
                audioLastBlocksAnalyzed = blocks
            }
            if dirty && cachedAudioRawCols > 0 {
                rebuildAudioWaterfallImages()
            }
        }

        snap = next

        if next.hasSnr {
            let value = Int(next.snrDb.rounded())
            if snrDb != value { snrDb = value }
        }
        protocolSnrAvailable = next.hasSnr
        updateSnrPolling()

        if next.netAudio.running && !audioRunning {
            audioRunning = true
        }
        if lastNetAudioRunning && !next.netAudio.running && audioRunning {
            audio.stop()
            audioRunning = false
        }
        lastNetAudioRunning = next.netAudio.running
        if next.netAudio.takenOver && !lastAudioTakenOver {
            lastAudioTakenOver = true
            if audioRunning {
                audio.stop()
                audioRunning = false
            }
            showToast(loc.t("audio_taken_over"))
        } else if !next.netAudio.takenOver {
            lastAudioTakenOver = false
        }

        updateIqRequestState(next)
        updateIqLiveLoop(next)

        // 频谱是状态视图：停留在「频谱」视图且已连接主机时自动运行机内直采流，
        // 切到扫频/仪表/Tab/后台或断开时由生命周期钩子发送 @IQ,stop。
        if iqVisible && next.canControl && next.spectrumRoute.isDirectIf && !iqLiveRunning {
            startIqLive()
        }

        // 自动化验收辅助：显式传入 -ui-iq-auto 且首页 IQ 视窗可见时自动开启实时瀑布
        if LaunchConfig.autoIq && iqVisible && next.canControl && !iqLiveRunning && !autoIqStarted &&
            next.spectrumRoute.isDirectIf {
            autoIqStarted = true
            startIqLive()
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

    // MARK: - 瀑布图渲染（固定 120 槽、整宽 128 列、最新行在顶部）

    private func rebuildWaterfallImages() {
        guard cachedRawCols > 0 else { return }
        if let dark = Self.makeWaterfallImage(compactRows: compactRows,
                                              rawFloats: cachedRawFloats,
                                              rawRows: cachedRawRows,
                                              cols: cachedRawCols,
                                              gapFlags: cachedGapFlags,
                                              minDb: cachedMinDb,
                                              maxDb: cachedMaxDb,
                                              showGapRows: iqShowGapRows,
                                              visibleSlots: iqWaterfallSlots,
                                              dark: true) {
            waterfallImageDark = dark
        }
        if let light = Self.makeWaterfallImage(compactRows: compactRows,
                                               rawFloats: cachedRawFloats,
                                               rawRows: cachedRawRows,
                                               cols: cachedRawCols,
                                               gapFlags: cachedGapFlags,
                                               minDb: cachedMinDb,
                                               maxDb: cachedMaxDb,
                                               showGapRows: iqShowGapRows,
                                               visibleSlots: iqWaterfallSlots,
                                               dark: false) {
            waterfallImageLight = light
        }
        if iqShowGapRows {
            let slots = min(cachedRawRows, iqWaterfallSlots)
            var gaps = 0
            for k in 0..<slots {
                let rawRow = cachedRawRows - 1 - k
                if rawRow < cachedGapFlags.count && cachedGapFlags[rawRow] != 0 { gaps += 1 }
            }
            waterfallDataRows = slots - gaps
            waterfallGapRows = gaps
        } else {
            waterfallDataRows = min(compactRows.count, iqWaterfallSlots)
            waterfallGapRows = 0
        }
    }

    private func rebuildNormWaterfallImages() {
        if let dark = Self.makeNormWaterfallImage(rows: compactNormRows,
                                                  visibleSlots: iqWaterfallSlots,
                                                  dark: true) {
            waterfallImageDark = dark
        }
        if let light = Self.makeNormWaterfallImage(rows: compactNormRows,
                                                   visibleSlots: iqWaterfallSlots,
                                                   dark: false) {
            waterfallImageLight = light
        }
    }

    private static func normPaletteRGB(_ norm: Float,
                                       stops: [(Float, Float, Float, Float)]) -> (UInt8, UInt8, UInt8) {
        var t = norm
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
        return (r, g, bl)
    }

    private static func makeNormWaterfallImage(rows: [[UInt8]],
                                               visibleSlots: Int,
                                               dark: Bool) -> CGImage? {
        guard let first = rows.first, !first.isEmpty, visibleSlots > 0 else { return nil }
        let cols = first.count
        let outCols = max(cols, 384)
        var bytes = [UInt8](repeating: 255, count: outCols * visibleSlots * 4)
        let stops = Theme.waterfallStops(dark: dark)
        let empty = emptyRowRGB(dark: dark)

        func writeColor(slot: Int, col: Int, rgb: (UInt8, UInt8, UInt8)) {
            let idx = (slot * outCols + col) * 4
            bytes[idx] = rgb.0
            bytes[idx + 1] = rgb.1
            bytes[idx + 2] = rgb.2
            bytes[idx + 3] = 255
        }
        func fillSolid(slot: Int, rgb: (UInt8, UInt8, UInt8)) {
            for c in 0..<outCols { writeColor(slot: slot, col: c, rgb: rgb) }
        }

        let count = min(rows.count, visibleSlots)
        for slot in 0..<visibleSlots {
            if slot >= count {
                fillSolid(slot: slot, rgb: empty)
                continue
            }
            let row = rows[slot]
            if outCols == cols {
                for c in 0..<outCols {
                    let rgb = normPaletteRGB(Float(row[c]) / 255.0, stops: stops)
                    writeColor(slot: slot, col: c, rgb: rgb)
                }
            } else {
                let scale = Float(cols - 1) / Float(max(outCols - 1, 1))
                for c in 0..<outCols {
                    let idx = min(cols - 1, max(0, Int((Float(c) * scale).rounded())))
                    let rgb = normPaletteRGB(Float(row[idx]) / 255.0, stops: stops)
                    writeColor(slot: slot, col: c, rgb: rgb)
                }
            }
        }

        let provider = CGDataProvider(data: Data(bytes) as CFData)
        guard let provider else { return nil }
        return CGImage(width: outCols,
                       height: visibleSlots,
                       bitsPerComponent: 8,
                       bitsPerPixel: 32,
                       bytesPerRow: outCols * 4,
                       space: CGColorSpaceCreateDeviceRGB(),
                       bitmapInfo: CGBitmapInfo(rawValue: CGImageAlphaInfo.noneSkipLast.rawValue),
                       provider: provider,
                       decode: nil,
                       shouldInterpolate: true,
                       intent: .defaultIntent)
    }

    private func rebuildAudioWaterfallImages() {
        guard cachedAudioRawCols > 0 else { return }
        if let dark = Self.makeWaterfallImage(compactRows: audioCompactRows,
                                              rawFloats: cachedAudioRawFloats,
                                              rawRows: cachedAudioRawRows,
                                              cols: cachedAudioRawCols,
                                              gapFlags: [],
                                              minDb: cachedAudioMinDb,
                                              maxDb: cachedAudioMaxDb,
                                              showGapRows: false,
                                              visibleSlots: iqWaterfallSlots,
                                              dark: true) {
            audioWaterfallImageDark = dark
        }
        if let light = Self.makeWaterfallImage(compactRows: audioCompactRows,
                                               rawFloats: cachedAudioRawFloats,
                                               rawRows: cachedAudioRawRows,
                                               cols: cachedAudioRawCols,
                                               gapFlags: [],
                                               minDb: cachedAudioMinDb,
                                               maxDb: cachedAudioMaxDb,
                                               showGapRows: false,
                                               visibleSlots: iqWaterfallSlots,
                                               dark: false) {
            audioWaterfallImageLight = light
        }
    }

    var activeWaterfallImageDark: CGImage? {
        snap.spectrumRoute.isAudioFft ? audioWaterfallImageDark : waterfallImageDark
    }

    var activeWaterfallImageLight: CGImage? {
        snap.spectrumRoute.isAudioFft ? audioWaterfallImageLight : waterfallImageLight
    }

    /// 切换频谱来源（auto / direct_if_40k / usb_iq_48k / audio_fft / audio_iq），
    /// 立即清屏并按需释放 @IQ 带宽。
    func setSpectrumSource(_ source: String) {
        guard spectrumSelection != source else { return }
        spectrumSelection = source
        UserDefaults.standard.set(source, forKey: "spectrum_source_selection")
        bridge.setSpectrumSourceSelection(source)
        compactRows.removeAll()
        lastBlocksAnalyzed = -1
        compactNormRows.removeAll()
        lastNormBlocksAnalyzed = -1
        cachedRawFloats = []
        cachedRawRows = 0
        cachedRawCols = 0
        waterfallImageDark = nil
        waterfallImageLight = nil
        audioCompactRows.removeAll()
        audioLastBlocksAnalyzed = -1
        cachedAudioRawFloats = []
        cachedAudioRawRows = 0
        cachedAudioRawCols = 0
        audioWaterfallImageDark = nil
        audioWaterfallImageLight = nil
        bridge.clearSpectrumHistory()
        if source != "direct_if_40k" {
            stopIqLiveAndRelease()
        }
        poll()
    }

    private static func paletteRGB(value: Float, lo: Float, span: Float,
                                   stops: [(Float, Float, Float, Float)]) -> (UInt8, UInt8, UInt8) {
        var t = (value - lo) / span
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
        return (r, g, bl)
    }

    private static func gapRowRGB(slot: Int, dark: Bool) -> (UInt8, UInt8, UInt8) {
        let beat = slot % 2
        if dark {
            return beat == 0 ? (10, 15, 24) : (13, 20, 31)
        }
        return beat == 0 ? (232, 238, 245) : (237, 242, 248)
    }

    private static func emptyRowRGB(dark: Bool) -> (UInt8, UInt8, UInt8) {
        dark ? (10, 15, 24) : (245, 248, 252)
    }

    private static func makeWaterfallImage(compactRows: [[Float]],
                                           rawFloats: [Float],
                                           rawRows: Int,
                                           cols: Int,
                                           gapFlags: [Int],
                                           minDb: Double,
                                           maxDb: Double,
                                           showGapRows: Bool,
                                           visibleSlots: Int,
                                           dark: Bool) -> CGImage? {
        guard cols > 0, visibleSlots > 0 else { return nil }
        let lo = Float(minDb)
        let hi = Float(maxDb > minDb + 6 ? maxDb : minDb + 34.5)
        let span = max(hi - lo, 1)
        let stops = Theme.waterfallStops(dark: dark)
        // 横向线性重采样到 384 列，配合 SwiftUI .interpolation(.medium) 告别 128 列方块马赛克。
        let outCols = max(cols, 384)
        let outputBytes = outCols * visibleSlots * 4
        var bytes = [UInt8](repeating: 255, count: outputBytes)

        func writeColor(slot: Int, col: Int, rgb: (UInt8, UInt8, UInt8)) {
            let idx = (slot * outCols + col) * 4
            bytes[idx] = rgb.0
            bytes[idx + 1] = rgb.1
            bytes[idx + 2] = rgb.2
            bytes[idx + 3] = 255
        }

        func fillSolid(slot: Int, rgb: (UInt8, UInt8, UInt8)) {
            for c in 0..<outCols { writeColor(slot: slot, col: c, rgb: rgb) }
        }

        func fillRow(slot: Int, source: [Float], baseOffset: Int) {
            let scale = Float(cols - 1) / Float(max(outCols - 1, 1))
            for c in 0..<outCols {
                let pos = Float(c) * scale
                let i0 = min(cols - 1, Int(pos))
                let i1 = min(cols - 1, i0 + 1)
                let frac = pos - Float(i0)
                let v = source[baseOffset + i0] + (source[baseOffset + i1] - source[baseOffset + i0]) * frac
                let rgb = paletteRGB(value: v, lo: lo, span: span, stops: stops)
                writeColor(slot: slot, col: c, rgb: rgb)
            }
        }

        if showGapRows {
            // 时间轴模式：最近 120 行原始时间轴，最新行在顶部，gap 行以中性色带呈现
            let slots = min(rawRows, visibleSlots)
            guard rawFloats.count >= rawRows * cols else { return nil }
            let empty = emptyRowRGB(dark: dark)
            for slot in 0..<visibleSlots {
                if slot >= slots {
                    fillSolid(slot: slot, rgb: empty)
                    continue
                }
                let srcRow = rawRows - 1 - slot
                let isGap = srcRow < gapFlags.count && gapFlags[srcRow] != 0
                if isGap {
                    fillSolid(slot: slot, rgb: gapRowRGB(slot: slot, dark: dark))
                } else {
                    fillRow(slot: slot, source: rawFloats, baseOffset: srcRow * cols)
                }
            }
        } else {
            // 紧凑连续瀑布：仅堆叠真实数据行，最新行在顶部，不足 120 行时按固定行高向下生长
            let count = min(compactRows.count, visibleSlots)
            let empty = emptyRowRGB(dark: dark)
            for slot in 0..<visibleSlots {
                if slot >= count {
                    fillSolid(slot: slot, rgb: empty)
                    continue
                }
                let row = compactRows[slot]
                guard row.count >= cols else { continue }
                fillRow(slot: slot, source: row, baseOffset: 0)
            }
        }

        let provider = CGDataProvider(data: Data(bytes) as CFData)
        guard let provider else { return nil }
        return CGImage(width: outCols,
                       height: visibleSlots,
                       bitsPerComponent: 8,
                       bitsPerPixel: 32,
                       bytesPerRow: outCols * 4,
                       space: CGColorSpaceCreateDeviceRGB(),
                       bitmapInfo: CGBitmapInfo(rawValue: CGImageAlphaInfo.noneSkipLast.rawValue),
                       provider: provider,
                       decode: nil,
                       shouldInterpolate: true,
                       intent: .defaultIntent)
    }

    // MARK: - SNR 轮询（协议优先，旧固件仅在调谐主屏前台低频兜底）

    func setActiveTab(_ tab: Int) {
        guard activeTab != tab else { return }
        activeTab = tab
        if tab != 0 {
            stopIqForLifecycle()
        }
        updateSnrPolling()
    }

    func handleScenePhase(_ phase: ScenePhase) {
        isAppForeground = phase == .active
        if !isAppForeground {
            stopIqForLifecycle()
        }
        if phase == .background {
            let activelyPlaying = audioRunning && !audioMuted && snap.netAudio.connected
            if !activelyPlaying {
                stopAudio()
            }
        }
        updateSnrPolling()
    }

    /// 首页原位主视窗切换：仅 IQ 视窗允许实时流；切到扫频/仪表立即释放 @IQ,stop
    func setHomePanel(_ panel: HomePanel) {
        guard homePanel != panel else { return }
        let previous = homePanel
        if panel == .iq && snap.scan.active {
            _ = bridge.stopScan()
        }
        homePanel = panel
        UserDefaults.standard.set(panel.rawValue, forKey: LaunchConfig.homePanelDefaultsKey)
        if panel != .iq {
            stopIqForLifecycle()
        } else if previous == .sweep {
            autoIqStarted = false
        }
    }

    private var iqVisible: Bool {
        activeTab == 0 && homePanel == .iq && isAppForeground
    }

    private func stopIqForLifecycle() {
        guard iqLiveRunning || iqPendingActive || iqStreamActive ||
                snap.dsp.streamActive || snap.dsp.requestPending else { return }
        stopIqLiveAndRelease()
    }

    // MARK: - 频谱/瀑布点击与拖动调台（防抖发送）

    func previewIqTune(_ hz: Int) {
        guard hz > 0 else { return }
        iqTunePreviewHz = hz
        iqPreviewClearWork?.cancel()
        let work = DispatchWorkItem { [weak self] in
            Task { @MainActor in
                self?.iqTunePreviewHz = nil
            }
        }
        iqPreviewClearWork = work
        DispatchQueue.main.asyncAfter(deadline: .now() + 1.8, execute: work)
    }

    func commitIqTune(_ hz: Int, immediate: Bool) {
        guard hz > 0 else { return }
        pendingIqTuneHz = hz
        iqTuneWork?.cancel()
        if immediate {
            sendPendingIqTune()
            return
        }
        let work = DispatchWorkItem { [weak self] in
            Task { @MainActor in self?.sendPendingIqTune() }
        }
        iqTuneWork = work
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.16, execute: work)
    }

    private func sendPendingIqTune() {
        iqTuneWork?.cancel()
        iqTuneWork = nil
        guard let target = pendingIqTuneHz else { return }
        pendingIqTuneHz = nil
        guard requireControl() else { return }
        let clamped = Snapshot.clampFrequency(target, band: snap.band, extended: snap.isExtended)
        guard clamped > 0, clamped != snap.effectiveFreqHz else { return }
        _ = bridge.tuneHz(Int64(clamped))
        previewIqTune(clamped)
    }

    private func updateSnrPolling() {
        let eligible = !protocolSnrAvailable && isAppForeground &&
            activeTab == 0 && snap.isReady
        if eligible {
            if snrTimer == nil {
                let timer = Timer(timeInterval: Self.snrFallbackInterval, repeats: true) {
                    [weak self] _ in
                    Task { @MainActor in self?.pollSnr() }
                }
                RunLoop.main.add(timer, forMode: .common)
                snrTimer = timer
            }
        } else {
            stopSnrPolling()
        }
    }

    private func stopSnrPolling() {
        if let timer = snrTimer {
            timer.invalidate()
            snrTimer = nil
        }
        if snrTask != nil || snrFetchInFlight {
            snrRequestGen += 1
            snrTask?.cancel()
            snrTask = nil
            snrFetchInFlight = false
        }
    }

    private func pollSnr() {
        guard !protocolSnrAvailable, isAppForeground, activeTab == 0,
              snap.isReady, !snrFetchInFlight else { return }
        let host = activeProfile()?.host ?? ""
        guard !host.isEmpty else { return }
        snrFetchInFlight = true
        snrRequestGen += 1
        fetchSnr(host: host, generation: snrRequestGen)
    }

    private func fetchSnr(host: String, generation: Int) {
        guard let url = URL(string: "http://\(host)/api/state") else {
            snrFetchInFlight = false
            return
        }
        var request = URLRequest(url: url)
        // 旧固件兜底轮询使用短超时，仅在成功时刷新
        request.timeoutInterval = 4.0
        request.cachePolicy = .reloadIgnoringLocalCacheData
        let task = URLSession.shared.dataTask(with: request) { [weak self] data, _, _ in
            var value: Int?
            if let data,
               let object = try? JSONSerialization.jsonObject(with: data) as? [String: Any] {
                let quality = object["quality"] as? [String: Any] ?? [:]
                let status = object["status"] as? [String: Any] ?? [:]
                value = (quality["snr"] as? NSNumber)?.intValue ??
                    (status["snr"] as? NSNumber)?.intValue
            }
            Task { @MainActor in
                guard let self, self.snrRequestGen == generation else { return }
                self.snrFetchInFlight = false
                self.snrTask = nil
                if let value, !self.protocolSnrAvailable { self.snrDb = value }
            }
        }
        snrTask = task
        task.resume()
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

    func connect(profile: ServerProfile) {
        let host = profile.host.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !host.isEmpty else {
            showToast(loc.t("toast_host_empty"))
            return
        }
        lastTouchedProfileId = ""
        protocolSnrAvailable = false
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
        if autoPlayAudioOnConnect && profile.audioMode != "none" {
            startAudio(profile: profile)
        } else {
            stopAudio()
        }
        showToast(String(format: loc.t("toast_connecting"), host, profile.port))
    }

    func disconnect() {
        protocolSnrAvailable = false
        if iqLiveRunning || iqPendingActive || iqStreamActive ||
            snap.dsp.streamActive || snap.dsp.requestPending {
            stopIqLiveAndRelease()
        }
        stopAudio()
        updateSnrPolling()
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
        case "ws_pull": mode = 3
        case "http_pull": mode = 1
        case "rtp_push": mode = 2
        default:
            stopAudio()
            return
        }
        var url = profile.audioStreamURL.trimmingCharacters(in: .whitespacesAndNewlines)
        if mode == 3 && url.isEmpty {
            url = "ws://\(profile.host)/ws/audio"
        }
        if mode == 1 && url.isEmpty {
            url = "http://\(profile.host)/audio"
        }
        let rtpPort = profile.rtpPort > 0 ? profile.rtpPort : 5004
        lastAudioProfile = profile
        lastAudioTakenOver = false
        let bridge = self.bridge
        netQueue.async {
            _ = bridge.startNetAudioMode(mode, url: url, rtpPort: rtpPort, password: profile.password)
        }
        audio.setMuted(audioMuted)
        audio.setVolume(audioVolume)
        if snap.spectrumRoute.isAudioFft {
            audioCompactRows.removeAll()
            audioLastBlocksAnalyzed = -1
            audioWaterfallImageDark = nil
            audioWaterfallImageLight = nil
            bridge.clearSpectrumHistory()
        }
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

    /// 自动/手动切换到音频频谱后的「播放音频」一键入口。
    func startAudioFromSpectrum() {
        if audioRunning || snap.netAudio.connected { return }
        guard let profile = activeProfile() else {
            showToast(loc.t("toast_host_required"))
            return
        }
        if profile.audioMode == "none" {
            showToast(loc.t("toast_no_audio_endpoint"))
            return
        }
        startAudio(profile: profile)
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

    // MARK: - 机内直采（实时瀑布循环与抓拍）

    func setIqShowGapRows(_ value: Bool) {
        guard iqShowGapRows != value else { return }
        iqShowGapRows = value
        UserDefaults.standard.set(value, forKey: "iq_show_gap_rows")
        rebuildWaterfallImages()
    }

    func startIqLive() {
        guard snap.canControl, !iqLiveRunning else { return }
        iqPendingActive = false
        iqStreamActive = false
        iqSnapshotActive = false
        let now = Date().timeIntervalSince1970
        lastIqLiveRequestAt = 0
        lastIqLiveProgressAt = now
        lastIqLiveBlockCount = Int(snap.dspSpec.blocksAnalyzed)
        iqLiveRunning = true
    }

    func stopIqLiveAndRelease() {
        iqLiveRunning = false
        iqPendingActive = false
        iqStreamActive = false
        iqSnapshotActive = false
        lastIqLiveRequestAt = 0
        _ = bridge.requestIqStop()
    }

    /// 主界面单一运行/暂停开关：运行中点击暂停定格并发送 @IQ,stop；暂停点击重新开始实时瀑布。
    func toggleIqLive() {
        if iqLiveRunning || iqPendingActive || iqStreamActive {
            stopIqLiveAndRelease()
        } else {
            startIqLive()
        }
    }

    func requestIqRead() {
        guard requireControl(), !iqLiveRunning else { return }
        iqPendingActive = true
        iqStreamActive = false
        iqSnapshotActive = true
        iqSingleIsStream = false
        iqSingleRequestBaseBlocks = Int(snap.dspSpec.blocksAnalyzed)
        iqSingleRequestAt = Date().timeIntervalSince1970
        _ = bridge.requestIqRead(128)
    }

    func requestIqStream() {
        guard requireControl(), !iqLiveRunning else { return }
        iqPendingActive = true
        iqStreamActive = true
        iqSnapshotActive = true
        iqSingleIsStream = true
        iqSingleRequestBaseBlocks = Int(snap.dspSpec.blocksAnalyzed)
        iqSingleRequestAt = Date().timeIntervalSince1970
        _ = bridge.requestIqStream(16)
    }

    func requestIqStop() {
        stopIqLiveAndRelease()
    }

    private func updateIqRequestState(_ next: Snapshot) {
        guard iqPendingActive || iqStreamActive else { return }
        let blocks = Int(next.dspSpec.blocksAnalyzed)
        let progressed = blocks > iqSingleRequestBaseBlocks
        if iqSingleIsStream {
            if progressed && !next.dsp.streamActive {
                iqStreamActive = false
                iqPendingActive = false
            } else if !next.dsp.requestPending && !next.dsp.streamActive {
                iqStreamActive = false
                iqPendingActive = false
            }
        } else if progressed || (!next.dsp.requestPending && !next.dsp.streamActive) {
            iqPendingActive = false
        }
        if Date().timeIntervalSince1970 - iqSingleRequestAt > 8.0 {
            iqPendingActive = false
            iqStreamActive = false
            iqSnapshotActive = false
        }
    }

    private func updateIqLiveLoop(_ next: Snapshot) {
        guard iqLiveRunning else { return }
        guard next.canControl else {
            if !next.isReady {
                iqLiveRunning = false
                lastIqLiveRequestAt = 0
            }
            return
        }
        let now = Date().timeIntervalSince1970
        let blocks = Int(next.dspSpec.blocksAnalyzed)
        if blocks != lastIqLiveBlockCount {
            lastIqLiveBlockCount = blocks
            lastIqLiveProgressAt = now
        }
        let busy = next.dsp.streamActive || next.dsp.requestPending
        let first = lastIqLiveRequestAt == 0
        let idleReady = !busy && (now - lastIqLiveRequestAt >= 0.12)
        let stalled = busy && (now - lastIqLiveProgressAt > 4.0) && (now - lastIqLiveRequestAt > 3.0)
        if first || idleReady || stalled {
            lastIqLiveRequestAt = now
            lastIqLiveProgressAt = now
            _ = bridge.requestIqStream(8)
        }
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
