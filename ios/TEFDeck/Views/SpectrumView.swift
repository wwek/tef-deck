import SwiftUI

struct SpectrumView: View {
    @EnvironmentObject var vm: RadioViewModel
    @State private var mode = 0
    @State private var showScanSettings = false

    var body: some View {
        NavigationStack {
            ScrollView {
                VStack(spacing: 12) {
                    Picker("频谱视图", selection: $mode) {
                        Text("扫频频谱").tag(0)
                        Text("DSP Ring IQ").tag(1)
                    }
                    .pickerStyle(.segmented)

                    if mode == 0 {
                        scanSection
                    } else {
                        iqSection
                    }

                    HStack(spacing: 6) {
                        Image(systemName: "wifi")
                        Text("iOS 为纯网络模式（无需 USB 串口 / USB 音频）")
                            .font(.system(size: 11, weight: .medium, design: .rounded))
                    }
                    .foregroundStyle(Theme.muted)
                    .frame(maxWidth: .infinity)
                    .padding(.top, 2)
                }
                .padding(.horizontal, 16)
                .padding(.top, 8)
                .padding(.bottom, 24)
            }
            .background(Theme.bg.ignoresSafeArea())
            .navigationTitle("频谱")
            .navigationBarTitleDisplayMode(.inline)
            .toolbarBackground(Theme.bg, for: .navigationBar)
        }
        .sheet(isPresented: $showScanSettings) {
            ScanSettingsSheet()
                .presentationDetents([.height(430)])
                .presentationDragIndicator(.visible)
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
        VStack(spacing: 12) {
            VStack(alignment: .leading, spacing: 12) {
                HStack(spacing: 8) {
                    InfoPill(text: vm.snap.scan.active ? "扫描中" : "就绪",
                             color: vm.snap.scan.active ? Theme.green : Theme.muted)
                    if vm.snap.scan.totalPoints > 0 {
                        Text("\(vm.snap.scan.roundPoints)/\(vm.snap.scan.totalPoints)")
                            .font(.system(size: 12, weight: .semibold, design: .monospaced))
                            .foregroundStyle(Theme.muted)
                    } else if !vm.snap.scan.points.isEmpty {
                        Text("\(vm.snap.scan.points.count) 点")
                            .font(.system(size: 12, weight: .semibold, design: .monospaced))
                            .foregroundStyle(Theme.muted)
                    }
                    Spacer()
                    Button {
                        showScanSettings = true
                    } label: {
                        Image(systemName: "slider.horizontal.3")
                            .font(.system(size: 14, weight: .semibold))
                            .foregroundStyle(Color.primary)
                            .frame(width: 34, height: 34)
                            .background(RoundedRectangle(cornerRadius: 9).fill(Theme.surface2))
                    }
                    .buttonStyle(.plain)

                    if vm.snap.scan.active {
                        Button {
                            vm.stopScan()
                        } label: {
                            Label("停止", systemImage: "stop.fill")
                                .font(.system(size: 12, weight: .semibold, design: .rounded))
                                .foregroundStyle(Theme.red)
                                .padding(.horizontal, 12)
                                .padding(.vertical, 8)
                                .background(RoundedRectangle(cornerRadius: 10).fill(Theme.red.opacity(0.14)))
                                .overlay(RoundedRectangle(cornerRadius: 10).stroke(Theme.red.opacity(0.4), lineWidth: 1))
                        }
                        .buttonStyle(.plain)
                    } else {
                        Button {
                            vm.startScan()
                        } label: {
                            Label("开始扫描", systemImage: "play.fill")
                                .font(.system(size: 12, weight: .semibold, design: .rounded))
                                .foregroundStyle(Color.black.opacity(0.85))
                                .padding(.horizontal, 12)
                                .padding(.vertical, 8)
                                .background(RoundedRectangle(cornerRadius: 10).fill(Theme.accent))
                        }
                        .buttonStyle(.plain)
                        .disabled(!vm.snap.canControl)
                        .opacity(vm.snap.canControl ? 1 : 0.45)
                    }
                }

                Text("\(scanFromKhz) – \(scanToKhz) kHz · 步进 \(scanStepKhz) kHz\(vm.scanRepeat ? " · 循环" : "")\(vm.scanMaxHold ? " · Max Hold" : "")")
                    .font(.system(size: 11, weight: .medium, design: .monospaced))
                    .foregroundStyle(Theme.muted)

                if vm.snap.scan.active && vm.snap.scan.totalPoints > 0 {
                    ProgressView(value: min(Double(vm.snap.scan.roundPoints),
                                            Double(vm.snap.scan.totalPoints)),
                                 total: Double(vm.snap.scan.totalPoints))
                        .tint(Theme.accent)
                }

                if !vm.snap.canControl {
                    Text("连接支持扫描的主机后可触发网络扫频")
                        .font(.system(size: 12, design: .rounded))
                        .foregroundStyle(Theme.muted)
                }
            }
            .card()

            VStack(alignment: .leading, spacing: 10) {
                HStack {
                    SectionLabel("扫频曲线")
                    Spacer()
                    if vm.snap.scan.hasPeak {
                        Text("峰值 \(formatScanFreq(vm.snap.scan.peakFreqKhz)) · \(String(format: "%.1f", vm.snap.scan.peakLevel)) dBf")
                            .font(.system(size: 11, weight: .semibold, design: .monospaced))
                            .foregroundStyle(Theme.amber)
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
                    .frame(height: 230)

                    if vm.snap.scan.points.count < 2 {
                        Text(vm.snap.canControl ? "尚无扫频数据\n点按「开始扫描」获取网络扫频曲线" : "连接主机后触发扫频")
                            .font(.system(size: 13, weight: .medium, design: .rounded))
                            .foregroundStyle(Theme.muted)
                            .multilineTextAlignment(.center)
                    }
                }
                .background(RoundedRectangle(cornerRadius: 10).fill(Theme.surface3))

                Text("点按频谱任意位置即可调谐到对应频率")
                    .font(.system(size: 11, design: .rounded))
                    .foregroundStyle(Theme.muted)
            }
            .card()
        }
    }

    private func drawScanChart(context: inout GraphicsContext, size: CGSize) {
        let inset: CGFloat = 6
        let plot = CGRect(x: inset, y: inset, width: size.width - inset * 2, height: size.height - inset * 2 - 16)
        let from = Double(scanFromKhz)
        let to = Double(max(scanToKhz, scanFromKhz + 1))

        // 网格
        for i in 0...4 {
            let y = plot.minY + plot.height * CGFloat(i) / 4.0
            var path = Path()
            path.move(to: CGPoint(x: plot.minX, y: y))
            path.addLine(to: CGPoint(x: plot.maxX, y: y))
            context.stroke(path, with: .color(Theme.stroke), lineWidth: 1)
        }
        for i in 0...4 {
            let x = plot.minX + plot.width * CGFloat(i) / 4.0
            var path = Path()
            path.move(to: CGPoint(x: x, y: plot.minY))
            path.addLine(to: CGPoint(x: x, y: plot.maxY))
            context.stroke(path, with: .color(Theme.stroke.opacity(0.6)), lineWidth: 1)
            let freq = from + (to - from) * Double(i) / 4.0
            let label = formatScanFreq(Int(freq.rounded()))
            context.draw(Text(label)
                            .font(.system(size: 9, weight: .medium, design: .monospaced))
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
                Gradient(colors: [Theme.accent.opacity(0.38), Theme.accent.opacity(0.02)]),
                startPoint: CGPoint(x: 0, y: plot.minY),
                endPoint: CGPoint(x: 0, y: plot.maxY)))
            context.stroke(line, with: .color(Theme.accent), lineWidth: 1.8)

            if vm.snap.scan.hasPeak {
                let p = CGPoint(x: mapX(vm.snap.scan.peakFreqKhz), y: mapY(vm.snap.scan.peakLevel))
                let dot = Path(ellipseIn: CGRect(x: p.x - 3.5, y: p.y - 3.5, width: 7, height: 7))
                context.fill(dot, with: .color(Theme.amber))
            }
        }

        // 当前调谐频率标记
        let tunedKhz = Double(vm.snap.effectiveFreqHz) / 1000.0
        if tunedKhz >= from && tunedKhz <= to {
            let x = plot.minX + plot.width * CGFloat((tunedKhz - from) / (to - from))
            var path = Path()
            path.move(to: CGPoint(x: x, y: plot.minY))
            path.addLine(to: CGPoint(x: x, y: plot.maxY))
            context.stroke(path, with: .color(Theme.green.opacity(0.9)), style: StrokeStyle(lineWidth: 1.5, dash: [4, 3]))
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

    private var iqSection: some View {
        VStack(spacing: 12) {
            VStack(alignment: .leading, spacing: 12) {
                HStack(spacing: 8) {
                    InfoPill(text: "tap=\(dspRingTap)",
                             color: Theme.accent)
                    if vm.snap.dsp.streamActive {
                        InfoPill(text: "流式", color: Theme.green)
                    } else if vm.snap.dsp.requestPending {
                        InfoPill(text: "请求中", color: Theme.amber)
                    } else {
                        InfoPill(text: "空闲", color: Theme.muted)
                    }
                    Spacer()
                    Text("\(vm.snap.dspSpec.blocksAnalyzed) 块")
                        .font(.system(size: 12, weight: .semibold, design: .monospaced))
                        .foregroundStyle(Theme.muted)
                }

                HStack(spacing: 8) {
                    iqActionButton(title: "读取 128 对", icon: "waveform.path", tint: Theme.accent) {
                        vm.requestIqRead()
                    }
                    iqActionButton(title: "流式 16 块", icon: "square.stack.3d.up", tint: Theme.green) {
                        vm.requestIqStream()
                    }
                    iqActionButton(title: "停止", icon: "stop.fill", tint: Theme.red) {
                        vm.requestIqStop()
                    }
                }

                if !vm.snap.canControl {
                    Text("连接支持 @IQ 的 Extended 固件后可读取 DSP Ring IQ")
                        .font(.system(size: 12, design: .rounded))
                        .foregroundStyle(Theme.muted)
                } else if vm.snap.demod == "WFM" {
                    Text("DSP Ring IQ 需要非 WFM 解调（可切到 AM / USB 等），并保持 @SIG,off")
                        .font(.system(size: 12, weight: .medium, design: .rounded))
                        .foregroundStyle(Theme.amber)
                }
            }
            .card()

            if !iqErrorText.isEmpty {
                HStack(alignment: .top, spacing: 8) {
                    Image(systemName: "exclamationmark.triangle.fill")
                        .foregroundStyle(Theme.red)
                    Text(iqErrorText)
                        .font(.system(size: 12, weight: .medium, design: .rounded))
                        .fixedSize(horizontal: false, vertical: true)
                    Spacer(minLength: 0)
                }
                .padding(12)
                .background(RoundedRectangle(cornerRadius: 12).fill(Theme.red.opacity(0.12)))
                .overlay(RoundedRectangle(cornerRadius: 12).stroke(Theme.red.opacity(0.35), lineWidth: 1))
            }

            VStack(alignment: .leading, spacing: 10) {
                HStack {
                    SectionLabel("DSP Ring 频谱（128 点复数 FFT）")
                    Spacer()
                    if vm.snap.dspSpec.hasFrame {
                        Text(String(format: "峰值 %.1f dB @ %.0f Hz", vm.snap.dspSpec.peakDb, vm.snap.dspSpec.peakFreqHz))
                            .font(.system(size: 10, weight: .semibold, design: .monospaced))
                            .foregroundStyle(Theme.amber)
                    }
                }

                ZStack {
                    Canvas { context, size in
                        drawDspSpectrum(context: &context, size: size)
                    }
                    .frame(height: 150)
                    .background(RoundedRectangle(cornerRadius: 10).fill(Theme.surface3))

                    if !vm.snap.dspSpec.hasFrame {
                        Text("等待 DSP Ring IQ 数据…")
                            .font(.system(size: 13, weight: .medium, design: .rounded))
                            .foregroundStyle(Theme.muted)
                    }
                }

                HStack {
                    SectionLabel("瀑布图")
                    Spacer()
                    Text("数据行 \(vm.snap.dspSpec.dataRows) · gap 行 \(vm.snap.dspSpec.gapRows)")
                        .font(.system(size: 10, weight: .medium, design: .monospaced))
                        .foregroundStyle(Theme.muted)
                }

                ZStack {
                    RoundedRectangle(cornerRadius: 10).fill(Theme.surface3)
                    if let image = vm.waterfallImage {
                        Image(decorative: image, scale: 1)
                            .resizable()
                            .interpolation(.low)
                            .aspectRatio(contentMode: .fill)
                            .clipShape(RoundedRectangle(cornerRadius: 10))
                    } else {
                        Text("尚无瀑布数据")
                            .font(.system(size: 12, weight: .medium, design: .rounded))
                            .foregroundStyle(Theme.muted)
                    }
                }
                .frame(height: 250)
                .clipped()

                Text("块间 gap 以暗色行/时间统计呈现，不将不连续块拼接为连续采样")
                    .font(.system(size: 11, design: .rounded))
                    .foregroundStyle(Theme.muted)
            }
            .card()

            dspStatsCard
        }
    }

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

    private func iqActionButton(title: String, icon: String, tint: Color,
                                action: @escaping () -> Void) -> some View {
        Button(action: action) {
            VStack(spacing: 4) {
                Image(systemName: icon)
                    .font(.system(size: 13, weight: .semibold))
                Text(title)
                    .font(.system(size: 11, weight: .semibold, design: .rounded))
                    .lineLimit(1)
                    .minimumScaleFactor(0.75)
            }
            .foregroundStyle(tint)
            .frame(maxWidth: .infinity)
            .padding(.vertical, 8)
            .background(RoundedRectangle(cornerRadius: 10).fill(tint.opacity(0.12)))
            .overlay(RoundedRectangle(cornerRadius: 10).stroke(tint.opacity(0.35), lineWidth: 1))
        }
        .buttonStyle(.plain)
        .disabled(!vm.snap.canControl)
        .opacity(vm.snap.canControl ? 1 : 0.45)
    }

    private func drawDspSpectrum(context: inout GraphicsContext, size: CGSize) {
        let inset: CGFloat = 8
        let plot = CGRect(x: inset, y: inset, width: size.width - inset * 2, height: size.height - inset * 2)

        for i in 0...3 {
            let y = plot.minY + plot.height * CGFloat(i) / 3.0
            var path = Path()
            path.move(to: CGPoint(x: plot.minX, y: y))
            path.addLine(to: CGPoint(x: plot.maxX, y: y))
            context.stroke(path, with: .color(Theme.stroke), lineWidth: 1)
        }
        for i in 0...4 {
            let x = plot.minX + plot.width * CGFloat(i) / 4.0
            var path = Path()
            path.move(to: CGPoint(x: x, y: plot.minY))
            path.addLine(to: CGPoint(x: x, y: plot.maxY))
            context.stroke(path, with: .color(Theme.stroke.opacity(0.6)), lineWidth: 1)
        }

        let bins = vm.snap.dspSpec.bins
        guard bins.count >= 2 else { return }
        let minDb = vm.snap.dspSpec.autoMinDb
        let maxDb = vm.snap.dspSpec.autoMaxDb > minDb + 6 ? vm.snap.dspSpec.autoMaxDb : minDb + 40
        let span = max(maxDb - minDb, 1)

        var line = Path()
        var area = Path()
        for (index, value) in bins.enumerated() {
            let x = plot.minX + plot.width * CGFloat(index) / CGFloat(bins.count - 1)
            let ratio = CGFloat(min(max((value - minDb) / span, 0), 1))
            let y = plot.maxY - plot.height * ratio
            let p = CGPoint(x: x, y: y)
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
            Gradient(colors: [Theme.accent.opacity(0.35), Theme.accent.opacity(0.02)]),
            startPoint: CGPoint(x: 0, y: plot.minY),
            endPoint: CGPoint(x: 0, y: plot.maxY)))
        context.stroke(line, with: .color(Theme.accent), lineWidth: 1.6)
    }

    private var dspStatsCard: some View {
        VStack(alignment: .leading, spacing: 10) {
            SectionLabel("DSP Ring 统计")
            VStack(spacing: 8) {
                HStack(spacing: 12) {
                    statItem("tap", dspRingTap)
                    statItem("块大小", "\(vm.snap.dsp.lastMeta.pairs > 0 ? vm.snap.dsp.lastMeta.pairs : vm.snap.dsp.requestedPairs) 对")
                }
                HStack(spacing: 12) {
                    statItem("采样率", "\(vm.snap.dsp.lastMeta.fsHz > 0 ? vm.snap.dsp.lastMeta.fsHz : Int(vm.snap.dspSpec.sampleRate)) Hz")
                    statItem("块率 avg", String(format: "%.1f ms", vm.snap.dspSpec.avgPeriodMs))
                }
                HStack(spacing: 12) {
                    statItem("gap avg", String(format: "%.1f ms", vm.snap.dspSpec.avgGapMs))
                    statItem("gap last", String(format: "%.1f ms", vm.snap.dspSpec.lastGapMs))
                }
                HStack(spacing: 12) {
                    statItem("完成块", "\(vm.snap.dsp.stats.blocksCompleted)")
                    statItem("跳过块", "\(vm.snap.dspSpec.blocksSkipped)")
                }
                HStack(spacing: 12) {
                    statItem("seq gaps", "\(vm.snap.dsp.stats.seqGaps)")
                    statItem("畸形行", "\(vm.snap.dsp.stats.malformedLines)")
                }
            }
            if vm.snap.dsp.hasSummary {
                Text(String(format: "最近流式汇总：ok=%d failed=%d blocks=%d elapsed=%d ms avg=%.1f ms",
                            vm.snap.dsp.lastSummary.ok, vm.snap.dsp.lastSummary.failed,
                            vm.snap.dsp.lastSummary.blocks, vm.snap.dsp.lastSummary.elapsedMs,
                            vm.snap.dsp.lastSummary.avgBlockMs))
                    .font(.system(size: 10, weight: .medium, design: .monospaced))
                    .foregroundStyle(Theme.muted)
            }
        }
        .card()
    }

    private func statItem(_ label: String, _ value: String) -> some View {
        HStack(spacing: 6) {
            Text(label)
                .font(.system(size: 11, weight: .medium, design: .rounded))
                .foregroundStyle(Theme.muted)
            Spacer(minLength: 0)
            Text(value)
                .font(.system(size: 11, weight: .semibold, design: .monospaced))
                .lineLimit(1)
                .minimumScaleFactor(0.7)
        }
        .frame(maxWidth: .infinity, alignment: .leading)
    }
}

// MARK: - 扫频设置

struct ScanSettingsSheet: View {
    @EnvironmentObject var vm: RadioViewModel
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        NavigationStack {
            Form {
                Section("频率范围（kHz）") {
                    HStack {
                        Text("起始")
                        Spacer()
                        TextField("87500", text: $vm.scanFromText)
                            .keyboardType(.numberPad)
                            .multilineTextAlignment(.trailing)
                            .monospacedDigit()
                            .frame(width: 120)
                    }
                    HStack {
                        Text("终止")
                        Spacer()
                        TextField("108000", text: $vm.scanToText)
                            .keyboardType(.numberPad)
                            .multilineTextAlignment(.trailing)
                            .monospacedDigit()
                            .frame(width: 120)
                    }
                    HStack {
                        Text("步进")
                        Spacer()
                        TextField("100", text: $vm.scanStepText)
                            .keyboardType(.numberPad)
                            .multilineTextAlignment(.trailing)
                            .monospacedDigit()
                            .frame(width: 120)
                    }
                }
                Section("扫描选项") {
                    Toggle("循环扫描", isOn: $vm.scanRepeat)
                    Toggle("Max Hold（保留峰值）", isOn: $vm.scanMaxHold)
                }
                Section {
                    Text("提示：FM 常用 87500–108000 / 100 kHz；MW 520–1710 / 9 kHz；SW 2300–26100 / 5 kHz。")
                        .font(.system(size: 12))
                        .foregroundStyle(Theme.muted)
                }
            }
            .navigationTitle("扫频设置")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .confirmationAction) {
                    Button("完成") { dismiss() }
                }
            }
        }
    }
}
