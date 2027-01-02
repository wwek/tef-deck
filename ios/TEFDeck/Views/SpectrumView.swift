import SwiftUI

struct SpectrumView: View {
    @EnvironmentObject var vm: RadioViewModel
    @EnvironmentObject var loc: LocalizationManager
    @Environment(\.colorScheme) private var colorScheme
    @State private var mode = LaunchConfig.spectrumMode
    @State private var showScanSettings = false
    @State private var showIqDetails = false

    var body: some View {
        NavigationStack {
            VStack(spacing: 8) {
                CompactSegmented(items: [loc.t("seg_scan"), loc.t("seg_iq")],
                                 selected: mode == 0 ? loc.t("seg_scan") : loc.t("seg_iq"),
                                 tint: Theme.accent) { value in
                    mode = value == loc.t("seg_iq") ? 1 : 0
                }
                .padding(.horizontal, 14)
                .padding(.top, 4)

                ScrollView {
                    VStack(spacing: 8) {
                        if mode == 0 {
                            scanSection
                        } else {
                            iqSection
                        }
                        HStack(spacing: 5) {
                            Image(systemName: "wifi")
                            Text(loc.t("net_only_hint"))
                                .font(.system(size: 10, weight: .medium, design: .rounded))
                                .lineLimit(1)
                                .minimumScaleFactor(0.75)
                        }
                        .foregroundStyle(Theme.muted)
                        .frame(maxWidth: .infinity)
                        .padding(.top, 2)
                    }
                    .padding(.horizontal, 14)
                    .padding(.bottom, 14)
                }
            }
            .background(Theme.bg.ignoresSafeArea())
            .toolbar(.hidden, for: .navigationBar)
        }
        .sheet(isPresented: $showScanSettings) {
            ScanSettingsSheet()
                .presentationDetents([.height(440)])
                .presentationDragIndicator(.visible)
        }
        .sheet(isPresented: $showIqDetails) {
            IqDetailsSheet()
                .presentationDetents([.height(520)])
                .presentationDragIndicator(.visible)
        }
        .onAppear {
            vm.setIqPageVisible(mode == 1)
        }
        .onDisappear {
            vm.setIqPageVisible(false)
        }
        .onChange(of: mode) { newMode in
            vm.setIqPageVisible(newMode == 1)
        }
    }

    // MARK: - 扫频频谱

    private var scanFromKhz: Int {
        Int(vm.scanFromText) ?? max(1, vm.snap.scan.fromKhz)
    }

    private var scanToKhz: Int {
        Int(vm.scanToText) ?? max(scanFromKhz + 1, vm.snap.scan.toKhz)
    }

    private var scanStepKhz: Int {
        Int(vm.scanStepText) ?? max(1, vm.snap.scan.stepKhz)
    }

