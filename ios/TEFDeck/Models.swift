import Foundation
import CoreGraphics

extension Dictionary where Key == String, Value == Any {
    func str(_ key: String, _ def: String = "") -> String {
        if let value = self[key] as? String { return value }
        return def
    }

    func int(_ key: String, _ def: Int = 0) -> Int {
        if let value = self[key] as? NSNumber { return value.intValue }
        if let value = self[key] as? String, let parsed = Int(value) { return parsed }
        return def
    }

    func double(_ key: String, _ def: Double = 0) -> Double {
        if let value = self[key] as? NSNumber { return value.doubleValue }
        if let value = self[key] as? String, let parsed = Double(value) { return parsed }
        return def
    }

    func bool(_ key: String, _ def: Bool = false) -> Bool {
        if let value = self[key] as? NSNumber { return value.boolValue }
        if let value = self[key] as? Bool { return value }
        return def
    }

    func dict(_ key: String) -> [String: Any] {
        self[key] as? [String: Any] ?? [:]
    }

    func dictArray(_ key: String) -> [[String: Any]] {
        self[key] as? [[String: Any]] ?? []
    }

    func intArray(_ key: String) -> [Int] {
        (self[key] as? [Any] ?? []).map { item in
            if let n = item as? NSNumber { return n.intValue }
            return 0
        }
    }

    func doubleArray(_ key: String) -> [Double] {
        (self[key] as? [Any] ?? []).map { item in
            if let n = item as? NSNumber { return n.doubleValue }
            return 0
        }
    }
}

struct Caps {
    var hasCapabilities = false
    var ssb = false
    var cw = false
    var sam = false
    var nfm = false
    var air = false
    var oirt = false
    var polar = false
    var fmsi = false
    var decoder = false
    var iqSupported = false
    var iqComplex = false
    var sigBwOptions: [Int] = []
    var bands = ""
    var demods = ""
    var hasNet = false
    var netHttpPort = 0
    var netAudioHttp = ""
    var netAudioWs = ""
    var netRtpPush = false
    var netRtpPort = 0
    var netRtpFmt = ""

    init() {}
    init(_ d: [String: Any]) {
        hasCapabilities = d.bool("has_capabilities")
        ssb = d.bool("ssb")
        cw = d.bool("cw")
        sam = d.bool("sam")
        nfm = d.bool("nfm")
        air = d.bool("air")
        oirt = d.bool("oirt")
        polar = d.bool("polar")
        fmsi = d.bool("fmsi")
        decoder = d.bool("decoder")
        iqSupported = d.bool("iq_supported")
        iqComplex = d.bool("iq_complex")
        sigBwOptions = d.intArray("sig_bw_options")
        bands = d.str("bands")
        demods = d.str("demods")
        hasNet = d.bool("has_net")
        netHttpPort = d.int("net_http_port")
        netAudioHttp = d.str("net_audio_http")
        netAudioWs = d.str("net_audio_ws")
        netRtpPush = d.bool("net_rtp_push")
        netRtpPort = d.int("net_rtp_port")
        netRtpFmt = d.str("net_rtp_fmt")
    }
}

struct RdsInfo {
    var pi = -1
    var pty = -1
    var ecc = -1
    var tp = false
    var ta = false
    var ms = false
    var psReady = false
    var rtReady = false
    var ps = ""
    var rt = ""
    var ptyLabel = ""
    var eccEntity = ""
    var ctValid = false
    var ctLocal = ""
    var rtplusActive = false
    var rtplusTitle = ""
    var rtplusArtist = ""

    var hasAny: Bool {
        !ps.trimmingCharacters(in: .whitespaces).isEmpty ||
            !rt.trimmingCharacters(in: .whitespaces).isEmpty || pi >= 0 || pty >= 0
    }

    init() {}
    init(_ d: [String: Any]) {
        pi = d.int("pi", -1)
        pty = d.int("pty", -1)
        ecc = d.int("ecc", -1)
        tp = d.bool("tp")
        ta = d.bool("ta")
        ms = d.bool("ms")
        psReady = d.bool("ps_ready")
        rtReady = d.bool("rt_ready")
        ps = d.str("ps")
        rt = d.str("rt")
        ptyLabel = d.str("pty_label")
        eccEntity = d.str("ecc_entity")
        ctValid = d.bool("ct_valid")
        ctLocal = d.str("ct_local")
        rtplusActive = d.bool("rtplus_active")
        rtplusTitle = d.str("rtplus_title")
        rtplusArtist = d.str("rtplus_artist")
    }
}

