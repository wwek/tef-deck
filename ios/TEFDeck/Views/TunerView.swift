import SwiftUI

struct TunerView: View {
    @EnvironmentObject var vm: RadioViewModel
    @State private var showKeypad = false
    @State private var showServerPicker = false
    @State private var dragStartFreq: Int?
    @State private var dragLastSent = 0

    var body: some View {
        NavigationStack {
            ScrollView {
                VStack(spacing: 12) {
                    connectionCapsule
                    frequencyCard
                    bandModeCard
                    signalCard
                    rdsCard
                    if !vm.snap.isReady, !connectionErrorText.isEmpty {
                        errorCard(connectionErrorText)
                    }
                }
                .padding(.horizontal, 16)
                .padding(.top, 8)
                .padding(.bottom, 24)
            }
            .background(Theme.bg.ignoresSafeArea())
            .safeAreaInset(edge: .bottom, spacing: 0) { audioBar }
            .navigationTitle("调谐")
            .navigationBarTitleDisplayMode(.inline)
            .toolbarBackground(Theme.bg, for: .navigationBar)
        }
        .sheet(isPresented: $showKeypad) {
            KeypadSheet()
                .presentationDetents([.height(520)])
                .presentationDragIndicator(.visible)
        }
        .sheet(isPresented: $showServerPicker) {
            ServerPickerSheet()
        }
    }

    private var activeProfile: ServerProfile? { vm.activeProfile() }

    private var statusColor: Color {
        if vm.snap.isReady { return Theme.green }
        switch vm.snap.connPhase {
        case "connecting", "authenticating", "handshaking", "reconnecting": return Theme.amber
        case "auth_failed": return Theme.red
        default: return vm.snap.lastError.isEmpty ? Theme.muted : Theme.red
        }
    }

    private var statusText: String {
        if vm.snap.isReady {
            let endpoint = vm.snap.endpointLabel.isEmpty
                ? "\(activeProfile?.host ?? ""):\(activeProfile?.port ?? 7373)"
                : vm.snap.endpointLabel
            return "已连接 \(endpoint)"
        }
        switch vm.snap.connPhase {
        case "connecting": return "正在连接…"
        case "authenticating": return "正在认证…"
        case "handshaking": return "握手协商中…"
        case "reconnecting": return "自动重连中（第 \(max(1, vm.snap.reconnectAttempt)) 次）…"
        case "auth_failed": return "认证失败 · 请检查密码"
        default: return "未连接 · 点按选择主机"
        }
    }

    private var connectionErrorText: String {
        if !vm.snap.lastErrorDetail.isEmpty { return "\(vm.snap.lastError)（\(vm.snap.lastErrorDetail)）" }
        return vm.snap.lastError
    }

    private var connectionCapsule: some View {
        Button {
            showServerPicker = true
        } label: {
            HStack(spacing: 10) {
                Circle()
                    .fill(statusColor)
                    .frame(width: 9, height: 9)
                    .shadow(color: statusColor.opacity(0.7), radius: 4)
                VStack(alignment: .leading, spacing: 3) {
                    Text(activeProfile?.name ?? "选择主机")
                        .font(.system(size: 13, weight: .semibold, design: .rounded))
                        .foregroundStyle(Color.primary)
                        .lineLimit(1)
                    HStack(spacing: 6) {
                        Text(statusText)
                            .font(.system(size: 11, weight: .medium, design: .rounded))
                            .foregroundStyle(Theme.muted)
                            .lineLimit(1)
                        if vm.snap.isReady {
                            InfoPill(text: vm.snap.chipBadgeText, color: Theme.accent)
                            InfoPill(text: vm.snap.protocolBadgeText,
                                     color: vm.snap.isExtended ? Theme.green : Theme.amber)
                        }
                    }
                }
                Spacer(minLength: 6)
                Image(systemName: "chevron.up.chevron.down")
                    .font(.system(size: 12, weight: .semibold))
                    .foregroundStyle(Theme.muted)
            }
            .padding(.horizontal, 14)
            .padding(.vertical, 10)
            .background(
                RoundedRectangle(cornerRadius: 14, style: .continuous).fill(Theme.surface)
            )
            .overlay(
                RoundedRectangle(cornerRadius: 14, style: .continuous).stroke(Theme.stroke, lineWidth: 1)
            )
        }
        .buttonStyle(.plain)
    }

