import SwiftUI

// MARK: - 通用紧凑按钮（主视窗工具条复用）

struct CompactActionButton: View {
    let title: String
    let icon: String
    var tint: Color = Theme.accent
    var active: Bool = false
    var enabled: Bool = true
    let action: () -> Void

    var body: some View {
        Button(action: action) {
            HStack(spacing: 3) {
                Image(systemName: icon)
                    .font(.system(size: 9.5, weight: .bold))
                Text(title)
                    .font(.system(size: 10.5, weight: .semibold, design: .rounded))
                    .lineLimit(1)
                    .minimumScaleFactor(0.7)
            }
            .foregroundStyle(tint)
            .padding(.horizontal, 8)
            .frame(height: 28)
            .background(RoundedRectangle(cornerRadius: 8, style: .continuous).fill(tint.opacity(active ? 0.26 : 0.12)))
            .overlay(RoundedRectangle(cornerRadius: 8, style: .continuous).strokeBorder(tint.opacity(active ? 0.78 : 0.36), lineWidth: 0.8))
        }
        .buttonStyle(.plain)
        .fixedSize(horizontal: true, vertical: false)
        .disabled(!enabled)
        .opacity(enabled ? 1 : 0.45)
    }
}

struct CompactIconButton: View {
    let icon: String
    var tint: Color = Theme.textPrimary
    var active: Bool = false
    var enabled: Bool = true
    let action: () -> Void

    var body: some View {
        Button(action: action) {
            Image(systemName: icon)
                .font(.system(size: 12, weight: .semibold))
                .foregroundStyle(tint)
                .frame(width: 28, height: 28)
                .background(RoundedRectangle(cornerRadius: 8, style: .continuous)
                    .fill(active ? tint.opacity(0.22) : Theme.surface2))
                .overlay(RoundedRectangle(cornerRadius: 8, style: .continuous)
                    .strokeBorder(active ? tint.opacity(0.65) : Theme.stroke, lineWidth: 0.8))
        }
        .buttonStyle(.plain)
        .disabled(!enabled)
        .opacity(enabled ? 1 : 0.45)
    }
}

// MARK: - IQ 频率轴与状态展示

struct IqPlotMetrics {
    let centerHz: Double
    let halfHz: Double
    let bandwidthHz: Double
    let tuneRatio: Double
    /// 音频频谱（AF）模式：0–16 kHz 线性轴，无中心红线/通带，禁止点击调台。
    let isAudioFft: Bool
    let audioMaxHz: Double

    init(spec: DspSpectrum, tunedHz: Int, bandwidthHz: Int, audioFft: Bool = false) {
        isAudioFft = audioFft
        audioMaxHz = 16000.0
        if audioFft {
            centerHz = 0
            halfHz = 8000.0
            self.bandwidthHz = 0
            tuneRatio = 0
            return
        }
        let fs = spec.sampleRate > 0 ? spec.sampleRate : Double(spec.meta.fsHz)
        if spec.dspRingIq && spec.profilePoints == 501 {
            halfHz = 20000.0
        } else {
            halfHz = fs > 1000 ? min(20000.0, fs * 0.5) : 20000.0
        }
        if spec.centerHz > 0 {
            centerHz = spec.centerHz
        } else if spec.meta.centerHz > 0 {
            centerHz = Double(spec.meta.centerHz)
        } else {
            centerHz = 0
        }
        self.bandwidthHz = bandwidthHz > 0 ? Double(bandwidthHz) : 6000.0
        if centerHz > 0 {
            let offset = tunedHz > 0 ? Double(tunedHz) - centerHz : 0
            tuneRatio = min(max(0.5 + offset / (2.0 * halfHz), 0), 1)
        } else {
            tuneRatio = 0.5
        }
    }

    var labels: [String] {
        if isAudioFft {
            return ["0", "4k", "8k", "12k", "16k"]
        }
        if centerHz > 0 {
            return (0...4).map { i in
                let f = centerHz - halfHz + (2.0 * halfHz) * Double(i) / 4.0
                return String(format: "%.0f", f / 1000.0)
            }
        }
        return ["-20k", "-10k", "0", "+10k", "+20k"]
    }

    func frequencyHz(atRatio ratio: Double) -> Int? {
        guard !isAudioFft, centerHz > 0 else { return nil }
        let offset = (ratio - 0.5) * 2.0 * halfHz
        return Int((centerHz + offset).rounded())
    }
}

@MainActor
enum SpectrumRoutePresenter {
    static func badgeKey(_ route: SpectrumRoute) -> String {
        if route.isAuto {
            if route.isDirectIf { return "route_badge_auto_direct" }
            if route.isAudioFft { return "route_badge_auto_audio" }
            if route.isUsbIq { return "route_badge_auto_usb" }
            return "route_badge_auto_audio"
        }
        if route.isDirectIf { return "route_badge_manual_direct" }
        if route.isUsbIq { return "route_badge_manual_usb" }
        if route.isAudioIq { return "route_badge_manual_audio_iq" }
        return "route_badge_manual_audio"
    }

    static func fallbackKey(_ reason: String) -> String? {
        switch reason {
        case "direct_if_unsupported": return "route_fallback_direct_unsupported"
        case "usb_iq_unsupported": return "route_fallback_usb_unsupported"
        case "audio_fft_unsupported": return "route_fallback_audio_unsupported"
        case "audio_iq_unsupported": return "route_fallback_audio_iq_unsupported"
        default: return nil
        }
    }
}

@MainActor
enum IqStatusPresenter {
    static func errorText(_ vm: RadioViewModel) -> String {
        let code = vm.snap.dsp.lastErrorCode
        let detail = vm.snap.dsp.lastErrorDetail
        if !code.isEmpty && !detail.isEmpty { return "\(code): \(detail)" }
        if !code.isEmpty { return code }
        return detail
    }

    static func badge(_ vm: RadioViewModel, _ loc: LocalizationManager) -> String {
        if vm.iqLiveRunning || vm.iqStreamActive { return loc.t("iq_status_live_badge") }
        if vm.iqPendingActive || vm.iqSnapshotActive { return loc.t("iq_status_snap_badge") }
        return loc.t("iq_status_paused_badge")
    }

    static func color(_ vm: RadioViewModel) -> Color {
        if vm.iqLiveRunning || vm.iqStreamActive { return Theme.green }
        if vm.iqPendingActive || vm.iqSnapshotActive { return Theme.accent }
        return Theme.muted
    }

    static func ringTap(_ vm: RadioViewModel) -> String {
        let tap = vm.snap.dsp.hasMeta ? vm.snap.dsp.lastMeta.tap : vm.snap.dspSpec.meta.tap
        return tap.isEmpty ? "dsp_ring" : tap
    }
}

struct IqTunePreviewBadge: View {
    @EnvironmentObject var vm: RadioViewModel
    @EnvironmentObject var loc: LocalizationManager
    let hz: Int

    var body: some View {
        Text(loc.f("toast_tuned_to", Snapshot.compactFrequencyLabel(hz: hz, band: vm.snap.band)))
            .font(.system(size: 11, weight: .bold, design: .monospaced))
            .foregroundStyle(Theme.amber)
            .padding(.horizontal, 8)
            .padding(.vertical, 3)
            .background(Capsule().fill(Theme.surface.opacity(0.94)))
            .overlay(Capsule().strokeBorder(Theme.amber.opacity(0.55), lineWidth: 0.8))
    }
}

// MARK: - 频谱绘制（自适应噪底 + 固定 SNR 色带 + 通带阴影 + 中心红线）

struct IqSpectrumCanvas: View {
    let spec: DspSpectrum
    let metrics: IqPlotMetrics
    private let inset: CGFloat = 8

    var body: some View {
        Canvas { context, size in
            draw(context: &context, size: size)
        }
    }