struct ScanPoint: Identifiable {
    var id: Int { Int(freqKhz) }
    var freqKhz: Int = 0
    var level: Double = 0
}

struct ScanState {
    var active = false
    var isRepeat = false
    var maxHold = false
    var fromKhz = 87500
    var toKhz = 108000
    var stepKhz = 100
    var roundPoints = 0
    var totalPoints = 0
    var lastFreqKhz = 0
    var lastLevel = 0.0
    var hasPeak = false
    var peakFreqKhz = 0
    var peakLevel = 0.0
    var points: [ScanPoint] = []

    init() {}
    init(_ d: [String: Any]) {
        active = d.bool("active")
        isRepeat = d.bool("repeat")
        maxHold = d.bool("max_hold")
        fromKhz = d.int("from_khz", 87500)
        toKhz = d.int("to_khz", 108000)
        stepKhz = d.int("step_khz", 100)
        roundPoints = d.int("round_points")
        totalPoints = d.int("total_points")
        lastFreqKhz = d.int("last_freq_khz")
        lastLevel = d.double("last_level")
        hasPeak = d.bool("has_peak")
        let peak = d.dict("peak")
        peakFreqKhz = peak.int("freq_khz")
        peakLevel = peak.double("level")
        points = d.dictArray("points").map {
            ScanPoint(freqKhz: $0.int("freq_khz"), level: $0.double("level"))
        }
    }
}

struct DspMeta {
    var seq = 0
    var tap = ""
    var mode = ""
    var stream = false
    var block = -1
    var blocks = -1
    var tMs = 0
    var pairs = 0
    var fsHz = 0
    var centerHz = 0
    var inverted = false

    init() {}
    init(_ d: [String: Any]) {
        seq = d.int("seq")
        tap = d.str("tap")
        mode = d.str("mode")
        stream = d.bool("stream")
        block = d.int("block", -1)
        blocks = d.int("blocks", -1)
        tMs = d.int("t_ms")
        pairs = d.int("pairs")
        fsHz = d.int("fs_hz")
        centerHz = d.int("center_hz")
        inverted = d.bool("inverted")
    }
}

struct DspSummary {
    var valid = false
    var ok = 0
    var failed = 0
    var elapsedMs = 0
    var avgBlockMs = 0.0
    var blocks = 0

    init() {}
    init(_ d: [String: Any]) {
        valid = d.bool("valid")
        ok = d.int("ok")
        failed = d.int("failed")
        elapsedMs = d.int("elapsed_ms")
        avgBlockMs = d.double("avg_block_ms")
        blocks = d.int("blocks")
    }
}

struct DspStats {
    var blocksCompleted = 0
    var blocksShort = 0
    var chunksReceived = 0
    var chunksDropped = 0
    var orphanChunks = 0
    var seqGaps = 0
    var outOfOrderChunks = 0
    var malformedLines = 0
    var lastGapMs = 0.0
    var avgGapMs = 0.0
    var lastPeriodMs = 0.0
    var avgPeriodMs = 0.0
    var lastArrivalPeriodMs = 0.0
    var avgArrivalPeriodMs = 0.0
    var lastTMs = 0

    init() {}
    init(_ d: [String: Any]) {
        blocksCompleted = d.int("blocks_completed")
        blocksShort = d.int("blocks_short")
        chunksReceived = d.int("chunks_received")
        chunksDropped = d.int("chunks_dropped")
        orphanChunks = d.int("orphan_chunks")
        seqGaps = d.int("seq_gaps")
        outOfOrderChunks = d.int("out_of_order_chunks")
        malformedLines = d.int("malformed_lines")
        lastGapMs = d.double("last_gap_ms")
        avgGapMs = d.double("avg_gap_ms")
        lastPeriodMs = d.double("last_period_ms")
        avgPeriodMs = d.double("avg_period_ms")
        lastArrivalPeriodMs = d.double("last_arrival_period_ms")
        avgArrivalPeriodMs = d.double("avg_arrival_period_ms")
        lastTMs = d.int("last_t_ms")
    }
}