    private var frequencyCard: some View {
        VStack(spacing: 12) {
            HStack(spacing: 8) {
                InfoPill(text: vm.snap.band, color: Theme.accent)
                InfoPill(text: vm.snap.modeBadgeText, color: Theme.purple)
                if vm.snap.isExtFrequency {
                    InfoPill(text: "EXT", color: Theme.amber)
                }
                if vm.snap.isStereo {
                    InfoPill(text: "STEREO", color: Theme.green)
                }
                Spacer()
                Button {
                    vm.addCurrentFavorite()
                } label: {
                    Image(systemName: "star.fill")
                        .font(.system(size: 15, weight: .semibold))
                        .foregroundStyle(Theme.amber)
                        .frame(width: 34, height: 30)
                        .background(RoundedRectangle(cornerRadius: 9).fill(Theme.surface2))
                }
                .buttonStyle(.plain)
                .accessibilityLabel("收藏当前频率")
            }

            Button {
                showKeypad = true
            } label: {
                HStack(alignment: .firstTextBaseline, spacing: 6) {
                    Text(vm.snap.frequencyText)
                        .font(.system(size: 58, weight: .bold, design: .rounded))
                        .monospacedDigit()
                        .foregroundStyle(vm.snap.isReady ? Color.primary : Theme.muted)
                        .minimumScaleFactor(0.5)
                        .lineLimit(1)
                    Text(vm.snap.frequencyUnit)
                        .font(.system(size: 16, weight: .semibold, design: .rounded))
                        .foregroundStyle(Theme.muted)
                }
                .frame(maxWidth: .infinity)
                .padding(.vertical, 2)
            }
            .buttonStyle(.plain)
            .accessibilityLabel("当前频率，点按输入")

            HStack(spacing: 10) {
                stepButton(icon: "minus") { vm.stepTune(-1) }
                tuningWheel
                stepButton(icon: "plus") { vm.stepTune(1) }
            }

            ScrollView(.horizontal, showsIndicators: false) {
                HStack(spacing: 8) {
                    SectionLabel("步进")
                    ForEach(Snapshot.stepOptions(for: vm.snap.band), id: \.hz) { option in
                        ChipButton(title: option.label, selected: vm.localStepHz == option.hz) {
                            vm.setLocalStep(option.hz)
                        }
                    }
                }
            }
        }
        .card()
    }