    private func draw(context: inout GraphicsContext, size: CGSize) {
        let plot = CGRect(x: inset, y: 5,
                          width: max(size.width - inset * 2, 1),
                          height: max(size.height - 10, 1))
        for i in 0...3 {
            let y = plot.minY + plot.height * CGFloat(i) / 3.0
            var path = Path()
            path.move(to: CGPoint(x: plot.minX, y: y))
            path.addLine(to: CGPoint(x: plot.maxX, y: y))
            context.stroke(path, with: .color(Theme.spectrumGrid), lineWidth: 0.8)
        }
        for i in 0...4 {
            let x = plot.minX + plot.width * CGFloat(i) / 4.0
            var path = Path()
            path.move(to: CGPoint(x: x, y: plot.minY))
            path.addLine(to: CGPoint(x: x, y: plot.maxY))
            context.stroke(path, with: .color(Theme.spectrumGrid), lineWidth: 0.8)
        }

        let tuneX = plot.minX + plot.width * CGFloat(metrics.tuneRatio)

        if !metrics.isAudioFft {
            // 当前滤波带宽半透明通带阴影（中心 ±bw/2）
            let bwRatio = metrics.bandwidthHz / (2.0 * metrics.halfHz)
            let passHalfW = plot.width * CGFloat(bwRatio * 0.5)
            if passHalfW > 0.5 {
                let x0 = max(plot.minX, tuneX - passHalfW)
                let x1 = min(plot.maxX, tuneX + passHalfW)
                if x1 > x0 {
                    let rect = CGRect(x: x0, y: plot.minY, width: x1 - x0, height: plot.height)
                    context.fill(Path(rect), with: .color(Theme.accent.opacity(0.15)))
                }
            }

            var centerLine = Path()
            centerLine.move(to: CGPoint(x: tuneX, y: plot.minY))
            centerLine.addLine(to: CGPoint(x: tuneX, y: plot.maxY))
            context.stroke(centerLine, with: .color(Color.red.opacity(0.85)), lineWidth: 1.2)
        }

        if !metrics.isAudioFft && spec.dspRingIq && spec.profile.count == 501 {
            drawWebParityProfile(context: &context, plot: plot)
            return
        }

        let values = spec.snrBins.count == spec.bins.count
            ? spec.snrBins
            : spec.bins.map { $0 - spec.noiseFloorDb }
        guard values.count >= 2 else { return }
        let freqs = spec.frequencies
        let minSnr = spec.snrMinDb
        let maxSnr = spec.snrMaxDb > minSnr + 6 ? spec.snrMaxDb : minSnr + 34.5
        let span = max(maxSnr - minSnr, 1)

        var points: [CGPoint] = []
        points.reserveCapacity(values.count)
        var peakPoint = CGPoint(x: tuneX, y: plot.maxY)
        var peakValue = -Double.greatestFiniteMagnitude
        for (index, value) in values.enumerated() {
            let f: Double
            let x: CGFloat
            if metrics.isAudioFft {
                f = index < freqs.count
                    ? freqs[index]
                    : Double(index) / Double(max(values.count - 1, 1)) * metrics.audioMaxHz
                guard f >= 0, f <= metrics.audioMaxHz * 1.005 else { continue }
                x = plot.minX + plot.width * CGFloat(min(max(f / metrics.audioMaxHz, 0), 1))
            } else {
                f = index < freqs.count
                    ? freqs[index]
                    : (Double(index) / Double(values.count - 1) - 0.5) * 2.0 * metrics.halfHz
                guard abs(f) <= metrics.halfHz * 1.02 else { continue }
                x = plot.midX + plot.width * CGFloat(f / (2.0 * metrics.halfHz))
            }
            let ratio = CGFloat(min(max((value - minSnr) / span, 0), 1))
            let y = plot.maxY - plot.height * ratio
            let p = CGPoint(x: x, y: y)
            points.append(p)
            if value > peakValue {
                peakValue = value
                peakPoint = p
            }
        }
        guard points.count >= 2 else { return }

        var line = Path()
        line.move(to: points[0])
        for p in points.dropFirst() { line.addLine(to: p) }
        var area = Path()
        area.move(to: CGPoint(x: points[0].x, y: plot.maxY))
        for p in points { area.addLine(to: p) }
        area.addLine(to: CGPoint(x: points[points.count - 1].x, y: plot.maxY))
        area.closeSubpath()
        context.fill(area, with: .linearGradient(
            Gradient(colors: [Theme.accent.opacity(0.30), Theme.accent.opacity(0.02)]),
            startPoint: CGPoint(x: 0, y: plot.minY),
            endPoint: CGPoint(x: 0, y: plot.maxY)))
        context.stroke(line, with: .color(Theme.accent), lineWidth: 1.5)

        let dot = Path(ellipseIn: CGRect(x: peakPoint.x - 2.5, y: peakPoint.y - 2.5,
                                         width: 5, height: 5))
        context.fill(dot, with: .color(Theme.amber))
    }

    /// 直接消费 core 输出的 501 点归一化曲线（-20 kHz ~ +20 kHz，80 Hz/点，0~255）。
    private func drawWebParityProfile(context: inout GraphicsContext, plot: CGRect) {
        let profile = spec.profile
        guard profile.count == 501 else { return }
        var points: [CGPoint] = []
        points.reserveCapacity(501)
        var peakIndex = 0
        var peakValue = -1
        for i in 0..<501 {
            let value = min(max(profile[i], 0), 255)
            if value > peakValue {
                peakValue = value
                peakIndex = i
            }
            let x = plot.minX + plot.width * CGFloat(i) / 500.0
            let y = plot.maxY - plot.height * CGFloat(value) / 255.0
            points.append(CGPoint(x: x, y: y))
        }
        guard points.count >= 2 else { return }
        var line = Path()
        line.move(to: points[0])
        for p in points.dropFirst() { line.addLine(to: p) }
        var area = Path()
        area.move(to: CGPoint(x: points[0].x, y: plot.maxY))
        for p in points { area.addLine(to: p) }
        area.addLine(to: CGPoint(x: points[points.count - 1].x, y: plot.maxY))
        area.closeSubpath()
        context.fill(area, with: .linearGradient(
            Gradient(colors: [Theme.accent.opacity(0.30), Theme.accent.opacity(0.02)]),
            startPoint: CGPoint(x: 0, y: plot.minY),
            endPoint: CGPoint(x: 0, y: plot.maxY)))
        context.stroke(line, with: .color(Theme.accent), lineWidth: 1.5)
        let peakPoint = points[peakIndex]
        let dot = Path(ellipseIn: CGRect(x: peakPoint.x - 2.5, y: peakPoint.y - 2.5,
                                         width: 5, height: 5))
        context.fill(dot, with: .color(Theme.amber))
    }
}

struct IqFrequencyScaleRow: View {
    let metrics: IqPlotMetrics

    var body: some View {
        let labels = metrics.labels
        HStack(spacing: 0) {
            ForEach(Array(labels.enumerated()), id: \.offset) { index, label in
                Text(label)
                    .font(.system(size: 9, weight: .medium, design: .monospaced))
                    .foregroundStyle(Theme.muted)
                    .frame(maxWidth: .infinity,
                           alignment: index == 0 ? .leading : (index == labels.count - 1 ? .trailing : .center))
            }
        }
        .padding(.horizontal, 8)
        .frame(height: 12)
    }
}

struct IqWaterfallPanel: View {
    @EnvironmentObject var vm: RadioViewModel
    @EnvironmentObject var loc: LocalizationManager
    @Environment(\.colorScheme) private var colorScheme
    let metrics: IqPlotMetrics
    private let inset: CGFloat = 8

    var body: some View {
        GeometryReader { geo in
            let plotW = max(geo.size.width - inset * 2, 1)
            ZStack(alignment: .topLeading) {
                RoundedRectangle(cornerRadius: 10, style: .continuous)
                    .fill(Theme.surface3)
                if let image = colorScheme == .dark ? vm.activeWaterfallImageDark : vm.activeWaterfallImageLight {
                    Image(decorative: image, scale: 1)
                        .resizable()
                        .interpolation(.medium)
                        .frame(width: plotW, height: geo.size.height, alignment: .top)
                        .clipped()
                        .offset(x: inset, y: 0)
                    if !metrics.isAudioFft {
                        Path { path in
                            let x = inset + plotW * CGFloat(metrics.tuneRatio)
                            path.move(to: CGPoint(x: x, y: 0))
                            path.addLine(to: CGPoint(x: x, y: geo.size.height))
                        }
                        .stroke(Color.red.opacity(0.82), lineWidth: 1.1)
                    }
                } else {
                    Text(loc.t("iq_no_waterfall"))
                        .font(.system(size: 11, weight: .medium, design: .rounded))
                        .foregroundStyle(Theme.muted)
                        .frame(width: geo.size.width, height: geo.size.height)
                }
            }
            .clipShape(RoundedRectangle(cornerRadius: 10, style: .continuous))
        }
        .overlay(
            RoundedRectangle(cornerRadius: 10, style: .continuous)
                .strokeBorder(Theme.stroke, lineWidth: 0.6)
        )
    }
}

// MARK: - 频谱/瀑布点击与拖动调台（防抖发送，拖动时显示目标频率）

struct IqTuneGestureModifier: ViewModifier {
    @EnvironmentObject var vm: RadioViewModel
    let metrics: IqPlotMetrics
    let inset: CGFloat
    var enabled: Bool = true
    @State private var active = false

    func body(content: Content) -> some View {
        content
            .overlay(
                GeometryReader { geo in
                    if enabled && !metrics.isAudioFft {
                        Color.clear
                            .contentShape(Rectangle())
                            .gesture(
                                DragGesture(minimumDistance: 0, coordinateSpace: .local)
                                    .onChanged { value in
                                        guard let hz = targetHz(x: value.location.x, width: geo.size.width) else { return }
                                        active = true
                                        vm.previewIqTune(hz)
                                        vm.commitIqTune(hz, immediate: false)
                                    }
                                    .onEnded { value in
                                        guard let hz = targetHz(x: value.location.x, width: geo.size.width) else { return }
                                        active = true
                                        vm.previewIqTune(hz)
                                        vm.commitIqTune(hz, immediate: true)
                                    }
                            )
                    }
                }
            )
            .overlay(alignment: .top) {
                if active, let hz = vm.iqTunePreviewHz {
                    IqTunePreviewBadge(hz: hz)
                        .padding(.top, 6)
                }
            }
            .onChange(of: vm.iqTunePreviewHz) { value in
                if value == nil { active = false }
            }
    }