    private var scanSection: some View {
        VStack(spacing: 8) {
            HStack(spacing: 6) {
                InfoPill(text: vm.snap.scan.active ? loc.t("scan_status_scanning") : loc.t("scan_status_ready"),
                         color: vm.snap.scan.active ? Theme.green : Theme.muted)
                if vm.snap.scan.totalPoints > 0 {
                    Text(verbatim: "\(vm.snap.scan.roundPoints)/\(vm.snap.scan.totalPoints)")
                        .font(.system(size: 11, weight: .semibold, design: .monospaced))
                        .foregroundStyle(Theme.muted)
                } else if !vm.snap.scan.points.isEmpty {
                    Text(loc.f("scan_points_fmt", vm.snap.scan.points.count))
                        .font(.system(size: 11, weight: .semibold, design: .monospaced))
                        .foregroundStyle(Theme.muted)
                }
                Spacer(minLength: 2)
                Button {
                    showScanSettings = true
                } label: {
                    Image(systemName: "slider.horizontal.3")
                        .font(.system(size: 13, weight: .semibold))
                        .foregroundStyle(Theme.textPrimary)
                        .frame(width: 34, height: 32)
                        .background(RoundedRectangle(cornerRadius: 9, style: .continuous).fill(Theme.surface))
                        .overlay(RoundedRectangle(cornerRadius: 9, style: .continuous).strokeBorder(Theme.stroke, lineWidth: 0.8))
                }
                .buttonStyle(.plain)

                if vm.snap.scan.active {
                    scanActionButton(title: loc.t("scan_stop"), icon: "stop.fill", tint: Theme.red) {
                        vm.stopScan()
                    }
                } else {
                    scanActionButton(title: loc.t("scan_start"), icon: "play.fill", tint: Theme.accent) {
                        vm.startScan()
                    }
                    .disabled(!vm.snap.canControl)
                    .opacity(vm.snap.canControl ? 1 : 0.45)
                }
            }

            Text(scanRangeSummary)
                .font(.system(size: 10, weight: .medium, design: .monospaced))
                .foregroundStyle(Theme.muted)
                .lineLimit(1)
                .minimumScaleFactor(0.75)
                .frame(maxWidth: .infinity, alignment: .leading)

            if vm.snap.scan.active && vm.snap.scan.totalPoints > 0 {
                ProgressView(value: min(Double(vm.snap.scan.roundPoints),
                                        Double(vm.snap.scan.totalPoints)),
                             total: Double(vm.snap.scan.totalPoints))
                    .tint(Theme.accent)
            }

            if !vm.snap.canControl {
                Text(loc.t("scan_need_host"))
                    .font(.system(size: 11, design: .rounded))
                    .foregroundStyle(Theme.muted)
                    .frame(maxWidth: .infinity, alignment: .leading)
            }

            VStack(spacing: 8) {
                HStack {
                    SectionLabel(loc.t("scan_chart_title"))
                    Spacer()
                    if vm.snap.scan.hasPeak {
                        Text(loc.f("scan_peak_fmt", formatScanFreq(vm.snap.scan.peakFreqKhz), vm.snap.scan.peakLevel))
                            .font(.system(size: 9.5, weight: .semibold, design: .monospaced))
                            .foregroundStyle(Theme.amber)
                            .lineLimit(1)
                    }
                }
                ZStack {
                    GeometryReader { geo in
                        Canvas { context, size in
                            drawScanChart(context: &context, size: size)
                        }
                        .contentShape(Rectangle())
                        .gesture(
                            SpatialTapGesture()
                                .onEnded { value in
                                    guard vm.snap.canControl else { return }
                                    let ratio = min(max(value.location.x / max(geo.size.width, 1), 0), 1)
                                    let span = Double(scanToKhz - scanFromKhz)
                                    let raw = Double(scanFromKhz) + Double(ratio) * span
                                    let step = Double(max(scanStepKhz, 1))
                                    let snapped = Int((raw / step).rounded() * step)
                                    vm.tuneFromScan(freqKhz: snapped)
                                }
                        )
                    }
                    .frame(height: 310)

                    if vm.snap.scan.points.count < 2 {
                        Text(vm.snap.canControl ? loc.t("scan_empty") : loc.t("scan_empty_connect"))
                            .font(.system(size: 12, weight: .medium, design: .rounded))
                            .foregroundStyle(Theme.muted)
                            .multilineTextAlignment(.center)
                    }
                }
                .background(
                    RoundedRectangle(cornerRadius: 10, style: .continuous).fill(Theme.surface3)
                )
                .overlay(
                    RoundedRectangle(cornerRadius: 10, style: .continuous).strokeBorder(Theme.stroke, lineWidth: 0.6)
                )

                Text(loc.t("scan_tap_hint"))
                    .font(.system(size: 10, design: .rounded))
                    .foregroundStyle(Theme.muted)
                    .frame(maxWidth: .infinity, alignment: .leading)
            }
            .card(padding: 10, radius: 14)
        }
    }