    private func stepButton(icon: String, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Image(systemName: icon)
                .font(.system(size: 18, weight: .bold))
                .foregroundStyle(Color.primary)
                .frame(width: 50, height: 44)
                .background(RoundedRectangle(cornerRadius: 12, style: .continuous).fill(Theme.surface2))
                .overlay(RoundedRectangle(cornerRadius: 12, style: .continuous).stroke(Theme.stroke, lineWidth: 1))
        }
        .buttonStyle(.plain)
    }

    private var tuningWheel: some View {
        ZStack {
            RoundedRectangle(cornerRadius: 12, style: .continuous)
                .fill(Theme.surface2)
            Canvas { context, size in
                let centerX = size.width / 2
                let centerY = size.height / 2
                let tickCount = 33
                let spacing = size.width / CGFloat(tickCount)
                for i in 0..<tickCount {
                    let x = CGFloat(i) * spacing + spacing / 2
                    let distance = abs(x - centerX)
                    let height: CGFloat = distance < 10 ? 20 : (i % 4 == 0 ? 14 : 8)
                    let rect = CGRect(x: x - 0.75, y: centerY - height / 2, width: 1.5, height: height)
                    let alpha = max(0.18, 1.0 - Double(distance / centerX) * 0.8)
                    context.fill(Path(roundedRect: rect, cornerRadius: 0.75),
                                 with: .color(Theme.accent.opacity(alpha)))
                }
            }
            HStack(spacing: 5) {
                Image(systemName: "chevron.left")
                Text("滑动调谐 · \(stepLabel(vm.localStepHz))")
                Image(systemName: "chevron.right")
            }
            .font(.system(size: 11, weight: .semibold, design: .rounded))
            .foregroundStyle(Theme.muted)
            .padding(.horizontal, 8)
            .padding(.vertical, 3)
            .background(Capsule().fill(Theme.surface.opacity(0.86)))
        }
        .frame(height: 44)
        .contentShape(Rectangle())
        .gesture(
            DragGesture(minimumDistance: 2)
                .onChanged { value in
                    guard vm.snap.canControl else { return }
                    if dragStartFreq == nil {
                        dragStartFreq = vm.snap.effectiveFreqHz
                        dragLastSent = vm.snap.effectiveFreqHz
                    }
                    guard let start = dragStartFreq, start > 0 else { return }
                    let steps = Int((value.translation.width / 14.0).rounded())
                    guard steps != 0 else { return }
                    let target = Snapshot.clampFrequency(start + steps * vm.localStepHz,
                                                         band: vm.snap.band,
                                                         extended: vm.snap.isExtended)
                    if target != dragLastSent {
                        dragLastSent = target
                        vm.tuneToFrequency(target, fromHz: start)
                    }
                }
                .onEnded { _ in
                    dragStartFreq = nil
                }
        )
    }

    private func stepLabel(_ hz: Int) -> String {
        if hz >= 1000 {
            if hz % 1000 == 0 { return "\(hz / 1000) kHz" }
            return String(format: "%.2f kHz", Double(hz) / 1000.0)
        }
        return "\(hz) Hz"
    }

    private var availableModes: [String] {
        var list = ["WFM", "AM"]
        if vm.snap.protocolMode != "standard_xdr" {
            list += ["USB", "LSB", "CW"]
        }
        if vm.snap.caps.sam { list.append("SAM") }
        if vm.snap.caps.nfm { list.append("NFM") }
        return list
    }

    private func modeEnabled(_ mode: String) -> Bool {
        switch mode {
        case "WFM", "AM": return true
        case "USB", "LSB", "CW":
            return vm.snap.protocolMode != "standard_xdr" && (!vm.snap.hasCapabilities || vm.snap.caps.ssb)
        case "SAM": return vm.snap.caps.sam
        case "NFM": return vm.snap.caps.nfm
        default: return true
        }
    }

    private let bands = ["FM", "LW", "MW", "SW"]

    private var extraBands: [String] {
        var list: [String] = []
        if vm.snap.caps.oirt { list.append("OIRT") }
        if vm.snap.caps.air { list.append("AIR") }
        return list
    }

    private var bandModeCard: some View {
        VStack(alignment: .leading, spacing: 12) {
            SectionLabel("波段")
            FlowLayout(spacing: 8, lineSpacing: 8) {
                ForEach(bands + extraBands, id: \.self) { band in
                    ChipButton(title: band, selected: vm.snap.band.uppercased() == band) {
                        vm.setBand(band)
                    }
                }
            }

            Divider().overlay(Theme.stroke)

            SectionLabel("模式")
            ScrollView(.horizontal, showsIndicators: false) {
                HStack(spacing: 8) {
                    ForEach(availableModes, id: \.self) { mode in
                        ChipButton(title: mode,
                                   selected: vm.snap.modeBadgeText == mode,
                                   enabled: modeEnabled(mode),
                                   tint: Theme.purple) {
                            vm.setDemod(mode)
                        }
                    }
                }
            }

            if !vm.snap.bandwidthOptions.isEmpty {
                SectionLabel("带宽")
                ScrollView(.horizontal, showsIndicators: false) {
                    HStack(spacing: 8) {
                        ForEach(vm.snap.bandwidthOptions) { option in
                            ChipButton(title: option.label, selected: isBandwidthSelected(option)) {
                                vm.setBandwidth(option.value)
                            }
                        }
                    }
                }
            }

            SectionLabel("常用选项")
            FlowLayout(spacing: 8, lineSpacing: 8) {
                TogglePill(title: "强制单声道", isOn: vm.snap.outputMode == 1) {
                    vm.toggleForceMono()
                }
                TogglePill(title: "自动静噪", isOn: vm.snap.autoSquelch,
                           enabled: vm.snap.isExtended) {
                    vm.toggleAutoSquelch()
                }
                TogglePill(title: "SSB AGC Fast", isOn: vm.snap.ssbAgcFast,
                           enabled: vm.snap.isExtended && vm.snap.caps.ssb && isSsbMode) {
                    vm.setSsbAgcFast(!vm.snap.ssbAgcFast)
                }
            }

            HStack(spacing: 8) {
                SectionLabel("去加重")
                ChipButton(title: "50µs", selected: vm.snap.deemphasis == 0) { vm.setDeemphasis(0) }
                ChipButton(title: "75µs", selected: vm.snap.deemphasis == 1) { vm.setDeemphasis(1) }
                ChipButton(title: "关", selected: vm.snap.deemphasis == 2) { vm.setDeemphasis(2) }
            }
        }
        .card()
    }

    private var isSsbMode: Bool {
        let m = vm.snap.modeBadgeText
        return m == "USB" || m == "LSB" || m == "CW"
    }

    private func isBandwidthSelected(_ option: BandwidthOption) -> Bool {
        if option.value == 0 {
            return vm.snap.bandwidthHz == 0 && (vm.snap.bandwidth == 0 || vm.snap.bwKhz == 0)
        }
        if vm.snap.bandwidthHz == option.value || vm.snap.bandwidth == option.value { return true }
        return vm.snap.bwKhz > 0 && vm.snap.bwKhz * 1000 == option.value
    }

    private var signalCard: some View {
        VStack(alignment: .leading, spacing: 12) {
            HStack(alignment: .firstTextBaseline) {
                VStack(alignment: .leading, spacing: 2) {
                    SectionLabel("信号电平")
                    HStack(alignment: .firstTextBaseline, spacing: 4) {
                        Text(vm.snap.hasLevel && vm.snap.isReady
                             ? String(format: "%.1f", vm.snap.levelDbf)
                             : "--.-")
                            .font(.system(size: 32, weight: .bold, design: .rounded))
                            .monospacedDigit()
                        Text("dBf")
                            .font(.system(size: 13, weight: .semibold, design: .rounded))
                            .foregroundStyle(Theme.muted)
                    }
                }
                Spacer()
                VStack(alignment: .trailing, spacing: 4) {
                    InfoPill(text: vm.snap.isStereo ? "STEREO" : "MONO",
                             color: vm.snap.isStereo ? Theme.green : Theme.muted,
                             filled: vm.snap.isStereo)
                    if vm.snap.isForcedMono {
                        Text("强制单声道")
                            .font(.system(size: 10, weight: .medium, design: .rounded))
                            .foregroundStyle(Theme.muted)
                    }
                }
            }

            SignalSegmentBar(levelDbf: vm.snap.levelDbf, hasLevel: vm.snap.hasLevel && vm.snap.isReady)

            HStack(spacing: 12) {
                MiniMeter(label: "SNR",
                          value: vm.snrDb.map { "\($0) dB" } ?? "--",
                          percent: Double(min(vm.snrDb ?? 0, 50)) / 50.0,
                          color: Theme.accent)
                MiniMeter(label: "WAM",
                          value: vm.snap.hasLevel ? "\(vm.snap.wam)" : "--",
                          percent: Double(vm.snap.wam) / 100.0,
                          color: Theme.amber)
                MiniMeter(label: "USN",
                          value: vm.snap.hasLevel ? "\(vm.snap.usn)" : "--",
                          percent: Double(vm.snap.usn) / 100.0,
                          color: Theme.purple)
            }

            HStack(spacing: 8) {
                InfoPill(text: "BW \(bandwidthText)", color: Theme.accent)
                if !vm.snap.rds.ptyLabel.isEmpty {
                    InfoPill(text: vm.snap.rds.ptyLabel, color: Theme.purple)
                }
                if vm.snap.rttMs >= 0 {
                    InfoPill(text: "RTT \(vm.snap.rttMs) ms", color: Theme.muted)
                }
            }
        }
        .card()
    }

    private var bandwidthText: String {
        if vm.snap.bwKhz > 0 { return "\(vm.snap.bwKhz) kHz" }
        if vm.snap.bandwidthHz > 0 {
            let khz = Double(vm.snap.bandwidthHz) / 1000.0
            return khz >= 10 ? String(format: "%.0f kHz", khz) : String(format: "%.1f kHz", khz)
        }
        return "Auto"
    }

    private var rdsCard: some View {
        VStack(alignment: .leading, spacing: 10) {
            HStack(spacing: 8) {
                SectionLabel("RDS")
                Spacer()
                if vm.snap.rds.pi >= 0 {
                    InfoPill(text: String(format: "PI %04X", vm.snap.rds.pi), color: Theme.green)
                }
                if vm.snap.rds.tp {
                    InfoPill(text: "TP", color: Theme.amber)
                }
                if vm.snap.rds.ta {
                    InfoPill(text: "TA", color: Theme.red)
                }
            }
            if vm.snap.rds.hasAny && vm.snap.isReady {
                let ps = vm.snap.rds.ps.trimmingCharacters(in: .whitespacesAndNewlines)
                let rt = vm.snap.rds.rt.trimmingCharacters(in: .whitespacesAndNewlines)
                if !ps.isEmpty {
                    Text(ps)
                        .font(.system(size: 22, weight: .bold, design: .rounded))
                        .lineLimit(1)
                }
                if !rt.isEmpty {
                    Text(rt)
                        .font(.system(size: 14, weight: .medium, design: .rounded))
                        .foregroundStyle(Theme.muted)
                        .lineLimit(2)
                }
                if !vm.snap.rds.rtplusArtist.isEmpty || !vm.snap.rds.rtplusTitle.isEmpty {
                    Text("RT+ \(vm.snap.rds.rtplusArtist) \(vm.snap.rds.rtplusTitle)")
                        .font(.system(size: 11, weight: .medium, design: .rounded))
                        .foregroundStyle(Theme.accent)
                        .lineLimit(1)
                }
                if !vm.snap.rds.ptyLabel.isEmpty {
                    Text("PTY · \(vm.snap.rds.ptyLabel)")
                        .font(.system(size: 12, design: .rounded))
                        .foregroundStyle(Theme.muted)
                }
            } else {
                Text(vm.snap.isReady ? "等待 RDS 数据…" : "连接后显示 RDS（PI / PS / RT）")
                    .font(.system(size: 13, design: .rounded))
                    .foregroundStyle(Theme.muted)
            }
        }
        .card()
    }

    private func errorCard(_ text: String) -> some View {
        HStack(alignment: .top, spacing: 10) {
            Image(systemName: "exclamationmark.triangle.fill")
                .foregroundStyle(Theme.red)
            Text(text)
                .font(.system(size: 12, weight: .medium, design: .rounded))
                .foregroundStyle(Color.primary)
                .fixedSize(horizontal: false, vertical: true)
            Spacer(minLength: 0)
        }
        .padding(12)
        .background(RoundedRectangle(cornerRadius: 12).fill(Theme.red.opacity(0.12)))
        .overlay(RoundedRectangle(cornerRadius: 12).stroke(Theme.red.opacity(0.35), lineWidth: 1))
    }

    private var audioBar: some View {
        HStack(spacing: 10) {
            Button {
                vm.toggleAudio()
            } label: {
                Image(systemName: vm.audioRunning ? "stop.fill" : "play.fill")
                    .font(.system(size: 14, weight: .bold))
                    .foregroundStyle(vm.audioRunning ? Theme.red : Theme.green)
                    .frame(width: 38, height: 38)
                    .background(Circle().fill(Theme.surface2))
                    .overlay(Circle().stroke(vm.audioRunning ? Theme.red.opacity(0.5) : Theme.green.opacity(0.5), lineWidth: 1))
            }
            .buttonStyle(.plain)
            .accessibilityLabel(vm.audioRunning ? "停止网络音频" : "播放网络音频")

            Button {
                vm.toggleMute()
            } label: {
                Image(systemName: vm.audioMuted ? "speaker.slash.fill" : "speaker.wave.2.fill")
                    .font(.system(size: 15, weight: .semibold))
                    .foregroundStyle(vm.audioMuted ? Theme.red : Color.primary)
                    .frame(width: 30, height: 38)
            }
            .buttonStyle(.plain)
            .accessibilityLabel(vm.audioMuted ? "取消静音" : "静音")

            VStack(alignment: .leading, spacing: 2) {
                HStack(spacing: 6) {
                    Text(audioStatusTitle)
                        .font(.system(size: 12, weight: .semibold, design: .rounded))
                    if vm.audioRunning && vm.snap.netAudio.connected {
                        Text("\(vm.snap.netAudio.protocolLabel) · \(vm.snap.netAudio.bitrateKbps) kbps · 缓冲 \(vm.snap.netAudio.bufferMs) ms")
                            .font(.system(size: 10, weight: .medium, design: .monospaced))
                            .foregroundStyle(Theme.muted)
                            .lineLimit(1)
                    } else if vm.audioRunning, !vm.snap.netAudio.lastError.isEmpty {
                        Text(vm.snap.netAudio.lastError)
                            .font(.system(size: 10, weight: .medium, design: .monospaced))
                            .foregroundStyle(Theme.red)
                            .lineLimit(1)
                    }
                }
                Slider(value: Binding(get: { vm.audioVolume }, set: { vm.setAudioVolume($0) }), in: 0...1)
                    .tint(Theme.accent)
                    .frame(height: 24)
            }
        }
        .padding(.horizontal, 16)
        .padding(.vertical, 8)
        .background(.ultraThinMaterial)
        .overlay(alignment: .top) {
            Divider().overlay(Theme.stroke)
        }
    }

    private var audioStatusTitle: String {
        if !vm.audioRunning { return "网络音频已停止" }
        if vm.snap.netAudio.connected { return "网络音频 · 播放中" }
        if !vm.snap.netAudio.lastError.isEmpty { return "网络音频错误" }
        return "网络音频 · 连接中…"
    }
}