    private func targetHz(x: CGFloat, width: CGFloat) -> Int? {
        let plotW = max(width - inset * 2, 1)
        let ratio = Double(min(max((x - inset) / plotW, 0), 1))
        guard let freq = metrics.frequencyHz(atRatio: ratio) else { return nil }
        // 板端 @TUNE 以 1 kHz 为分辨率，先四舍五入到最近 1 kHz 再钳制波段
        let khzRounded = Int((Double(freq) / 1000.0).rounded()) * 1000
        return Snapshot.clampFrequency(khzRounded, band: vm.snap.band, extended: vm.snap.isExtended)
    }
}

extension View {
    func iqTuneGesture(metrics: IqPlotMetrics, inset: CGFloat = 8, enabled: Bool = true) -> some View {
        modifier(IqTuneGestureModifier(metrics: metrics, inset: inset, enabled: enabled))
    }
}

// MARK: - IQ 首页原位视图（紧凑一屏）

struct IqInlineContent: View {
    @EnvironmentObject var vm: RadioViewModel
    @EnvironmentObject var loc: LocalizationManager

    private var route: SpectrumRoute { vm.snap.spectrumRoute }
    private var isAudioFft: Bool { route.isAudioFft }
    private var audioStreaming: Bool { vm.audioRunning || vm.snap.netAudio.connected }

    var body: some View {
        let spec = isAudioFft ? vm.snap.audioSpec : vm.snap.dspSpec
        let metrics = IqPlotMetrics(spec: spec,
                                    tunedHz: vm.snap.effectiveFreqHz,
                                    bandwidthHz: vm.snap.bandwidthHz,
                                    audioFft: isAudioFft)
        let canTap = route.allowTapToTune && !isAudioFft
        VStack(spacing: 5) {
            routeBadgeRow
            iqWarnings
            if isAudioFft && !audioStreaming {
                audioGuide
            } else if spec.hasFrame {
                IqSpectrumCanvas(spec: spec, metrics: metrics)
                    .background(RoundedRectangle(cornerRadius: 10, style: .continuous).fill(Theme.surface3))
                    .clipShape(RoundedRectangle(cornerRadius: 10, style: .continuous))
                    .overlay(RoundedRectangle(cornerRadius: 10, style: .continuous).strokeBorder(Theme.stroke, lineWidth: 0.6))
                    .iqTuneGesture(metrics: metrics, enabled: canTap)
                    .frame(height: 112)

                IqFrequencyScaleRow(metrics: metrics)

                IqWaterfallPanel(metrics: metrics)
                    .iqTuneGesture(metrics: metrics, enabled: canTap)
                    .frame(height: 132)

                iqStatusLine(metrics: metrics, spec: spec)
            } else if isAudioFft {
                audioGuide
            } else {
                iqStatusLine(metrics: metrics, spec: spec)
                emptyPlaceholder
            }
        }
    }

    private var routeBadgeRow: some View {
        HStack(spacing: 5) {
            let tint = route.isAuto ? Theme.accent : Theme.amber
            Text(loc.t(SpectrumRoutePresenter.badgeKey(route)))
                .font(.system(size: 9.5, weight: .bold, design: .rounded))
                .foregroundStyle(tint)
                .padding(.horizontal, 8)
                .frame(height: 20)
                .background(Capsule().fill(tint.opacity(0.12)))
                .overlay(Capsule().strokeBorder(tint.opacity(0.42), lineWidth: 0.7))
                .lineLimit(1)
                .minimumScaleFactor(0.7)
                .accessibilityIdentifier("spectrumRouteBadge")
            Spacer(minLength: 0)
        }
    }

    @ViewBuilder
    private var iqWarnings: some View {
        let errorText = IqStatusPresenter.errorText(vm)
        if !errorText.isEmpty && !isAudioFft {
            HStack(alignment: .top, spacing: 6) {
                Image(systemName: "exclamationmark.triangle.fill")
                    .font(.system(size: 11))
                    .foregroundStyle(Theme.red)
                Text(errorText)
                    .font(.system(size: 10, weight: .medium, design: .monospaced))
                    .foregroundStyle(Theme.textSecondary)
                    .fixedSize(horizontal: false, vertical: true)
                Spacer(minLength: 0)
            }
            .padding(.horizontal, 8)
            .padding(.vertical, 5)
            .background(RoundedRectangle(cornerRadius: 9).fill(Theme.red.opacity(0.10)))
            .overlay(RoundedRectangle(cornerRadius: 9).strokeBorder(Theme.red.opacity(0.32), lineWidth: 0.8))
        }
        if let fallbackKey = SpectrumRoutePresenter.fallbackKey(route.fallbackReason) {
            Text(loc.t(fallbackKey))
                .font(.system(size: 10, weight: .medium, design: .rounded))
                .foregroundStyle(Theme.amber)
                .fixedSize(horizontal: false, vertical: true)
                .frame(maxWidth: .infinity, alignment: .leading)
        }
        if route.isUsbIq {
            Text(loc.t("usb_iq_takeover_hint"))
                .font(.system(size: 10, weight: .medium, design: .rounded))
                .foregroundStyle(Theme.amber)
                .fixedSize(horizontal: false, vertical: true)
                .frame(maxWidth: .infinity, alignment: .leading)
        }
        if route.isDirectIf && !vm.snap.canControl {
            Text(loc.t("iq_need_ext"))
                .font(.system(size: 10, design: .rounded))
                .foregroundStyle(Theme.muted)
                .frame(maxWidth: .infinity, alignment: .leading)
        } else if route.isDirectIf && vm.snap.demod == "WFM" {
            Text(loc.t("iq_need_nonwfm"))
                .font(.system(size: 10, weight: .medium, design: .rounded))
                .foregroundStyle(Theme.amber)
                .frame(maxWidth: .infinity, alignment: .leading)
        }
    }

    private func iqStatusLine(metrics: IqPlotMetrics, spec: DspSpectrum) -> some View {
        let halfKhz = metrics.halfHz / 1000.0
        let liveColor = isAudioFft ? (audioStreaming ? Theme.green : Theme.muted) : IqStatusPresenter.color(vm)
        let liveText = isAudioFft ? loc.t("iq_status_audio_badge") : IqStatusPresenter.badge(vm, loc)
        let spanText = isAudioFft ? loc.t("route_badge_audio_span") : loc.f("iq_span_fmt", halfKhz)
        return HStack(spacing: 5) {
            Circle()
                .fill(liveColor)
                .frame(width: 5, height: 5)
            Text(liveText)
                .font(.system(size: 9.5, weight: .bold, design: .rounded))
                .foregroundStyle(liveColor)
                .lineLimit(1)
                .minimumScaleFactor(0.75)
            Text(verbatim: "· " + spanText)
                .font(.system(size: 9.5, weight: .semibold, design: .monospaced))
                .foregroundStyle(Theme.muted)
                .lineLimit(1)
            if spec.hasFrame {
                let peakText = isAudioFft
                    ? String(format: "%.1f dB @ %.1f kHz", spec.peakDb, spec.peakFreqHz / 1000.0)
                    : loc.f("iq_peak_fmt", spec.peakDb, spec.peakFreqHz)
                Text(verbatim: "· " + peakText)
                    .font(.system(size: 9.5, weight: .semibold, design: .monospaced))
                    .foregroundStyle(Theme.amber)
                    .lineLimit(1)
                    .minimumScaleFactor(0.72)
            }
            Spacer(minLength: 0)
        }
        .frame(height: 14)
    }

    private var audioGuide: some View {
        ZStack {
            RoundedRectangle(cornerRadius: 12, style: .continuous).fill(Theme.surface3)
            VStack(spacing: 9) {
                Image(systemName: "waveform")
                    .font(.system(size: 24, weight: .light))
                    .foregroundStyle(Theme.muted)
                Text(loc.t("audio_fft_empty_title"))
                    .font(.system(size: 12.5, weight: .semibold, design: .rounded))
                    .foregroundStyle(Theme.textPrimary)
                    .multilineTextAlignment(.center)
                    .fixedSize(horizontal: false, vertical: true)
                    .padding(.horizontal, 18)
            }
        }
        .frame(height: 248)
        .overlay(
            RoundedRectangle(cornerRadius: 12, style: .continuous)
                .strokeBorder(Theme.stroke, lineWidth: 0.6)
        )
    }

    private var emptyPlaceholder: some View {
        ZStack {
            RoundedRectangle(cornerRadius: 12, style: .continuous).fill(Theme.surface3)
            VStack(spacing: 7) {
                Image(systemName: "waveform.path.ecg")
                    .font(.system(size: 22, weight: .light))
                    .foregroundStyle(Theme.muted)
                Text(loc.t("iq_empty"))
                    .font(.system(size: 12.5, weight: .semibold, design: .rounded))
                    .foregroundStyle(Theme.textPrimary)
                Text(loc.t("iq_placeholder_hint"))
                    .font(.system(size: 10, weight: .medium, design: .rounded))
                    .foregroundStyle(Theme.muted)
                    .multilineTextAlignment(.center)
                    .fixedSize(horizontal: false, vertical: true)
                    .padding(.horizontal, 18)
            }
        }
        .frame(height: 248)
        .overlay(
            RoundedRectangle(cornerRadius: 12, style: .continuous)
                .strokeBorder(Theme.stroke, lineWidth: 0.6)
        )
    }
}

// MARK: - 全屏频谱与瀑布