struct DspRingStatus {
    var requestPending = false
    var streamActive = false
    var lastRequestStream = false
    var requestedPairs = 128
    var requestedBlocks = 8
    var hasMeta = false
    var lastMeta = DspMeta()
    var hasLastBlock = false
    var lastBlockMeta = DspMeta()
    var lastBlockSamples = 0
    var lastBlockChunks = 0
    var lastBlockComplete = false
    var hasSummary = false
    var lastSummary = DspSummary()
    var stats = DspStats()
    var lastErrorCode = ""
    var lastErrorDetail = ""

    init() {}
    init(_ d: [String: Any]) {
        requestPending = d.bool("request_pending")
        streamActive = d.bool("stream_active")
        lastRequestStream = d.bool("last_request_stream")
        requestedPairs = d.int("requested_pairs", 128)
        requestedBlocks = d.int("requested_blocks", 8)
        hasMeta = d.bool("has_meta")
        lastMeta = DspMeta(d.dict("last_meta"))
        hasLastBlock = d.bool("has_last_block")
        lastBlockMeta = DspMeta(d.dict("last_block_meta"))
        lastBlockSamples = d.int("last_block_samples")
        lastBlockChunks = d.int("last_block_chunks")
        lastBlockComplete = d.bool("last_block_complete")
        hasSummary = d.bool("has_summary")
        lastSummary = DspSummary(d.dict("last_summary"))
        stats = DspStats(d.dict("stats"))
        lastErrorCode = d.str("last_error_code")
        lastErrorDetail = d.str("last_error_detail")
    }
}

struct DspSpectrum {
    var hasFrame = false
    var hasMeta = false
    var dataRows = 0
    var gapRows = 0
    var blocksAnalyzed = 0
    var blocksSkipped = 0
    var sampleMs = 0.0
    var lastPeriodMs = 0.0
    var avgPeriodMs = 0.0
    var lastGapMs = 0.0
    var avgGapMs = 0.0
    var lastArrivalPeriodMs = 0.0
    var centerHz = 0.0
    var inverted = false
    var dspRingIq = false
    var fftSize = 128
    var fftDetailSize = 512
    var fftPairs = 128
    var sampleRate = 0.0
    var minFreqHz = 0.0
    var maxFreqHz = 0.0
    var peakDb = 0.0
    var peakFreqHz = 0.0
    var displayPeakDb = 7.6
    var peakSnrDb = 0.0
    var profilePoints = 0
    var profileMinFreqHz = -20000.0
    var profileMaxFreqHz = 20000.0
    var autoMinDb = -110.0
    var autoMaxDb = 0.0
    var noiseFloorDb = -120.0
    var snrMinDb = 1.5
    var snrMaxDb = 36.0
    var waterfallRows = 0
    var waterfallCols = 0
    var frequencies: [Double] = []
    var bins: [Double] = []
    var snrBins: [Double] = []
    var profile: [Int] = []
    var gapFlags: [Int] = []
    var meta = DspMeta()

    init() {}
    init(_ d: [String: Any]) {
        hasFrame = d.bool("has_frame")
        hasMeta = d.bool("has_meta")
        dataRows = d.int("data_rows")
        gapRows = d.int("gap_rows")
        blocksAnalyzed = d.int("blocks_analyzed")
        blocksSkipped = d.int("blocks_skipped")
        sampleMs = d.double("sample_ms")
        lastPeriodMs = d.double("last_period_ms")
        avgPeriodMs = d.double("avg_period_ms")
        lastGapMs = d.double("last_gap_ms")
        avgGapMs = d.double("avg_gap_ms")
        lastArrivalPeriodMs = d.double("last_arrival_period_ms")
        centerHz = d.double("center_hz")
        inverted = d.bool("inverted")
        dspRingIq = d.bool("dsp_ring_iq")
        fftSize = d.int("fft_size", 128)
        fftDetailSize = d.int("fft_detail_size", 512)
        fftPairs = d.int("fft_pairs", 128)
        sampleRate = d.double("sample_rate")
        minFreqHz = d.double("min_freq_hz")
        maxFreqHz = d.double("max_freq_hz")
        peakDb = d.double("peak_db")
        peakFreqHz = d.double("peak_freq_hz")
        displayPeakDb = d.double("display_peak_db", 7.6)
        peakSnrDb = d.double("peak_snr_db")
        profilePoints = d.int("profile_points")
        profileMinFreqHz = d.double("profile_min_freq_hz", -20000)
        profileMaxFreqHz = d.double("profile_max_freq_hz", 20000)
        autoMinDb = d.double("auto_min_db", -110)
        autoMaxDb = d.double("auto_max_db", 0)
        noiseFloorDb = d.double("noise_floor_db", -120)
        snrMinDb = d.double("snr_min_db", 1.5)
        snrMaxDb = d.double("snr_max_db", 36.0)
        waterfallRows = d.int("waterfall_rows")
        waterfallCols = d.int("waterfall_cols")
        frequencies = d.doubleArray("frequencies")
        bins = d.doubleArray("bins")
        snrBins = d.doubleArray("snr_bins")
        profile = d.intArray("profile")
        gapFlags = d.intArray("gap_flags")
        meta = DspMeta(d.dict("meta"))
    }
}