    private var scanRangeSummary: String {
        var text = loc.f("scan_range_fmt", scanFromKhz, scanToKhz, scanStepKhz)
        if vm.scanRepeat { text += loc.t("scan_flags_repeat_fmt") }
        if vm.scanMaxHold { text += loc.t("scan_flags_maxhold_fmt") }
        return text
    }

    private func scanActionButton(title: String, icon: String, tint: Color,
                                  action: @escaping () -> Void) -> some View {
        Button(action: action) {
            HStack(spacing: 4) {
                Image(systemName: icon)
                    .font(.system(size: 10, weight: .bold))
                Text(title)
                    .font(.system(size: 11, weight: .semibold, design: .rounded))
                    .lineLimit(1)
            }
            .foregroundStyle(tint)
            .padding(.horizontal, 10)
            .frame(height: 32)
            .background(RoundedRectangle(cornerRadius: 9, style: .continuous).fill(tint.opacity(0.13)))
            .overlay(RoundedRectangle(cornerRadius: 9, style: .continuous).strokeBorder(tint.opacity(0.4), lineWidth: 0.8))
        }
        .buttonStyle(.plain)
    }

    private func drawScanChart(context: inout GraphicsContext, size: CGSize) {
        let insetLeft: CGFloat = 8
        let insetRight: CGFloat = 8
        let insetTop: CGFloat = 10
        let insetBottom: CGFloat = 20
        let plot = CGRect(x: insetLeft, y: insetTop,
                          width: size.width - insetLeft - insetRight,
                          height: size.height - insetTop - insetBottom)
        let from = Double(scanFromKhz)
        let to = Double(max(scanToKhz, scanFromKhz + 1))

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

    private func formatScanFreq(_ khz: Int) -> String {
        if khz >= 1000 {
            let mhz = Double(khz) / 1000.0
            return mhz >= 100 ? String(format: "%.0f", mhz) : String(format: "%.1f", mhz)
        }
        return "\(khz)"
    }

    // MARK: - DSP Ring IQ

    private var dspRingTap: String {
        let tap = vm.snap.dsp.hasMeta ? vm.snap.dsp.lastMeta.tap : vm.snap.dspSpec.meta.tap
        return tap.isEmpty ? "dsp_ring" : tap
    }

    private var iqErrorText: String {
        let code = vm.snap.dsp.lastErrorCode
        let detail = vm.snap.dsp.lastErrorDetail
        if !code.isEmpty && !detail.isEmpty { return "\(code): \(detail)" }
        if !code.isEmpty { return code }
        return detail
    }

    private var iqStatusText: String {
        if vm.iqLiveRunning { return loc.t("iq_status_live") }
        if vm.iqStreamActive { return loc.t("iq_status_streaming") }
        if vm.iqPendingActive { return loc.t("iq_status_pending") }
        return loc.t("iq_status_idle")
    }

    private var iqStatusColor: Color {
        if vm.iqLiveRunning || vm.iqStreamActive { return Theme.green }
        if vm.iqPendingActive { return Theme.amber }
        return Theme.muted
    }

    private var iqSection: some View {
        VStack(spacing: 8) {
            // 单行工具条：实时瀑布 / 单次快照 / 停止 / 详情设置
            HStack(spacing: 5) {
                iqActionButton(title: vm.iqLiveRunning ? loc.t("iq_live_running") : loc.t("iq_live_start"),
                               icon: vm.iqLiveRunning ? "waveform" : "play.fill",
                               tint: Theme.green,
                               active: vm.iqLiveRunning) {
                    if vm.iqLiveRunning {
                        vm.stopIqLiveAndRelease()
                    } else {
                        vm.startIqLive()
                    }
                }
                iqActionButton(title: loc.t("iq_snapshot"), icon: "camera", tint: Theme.accent,
                               enabled: !vm.iqLiveRunning) {
                    vm.requestIqRead()
                }
                iqActionButton(title: loc.t("iq_stop"), icon: "stop.fill", tint: Theme.red) {
                    vm.stopIqLiveAndRelease()
                }
                Button {
                    showIqDetails = true
                } label: {
                    Image(systemName: "slider.horizontal.3")
                        .font(.system(size: 13, weight: .semibold))
                        .foregroundStyle(Theme.textPrimary)
                        .frame(width: 36, height: 32)
                        .background(RoundedRectangle(cornerRadius: 9, style: .continuous).fill(Theme.surface))
                        .overlay(RoundedRectangle(cornerRadius: 9, style: .continuous).strokeBorder(Theme.stroke, lineWidth: 0.8))
                }
                .buttonStyle(.plain)
            }

            // 单行数据条
            HStack(spacing: 6) {
                HStack(spacing: 3) {
                    Circle()
                        .fill(iqStatusColor)
                        .frame(width: 5, height: 5)
                    Text(iqStatusText)
                        .font(.system(size: 9.5, weight: .bold, design: .rounded))
                        .foregroundStyle(iqStatusColor)
                }
                Text(loc.f("iq_data_bar_fmt", dspRingTap,
                           vm.snap.dspSpec.avgPeriodMs,
                           vm.snap.dspSpec.avgGapMs,
                           vm.snap.dspSpec.blocksAnalyzed))
                    .font(.system(size: 9.5, weight: .medium, design: .monospaced))
                    .foregroundStyle(Theme.muted)
                    .lineLimit(1)
                    .minimumScaleFactor(0.72)
                Spacer(minLength: 0)
            }
            .padding(.horizontal, 8)
            .frame(height: 24)
            .background(RoundedRectangle(cornerRadius: 8, style: .continuous).fill(Theme.surface))
            .overlay(RoundedRectangle(cornerRadius: 8, style: .continuous).strokeBorder(Theme.stroke, lineWidth: 0.6))

            if !iqErrorText.isEmpty {
                HStack(alignment: .top, spacing: 6) {
                    Image(systemName: "exclamationmark.triangle.fill")
                        .font(.system(size: 11))
                        .foregroundStyle(Theme.red)
                    Text(iqErrorText)
                        .font(.system(size: 10.5, weight: .medium, design: .monospaced))
                        .foregroundStyle(Theme.textSecondary)
                        .fixedSize(horizontal: false, vertical: true)
                    Spacer(minLength: 0)
                }
                .padding(8)
                .background(RoundedRectangle(cornerRadius: 10).fill(Theme.red.opacity(0.10)))
                .overlay(RoundedRectangle(cornerRadius: 10).strokeBorder(Theme.red.opacity(0.32), lineWidth: 0.8))
            }

            if !vm.snap.canControl {
                Text(loc.t("iq_need_ext"))
                    .font(.system(size: 10.5, design: .rounded))
                    .foregroundStyle(Theme.muted)
                    .frame(maxWidth: .infinity, alignment: .leading)
            } else if vm.snap.demod == "WFM" {
                Text(loc.t("iq_need_nonwfm"))
                    .font(.system(size: 10.5, weight: .medium, design: .rounded))
                    .foregroundStyle(Theme.amber)
                    .frame(maxWidth: .infinity, alignment: .leading)
            }

            // 频谱图
            VStack(spacing: 6) {
                HStack(spacing: 6) {
                    SectionLabel(loc.t("iq_spectrum_title"))
                        .lineLimit(1)
                        .minimumScaleFactor(0.8)
                    Spacer(minLength: 2)
                    if vm.snap.dspSpec.hasFrame {
                        Text(loc.f("iq_peak_fmt", vm.snap.dspSpec.peakDb, vm.snap.dspSpec.peakFreqHz))
                            .font(.system(size: 9.5, weight: .semibold, design: .monospaced))
                            .foregroundStyle(Theme.amber)
                            .lineLimit(1)
                            .minimumScaleFactor(0.75)
                    }
                }
                ZStack {
                    Canvas { context, size in
                        drawDspSpectrum(context: &context, size: size)
                    }
                    .background(
                        RoundedRectangle(cornerRadius: 10, style: .continuous).fill(Theme.surface3)
                    )
                    .clipShape(RoundedRectangle(cornerRadius: 10, style: .continuous))
                    .overlay(
                        RoundedRectangle(cornerRadius: 10, style: .continuous).strokeBorder(Theme.stroke, lineWidth: 0.6)
                    )
                    if !vm.snap.dspSpec.hasFrame {
                        Text(loc.t("iq_empty"))
                            .font(.system(size: 12, weight: .medium, design: .rounded))
                            .foregroundStyle(Theme.muted)
                    }
                }
                .frame(height: 176)
            }
            .card(padding: 10, radius: 14)

            // 瀑布图
            VStack(spacing: 6) {
                HStack {
                    SectionLabel(loc.t("iq_waterfall_title"))
                    Spacer()
                    Text(loc.f("iq_rows_fmt", vm.waterfallDataRows, vm.waterfallGapRows))
                        .font(.system(size: 9.5, weight: .medium, design: .monospaced))
                        .foregroundStyle(Theme.muted)
                        .lineLimit(1)
                }
                ZStack {
                    RoundedRectangle(cornerRadius: 10, style: .continuous).fill(Theme.surface3)
                    if let image = colorScheme == .dark ? vm.waterfallImageDark : vm.waterfallImageLight {
                        GeometryReader { geo in
                            // 固定 128 列 × 120 槽位：整宽拉伸映射全部 bin，禁止任何横向裁切
                            Image(decorative: image, scale: 1)
                                .resizable()
                                .interpolation(.none)
                                .frame(width: geo.size.width, height: 250, alignment: .top)
                                .clipped()
                        }
                        .frame(height: 250)
                        .clipShape(RoundedRectangle(cornerRadius: 10, style: .continuous))
                    } else {
                        Text(loc.t("iq_no_waterfall"))
                            .font(.system(size: 11, weight: .medium, design: .rounded))
                            .foregroundStyle(Theme.muted)
                    }
                }
                .frame(height: 250)
                .clipShape(RoundedRectangle(cornerRadius: 10, style: .continuous))
                .overlay(
                    RoundedRectangle(cornerRadius: 10, style: .continuous).strokeBorder(Theme.stroke, lineWidth: 0.6)
                )

                Text(loc.t(vm.iqShowGapRows ? "iq_gap_note" : "iq_gap_note_compact"))
                    .font(.system(size: 9.5, design: .rounded))
                    .foregroundStyle(Theme.muted)
                    .lineLimit(2)
                    .fixedSize(horizontal: false, vertical: true)
                    .frame(maxWidth: .infinity, alignment: .leading)
            }
            .card(padding: 10, radius: 14)
        }
    }

    private func iqActionButton(title: String, icon: String, tint: Color,
                                active: Bool = false, enabled: Bool = true,
                                action: @escaping () -> Void) -> some View {
        Button(action: action) {
            HStack(spacing: 4) {
                Image(systemName: icon)
                    .font(.system(size: 10, weight: .bold))
                Text(title)
                    .font(.system(size: 10.5, weight: .semibold, design: .rounded))
                    .lineLimit(1)
                    .minimumScaleFactor(0.7)
            }
            .foregroundStyle(tint)
            .frame(maxWidth: .infinity)
            .frame(height: 32)
            .background(RoundedRectangle(cornerRadius: 9, style: .continuous).fill(tint.opacity(active ? 0.26 : 0.12)))
            .overlay(RoundedRectangle(cornerRadius: 9, style: .continuous).strokeBorder(tint.opacity(active ? 0.78 : 0.36), lineWidth: 0.8))
        }
        .buttonStyle(.plain)
        .disabled(!vm.snap.canControl || !enabled)
        .opacity((vm.snap.canControl && enabled) ? 1 : 0.45)
    }

    private func drawDspSpectrum(context: inout GraphicsContext, size: CGSize) {
        let insetLeft: CGFloat = 8
        let insetRight: CGFloat = 8
        let insetTop: CGFloat = 10
        let insetBottom: CGFloat = 18
        let plot = CGRect(x: insetLeft, y: insetTop,
                          width: size.width - insetLeft - insetRight,
                          height: size.height - insetTop - insetBottom)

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

        // 频率轴标注：-Fs/2、0、+Fs/2（中心频）
        let fs = vm.snap.dspSpec.sampleRate > 0 ? vm.snap.dspSpec.sampleRate : Double(vm.snap.dspSpec.meta.fsHz)
        let labels: [String]
        if fs > 0 {
            let half = fs / 2000.0
            if half >= 10 {
                labels = [String(format: "-%.0fk", half), "0", String(format: "+%.0fk", half)]
            } else {
                labels = [String(format: "-%.1fk", half), "0", String(format: "+%.1fk", half)]
            }
        } else {
            labels = ["-Fs/2", "0", "+Fs/2"]
        }
        context.draw(Text(labels[0]).font(.system(size: 8.5, weight: .medium, design: .monospaced)).foregroundColor(Theme.muted),
                     at: CGPoint(x: plot.minX, y: plot.maxY + 9), anchor: .leading)
        context.draw(Text(labels[1]).font(.system(size: 8.5, weight: .medium, design: .monospaced)).foregroundColor(Theme.muted),
                     at: CGPoint(x: plot.midX, y: plot.maxY + 9), anchor: .center)
        context.draw(Text(labels[2]).font(.system(size: 8.5, weight: .medium, design: .monospaced)).foregroundColor(Theme.muted),
                     at: CGPoint(x: plot.maxX, y: plot.maxY + 9), anchor: .trailing)

        // 中心频竖线
        var centerLine = Path()
        centerLine.move(to: CGPoint(x: plot.midX, y: plot.minY))
        centerLine.addLine(to: CGPoint(x: plot.midX, y: plot.maxY))
        context.stroke(centerLine, with: .color(Theme.accent.opacity(0.55)),
                       style: StrokeStyle(lineWidth: 1, dash: [3, 3]))

        let bins = vm.snap.dspSpec.bins
        guard bins.count >= 2 else { return }
        let minDb = vm.snap.dspSpec.autoMinDb
        let maxDb = vm.snap.dspSpec.autoMaxDb > minDb + 6 ? vm.snap.dspSpec.autoMaxDb : minDb + 40
        let span = max(maxDb - minDb, 1)

        var line = Path()
        var area = Path()
        var peakIndex = 0
        var peakValue = -Double.greatestFiniteMagnitude
        for (index, value) in bins.enumerated() {
            let x = plot.minX + plot.width * CGFloat(index) / CGFloat(bins.count - 1)
            let ratio = CGFloat(min(max((value - minDb) / span, 0), 1))
            let y = plot.maxY - plot.height * ratio
            let p = CGPoint(x: x, y: y)
            if value > peakValue {
                peakValue = value
                peakIndex = index
            }
            if index == 0 {
                line.move(to: p)
                area.move(to: CGPoint(x: x, y: plot.maxY))
                area.addLine(to: p)
            } else {
                line.addLine(to: p)
                area.addLine(to: p)
            }
        }
        area.addLine(to: CGPoint(x: plot.maxX, y: plot.maxY))
        area.closeSubpath()
        context.fill(area, with: .linearGradient(
            Gradient(colors: [Theme.accent.opacity(0.34), Theme.accent.opacity(0.02)]),
            startPoint: CGPoint(x: 0, y: plot.minY),
            endPoint: CGPoint(x: 0, y: plot.maxY)))
        context.stroke(line, with: .color(Theme.accent), lineWidth: 1.6)

        // 峰值标注点
        let px = plot.minX + plot.width * CGFloat(peakIndex) / CGFloat(bins.count - 1)
        let pr = CGFloat(min(max((peakValue - minDb) / span, 0), 1))
        let py = plot.maxY - plot.height * pr
        let dot = Path(ellipseIn: CGRect(x: px - 2.5, y: py - 2.5, width: 5, height: 5))
        context.fill(dot, with: .color(Theme.amber))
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

// MARK: - DSP Ring IQ 详情弹窗

struct IqDetailsSheet: View {
    @EnvironmentObject var vm: RadioViewModel
    @EnvironmentObject var loc: LocalizationManager
    @Environment(\.dismiss) private var dismiss

    private var dspRingTap: String {
        let tap = vm.snap.dsp.hasMeta ? vm.snap.dsp.lastMeta.tap : vm.snap.dspSpec.meta.tap
        return tap.isEmpty ? "dsp_ring" : tap
    }

    var body: some View {
        NavigationStack {
            ScrollView {
                VStack(spacing: 8) {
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

                    VStack(spacing: 8) {
                        HStack(spacing: 12) {
                            statItem(loc.t("iq_stat_tap"), dspRingTap)
                            statItem(loc.t("iq_stat_pairs"),
                                     loc.f("iq_stat_pairs_fmt",
                                           vm.snap.dsp.lastMeta.pairs > 0 ? vm.snap.dsp.lastMeta.pairs : vm.snap.dsp.requestedPairs))
                        }
                        HStack(spacing: 12) {
                            statItem(loc.t("iq_stat_fs"),
                                     loc.f("iq_stat_fs_fmt",
                                           vm.snap.dsp.lastMeta.fsHz > 0 ? vm.snap.dsp.lastMeta.fsHz : Int(vm.snap.dspSpec.sampleRate)))
                            statItem(loc.t("iq_stat_period"), loc.f("iq_stat_ms_fmt", vm.snap.dspSpec.avgPeriodMs))
                        }
                        HStack(spacing: 12) {
                            statItem(loc.t("iq_stat_gap_avg"), loc.f("iq_stat_ms_fmt", vm.snap.dspSpec.avgGapMs))
                            statItem(loc.t("iq_stat_gap_last"), loc.f("iq_stat_ms_fmt", vm.snap.dspSpec.lastGapMs))
                        }
                        HStack(spacing: 12) {
                            statItem(loc.t("iq_stat_blocks"), "\(vm.snap.dsp.stats.blocksCompleted)")
                            statItem(loc.t("iq_stat_skipped"), "\(vm.snap.dspSpec.blocksSkipped)")
                        }
                        HStack(spacing: 12) {
                            statItem(loc.t("iq_stat_seq_gaps"), "\(vm.snap.dsp.stats.seqGaps)")
                            statItem(loc.t("iq_stat_malformed"), "\(vm.snap.dsp.stats.malformedLines)")
                        }
                    }
                    .card(padding: 12, radius: 14)

                    if vm.snap.dsp.hasSummary {
                        let s = vm.snap.dsp.lastSummary
                        Text(loc.f("iq_summary_fmt", s.ok, s.failed, s.blocks, s.elapsedMs, s.avgBlockMs))
                            .font(.system(size: 10, weight: .medium, design: .monospaced))
                            .foregroundStyle(Theme.muted)
                            .frame(maxWidth: .infinity, alignment: .leading)
                            .padding(.horizontal, 4)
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

    private func statItem(_ label: String, _ value: String) -> some View {
        HStack(spacing: 6) {
            Text(label)
                .font(.system(size: 11, weight: .medium, design: .rounded))
                .foregroundStyle(Theme.muted)
            Spacer(minLength: 0)
            Text(value)
                .font(.system(size: 11, weight: .semibold, design: .monospaced))
                .foregroundStyle(Theme.textPrimary)
                .lineLimit(1)
                .minimumScaleFactor(0.7)
        }
        .frame(maxWidth: .infinity, alignment: .leading)
    }
}