// MARK: - 数字键盘输入

struct KeypadSheet: View {
    @EnvironmentObject var vm: RadioViewModel
    @Environment(\.dismiss) private var dismiss
    @State private var entry = ""

    private let keyRows: [[String]] = [
        ["1", "2", "3"],
        ["4", "5", "6"],
        ["7", "8", "9"],
        [".", "0", "⌫"],
    ]

    private var hintText: String {
        switch vm.snap.band.uppercased() {
        case "FM", "OIRT", "AIR":
            return "输入 MHz（如 97.5）或 kHz（如 97500）"
        case "LW", "MW":
            return "输入 kHz（如 1000）"
        default:
            return "输入 kHz（如 14074）"
        }
    }

    var body: some View {
        VStack(spacing: 14) {
            HStack {
                Text("直接输入频率")
                    .font(.system(size: 16, weight: .semibold, design: .rounded))
                Spacer()
                Button("取消") { dismiss() }
                    .font(.system(size: 14, weight: .medium))
            }

            VStack(spacing: 4) {
                Text(entry.isEmpty ? vm.snap.frequencyText : entry)
                    .font(.system(size: 42, weight: .bold, design: .rounded))
                    .monospacedDigit()
                    .foregroundStyle(entry.isEmpty ? Theme.muted : Color.primary)
                    .lineLimit(1)
                    .minimumScaleFactor(0.5)
                Text(hintText)
                    .font(.system(size: 12, design: .rounded))
                    .foregroundStyle(Theme.muted)
            }
            .frame(maxWidth: .infinity)
            .padding(.vertical, 8)
            .background(RoundedRectangle(cornerRadius: 14, style: .continuous).fill(Theme.surface2))

            VStack(spacing: 10) {
                ForEach(keyRows, id: \.self) { row in
                    HStack(spacing: 10) {
                        ForEach(row, id: \.self) { key in
                            Button {
                                tap(key)
                            } label: {
                                Text(key)
                                    .font(.system(size: 24, weight: .semibold, design: .rounded))
                                    .foregroundStyle(Color.primary)
                                    .frame(maxWidth: .infinity)
                                    .frame(height: 50)
                                    .background(RoundedRectangle(cornerRadius: 12, style: .continuous).fill(Theme.surface2))
                                    .overlay(RoundedRectangle(cornerRadius: 12, style: .continuous).stroke(Theme.stroke, lineWidth: 1))
                            }
                            .buttonStyle(.plain)
                        }
                    }
                }
            }

            Button {
                vm.tuneInput(entry)
                dismiss()
            } label: {
                Text("调台")
                    .font(.system(size: 16, weight: .bold, design: .rounded))
                    .foregroundStyle(Color.black.opacity(0.85))
                    .frame(maxWidth: .infinity)
                    .frame(height: 50)
                    .background(
                        RoundedRectangle(cornerRadius: 14, style: .continuous)
                            .fill(vm.snap.canControl && !entry.isEmpty ? Theme.accent : Theme.muted.opacity(0.35))
                    )
            }
            .buttonStyle(.plain)
            .disabled(!vm.snap.canControl || entry.isEmpty)
        }
        .padding(18)
        .background(Theme.surface.ignoresSafeArea())
    }