struct NetAudioState {
    var mode = "none"
    var running = false
    var connected = false
    var sampleRate = 48000
    var channels = 2
    var packetsReceived = 0
    var packetsLost = 0
    var droppedPackets = 0
    var badPackets = 0
    var framesReceived = 0
    var bufferOverruns = 0
    var bufferedFrames = 0
    var serverBitrateKbps = 0
    var codec = ""
    var takenOver = false
    var boundRtpPort = 0
    var endpoint = ""
    var lastError = ""

    var bitrateKbps: Int {
        if connected && serverBitrateKbps > 0 { return serverBitrateKbps }
        guard connected, sampleRate > 0, channels > 0 else { return 0 }
        return sampleRate * channels * 16 / 1000
    }

    var bufferMs: Int {
        guard sampleRate > 0 else { return 0 }
        return Int((Double(bufferedFrames) * 1000.0 / Double(sampleRate)).rounded())
    }

    var protocolLabel: String {
        switch mode {
        case "ws_pull": return codec == "pcm" ? "WS PCM" : "WS ADPCM"
        case "http_pull": return "HTTP Pull"
        case "rtp_push": return "RTP Push"
        default: return "—"
        }
    }

    init() {}
    init(_ d: [String: Any]) {
        mode = d.str("mode", "none")
        running = d.bool("running")
        connected = d.bool("connected")
        sampleRate = d.int("sample_rate", 48000)
        channels = d.int("channels", 2)
        packetsReceived = d.int("packets_received")
        packetsLost = d.int("packets_lost")
        droppedPackets = d.int("dropped_packets")
        badPackets = d.int("bad_packets")
        framesReceived = d.int("frames_received")
        bufferOverruns = d.int("buffer_overruns")
        bufferedFrames = d.int("buffered_frames")
        serverBitrateKbps = d.int("bitrate_kbps")
        codec = d.str("codec")
        takenOver = d.bool("taken_over")
        boundRtpPort = d.int("bound_rtp_port")
        endpoint = d.str("endpoint")
        lastError = d.str("last_error")
    }
}

struct BandwidthOption: Identifiable {
    var id: Int { value }
    var value: Int
    var label: String
}

struct FavoriteItem: Identifiable {
    var id: String
    var name: String
    var category: String
    var freqKhz: Int
    var demod: String
    var bandwidth: Int
}

struct ServerProfile: Identifiable, Equatable {
    var id: String
    var name: String
    var host: String
    var port: Int
    var password: String
    var guestOnly: Bool
    var autoReconnect: Bool
    var note: String
    var audioMode: String
    var audioStreamURL: String
    var rtpPort: Int
    var lastRttMs: Int
    var lastConnectedMs: Int
}

struct SpectrumRoute {
    var selection = "auto"
    var effectiveSource = "audio_fft"
    var isAuto = true
    var allowTapToTune = false
    var needsAudioPlayback = false
    var fallbackReason = "none"
    var usesDirectIfIq = false
    var usesUsbIq = false
    var hasDirectIfIq = false
    var hasUsbIq = false
    var hasAudioFft = false