struct IqFullscreenView: View {
    @EnvironmentObject var vm: RadioViewModel
    @EnvironmentObject var loc: LocalizationManager
    @Environment(\.dismiss) private var dismiss
    @State private var showIqDetails = false

    private var route: SpectrumRoute { vm.snap.spectrumRoute }
    private var isAudioFft: Bool { route.isAudioFft }
    private var audioStreaming: Bool { vm.audioRunning || vm.snap.netAudio.connected }

    var body: some View {
        ZStack {
            Theme.bg.ignoresSafeArea()
            GeometryReader { geo in
                let spec = isAudioFft ? vm.snap.audioSpec : vm.snap.dspSpec
                let metrics = IqPlotMetrics(spec: spec,
                                            tunedHz: vm.snap.effectiveFreqHz,
                                            bandwidthHz: vm.snap.bandwidthHz,
                                            audioFft: isAudioFft)
                let canTap = route.allowTapToTune && !isAudioFft
                let plotHeight = max(170, min(280, geo.size.height * 0.28))
                VStack(spacing: 8) {
                    header
                    if !isAudioFft { toolbar }
                    iqDataBar(metrics: metrics)
                    if isAudioFft && !audioStreaming {
                        emptyState
                    } else if spec.hasFrame {
                        IqSpectrumCanvas(spec: spec, metrics: metrics)
                            .background(RoundedRectangle(cornerRadius: 12, style: .continuous).fill(Theme.surface3))
                            .clipShape(RoundedRectangle(cornerRadius: 12, style: .continuous))
                            .overlay(RoundedRectangle(cornerRadius: 12, style: .continuous).strokeBorder(Theme.stroke, lineWidth: 0.6))
                            .iqTuneGesture(metrics: metrics, enabled: canTap)
                            .frame(height: plotHeight)

                        IqFrequencyScaleRow(metrics: metrics)

                        IqWaterfallPanel(metrics: metrics)
                            .iqTuneGesture(metrics: metrics, enabled: canTap)
                            .frame(maxHeight: .infinity)
                    } else {
                        emptyState
                    }
                }
                .padding(.horizontal, 14)
                .padding(.top, 6)
                .padding(.bottom, 10)
            }
        }
        .sheet(isPresented: $showIqDetails) {
            IqDetailsSheet()
                .presentationDetents([.height(520)])
                .presentationDragIndicator(.visible)
        }
    }

    private var header: some View {
        HStack(spacing: 8) {
            VStack(alignment: .leading, spacing: 1) {
                Text(loc.t("iq_fullscreen_title"))
                    .font(.system(size: 17, weight: .bold, design: .rounded))
                    .foregroundStyle(Theme.textPrimary)
                Text(verbatim: "\(vm.snap.frequencyText) \(vm.snap.frequencyUnit) · \(vm.snap.modeBadgeText) · \(bandwidthShort)")
                    .font(.system(size: 11, weight: .medium, design: .monospaced))
                    .foregroundStyle(Theme.muted)
                    .lineLimit(1)
            }
            Spacer(minLength: 4)
            Button {
                dismiss()
            } label: {
                HStack(spacing: 4) {
                    Image(systemName: "xmark")
                        .font(.system(size: 10, weight: .bold))
                    Text(loc.t("action_close"))
                        .font(.system(size: 12, weight: .semibold, design: .rounded))
                }
                .foregroundStyle(Theme.textPrimary)
                .padding(.horizontal, 10)
                .frame(height: 32)
                .background(RoundedRectangle(cornerRadius: 10, style: .continuous).fill(Theme.surface2))
                .overlay(RoundedRectangle(cornerRadius: 10, style: .continuous).strokeBorder(Theme.stroke, lineWidth: 0.8))
            }
            .buttonStyle(.plain)
            .accessibilityLabel(loc.t("action_close"))
        }
    }

    private var toolbar: some View {
        HStack(spacing: 5) {
            CompactIconButton(icon: "slider.horizontal.3", tint: Theme.textPrimary) {
                showIqDetails = true
            }
            .accessibilityLabel(loc.t("a11y_iq_params"))
            Spacer(minLength: 0)
        }
    }

    private func iqDataBar(metrics: IqPlotMetrics) -> some View {
        let halfKhz = metrics.halfHz / 1000.0
        let spec = isAudioFft ? vm.snap.audioSpec : vm.snap.dspSpec
        let tint = isAudioFft ? Theme.accent : IqStatusPresenter.color(vm)
        let liveText = isAudioFft ? loc.t(SpectrumRoutePresenter.badgeKey(route)) : IqStatusPresenter.badge(vm, loc)
        let spanText = isAudioFft ? loc.t("route_badge_audio_span") : loc.f("iq_span_fmt", halfKhz)
        return HStack(spacing: 6) {
            Circle()
                .fill(tint)
                .frame(width: 6, height: 6)
            Text(liveText)
                .font(.system(size: 10, weight: .bold, design: .rounded))
                .foregroundStyle(tint)
                .lineLimit(1)
                .minimumScaleFactor(0.75)
            Text(verbatim: "· " + spanText)
                .font(.system(size: 10, weight: .semibold, design: .monospaced))
                .foregroundStyle(Theme.muted)
                .lineLimit(1)
            Spacer(minLength: 0)
            if spec.hasFrame {
                let peakText = isAudioFft
                    ? String(format: "%.1f dB @ %.1f kHz", spec.peakDb, spec.peakFreqHz / 1000.0)
                    : loc.f("iq_peak_fmt", spec.peakDb, spec.peakFreqHz)
                Text(verbatim: peakText)
                    .font(.system(size: 10, weight: .semibold, design: .monospaced))
                    .foregroundStyle(Theme.amber)
                    .lineLimit(1)
                    .minimumScaleFactor(0.7)
            }
        }
        .padding(.horizontal, 8)
        .frame(height: 24)
        .background(RoundedRectangle(cornerRadius: 8, style: .continuous).fill(Theme.surface))
        .overlay(RoundedRectangle(cornerRadius: 8, style: .continuous).strokeBorder(Theme.stroke, lineWidth: 0.6))
    }

    private var emptyState: some View {
        VStack(spacing: 10) {
            Spacer(minLength: 0)
            Image(systemName: isAudioFft ? "waveform" : "waveform.path.ecg")
                .font(.system(size: 34, weight: .light))
                .foregroundStyle(Theme.muted)
            if isAudioFft {
                Text(loc.t("audio_fft_empty_title"))
                    .font(.system(size: 13, weight: .semibold, design: .rounded))
                    .foregroundStyle(Theme.textPrimary)
                    .multilineTextAlignment(.center)
                    .padding(.horizontal, 24)
            } else {
                Text(loc.t("iq_empty"))
                    .font(.system(size: 14, weight: .semibold, design: .rounded))
                    .foregroundStyle(Theme.textPrimary)
                Text(loc.t("iq_placeholder_hint"))
                    .font(.system(size: 11, weight: .medium, design: .rounded))
                    .foregroundStyle(Theme.muted)
                    .multilineTextAlignment(.center)
                    .padding(.horizontal, 24)
            }
            Spacer(minLength: 0)
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .background(RoundedRectangle(cornerRadius: 12, style: .continuous).fill(Theme.surface3))
        .overlay(RoundedRectangle(cornerRadius: 12, style: .continuous).strokeBorder(Theme.stroke, lineWidth: 0.6))
    }

    private var bandwidthShort: String {
        formatBandwidthShort(vm.snap, loc: loc)
    }
}

// MARK: - 扫频模型与共用图表

struct ScanChartParams {
    let fromKhz: Int
    let toKhz: Int
    let stepKhz: Int

    @MainActor
    init(vm: RadioViewModel) {
        let from = Int(vm.scanFromText) ?? max(1, vm.snap.scan.fromKhz)
        let to = Int(vm.scanToText) ?? max(from + 1, vm.snap.scan.toKhz)
        fromKhz = from
        toKhz = max(to, from + 1)
        stepKhz = Int(vm.scanStepText) ?? max(1, vm.snap.scan.stepKhz)
    }

    func targetKhz(atRatio ratio: Double) -> Int {
        let raw = Double(fromKhz) + ratio * Double(toKhz - fromKhz)
        let step = Double(max(stepKhz, 1))
        return max(1, Int((raw / step).rounded() * step))
    }
}

func formatScanFreq(_ khz: Int) -> String {
    if khz >= 1000 {
        let mhz = Double(khz) / 1000.0
        return mhz >= 100 ? String(format: "%.0f", mhz) : String(format: "%.1f", mhz)
    }
    return "\(khz)"
}

func formatBandwidthShort(_ snap: Snapshot, loc: LocalizationManager) -> String {
    if snap.bwKhz > 0 { return "\(snap.bwKhz)k" }
    if snap.bandwidthHz > 0 {
        let khz = Double(snap.bandwidthHz) / 1000.0
        return khz >= 10 ? String(format: "%.0fk", khz) : String(format: "%.1fk", khz)
    }
    return loc.t("bw_auto")
}

func formatStepShort(_ hz: Int) -> String {
    if hz == 8330 { return "8.33k" }
    if hz >= 1000 {
        if hz % 1000 == 0 { return "\(hz / 1000)k" }
        return String(format: "%.2fk", Double(hz) / 1000.0)
    }
    return "\(hz)Hz"
}

private let scanPlotInset: CGFloat = 8

struct ScanChartArea: View {
    @EnvironmentObject var vm: RadioViewModel
    @EnvironmentObject var loc: LocalizationManager
    let params: ScanChartParams
    let height: CGFloat