    private func tap(_ key: String) {
        if key == "⌫" {
            if !entry.isEmpty { entry.removeLast() }
        } else if key == "." {
            if !entry.contains(".") && !entry.isEmpty { entry.append(".") }
        } else {
            if entry.count < 10 { entry.append(key) }
        }
    }
}

// MARK: - 主机快捷切换

struct ServerPickerSheet: View {
    @EnvironmentObject var vm: RadioViewModel
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        NavigationStack {
            List {
                Section("当前连接") {
                    HStack(spacing: 10) {
                        Circle()
                            .fill(vm.snap.isReady ? Theme.green : Theme.amber)
                            .frame(width: 9, height: 9)
                        VStack(alignment: .leading, spacing: 2) {
                            Text(vm.snap.isReady ? "已连接" : vm.snap.connPhase)
                                .font(.system(size: 14, weight: .semibold, design: .rounded))
                            Text(vm.snap.endpointLabel.isEmpty
                                 ? "\(vm.activeProfile()?.host ?? "-"):\(vm.activeProfile()?.port ?? 7373)"
                                 : vm.snap.endpointLabel)
                                .font(.system(size: 11, design: .monospaced))
                                .foregroundStyle(Theme.muted)
                        }
                    }
                    HStack(spacing: 12) {
                        Button {
                            vm.disconnect()
                            dismiss()
                        } label: {
                            Label("断开", systemImage: "wifi.slash")
                        }
                        .buttonStyle(.borderless)
                        Spacer()
                        Button {
                            vm.reconnectNow()
                            dismiss()
                        } label: {
                            Label("立即重连", systemImage: "arrow.clockwise")
                        }
                        .buttonStyle(.borderless)
                    }
                }

                Section("主机配置") {
                    ForEach(vm.snap.servers) { profile in
                        Button {
                            vm.connect(profile: profile)
                            dismiss()
                        } label: {
                            HStack(spacing: 10) {
                                VStack(alignment: .leading, spacing: 3) {
                                    Text(profile.name)
                                        .font(.system(size: 14, weight: .semibold, design: .rounded))
                                        .foregroundStyle(Color.primary)
                                    Text("\(profile.host):\(profile.port) · \(audioLabel(profile.audioMode))")
                                        .font(.system(size: 11, design: .monospaced))
                                        .foregroundStyle(Theme.muted)
                                }
                                Spacer()
                                if vm.snap.activeProfileId == profile.id {
                                    Image(systemName: "checkmark.circle.fill")
                                        .foregroundStyle(Theme.green)
                                }
                            }
                        }
                        .buttonStyle(.plain)
                    }
                }
            }
            .navigationTitle("连接主机")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .confirmationAction) {
                    Button("完成") { dismiss() }
                }
            }
        }
    }

    private func audioLabel(_ mode: String) -> String {
        switch mode {
        case "http_pull": return "HTTP 音频"
        case "rtp_push": return "RTP 音频"
        default: return "无音频"
        }
    }
}