    init() {}
    init(_ d: [String: Any]) {
        selection = d.str("selection", "auto")
        effectiveSource = d.str("effective_source", "audio_fft")
        isAuto = d.bool("is_auto", true)
        allowTapToTune = d.bool("allow_tap_to_tune")
        needsAudioPlayback = d.bool("needs_audio_playback")
        fallbackReason = d.str("fallback_reason", "none")
        usesDirectIfIq = d.bool("uses_direct_if_iq")
        usesUsbIq = d.bool("uses_usb_iq")
        hasDirectIfIq = d.bool("has_direct_if_iq")
        hasUsbIq = d.bool("has_usb_iq")
        hasAudioFft = d.bool("has_audio_fft")
    }

    var isDirectIf: Bool { effectiveSource == "direct_if_40k" }
    var isAudioFft: Bool { effectiveSource == "audio_fft" }
    var isUsbIq: Bool { effectiveSource == "usb_iq_48k" }
    var isAudioIq: Bool { effectiveSource == "audio_iq" }
}

struct Snapshot {
    var connected = false
    var sessionReady = false
    var connPhase = "disconnected"
    var transportKind = "none"
    var authRole = "owner"
    var endpointLabel = ""
    var activeProfileId = ""
    var rttMs = -1
    var reconnectAttempt = 0
    var lastError = ""
    var lastErrorCode = ""
    var lastErrorDetail = ""
    var protocolMode = "probing"
    var hasCapabilities = false
    var chipModel = ""
    var chipVersion = 0
    var boardId = ""
    var firmwareVersion = ""
    var band = "FM"
    var demod = "WFM"
    var demodAtom = "wfm"
    var rawMode = "off"
    var freqKhz = 0
    var freqHz = 0
    var stepKhz = 0
    var stepHz = 0
    var fine10hz = 0
    var volume = 0
    var deemphasis = 0
    var agc = 0
    var bandwidth = 0
    var bandwidthHz = 0
    var bwKhz = 0
    var squelch = 0
    var outputMode = 0
    var antenna = 0
    var eqEnabled = false
    var imsEnabled = false
    var nrEnabled = false
    var noMuteTuning = false
    var samSide = 0
    var polarMode = 0
    var ssbAgcFast = false
    var autoSquelch = false
    var dxScan = false
    var scanHold = 0
    var stereo = "mono"
    var hasLevel = false
    var levelDbf = 0.0
    var hasSnr = false
    var snrDb = 0.0
    var wam = 0
    var usn = 0
    var caps = Caps()
    var rds = RdsInfo()
    var scan = ScanState()
    var dsp = DspRingStatus()
    var dspSpec = DspSpectrum()
    var audioSpec = DspSpectrum()
    var spectrumRoute = SpectrumRoute()
    var netAudio = NetAudioState()
    var bandwidthOptions: [BandwidthOption] = []
    var favorites: [FavoriteItem] = []
    var servers: [ServerProfile] = []

    var isReady: Bool { connected && sessionReady }
    var isExtended: Bool { protocolMode == "extended" }
    var isGuest: Bool { authRole == "guest" }
    var canControl: Bool { isReady && !isGuest }

    var isStereo: Bool { stereo.hasPrefix("stereo") }
    var isForcedMono: Bool { stereo == "forced mono" || stereo == "stereo (forced mono)" || outputMode == 1 }

    var effectiveFreqHz: Int { freqHz > 0 ? freqHz : freqKhz * 1000 }

    var frequencyText: String {
        let hz = effectiveFreqHz
        guard hz > 0 else { return "--" }
        switch band.uppercased() {
        case "FM", "OIRT", "AIR":
            return String(format: "%.3f", Double(hz) / 1_000_000.0)
        case "LW", "MW":
            if hz % 1000 == 0 { return String(hz / 1000) }
            return Self.trimmed(Double(hz) / 1000.0, digits: 1)
        default:
            // 短波在高频段以 MHz 显示，读数更符合接收机惯例（如 14.074 MHz）
            if hz >= 1_000_000 {
                return String(format: "%.3f", Double(hz) / 1_000_000.0)
            }
            if hz % 1000 == 0 { return String(hz / 1000) }
            return Self.trimmed(Double(hz) / 1000.0, digits: 3)
        }
    }