    var body: some View {
        GeometryReader { geo in
            ZStack {
                Canvas { context, size in
                    drawScanChart(context: &context, size: size)
                }
                if vm.snap.scan.points.count < 2 {
                    Text(vm.snap.canControl ? loc.t("scan_empty") : loc.t("scan_empty_connect"))
                        .font(.system(size: 12, weight: .medium, design: .rounded))
                        .foregroundStyle(Theme.muted)
                        .multilineTextAlignment(.center)
                }
            }
            .contentShape(Rectangle())
            .gesture(
                SpatialTapGesture(coordinateSpace: .local)
                    .onEnded { value in
                        guard vm.snap.canControl else { return }
                        let plotW = max(geo.size.width - scanPlotInset * 2, 1)
                        let ratio = min(max((value.location.x - scanPlotInset) / plotW, 0), 1)
                        vm.tuneFromScan(freqKhz: params.targetKhz(atRatio: Double(ratio)))
                    }
            )
        }
        .frame(height: height)
        .background(RoundedRectangle(cornerRadius: 10, style: .continuous).fill(Theme.surface3))
        .overlay(RoundedRectangle(cornerRadius: 10, style: .continuous).strokeBorder(Theme.stroke, lineWidth: 0.6))
    }

    private func drawScanChart(context: inout GraphicsContext, size: CGSize) {
        let insetLeft = scanPlotInset
        let insetRight = scanPlotInset
        let insetTop: CGFloat = 10
        let insetBottom: CGFloat = 20
        let plot = CGRect(x: insetLeft, y: insetTop,
                          width: size.width - insetLeft - insetRight,
                          height: size.height - insetTop - insetBottom)
        let from = Double(params.fromKhz)
        let to = Double(max(params.toKhz, params.fromKhz + 1))

        for i in 0...4 {
            let y = plot.minY + plot.height * CGFloat(i) / 4.0
            var path = Path()
            path.move(to: CGPoint(x: plot.minX, y: y))
            path.addLine(to: CGPoint(x: plot.maxX, y: y))
            context.stroke(path, with: .color(Theme.spectrumGrid), lineWidth: 0.8)
        }
        for i in 0...4 {
            let x = plot.minX + plot.width * CGFloat(i) / 4.0
            var path = Path()
            path.move(to: CGPoint(x: x, y: plot.minY))
            path.addLine(to: CGPoint(x: x, y: plot.maxY))
            context.stroke(path, with: .color(Theme.spectrumGrid), lineWidth: 0.8)
            let freq = from + (to - from) * Double(i) / 4.0
            let label = formatScanFreq(Int(freq.rounded()))
            context.draw(Text(label)
                            .font(.system(size: 8.5, weight: .medium, design: .monospaced))
                            .foregroundColor(Theme.muted),
                         at: CGPoint(x: x, y: plot.maxY + 10),
                         anchor: i == 0 ? .leading : (i == 4 ? .trailing : .center))
        }

        let points = vm.snap.scan.points
        if points.count >= 2 {
            let levels = points.map { $0.level }
            let rawMin = levels.min() ?? 0
            let rawMax = levels.max() ?? 100
            let minLvl = floor(min(rawMin - 4, rawMax - 12))
            let maxLvl = ceil(max(rawMax + 4, rawMin + 12))
            let range = max(maxLvl - minLvl, 1)

            func mapX(_ freqKhz: Int) -> CGFloat {
                let ratio = (Double(freqKhz) - from) / (to - from)
                return plot.minX + plot.width * CGFloat(min(max(ratio, 0), 1))
            }
            func mapY(_ level: Double) -> CGFloat {
                let ratio = (level - minLvl) / range
                return plot.maxY - plot.height * CGFloat(min(max(ratio, 0), 1))
            }

            var line = Path()
            var area = Path()
            for (index, point) in points.enumerated() {
                let p = CGPoint(x: mapX(point.freqKhz), y: mapY(point.level))
                if index == 0 {
                    line.move(to: p)
                    area.move(to: CGPoint(x: p.x, y: plot.maxY))
                    area.addLine(to: p)
                } else {
                    line.addLine(to: p)
                    area.addLine(to: p)
                }
            }
            if let last = points.last {
                area.addLine(to: CGPoint(x: mapX(last.freqKhz), y: plot.maxY))
                area.closeSubpath()
            }

            context.fill(area, with: .linearGradient(
                Gradient(colors: [Theme.accent.opacity(0.36), Theme.accent.opacity(0.02)]),
                startPoint: CGPoint(x: 0, y: plot.minY),
                endPoint: CGPoint(x: 0, y: plot.maxY)))
            context.stroke(line, with: .color(Theme.accent), lineWidth: 1.8)

            if vm.snap.scan.hasPeak {
                let p = CGPoint(x: mapX(vm.snap.scan.peakFreqKhz), y: mapY(vm.snap.scan.peakLevel))
                let dot = Path(ellipseIn: CGRect(x: p.x - 3.5, y: p.y - 3.5, width: 7, height: 7))
                context.fill(dot, with: .color(Theme.amber))
            }
        }

        let tunedKhz = Double(vm.snap.effectiveFreqHz) / 1000.0
        if tunedKhz >= from && tunedKhz <= to {
            let x = plot.minX + plot.width * CGFloat((tunedKhz - from) / (to - from))
            var path = Path()
            path.move(to: CGPoint(x: x, y: plot.minY))
            path.addLine(to: CGPoint(x: x, y: plot.maxY))
            context.stroke(path, with: .color(Theme.green.opacity(0.9)), style: StrokeStyle(lineWidth: 1.4, dash: [4, 3]))
        }
    }
}

private let scanPresets: [(id: String, from: String, to: String, step: String)] = [
    ("scan_span_fm", "87500", "108000", "100"),
    ("scan_span_mw", "520", "1710", "9"),
    ("scan_span_sw", "2300", "26100", "5"),
]

struct SweepSpanMenu: View {
    @EnvironmentObject var vm: RadioViewModel
    @EnvironmentObject var loc: LocalizationManager

    var body: some View {
        Menu {
            ForEach(scanPresets, id: \.id) { preset in
                Button {
                    vm.scanFromText = preset.from
                    vm.scanToText = preset.to
                    vm.scanStepText = preset.step
                } label: {
                    if isSelected(preset) {
                        Label(loc.t(preset.id), systemImage: "checkmark")
                    } else {
                        Text(loc.t(preset.id))
                    }
                }
            }
        } label: {
            HStack(spacing: 3) {
                Image(systemName: "arrow.left.and.right")
                    .font(.system(size: 9, weight: .bold))
                Text(loc.t("sweep_span_menu"))
                    .font(.system(size: 10.5, weight: .semibold, design: .rounded))
                    .lineLimit(1)
            }
            .foregroundStyle(Theme.accent)
            .padding(.horizontal, 8)
            .frame(height: 26)
            .background(RoundedRectangle(cornerRadius: 8, style: .continuous).fill(Theme.accent.opacity(0.12)))
            .overlay(RoundedRectangle(cornerRadius: 8, style: .continuous).strokeBorder(Theme.accent.opacity(0.38), lineWidth: 0.8))
        }
        .buttonStyle(.plain)
        .disabled(vm.snap.scan.active)
        .opacity(vm.snap.scan.active ? 0.45 : 1)
    }

    private func isSelected(_ preset: (id: String, from: String, to: String, step: String)) -> Bool {
        vm.scanFromText == preset.from && vm.scanToText == preset.to && vm.scanStepText == preset.step
    }
}

struct SweepInlineContent: View {
    @EnvironmentObject var vm: RadioViewModel
    @EnvironmentObject var loc: LocalizationManager

    var body: some View {
        let params = ScanChartParams(vm: vm)
        VStack(spacing: 6) {
            HStack(spacing: 5) {
                InfoPill(text: vm.snap.scan.active ? loc.t("scan_status_scanning") : loc.t("scan_status_ready"),
                         color: vm.snap.scan.active ? Theme.green : Theme.muted)
                if vm.snap.scan.totalPoints > 0 {
                    Text(verbatim: "\(vm.snap.scan.roundPoints)/\(vm.snap.scan.totalPoints)")
                        .font(.system(size: 10.5, weight: .semibold, design: .monospaced))
                        .foregroundStyle(Theme.muted)
                } else if !vm.snap.scan.points.isEmpty {
                    Text(loc.f("scan_points_fmt", vm.snap.scan.points.count))
                        .font(.system(size: 10.5, weight: .semibold, design: .monospaced))
                        .foregroundStyle(Theme.muted)
                }
                Spacer(minLength: 2)
                SweepSpanMenu()
            }
            Text(scanRangeSummary(params))
                .font(.system(size: 9.5, weight: .medium, design: .monospaced))
                .foregroundStyle(Theme.muted)
                .lineLimit(1)
                .minimumScaleFactor(0.72)
                .frame(maxWidth: .infinity, alignment: .leading)
            if vm.snap.scan.active && vm.snap.scan.totalPoints > 0 {
                ProgressView(value: min(Double(vm.snap.scan.roundPoints), Double(vm.snap.scan.totalPoints)),
                             total: Double(vm.snap.scan.totalPoints))
                    .tint(Theme.accent)
            }
            if !vm.snap.canControl {
                Text(loc.t("scan_need_host"))
                    .font(.system(size: 10, design: .rounded))
                    .foregroundStyle(Theme.muted)
                    .frame(maxWidth: .infinity, alignment: .leading)
            }
            ScanChartArea(params: params, height: 244)
            HStack(spacing: 6) {
                Text(loc.t("scan_tap_hint"))
                    .font(.system(size: 9.5, design: .rounded))
                    .foregroundStyle(Theme.muted)
                    .lineLimit(1)
                    .minimumScaleFactor(0.7)
                Spacer(minLength: 0)
                if vm.snap.scan.hasPeak {
                    Text(loc.f("scan_peak_fmt", formatScanFreq(vm.snap.scan.peakFreqKhz), vm.snap.scan.peakLevel))
                        .font(.system(size: 9.5, weight: .semibold, design: .monospaced))
                        .foregroundStyle(Theme.amber)
                        .lineLimit(1)
                }
            }
        }
    }

    private func scanRangeSummary(_ params: ScanChartParams) -> String {
        var text = loc.f("scan_range_fmt", params.fromKhz, params.toKhz, params.stepKhz)
        if vm.scanRepeat { text += loc.t("scan_flags_repeat_fmt") }
        if vm.scanMaxHold { text += loc.t("scan_flags_maxhold_fmt") }
        return text
    }
}

struct SweepFullscreenView: View {
    @EnvironmentObject var vm: RadioViewModel
    @EnvironmentObject var loc: LocalizationManager
    @Environment(\.dismiss) private var dismiss
    @State private var showScanSettings = false

    var body: some View {
        ZStack {
            Theme.bg.ignoresSafeArea()
            GeometryReader { geo in
                let params = ScanChartParams(vm: vm)
                VStack(spacing: 8) {
                    header(params)
                    HStack(spacing: 6) {
                        InfoPill(text: vm.snap.scan.active ? loc.t("scan_status_scanning") : loc.t("scan_status_ready"),
                                 color: vm.snap.scan.active ? Theme.green : Theme.muted)
                        if vm.snap.scan.totalPoints > 0 {
                            Text(verbatim: "\(vm.snap.scan.roundPoints)/\(vm.snap.scan.totalPoints)")
                                .font(.system(size: 11, weight: .semibold, design: .monospaced))
                                .foregroundStyle(Theme.muted)
                        }
                        Spacer(minLength: 2)
                        SweepSpanMenu()
                        CompactIconButton(icon: "slider.horizontal.3") { showScanSettings = true }
                        if vm.snap.scan.active {
                            CompactActionButton(title: loc.t("scan_stop"), icon: "stop.fill", tint: Theme.red) {
                                vm.stopScan()
                            }
                        } else {
                            CompactActionButton(title: loc.t("scan_start"), icon: "play.fill", tint: Theme.accent,
                                                enabled: vm.snap.canControl) {
                                vm.startScan()
                            }
                        }
                    }
                    Text(scanRangeSummary(params))
                        .font(.system(size: 10.5, weight: .medium, design: .monospaced))
                        .foregroundStyle(Theme.muted)
                        .lineLimit(1)
                        .minimumScaleFactor(0.75)
                        .frame(maxWidth: .infinity, alignment: .leading)
                    if vm.snap.scan.active && vm.snap.scan.totalPoints > 0 {
                        ProgressView(value: min(Double(vm.snap.scan.roundPoints), Double(vm.snap.scan.totalPoints)),
                                     total: Double(vm.snap.scan.totalPoints))
                            .tint(Theme.accent)
                    }
                    if !vm.snap.canControl {
                        Text(loc.t("scan_need_host"))
                            .font(.system(size: 11, design: .rounded))
                            .foregroundStyle(Theme.muted)
                            .frame(maxWidth: .infinity, alignment: .leading)
                    }
                    ScanChartArea(params: params, height: max(280, geo.size.height * 0.60))
                    HStack(spacing: 6) {
                        Text(loc.t("scan_tap_hint"))
                            .font(.system(size: 10, design: .rounded))
                            .foregroundStyle(Theme.muted)
                        Spacer(minLength: 0)
                        if vm.snap.scan.hasPeak {
                            Text(loc.f("scan_peak_fmt", formatScanFreq(vm.snap.scan.peakFreqKhz), vm.snap.scan.peakLevel))
                                .font(.system(size: 10, weight: .semibold, design: .monospaced))
                                .foregroundStyle(Theme.amber)
                                .lineLimit(1)
                        }
                    }
                }
                .padding(.horizontal, 14)
                .padding(.top, 6)
                .padding(.bottom, 10)
            }
        }
        .sheet(isPresented: $showScanSettings) {
            ScanSettingsSheet()
                .presentationDetents([.height(440)])
                .presentationDragIndicator(.visible)
        }
    }

    private func header(_ params: ScanChartParams) -> some View {
        HStack(spacing: 8) {
            Text(loc.t("sweep_fullscreen_title"))
                .font(.system(size: 17, weight: .bold, design: .rounded))
                .foregroundStyle(Theme.textPrimary)
            Spacer(minLength: 4)
            Button {
                dismiss()
            } label: {
                HStack(spacing: 4) {
                    Image(systemName: "xmark")
                        .font(.system(size: 10, weight: .bold))
                    Text(loc.t("action_close"))
                        .font(.system(size: 12, weight: .semibold, design: .rounded))
                }
                .foregroundStyle(Theme.textPrimary)
                .padding(.horizontal, 10)
                .frame(height: 32)
                .background(RoundedRectangle(cornerRadius: 10, style: .continuous).fill(Theme.surface2))
                .overlay(RoundedRectangle(cornerRadius: 10, style: .continuous).strokeBorder(Theme.stroke, lineWidth: 0.8))
            }
            .buttonStyle(.plain)
            .accessibilityLabel(loc.t("action_close"))
        }
    }

    private func scanRangeSummary(_ params: ScanChartParams) -> String {
        var text = loc.f("scan_range_fmt", params.fromKhz, params.toKhz, params.stepKhz)
        if vm.scanRepeat { text += loc.t("scan_flags_repeat_fmt") }
        if vm.scanMaxHold { text += loc.t("scan_flags_maxhold_fmt") }
        return text
    }
}

// MARK: - 仪表视图（WFM 完整 RDS / 非 WFM 精细化信号仪表）

struct LargeSignalMeter: View {
    let levelDbf: Double
    let hasLevel: Bool

    private let marks: [(ratio: CGFloat, label: String)] = [
        (0.08, "S1"), (0.20, "S3"), (0.32, "S5"), (0.44, "S7"),
        (0.56, "S9"), (0.68, "+20"), (0.80, "+40"), (0.94, "+60"),
    ]

    var body: some View {
        Canvas { context, size in
            let barTop: CGFloat = 2
            let barHeight: CGFloat = 16
            let segments = 56
            let gap: CGFloat = 1.5
            let segWidth = max(1.5, (size.width - gap * CGFloat(segments - 1)) / CGFloat(segments))
            let normalized = hasLevel ? min(max((levelDbf + 10.0) / 90.0, 0), 1) : 0
            let lit = Int((normalized * Double(segments)).rounded())
            for i in 0..<segments {
                let rect = CGRect(x: CGFloat(i) * (segWidth + gap), y: barTop, width: segWidth, height: barHeight)
                let color: Color
                if i >= lit {
                    color = Theme.stroke
                } else if i >= Int(Double(segments) * 0.72) {
                    color = Theme.amber
                } else if i >= Int(Double(segments) * 0.52) {
                    color = Theme.green
                } else {
                    color = Theme.accent
                }
                context.fill(Path(roundedRect: rect, cornerRadius: 2), with: .color(color))
            }
            let tickTop = barTop + barHeight + 1
            let labelCenterY = barTop + barHeight + 14
            for mark in marks {
                let x = min(max(size.width * mark.ratio, 11), size.width - 11)
                var tick = Path()
                tick.move(to: CGPoint(x: x, y: tickTop))
                tick.addLine(to: CGPoint(x: x, y: tickTop + 3))
                context.stroke(tick, with: .color(Theme.tickStrong), lineWidth: 1)
                context.draw(Text(mark.label)
                                .font(.system(size: 9, weight: .medium, design: .monospaced))
                                .foregroundColor(Theme.muted),
                             at: CGPoint(x: x, y: labelCenterY),
                             anchor: .center)
            }
        }
    }
}

struct MeterInlineContent: View {
    @EnvironmentObject var vm: RadioViewModel
    @EnvironmentObject var loc: LocalizationManager

    private var isWfmMode: Bool { vm.snap.modeBadgeText == "WFM" }

    private var levelValueText: String {
        (vm.snap.hasLevel && vm.snap.isReady) ? String(format: "%.1f", vm.snap.levelDbf) : "--.-"
    }

    private var levelMicrovoltText: String {
        guard vm.snap.hasLevel && vm.snap.isReady else { return "-- dBµV" }
        return String(format: "%.1f dBµV", vm.snap.levelDbf + 11.0)
    }

    var body: some View {
        if isWfmMode {
            wfmRdsContent
        } else {
            signalMeterContent
        }
    }