    var frequencyUnit: String {
        switch band.uppercased() {
        case "FM", "OIRT", "AIR": return "MHz"
        case "LW", "MW": return "kHz"
        default: return effectiveFreqHz >= 1_000_000 ? "MHz" : "kHz"
        }
    }

    var frequencyCompactText: String {
        let hz = effectiveFreqHz
        if hz <= 0 { return "--" }
        let mhz = Double(hz) / 1_000_000.0
        if band.uppercased() == "FM" || band.uppercased() == "OIRT" || band.uppercased() == "AIR" ||
            hz >= 1_000_000 {
            return String(format: "%.3f MHz", mhz)
        }
        if hz % 1000 == 0 { return "\(hz / 1000) kHz" }
        return String(format: "%.3f kHz", Double(hz) / 1000.0)
    }

    var modeBadgeText: String {
        if rawMode != "off" { return rawMode.uppercased() }
        return demod.uppercased()
    }

    var protocolBadgeText: String {
        switch protocolMode {
        case "extended": return "Extended"
        case "standard_xdr": return "Legacy"
        default: return "Probing"
        }
    }

    var chipBadgeText: String {
        chipModel.isEmpty ? "TEF668x" : chipModel
    }

    var isExtFrequency: Bool {
        let hz = effectiveFreqHz
        return hz > 0 && (hz < 144_000 || (hz > 27_000_000 && hz < 46_000_000) ||
            (hz >= 46_000_000 && hz < 64_000_000) || hz > 137_000_000)
    }

    static func compactFrequencyLabel(hz: Int, band: String) -> String {
        guard hz > 0 else { return "--" }
        switch band.uppercased() {
        case "FM", "OIRT", "AIR":
            return String(format: "%.3f MHz", Double(hz) / 1_000_000.0)
        case "LW", "MW":
            if hz % 1000 == 0 { return "\(hz / 1000) kHz" }
            return String(format: "%.1f kHz", Double(hz) / 1000.0)
        default:
            if hz >= 1_000_000 { return String(format: "%.3f MHz", Double(hz) / 1_000_000.0) }
            if hz % 1000 == 0 { return "\(hz / 1000) kHz" }
            return String(format: "%.3f kHz", Double(hz) / 1000.0)
        }
    }

    static func trimmed(_ value: Double, digits: Int) -> String {
        var text = String(format: "%.\(digits)f", value)
        while text.hasSuffix("0") { text.removeLast() }
        if text.hasSuffix(".") { text.removeLast() }
        return text
    }

    static func stepOptions(for band: String) -> [(hz: Int, label: String)] {
        switch band.uppercased() {
        case "LW", "MW":
            return [(1000, "1k"), (9000, "9k"), (10000, "10k")]
        case "SW":
            return [(1000, "1k"), (5000, "5k"), (10000, "10k")]
        case "AIR":
            return [(8330, "8.33k"), (25000, "25k"), (50000, "50k")]
        default:
            return [(10000, "10k"), (50000, "50k"), (100000, "100k")]
        }
    }

    static func adaptiveStep(for band: String) -> Int {
        switch band.uppercased() {
        case "LW", "MW": return 9000
        case "SW": return 5000
        case "AIR": return 25000
        default: return 100000
        }
    }

    static func inferBand(for freqHz: Int) -> String {
        if freqHz < 520_000 { return "LW" }
        if freqHz < 1_711_000 { return "MW" }
        if freqHz < 30_000_000 { return "SW" }
        if freqHz >= 108_000_000 && freqHz <= 137_000_000 { return "AIR" }
        return "FM"
    }

    static func clampFrequency(_ hz: Int, band: String, extended: Bool) -> Int {
        if extended {
            if hz < 5000 { return 5000 }
            if hz > 327_100_000 { return 327_100_000 }
            if hz > 32_766_000 && hz < 46_000_000 {
                return hz < 39_383_000 ? 32_766_000 : 46_000_000
            }
            return hz
        }
        switch band.uppercased() {
        case "LW": return min(max(hz, 144_000), 519_000)
        case "MW": return min(max(hz, 520_000), 1_710_000)
        case "SW": return min(max(hz, 1_711_000), 27_000_000)
        case "OIRT": return min(max(hz, 65_000_000), 74_000_000)
        case "AIR": return min(max(hz, 108_000_000), 137_000_000)
        default: return min(max(hz, 64_000_000), 108_000_000)
        }
    }