    private var wfmRdsContent: some View {
        let ready = vm.snap.isReady
        let rds = vm.snap.rds
        let ps = rds.ps.trimmingCharacters(in: .whitespacesAndNewlines)
        let rt = rds.rt.trimmingCharacters(in: .whitespacesAndNewlines)
        let piText = rds.pi >= 0 ? String(format: "%04X", rds.pi) : "--"
        let ptyText = !rds.ptyLabel.isEmpty ? rds.ptyLabel : (rds.pty >= 0 ? "\(rds.pty)" : "--")
        let stereoText = vm.snap.isStereo ? loc.t("meter_stereo_on") : loc.t("meter_stereo_off")
        return VStack(spacing: 8) {
            HStack(spacing: 6) {
                SectionLabel(loc.t("meter_rds_title"))
                Spacer(minLength: 2)
                StatusLamp(text: "ST", on: vm.snap.isStereo, color: Theme.green)
                StatusLamp(text: "RDS", on: rds.hasAny && ready, color: Theme.accent)
                if rds.tp { InfoPill(text: "TP", color: Theme.amber) }
                if rds.ta { InfoPill(text: "TA", color: Theme.red) }
            }
            rdsTextRow(loc.t("meter_ps"), ready && !ps.isEmpty ? ps : "--")
            rdsTextRow(loc.t("meter_rt"), ready && !rt.isEmpty ? rt : loc.t(ready ? "rds_waiting" : "rds_connect_hint"))
            HStack(spacing: 6) {
                metricTile(loc.t("meter_pi"), piText)
                metricTile(loc.t("meter_pty"), ptyText)
            }
            HStack(spacing: 6) {
                metricTile(loc.t("meter_stereo"), stereoText)
                metricTile(loc.t("param_deemph"), deemphShort)
            }
            HStack(spacing: 6) {
                TogglePill(title: loc.t("opt_force_mono"), isOn: vm.snap.isForcedMono, enabled: vm.snap.canControl) {
                    vm.toggleForceMono()
                }
                Spacer(minLength: 0)
                InfoPill(text: "BW \(formatBandwidthShort(vm.snap, loc: loc))", color: Theme.muted)
            }
        }
    }

    private var signalMeterContent: some View {
        let hasLevel = vm.snap.hasLevel && vm.snap.isReady
        return VStack(spacing: 8) {
            HStack(spacing: 6) {
                SectionLabel(loc.t("meter_signal_title"))
                Spacer(minLength: 2)
                InfoPill(text: vm.snap.modeBadgeText, color: Theme.purple)
                InfoPill(text: "BW \(formatBandwidthShort(vm.snap, loc: loc))", color: Theme.muted)
            }
            HStack(alignment: .firstTextBaseline, spacing: 5) {
                Text(levelValueText)
                    .font(.system(size: 34, weight: .bold, design: .rounded))
                    .monospacedDigit()
                    .foregroundStyle(hasLevel ? Theme.textPrimary : Theme.muted)
                Text("dBf")
                    .font(.system(size: 12, weight: .semibold, design: .rounded))
                    .foregroundStyle(Theme.muted)
                Spacer(minLength: 2)
                Text(verbatim: levelMicrovoltText)
                    .font(.system(size: 11, weight: .medium, design: .monospaced))
                    .foregroundStyle(Theme.muted)
            }
            LargeSignalMeter(levelDbf: vm.snap.levelDbf, hasLevel: hasLevel)
                .frame(height: 42)
            HStack(spacing: 5) {
                TelemetryCell(label: "LVL", value: levelValueText, unit: "dBf", color: Theme.accent)
                TelemetryCell(label: "SNR",
                              value: vm.snrDb.map { "\($0)" } ?? "--",
                              unit: "dB", color: Theme.green)
                TelemetryCell(label: loc.t("param_bandwidth"), value: formatBandwidthShort(vm.snap, loc: loc),
                              color: Theme.textPrimary)
            }
            HStack(spacing: 5) {
                TelemetryCell(label: loc.t("meter_demod"), value: vm.snap.modeBadgeText, color: Theme.purple)
                TelemetryCell(label: loc.t("param_step"), value: formatStepShort(vm.localStepHz), color: Theme.textPrimary)
                TelemetryCell(label: "USN",
                              value: vm.snap.hasLevel ? "\(vm.snap.usn)" : "--",
                              color: Theme.amber)
            }
            HStack(spacing: 6) {
                InfoPill(text: vm.snap.band.uppercased(), color: Theme.accent)
                InfoPill(text: "WAM \(vm.snap.hasLevel ? "\(vm.snap.wam)" : "--")", color: Theme.muted)
                if vm.snap.isExtFrequency { InfoPill(text: "EXT", color: Theme.amber) }
                Spacer(minLength: 0)
            }
        }
    }

    private func rdsTextRow(_ label: String, _ value: String) -> some View {
        HStack(alignment: .firstTextBaseline, spacing: 6) {
            Text(label)
                .font(.system(size: 10, weight: .semibold, design: .rounded))
                .foregroundStyle(Theme.muted)
                .frame(width: 74, alignment: .leading)
            Text(value)
                .font(.system(size: 12.5, weight: .semibold, design: .rounded))
                .foregroundStyle(Theme.textPrimary)
                .lineLimit(2)
                .minimumScaleFactor(0.75)
                .frame(maxWidth: .infinity, alignment: .leading)
        }
        .padding(.horizontal, 8)
        .padding(.vertical, 5)
        .background(RoundedRectangle(cornerRadius: 8, style: .continuous).fill(Theme.surface2.opacity(0.72)))
        .overlay(RoundedRectangle(cornerRadius: 8, style: .continuous).strokeBorder(Theme.stroke, lineWidth: 0.6))
    }

    private func metricTile(_ label: String, _ value: String) -> some View {
        VStack(alignment: .leading, spacing: 2) {
            Text(label)
                .font(.system(size: 9, weight: .semibold, design: .rounded))
                .foregroundStyle(Theme.muted)
                .lineLimit(1)
            Text(value)
                .font(.system(size: 13, weight: .bold, design: .monospaced))
                .foregroundStyle(Theme.textPrimary)
                .lineLimit(1)
                .minimumScaleFactor(0.65)
        }
        .padding(.horizontal, 8)
        .padding(.vertical, 6)
        .frame(maxWidth: .infinity, alignment: .leading)
        .background(RoundedRectangle(cornerRadius: 8, style: .continuous).fill(Theme.surface2.opacity(0.72)))
        .overlay(RoundedRectangle(cornerRadius: 8, style: .continuous).strokeBorder(Theme.stroke, lineWidth: 0.6))
    }

    private var deemphShort: String {
        switch vm.snap.deemphasis {
        case 0: return "50µs"
        case 1: return "75µs"
        default: return loc.t("deemph_off")
        }
    }
}

// MARK: - 扫频设置弹窗

struct ScanSettingsSheet: View {
    @EnvironmentObject var vm: RadioViewModel
    @EnvironmentObject var loc: LocalizationManager
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        NavigationStack {
            Form {
                Section(loc.t("scan_range_section")) {
                    HStack {
                        Text(loc.t("scan_start_khz"))
                        Spacer()
                        TextField("87500", text: $vm.scanFromText)
                            .keyboardType(.numberPad)
                            .multilineTextAlignment(.trailing)
                            .monospacedDigit()
                            .frame(width: 120)
                    }
                    HStack {
                        Text(loc.t("scan_end_khz"))
                        Spacer()
                        TextField("108000", text: $vm.scanToText)
                            .keyboardType(.numberPad)
                            .multilineTextAlignment(.trailing)
                            .monospacedDigit()
                            .frame(width: 120)
                    }
                    HStack {
                        Text(loc.t("scan_step_khz"))
                        Spacer()
                        TextField("100", text: $vm.scanStepText)
                            .keyboardType(.numberPad)
                            .multilineTextAlignment(.trailing)
                            .monospacedDigit()
                            .frame(width: 120)
                    }
                }
                Section(loc.t("scan_options_section")) {
                    Toggle(loc.t("scan_repeat"), isOn: $vm.scanRepeat)
                    Toggle(loc.t("scan_maxhold"), isOn: $vm.scanMaxHold)
                }
                Section {
                    Text(loc.t("scan_tip"))
                        .font(.system(size: 11))
                        .foregroundStyle(Theme.muted)
                }
            }
            .scrollContentBackground(.hidden)
            .background(Theme.bg)
            .navigationTitle(loc.t("scan_settings_title"))
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .confirmationAction) {
                    Button(loc.t("action_done")) { dismiss() }
                }
            }
        }
    }
}

// MARK: - 频谱详情弹窗

struct IqDetailsSheet: View {
    @EnvironmentObject var vm: RadioViewModel
    @EnvironmentObject var loc: LocalizationManager
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        NavigationStack {
            ScrollView {
                VStack(spacing: 8) {
                    sourcePickerCard

                    Toggle(isOn: Binding(get: { vm.iqShowGapRows },
                                         set: { vm.setIqShowGapRows($0) })) {
                        VStack(alignment: .leading, spacing: 2) {
                            Text(loc.t("iq_show_gap_rows"))
                                .font(.system(size: 13, weight: .semibold, design: .rounded))
                                .foregroundStyle(Theme.textPrimary)
                            Text(loc.t("iq_show_gap_rows_detail"))
                                .font(.system(size: 10.5, design: .rounded))
                                .foregroundStyle(Theme.muted)
                                .fixedSize(horizontal: false, vertical: true)
                        }
                    }
                    .tint(Theme.accent)
                    .padding(12)
                    .background(RoundedRectangle(cornerRadius: 14, style: .continuous).fill(Theme.surface))
                    .overlay(RoundedRectangle(cornerRadius: 14, style: .continuous).strokeBorder(Theme.stroke, lineWidth: 0.8))

                    if vm.snap.spectrumRoute.isAudioFft {
                        let audioSpec = vm.snap.audioSpec
                        VStack(spacing: 8) {
                            statItem(loc.t("iq_details_source"),
                                     loc.t(SpectrumRoutePresenter.badgeKey(vm.snap.spectrumRoute)))
                            HStack(spacing: 12) {
                                statItem(loc.t("iq_stat_tap"), "audio_fft")
                                statItem(loc.t("iq_stat_fft"),
                                         loc.f("iq_stat_fft_fmt", audioSpec.fftSize))
                            }
                            HStack(spacing: 12) {
                                statItem(loc.t("iq_stat_fs"),
                                         loc.f("iq_stat_fs_fmt", Int(audioSpec.sampleRate)))
                                statItem(loc.t("iq_stat_data_rows"), "\(audioSpec.waterfallRows)")
                            }
                            statItem(loc.t("iq_stat_total_blocks"), "\(Int(audioSpec.blocksAnalyzed))")
                            Text(loc.f("iq_peak_fmt", audioSpec.peakDb, audioSpec.peakFreqHz))
                                .font(.system(size: 11, weight: .semibold, design: .monospaced))
                                .foregroundStyle(Theme.amber)
                                .frame(maxWidth: .infinity, alignment: .leading)
                        }
                        .card(padding: 12, radius: 14)
                    } else {
                        VStack(spacing: 8) {
                            statItem(loc.t("iq_details_source"),
                                     loc.t(SpectrumRoutePresenter.badgeKey(vm.snap.spectrumRoute)))
                            HStack(spacing: 12) {
                                statItem(loc.t("iq_stat_tap"), IqStatusPresenter.ringTap(vm))
                                statItem(loc.t("iq_stat_pairs"),
                                         loc.f("iq_stat_pairs_fmt",
                                               vm.snap.dsp.lastMeta.pairs > 0 ? vm.snap.dsp.lastMeta.pairs : vm.snap.dsp.requestedPairs))
                            }
                            HStack(spacing: 12) {
                                let dspSpec = vm.snap.dspSpec
                                let fftText = dspSpec.dspRingIq && dspSpec.fftDetailSize > 0
                                    ? "\(dspSpec.fftDetailSize) (\(dspSpec.fftPairs > 0 ? dspSpec.fftPairs : 128)×4)"
                                    : loc.f("iq_stat_fft_fmt", dspSpec.fftSize)
                                statItem(loc.t("iq_stat_fft"), fftText)
                                statItem(loc.t("iq_stat_fs"),
                                         loc.f("iq_stat_fs_fmt",
                                               vm.snap.dsp.lastMeta.fsHz > 0 ? vm.snap.dsp.lastMeta.fsHz : Int(vm.snap.dspSpec.sampleRate)))
                            }
                            HStack(spacing: 12) {
                                statItem(loc.t("iq_stat_period"), loc.f("iq_stat_ms_fmt", vm.snap.dspSpec.avgPeriodMs))
                                statItem(loc.t("iq_stat_gap_avg"), loc.f("iq_stat_ms_fmt", vm.snap.dspSpec.avgGapMs))
                            }
                            HStack(spacing: 12) {
                                statItem(loc.t("iq_stat_gap_last"), loc.f("iq_stat_ms_fmt", vm.snap.dspSpec.lastGapMs))
                                statItem(loc.t("iq_stat_data_rows"), "\(vm.snap.dspSpec.dataRows)")
                            }
                            HStack(spacing: 12) {
                                statItem(loc.t("iq_stat_total_blocks"), "\(vm.snap.dspSpec.blocksAnalyzed)")
                                statItem(loc.t("iq_stat_blocks"), "\(vm.snap.dsp.stats.blocksCompleted)")
                            }
                            HStack(spacing: 12) {
                                statItem(loc.t("iq_stat_skipped"), "\(vm.snap.dspSpec.blocksSkipped)")
                                statItem(loc.t("iq_stat_seq_gaps"), "\(vm.snap.dsp.stats.seqGaps)")
                            }
                            statItem(loc.t("iq_stat_malformed"), "\(vm.snap.dsp.stats.malformedLines)")
                        }
                        .card(padding: 12, radius: 14)
                    }

                    if vm.snap.dsp.hasSummary {
                        let s = vm.snap.dsp.lastSummary
                        Text(loc.f("iq_summary_fmt", s.ok, s.failed, s.blocks, s.elapsedMs, s.avgBlockMs))
                            .font(.system(size: 10, weight: .medium, design: .monospaced))
                            .foregroundStyle(Theme.muted)
                            .fixedSize(horizontal: false, vertical: true)
                            .frame(maxWidth: .infinity, alignment: .leading)
                            .padding(.horizontal, 12)
                            .padding(.vertical, 10)
                            .background(RoundedRectangle(cornerRadius: 12, style: .continuous)
                                .fill(Theme.surface))
                            .overlay(RoundedRectangle(cornerRadius: 12, style: .continuous)
                                .strokeBorder(Theme.stroke, lineWidth: 0.7))
                            .padding(.bottom, 4)
                    }
                }
                .padding(14)
            }
            .background(Theme.bg.ignoresSafeArea())
            .navigationTitle(loc.t("iq_details_title"))
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .confirmationAction) {
                    Button(loc.t("action_done")) { dismiss() }
                }
            }
        }
    }

    private var sourcePickerCard: some View {
        let route = vm.snap.spectrumRoute
        let options: [(key: String, titleKey: String)] = [
            ("auto", "route_option_auto"),
            ("direct_if_40k", "route_option_direct"),
            ("audio_fft", "route_option_audio"),
        ]
        return VStack(alignment: .leading, spacing: 8) {
            Text(loc.t("route_source_title"))
                .font(.system(size: 12, weight: .semibold, design: .rounded))
                .foregroundStyle(Theme.muted)
            ForEach(options, id: \.key) { option in
                let selected = route.selection == option.key
                Button {
                    vm.setSpectrumSource(option.key)
                } label: {
                    HStack(spacing: 8) {
                        Image(systemName: selected ? "checkmark.circle.fill" : "circle")
                            .font(.system(size: 14, weight: .semibold))
                            .foregroundStyle(selected ? Theme.accent : Theme.muted)
                        Text(loc.t(option.titleKey))
                            .font(.system(size: 13, weight: selected ? .bold : .medium, design: .rounded))
                            .foregroundStyle(Theme.textPrimary)
                            .multilineTextAlignment(.leading)
                            .fixedSize(horizontal: false, vertical: true)
                        Spacer(minLength: 0)
                    }
                    .padding(.horizontal, 10)
                    .frame(minHeight: 34)
                    .background(RoundedRectangle(cornerRadius: 9, style: .continuous)
                        .fill(selected ? Theme.accent.opacity(0.10) : Theme.surface2.opacity(0.6)))
                    .overlay(RoundedRectangle(cornerRadius: 9, style: .continuous)
                        .strokeBorder(selected ? Theme.accent.opacity(0.45) : Theme.stroke, lineWidth: 0.7))
                }
                .buttonStyle(.plain)
                .accessibilityIdentifier("routeOption-\(option.key)")
            }
            if let fallbackKey = SpectrumRoutePresenter.fallbackKey(route.fallbackReason) {
                Text(loc.t(fallbackKey))
                    .font(.system(size: 10.5, weight: .medium, design: .rounded))
                    .foregroundStyle(Theme.amber)
                    .fixedSize(horizontal: false, vertical: true)
            }
            if route.isAudioFft && route.needsAudioPlayback {
                Text(loc.t("audio_fft_empty_title"))
                    .font(.system(size: 10.5, weight: .medium, design: .rounded))
                    .foregroundStyle(Theme.muted)
                    .fixedSize(horizontal: false, vertical: true)
            }
        }
        .padding(12)
        .frame(maxWidth: .infinity, alignment: .leading)
        .background(RoundedRectangle(cornerRadius: 14, style: .continuous).fill(Theme.surface))
        .overlay(RoundedRectangle(cornerRadius: 14, style: .continuous).strokeBorder(Theme.stroke, lineWidth: 0.8))
    }

    private func statItem(_ label: String, _ value: String) -> some View {
        HStack(spacing: 6) {
            Text(label)
                .font(.system(size: 11, weight: .medium, design: .rounded))
                .foregroundStyle(Theme.muted)
            Spacer(minLength: 0)
            Text(value)
                .font(.system(size: 11, weight: .semibold, design: .monospaced))
                .foregroundStyle(Theme.textPrimary)
                .lineLimit(2)
                .minimumScaleFactor(0.62)
                .multilineTextAlignment(.trailing)
                .fixedSize(horizontal: false, vertical: true)
        }
        .frame(maxWidth: .infinity, alignment: .leading)
    }
}