    init() {}

    init(_ d: [String: Any]) {
        connected = d.bool("connected")
        sessionReady = d.bool("session_ready")
        connPhase = d.str("conn_phase", "disconnected")
        transportKind = d.str("transport_kind", "none")
        authRole = d.str("auth_role", "owner")
        endpointLabel = d.str("endpoint_label")
        activeProfileId = d.str("active_profile_id")
        rttMs = d.int("rtt_ms", -1)
        reconnectAttempt = d.int("reconnect_attempt")
        lastError = d.str("last_error")
        lastErrorCode = d.str("last_error_code")
        lastErrorDetail = d.str("last_error_detail")
        protocolMode = d.str("protocol_mode", "probing")
        hasCapabilities = d.bool("has_capabilities")
        chipModel = d.str("chip_model")
        chipVersion = d.int("chip_version")
        boardId = d.str("board_id")
        firmwareVersion = d.str("firmware_version")
        band = d.str("band", "FM")
        demod = d.str("demod", "WFM")
        demodAtom = d.str("demod_atom", "wfm")
        rawMode = d.str("raw_mode", "off")
        freqKhz = d.int("freq_khz")
        freqHz = d.int("freq_hz")
        stepKhz = d.int("step_khz")
        stepHz = d.int("step_hz")
        fine10hz = d.int("fine_10hz")
        volume = d.int("volume")
        deemphasis = d.int("deemphasis")
        agc = d.int("agc")
        bandwidth = d.int("bandwidth")
        bandwidthHz = d.int("bandwidth_hz")
        bwKhz = d.int("bw_khz")
        squelch = d.int("squelch")
        outputMode = d.int("output_mode")
        antenna = d.int("antenna")
        eqEnabled = d.bool("eq_enabled")
        imsEnabled = d.bool("ims_enabled")
        nrEnabled = d.bool("nr_enabled")
        noMuteTuning = d.bool("no_mute_tuning")
        samSide = d.int("sam_side")
        polarMode = d.int("polar_mode")
        ssbAgcFast = d.bool("ssb_agc_fast")
        autoSquelch = d.bool("auto_squelch")
        dxScan = d.bool("dx_scan")
        scanHold = d.int("scan_hold")
        stereo = d.str("stereo", "mono")
        hasLevel = d.bool("has_level")
        levelDbf = d.double("level_dbf")
        hasSnr = d.bool("has_snr")
        snrDb = d.double("snr_db")
        wam = d.int("wam")
        usn = d.int("usn")
        caps = Caps(d.dict("caps"))
        rds = RdsInfo(d.dict("rds"))
        scan = ScanState(d.dict("scan"))
        dsp = DspRingStatus(d.dict("dsp"))
        dspSpec = DspSpectrum(d.dict("dsp_spectrum"))
        audioSpec = DspSpectrum(d.dict("audio_spectrum"))
        spectrumRoute = SpectrumRoute(d.dict("spectrum_route"))
        netAudio = NetAudioState(d.dict("net_audio"))
        bandwidthOptions = d.dictArray("bandwidth_options").compactMap { item in
            BandwidthOption(value: item.int("value"), label: item.str("label"))
        }
        favorites = d.dictArray("favorites").map { item in
            FavoriteItem(id: item.str("id"), name: item.str("name"),
                         category: item.str("category"), freqKhz: item.int("freq_khz"),
                         demod: item.str("demod"), bandwidth: item.int("bandwidth"))
        }
        servers = d.dictArray("servers").map { item in
            ServerProfile(id: item.str("id"), name: item.str("name"),
                          host: item.str("host"), port: item.int("port", 7373),
                          password: item.str("password"), guestOnly: item.bool("guest_only"),
                          autoReconnect: item.bool("auto_reconnect", true),
                          note: item.str("note"), audioMode: item.str("audio_mode", "none"),
                          audioStreamURL: item.str("audio_stream_url"),
                          rtpPort: item.int("rtp_port", 5004),
                          lastRttMs: item.int("last_rtt_ms", -1),
                          lastConnectedMs: item.int("last_connected_ms"))
        }
    }
}
