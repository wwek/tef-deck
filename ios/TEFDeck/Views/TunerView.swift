import SwiftUI
import UIKit

struct TunerView: View {
    @EnvironmentObject var vm: RadioViewModel
    @EnvironmentObject var loc: LocalizationManager
    @State private var showKeypad = false
    @State private var showServerPicker = false
    @State private var showSettings = false
    @State private var dragStartFreq: Int?
    @State private var dragLastSteps = 0
    @State private var dragLastSent = 0

    var body: some View {
        NavigationStack {
            ScrollView {
                VStack(spacing: 8) {
                    topBar
                    mainPanel
                    controlPanel
                    if !vm.snap.isReady, !connectionErrorText.isEmpty {
                        errorCard(connectionErrorText)
                    }
                }
                .padding(.horizontal, 14)
                .padding(.top, 4)
                .padding(.bottom, 10)
            }
            .background(Theme.bg.ignoresSafeArea())
            .safeAreaInset(edge: .bottom, spacing: 4) { audioCapsule }
            .toolbar(.hidden, for: .navigationBar)
        }
        .sheet(isPresented: $showKeypad) {
            KeypadSheet()
                .presentationDetents([.height(520)])
                .presentationDragIndicator(.visible)
        }
        .sheet(isPresented: $showServerPicker) {
            ServerPickerSheet()
        }
        .sheet(isPresented: $showSettings) {
            SettingsSheet()
        }
        .onAppear {
            if LaunchConfig.openSettings { showSettings = true }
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

    private var hostTitle: String {
        if let profile = activeProfile, !profile.name.isEmpty {
            return profile.name
        }
        let host = activeProfile?.host ?? ""
        return host.isEmpty ? loc.t("host_select") : "\(host):\(activeProfile?.port ?? 7373)"
    }

    private var statusText: String {
        if vm.snap.isReady {
            if vm.snap.rttMs >= 0 {
                return loc.f("status_connected_rtt", vm.snap.rttMs)
            }
            return loc.t("status_connected")
        }
        switch vm.snap.connPhase {
        case "connecting": return loc.t("status_connecting")
        case "authenticating": return loc.t("status_authenticating")
        case "handshaking": return loc.t("status_handshaking")
        case "reconnecting": return loc.f("status_reconnecting", vm.snap.reconnectAttempt)
        case "auth_failed": return loc.t("status_auth_failed")
        default: return loc.t("status_disconnected_tap")
        }
    }

    private var connectionErrorText: String {
        let code = vm.snap.lastErrorCode
        let detail = vm.snap.lastErrorDetail
        if !code.isEmpty && !detail.isEmpty { return "\(code): \(detail)" }
        if !vm.snap.lastError.isEmpty { return vm.snap.lastError }
        if !detail.isEmpty { return detail }
        return code
    }

    // MARK: - 顶部紧凑栏

    private var topBar: some View {
        HStack(spacing: 8) {
            Button {
                showServerPicker = true
            } label: {
                HStack(spacing: 7) {
                    Circle()
                        .fill(statusColor)
                        .frame(width: 8, height: 8)
                        .shadow(color: statusColor.opacity(0.6), radius: 3)
                    VStack(alignment: .leading, spacing: 1) {
                        HStack(spacing: 4) {
                            Text(hostTitle)
                                .font(.system(size: 12, weight: .semibold, design: .rounded))
                                .foregroundStyle(Theme.textPrimary)
                                .lineLimit(1)
                                .minimumScaleFactor(0.75)
                            if vm.snap.isReady {
                                Text(vm.snap.chipBadgeText)
                                    .font(.system(size: 8, weight: .bold, design: .monospaced))
                                    .foregroundStyle(Theme.accent)
                                    .padding(.horizontal, 4)
                                    .padding(.vertical, 1)
                                    .background(Capsule().fill(Theme.accent.opacity(0.14)))
                                Text(vm.snap.isExtended ? "EXT" : vm.snap.protocolBadgeText.uppercased())
                                    .font(.system(size: 8, weight: .bold, design: .monospaced))
                                    .foregroundStyle(vm.snap.isExtended ? Theme.green : Theme.amber)
                                    .padding(.horizontal, 4)
                                    .padding(.vertical, 1)
                                    .background(Capsule().fill((vm.snap.isExtended ? Theme.green : Theme.amber).opacity(0.14)))
                            }
                        }
                        Text(statusText)
                            .font(.system(size: 10, weight: .medium, design: .rounded))
                            .foregroundStyle(Theme.muted)
                            .lineLimit(1)
                    }
                    Image(systemName: "chevron.up.chevron.down")
                        .font(.system(size: 9, weight: .semibold))
                        .foregroundStyle(Theme.muted)
                }
                .padding(.horizontal, 10)
                .frame(height: 40)
                .background(
                    Capsule(style: .continuous).fill(Theme.surface)
                )
                .overlay(
                    Capsule(style: .continuous).strokeBorder(Theme.stroke, lineWidth: 0.8)
                )
            }
            .buttonStyle(.plain)
            .accessibilityLabel(loc.t("host_select"))

            Spacer(minLength: 2)

            IconCapsuleButton(icon: "star.fill", tint: Theme.amber) {
                vm.addCurrentFavorite()
            }
            .accessibilityLabel(loc.t("a11y_favorite_current"))

            IconCapsuleButton(icon: "gearshape.fill", tint: Theme.textPrimary) {
                showSettings = true
            }
            .accessibilityLabel(loc.t("a11y_settings"))
        }
    }

    // MARK: - 一体化频率 + 信号仪表主面板

    private var mainPanel: some View {
        VStack(spacing: 10) {
            infoBar
            frequencyRow
            rulerRow
            Divider().overlay(Theme.stroke).padding(.vertical, 1)
            signalBlock
            // RDS 仅在宽带 FM（WFM）解调下存在；其余模式彻底收起，不占高度
            if isWfmMode {
                rdsRow
            }
        }
        .card(padding: 14, radius: 16)
    }

    private var infoBar: some View {
        HStack(spacing: 5) {
            InfoPill(text: vm.snap.band.uppercased(), color: Theme.accent)
            InfoPill(text: vm.snap.modeBadgeText, color: Theme.purple)
            InfoPill(text: "BW \(bandwidthShort)", color: Theme.muted)
            InfoPill(text: stepShort(vm.localStepHz), color: Theme.muted)
            if vm.snap.isExtFrequency {
                InfoPill(text: "EXT", color: Theme.amber)
            }
            Spacer(minLength: 2)
            // 立体声与 RDS 指示仅在 WFM 模式下展示
            if isWfmMode {
                StatusLamp(text: "ST", on: vm.snap.isStereo, color: Theme.green)
                StatusLamp(text: "RDS", on: vm.snap.rds.hasAny && vm.snap.isReady, color: Theme.accent)
            }
        }
    }

    private var frequencyRow: some View {
        HStack(spacing: 8) {
            stepButton(icon: "minus") { vm.stepTune(-1) }
            Button {
                showKeypad = true
            } label: {
                HStack(alignment: .firstTextBaseline, spacing: 4) {
                    Text(vm.snap.frequencyText)
                        .font(.system(size: 52, weight: .bold, design: .rounded))
                        .monospacedDigit()
                        .foregroundStyle(vm.snap.isReady ? Theme.textPrimary : Theme.muted)
                        .lineLimit(1)
                        .minimumScaleFactor(0.5)
                    Text(vm.snap.frequencyUnit)
                        .font(.system(size: 15, weight: .semibold, design: .rounded))
                        .foregroundStyle(Theme.muted)
                }
                .frame(maxWidth: .infinity)
                .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .accessibilityLabel(loc.t("a11y_frequency_tap"))
            stepButton(icon: "plus") { vm.stepTune(1) }
        }
    }

    private func stepButton(icon: String, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Image(systemName: icon)
                .font(.system(size: 15, weight: .bold))
                .foregroundStyle(Theme.textPrimary)
                .frame(width: 40, height: 44)
                .background(RoundedRectangle(cornerRadius: 11, style: .continuous).fill(Theme.surface2))
                .overlay(RoundedRectangle(cornerRadius: 11, style: .continuous).strokeBorder(Theme.stroke, lineWidth: 0.8))
        }
        .buttonStyle(.plain)
    }

    // 纯净滑尺式微调拨轮：刻度线 + 中央游标，不叠任何文字
    private var rulerRow: some View {
        HStack(spacing: 8) {
            ZStack {
                RoundedRectangle(cornerRadius: 10, style: .continuous)
                    .fill(Theme.surface3)
                Canvas { context, size in
                    let centerX = size.width / 2
                    let centerY = size.height / 2
                    let tickCount = 37
                    let spacing = size.width / CGFloat(tickCount)
                    for i in 0..<tickCount {
                        let x = CGFloat(i) * spacing + spacing / 2
                        let distance = abs(x - centerX)
                        let isMajor = i % 4 == 0
                        let height: CGFloat = isMajor ? 14 : 8
                        let rect = CGRect(x: x - 0.6, y: centerY - height / 2, width: 1.2, height: height)
                        let alpha = max(0.16, 1.0 - Double(distance / max(centerX, 1)) * 0.75)
                        context.fill(Path(roundedRect: rect, cornerRadius: 0.6),
                                     with: .color((isMajor ? Theme.tickStrong : Theme.tick).opacity(alpha)))
                    }
                    // 中央游标指针
                    var pointer = Path()
                    pointer.move(to: CGPoint(x: centerX, y: 2))
                    pointer.addLine(to: CGPoint(x: centerX, y: size.height - 2))
                    context.stroke(pointer, with: .color(Theme.accent), lineWidth: 1.8)
                    var cap = Path()
                    cap.move(to: CGPoint(x: centerX - 4, y: 1))
                    cap.addLine(to: CGPoint(x: centerX + 4, y: 1))
                    cap.addLine(to: CGPoint(x: centerX, y: 6))
                    cap.closeSubpath()
                    context.fill(cap, with: .color(Theme.accent))
                }
            }
            .frame(height: 38)
            .frame(maxWidth: .infinity)
            .overlay(
                RoundedRectangle(cornerRadius: 10, style: .continuous)
                    .strokeBorder(Theme.stroke, lineWidth: 0.6)
            )
            .contentShape(Rectangle())
            .gesture(
                DragGesture(minimumDistance: 2)
                    .onChanged { value in
                        guard vm.snap.canControl else { return }
                        if dragStartFreq == nil {
                            dragStartFreq = vm.snap.effectiveFreqHz
                            dragLastSent = vm.snap.effectiveFreqHz
                            dragLastSteps = 0
                        }
                        guard let start = dragStartFreq, start > 0 else { return }
                        let steps = Int((value.translation.width / 11.0).rounded())
                        guard steps != dragLastSteps else { return }
                        dragLastSteps = steps
                        let target = Snapshot.clampFrequency(start + steps * vm.localStepHz,
                                                             band: vm.snap.band,
                                                             extended: vm.snap.isExtended)
                        let previous = dragLastSent
                        if target != previous {
                            dragLastSent = target
                            UIImpactFeedbackGenerator(style: .light).impactOccurred()
                            vm.tuneToFrequency(target, fromHz: previous)
                        }
                    }
                    .onEnded { _ in
                        dragStartFreq = nil
                        dragLastSteps = 0
                    }
            )

            Menu {
                ForEach(Snapshot.stepOptions(for: vm.snap.band), id: \.hz) { option in
                    Button {
                        vm.setLocalStep(option.hz)
                    } label: {
                        if vm.localStepHz == option.hz {
                            Label(stepLong(option.hz), systemImage: "checkmark")
                        } else {
                            Text(stepLong(option.hz))
                        }
                    }
                }
            } label: {
                VStack(spacing: 1) {
                    Text(loc.t("param_step"))
                        .font(.system(size: 8, weight: .semibold, design: .rounded))
                        .foregroundStyle(Theme.muted)
                        .lineLimit(1)
                    Text(stepShort(vm.localStepHz))
                        .font(.system(size: 11, weight: .bold, design: .monospaced))
                        .foregroundStyle(Theme.accent)
                        .lineLimit(1)
                }
                .frame(width: 52, height: 38)
                .background(RoundedRectangle(cornerRadius: 10, style: .continuous).fill(Theme.surface2))
                .overlay(RoundedRectangle(cornerRadius: 10, style: .continuous).strokeBorder(Theme.stroke, lineWidth: 0.8))
            }
            .buttonStyle(.plain)
        }
    }

    // MARK: - 信号与遥测

    private var levelValueText: String {
        (vm.snap.hasLevel && vm.snap.isReady) ? String(format: "%.1f", vm.snap.levelDbf) : "--.-"
    }

    private var levelMicrovoltText: String {
        guard vm.snap.hasLevel && vm.snap.isReady else { return "-- dBµV" }
        return String(format: "%.1f dBµV", vm.snap.levelDbf + 11.0)
    }

    private var signalBlock: some View {
        VStack(spacing: 7) {
            HStack(alignment: .firstTextBaseline, spacing: 4) {
                Text(loc.t("signal_level"))
                    .font(.system(size: 10, weight: .semibold, design: .rounded))
                    .foregroundStyle(Theme.muted)
                Spacer()
                Text(levelValueText)
                    .font(.system(size: 22, weight: .bold, design: .rounded))
                    .monospacedDigit()
                    .foregroundStyle(vm.snap.isReady && vm.snap.hasLevel ? Theme.textPrimary : Theme.muted)
                Text("dBf")
                    .font(.system(size: 11, weight: .semibold, design: .rounded))
                    .foregroundStyle(Theme.muted)
                Text(verbatim: "· \(levelMicrovoltText)")
                    .font(.system(size: 10, weight: .medium, design: .monospaced))
                    .foregroundStyle(Theme.muted)
            }
            SignalMeter(levelDbf: vm.snap.levelDbf, hasLevel: vm.snap.hasLevel && vm.snap.isReady)
                .frame(height: 30)
            HStack(spacing: 5) {
                TelemetryCell(label: "LVL", value: levelValueText, unit: "dBf", color: Theme.accent)
                TelemetryCell(label: "SNR",
                              value: vm.snrDb.map { "\($0)" } ?? "--",
                              unit: "dB", color: Theme.green)
                TelemetryCell(label: "USN",
                              value: vm.snap.hasLevel ? "\(vm.snap.usn)" : "--",
                              color: Theme.purple)
                TelemetryCell(label: "WAM",
                              value: vm.snap.hasLevel ? "\(vm.snap.wam)" : "--",
                              color: Theme.amber)
            }
        }
    }

    private var rdsRow: some View {
        let ready = vm.snap.isReady
        let rds = vm.snap.rds
        let ps = rds.ps.trimmingCharacters(in: .whitespacesAndNewlines)
        let rt = rds.rt.trimmingCharacters(in: .whitespacesAndNewlines)
        return HStack(spacing: 6) {
            Image(systemName: "radio")
                .font(.system(size: 10, weight: .semibold))
                .foregroundStyle(rds.hasAny && ready ? Theme.accent : Theme.muted)
            if ready && rds.hasAny {
                if !ps.isEmpty {
                    Text(ps)
                        .font(.system(size: 12, weight: .bold, design: .rounded))
                        .foregroundStyle(Theme.textPrimary)
                        .lineLimit(1)
                }
                if rds.pi >= 0 {
                    InfoPill(text: String(format: "PI %04X", rds.pi), color: Theme.green)
                }
                if !rt.isEmpty {
                    Text(rt)
                        .font(.system(size: 11, weight: .medium, design: .rounded))
                        .foregroundStyle(Theme.textSecondary)
                        .lineLimit(1)
                } else if !rds.ptyLabel.isEmpty {
                    Text(rds.ptyLabel)
                        .font(.system(size: 10, weight: .medium, design: .rounded))
                        .foregroundStyle(Theme.muted)
                        .lineLimit(1)
                }
                if rds.tp { InfoPill(text: "TP", color: Theme.amber) }
                if rds.ta { InfoPill(text: "TA", color: Theme.red) }
            } else {
                Text(ready ? loc.t("rds_waiting") : loc.t("rds_connect_hint"))
                    .font(.system(size: 11, weight: .medium, design: .rounded))
                    .foregroundStyle(Theme.muted)
                    .lineLimit(1)
            }
            Spacer(minLength: 0)
            if vm.snap.isForcedMono {
                Text(loc.t("opt_force_mono"))
                    .font(.system(size: 9, weight: .semibold, design: .rounded))
                    .foregroundStyle(Theme.amber)
                    .lineLimit(1)
            }
        }
        .padding(.horizontal, 8)
        .frame(height: 30)
        .background(
            RoundedRectangle(cornerRadius: 8, style: .continuous)
                .fill(Theme.surface3)
        )
        .overlay(
            RoundedRectangle(cornerRadius: 8, style: .continuous)
                .strokeBorder(Theme.stroke, lineWidth: 0.6)
        )
    }

    // MARK: - 紧凑矩阵式参数控制区

    private var availableBands: [String] {
        var list = ["FM", "LW", "MW", "SW"]
        if vm.snap.caps.oirt { list.append("OIRT") }
        if vm.snap.caps.air { list.append("AIR") }
        return list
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

    private var isSsbMode: Bool {
        let m = vm.snap.modeBadgeText
        return m == "USB" || m == "LSB" || m == "CW"
    }

    // RDS、立体声与去加重/强制单声道仅对宽带 FM（WFM）有效
    private var isWfmMode: Bool {
        vm.snap.modeBadgeText == "WFM"
    }

    private var controlPanel: some View {
        VStack(spacing: 8) {
            CompactSegmented(items: availableBands,
                             selected: vm.snap.band.uppercased(),
                             tint: Theme.accent) { band in
                vm.setBand(band)
            }
            CompactSegmented(items: availableModes,
                             selected: vm.snap.modeBadgeText,
                             tint: Theme.purple,
                             enabled: modeEnabled) { mode in
                vm.setDemod(mode)
            }
            HStack(spacing: 6) {
                bandwidthMenu
                stepMenu
                if isWfmMode {
                    deemphMenu
                }
                optionsMenu
            }
        }
        .card(padding: 10, radius: 14)
    }

    private func paramMenuLabel(_ title: String, _ value: String, tint: Color = Theme.accent) -> some View {
        VStack(spacing: 1) {
            Text(title)
                .font(.system(size: 8.5, weight: .semibold, design: .rounded))
                .foregroundStyle(Theme.muted)
                .lineLimit(1)
            Text(value)
                .font(.system(size: 11, weight: .bold, design: .rounded))
                .foregroundStyle(tint)
                .lineLimit(1)
                .minimumScaleFactor(0.65)
        }
        .frame(maxWidth: .infinity)
        .frame(height: 38)
        .background(RoundedRectangle(cornerRadius: 9, style: .continuous).fill(Theme.surface2))
        .overlay(RoundedRectangle(cornerRadius: 9, style: .continuous).strokeBorder(Theme.stroke, lineWidth: 0.8))
    }

    private var bandwidthMenu: some View {
        Menu {
            ForEach(vm.snap.bandwidthOptions) { option in
                Button {
                    vm.setBandwidth(option.value)
                } label: {
                    if isBandwidthSelected(option) {
                        Label(option.label, systemImage: "checkmark")
                    } else {
                        Text(option.label)
                    }
                }
            }
        } label: {
            paramMenuLabel(loc.t("param_bandwidth"), bandwidthShort)
        }
        .buttonStyle(.plain)
        .disabled(!vm.snap.canControl || vm.snap.bandwidthOptions.isEmpty)
    }

    private var stepMenu: some View {
        Menu {
            ForEach(Snapshot.stepOptions(for: vm.snap.band), id: \.hz) { option in
                Button {
                    vm.setLocalStep(option.hz)
                } label: {
                    if vm.localStepHz == option.hz {
                        Label(stepLong(option.hz), systemImage: "checkmark")
                    } else {
                        Text(stepLong(option.hz))
                    }
                }
            }
        } label: {
            paramMenuLabel(loc.t("param_step"), stepShort(vm.localStepHz), tint: Theme.textPrimary)
        }
        .buttonStyle(.plain)
    }

    private var deemphMenu: some View {
        Menu {
            Button {
                vm.setDeemphasis(0)
            } label: {
                if vm.snap.deemphasis == 0 { Label("50µs", systemImage: "checkmark") } else { Text("50µs") }
            }
            Button {
                vm.setDeemphasis(1)
            } label: {
                if vm.snap.deemphasis == 1 { Label("75µs", systemImage: "checkmark") } else { Text("75µs") }
            }
            Button {
                vm.setDeemphasis(2)
            } label: {
                if vm.snap.deemphasis == 2 { Label(loc.t("deemph_off"), systemImage: "checkmark") } else { Text(loc.t("deemph_off")) }
            }
        } label: {
            paramMenuLabel(loc.t("param_deemph"), deemphShort, tint: Theme.textPrimary)
        }
        .buttonStyle(.plain)
        .disabled(!vm.snap.canControl)
    }

    private var optionsMenu: some View {
        Menu {
            if isWfmMode {
                Button {
                    vm.toggleForceMono()
                } label: {
                    Label(loc.t("opt_force_mono"), systemImage: vm.snap.isForcedMono ? "checkmark.circle.fill" : "circle")
                }
            }
            Button {
                vm.toggleAutoSquelch()
            } label: {
                Label(loc.t("opt_auto_squelch"), systemImage: vm.snap.autoSquelch ? "checkmark.circle.fill" : "circle")
            }
            .disabled(!vm.snap.isExtended)
            Button {
                vm.setSsbAgcFast(!vm.snap.ssbAgcFast)
            } label: {
                Label(loc.t("opt_ssb_agc_fast"), systemImage: vm.snap.ssbAgcFast ? "checkmark.circle.fill" : "circle")
            }
            .disabled(!(vm.snap.isExtended && vm.snap.caps.ssb && isSsbMode))
        } label: {
            paramMenuLabel(loc.t("param_options"), optionsShort, tint: Theme.textPrimary)
        }
        .buttonStyle(.plain)
        .disabled(!vm.snap.canControl)
    }

    private func isBandwidthSelected(_ option: BandwidthOption) -> Bool {
        if option.value == 0 {
            return vm.snap.bandwidthHz == 0 && (vm.snap.bandwidth == 0 || vm.snap.bwKhz == 0)
        }
        if vm.snap.bandwidthHz == option.value || vm.snap.bandwidth == option.value { return true }
        return vm.snap.bwKhz > 0 && vm.snap.bwKhz * 1000 == option.value
    }

    private var bandwidthShort: String {
        if vm.snap.bwKhz > 0 { return "\(vm.snap.bwKhz)k" }
        if vm.snap.bandwidthHz > 0 {
            let khz = Double(vm.snap.bandwidthHz) / 1000.0
            return khz >= 10 ? String(format: "%.0fk", khz) : String(format: "%.1fk", khz)
        }
        return loc.t("bw_auto")
    }

    private var deemphShort: String {
        switch vm.snap.deemphasis {
        case 0: return "50µs"
        case 1: return "75µs"
        default: return loc.t("deemph_off")
        }
    }

    private var optionsShort: String {
        if isWfmMode && vm.snap.isForcedMono { return loc.t("opt_mono_short") }
        if vm.snap.autoSquelch { return loc.t("opt_squelch_short") }
        return loc.t("opt_default_short")
    }

    private func stepShort(_ hz: Int) -> String {
        if hz == 8330 { return "8.33k" }
        if hz >= 1000 {
            if hz % 1000 == 0 { return "\(hz / 1000)k" }
            return String(format: "%.2fk", Double(hz) / 1000.0)
        }
        return "\(hz)Hz"
    }

    private func stepLong(_ hz: Int) -> String {
        if hz == 8330 { return "8.33 kHz" }
        if hz >= 1000 {
            if hz % 1000 == 0 { return "\(hz / 1000) kHz" }
            return String(format: "%.2f kHz", Double(hz) / 1000.0)
        }
        return "\(hz) Hz"
    }

    // MARK: - 错误提示

    private func errorCard(_ text: String) -> some View {
        HStack(alignment: .top, spacing: 8) {
            Image(systemName: "exclamationmark.triangle.fill")
                .font(.system(size: 12))
                .foregroundStyle(Theme.red)
            VStack(alignment: .leading, spacing: 2) {
                Text(loc.t("error_title"))
                    .font(.system(size: 11, weight: .semibold, design: .rounded))
                    .foregroundStyle(Theme.textPrimary)
                Text(text)
                    .font(.system(size: 10, weight: .medium, design: .monospaced))
                    .foregroundStyle(Theme.textSecondary)
                    .fixedSize(horizontal: false, vertical: true)
            }
            Spacer(minLength: 0)
            Button {
                vm.reconnectNow()
            } label: {
                Text(loc.t("error_retry"))
                    .font(.system(size: 11, weight: .semibold, design: .rounded))
                    .foregroundStyle(Theme.red)
                    .padding(.horizontal, 10)
                    .padding(.vertical, 5)
                    .background(RoundedRectangle(cornerRadius: 8).fill(Theme.red.opacity(0.12)))
            }
            .buttonStyle(.plain)
        }
        .padding(10)
        .background(RoundedRectangle(cornerRadius: 12).fill(Theme.red.opacity(0.08)))
        .overlay(RoundedRectangle(cornerRadius: 12).strokeBorder(Theme.red.opacity(0.3), lineWidth: 0.8))
    }

    // MARK: - 悬浮胶囊迷你音频条

    private var audioCapsule: some View {
        HStack(spacing: 7) {
            Button {
                vm.toggleAudio()
            } label: {
                Image(systemName: vm.audioRunning ? "stop.fill" : "play.fill")
                    .font(.system(size: 11, weight: .bold))
                    .foregroundStyle(vm.audioRunning ? Theme.red : Theme.green)
                    .frame(width: 30, height: 30)
                    .background(Circle().fill(Theme.surface2))
                    .overlay(Circle().strokeBorder(vm.audioRunning ? Theme.red.opacity(0.5) : Theme.green.opacity(0.5), lineWidth: 0.8))
            }
            .buttonStyle(.plain)
            .accessibilityLabel(vm.audioRunning ? loc.t("a11y_audio_stop") : loc.t("a11y_audio_play"))

            Button {
                vm.toggleMute()
            } label: {
                Image(systemName: vm.audioMuted ? "speaker.slash.fill" : "speaker.wave.2.fill")
                    .font(.system(size: 12, weight: .semibold))
                    .foregroundStyle(vm.audioMuted ? Theme.red : Theme.textPrimary)
                    .frame(width: 26, height: 30)
            }
            .buttonStyle(.plain)
            .accessibilityLabel(vm.audioMuted ? loc.t("a11y_unmute") : loc.t("a11y_mute"))

            VStack(alignment: .leading, spacing: 1) {
                Text(audioStatusTitle)
                    .font(.system(size: 11, weight: .semibold, design: .rounded))
                    .foregroundStyle(Theme.textPrimary)
                    .lineLimit(1)
                Text(audioDetailText)
                    .font(.system(size: 9, weight: .medium, design: .monospaced))
                    .foregroundStyle(audioDetailIsError ? Theme.red : Theme.muted)
                    .lineLimit(1)
                    .minimumScaleFactor(0.8)
            }
            .frame(maxWidth: .infinity, alignment: .leading)

            Slider(value: Binding(get: { vm.audioVolume }, set: { vm.setAudioVolume($0) }), in: 0...1)
                .tint(Theme.accent)
                .frame(width: 78, height: 24)
        }
        .padding(.horizontal, 10)
        .padding(.vertical, 6)
        .background(
            Capsule(style: .continuous)
                .fill(.regularMaterial)
        )
        .overlay(
            Capsule(style: .continuous)
                .strokeBorder(Theme.stroke, lineWidth: 0.8)
        )
        .shadow(color: .black.opacity(0.14), radius: 10, y: 3)
        .padding(.horizontal, 14)
        .padding(.bottom, 4)
    }

    private var audioStatusTitle: String {
        if !vm.audioRunning {
            return vm.snap.isReady ? loc.t("audio_ready") : loc.t("audio_stopped")
        }
        if vm.snap.netAudio.connected { return loc.t("audio_playing") }
        if !vm.snap.netAudio.lastError.isEmpty { return loc.t("audio_error") }
        return loc.t("audio_connecting")
    }

    private var audioDetailIsError: Bool {
        vm.audioRunning && !vm.snap.netAudio.connected && !vm.snap.netAudio.lastError.isEmpty
    }

    private var audioDetailText: String {
        if vm.audioRunning && vm.snap.netAudio.connected {
            let label = vm.snap.netAudio.protocolLabel
            let bitratePrefix = label == "WS ADPCM" ? "~" : ""
            var text = "\(label) · \(bitratePrefix)\(vm.snap.netAudio.bitrateKbps) kbps · \(vm.snap.netAudio.bufferMs) ms"
            if vm.snap.netAudio.droppedPackets > 0 {
                text += " · " + loc.f("audio_drop_fmt", vm.snap.netAudio.droppedPackets)
            }
            return text
        }
        if vm.audioRunning, !vm.snap.netAudio.lastError.isEmpty {
            return vm.snap.netAudio.lastError
        }
        return loc.t("audio_detail_stopped")
    }
}

// MARK: - 数字键盘输入

struct KeypadSheet: View {
    @EnvironmentObject var vm: RadioViewModel
    @EnvironmentObject var loc: LocalizationManager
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
            return loc.t("keypad_hint_mhz")
        case "LW", "MW":
            return loc.t("keypad_hint_mw")
        default:
            return loc.t("keypad_hint_khz")
        }
    }

    var body: some View {
        VStack(spacing: 12) {
            HStack {
                Text(loc.t("keypad_title"))
                    .font(.system(size: 16, weight: .semibold, design: .rounded))
                    .foregroundStyle(Theme.textPrimary)
                Spacer()
                Button(loc.t("action_cancel")) { dismiss() }
                    .font(.system(size: 14, weight: .medium))
                    .foregroundStyle(Theme.muted)
            }

            VStack(spacing: 4) {
                HStack(alignment: .firstTextBaseline, spacing: 4) {
                    Text(entry.isEmpty ? vm.snap.frequencyText : entry)
                        .font(.system(size: 36, weight: .bold, design: .rounded))
                        .monospacedDigit()
                        .foregroundStyle(entry.isEmpty ? Theme.muted : Theme.textPrimary)
                        .lineLimit(1)
                        .minimumScaleFactor(0.5)
                    if entry.isEmpty {
                        Text(vm.snap.frequencyUnit)
                            .font(.system(size: 13, weight: .semibold, design: .rounded))
                            .foregroundStyle(Theme.muted)
                    }
                }
                Text(hintText)
                    .font(.system(size: 11, design: .rounded))
                    .foregroundStyle(Theme.muted)
            }
            .frame(maxWidth: .infinity)
            .padding(.vertical, 6)
            .background(RoundedRectangle(cornerRadius: 12, style: .continuous).fill(Theme.surface2))

            VStack(spacing: 8) {
                ForEach(keyRows, id: \.self) { row in
                    HStack(spacing: 8) {
                        ForEach(row, id: \.self) { key in
                            Button {
                                tap(key)
                            } label: {
                                Text(key)
                                    .font(.system(size: 22, weight: .semibold, design: .rounded))
                                    .foregroundStyle(Theme.textPrimary)
                                    .frame(maxWidth: .infinity)
                                    .frame(height: 46)
                                    .background(RoundedRectangle(cornerRadius: 11, style: .continuous).fill(Theme.surface2))
                                    .overlay(RoundedRectangle(cornerRadius: 11, style: .continuous).strokeBorder(Theme.stroke, lineWidth: 0.8))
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
                Text(loc.t("keypad_apply"))
                    .font(.system(size: 15, weight: .bold, design: .rounded))
                    .foregroundStyle(Theme.onAccent)
                    .frame(maxWidth: .infinity)
                    .frame(height: 46)
                    .background(
                        RoundedRectangle(cornerRadius: 12, style: .continuous)
                            .fill(vm.snap.canControl && !entry.isEmpty ? Theme.accent : Theme.muted.opacity(0.35))
                    )
            }
            .buttonStyle(.plain)
            .disabled(!vm.snap.canControl || entry.isEmpty)
        }
        .padding(16)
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
    @EnvironmentObject var loc: LocalizationManager
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        NavigationStack {
            List {
                Section(loc.t("host_current")) {
                    HStack(spacing: 10) {
                        Circle()
                            .fill(vm.snap.isReady ? Theme.green : Theme.amber)
                            .frame(width: 8, height: 8)
                        VStack(alignment: .leading, spacing: 2) {
                            Text(vm.snap.isReady ? loc.t("host_connected") : loc.t("status_disconnected_tap"))
                                .font(.system(size: 13, weight: .semibold, design: .rounded))
                                .foregroundStyle(Theme.textPrimary)
                            Text(vm.snap.endpointLabel.isEmpty
                                 ? "\(vm.activeProfile()?.host ?? "-"):\(vm.activeProfile()?.port ?? 7373)"
                                 : vm.snap.endpointLabel)
                                .font(.system(size: 11, design: .monospaced))
                                .foregroundStyle(Theme.muted)
                        }
                        Spacer()
                    }
                    HStack(spacing: 12) {
                        Button {
                            vm.disconnect()
                            dismiss()
                        } label: {
                            Label(loc.t("host_disconnect"), systemImage: "wifi.slash")
                        }
                        .buttonStyle(.borderless)
                        Spacer()
                        Button {
                            vm.reconnectNow()
                            dismiss()
                        } label: {
                            Label(loc.t("host_reconnect"), systemImage: "arrow.clockwise")
                        }
                        .buttonStyle(.borderless)
                    }
                    .font(.system(size: 13, weight: .medium))
                }
                .listRowBackground(Theme.surface)

                Section(loc.t("host_profiles")) {
                    ForEach(vm.snap.servers) { profile in
                        Button {
                            vm.connect(profile: profile)
                            dismiss()
                        } label: {
                            HStack(spacing: 10) {
                                VStack(alignment: .leading, spacing: 3) {
                                    HStack(spacing: 5) {
                                        Text(profile.name)
                                            .font(.system(size: 13, weight: .semibold, design: .rounded))
                                            .foregroundStyle(Theme.textPrimary)
                                            .lineLimit(1)
                                        if !profile.password.isEmpty {
                                            Image(systemName: "lock.fill")
                                                .font(.system(size: 9))
                                                .foregroundStyle(Theme.green)
                                        }
                                    }
                                    Text(verbatim: "\(profile.host):\(profile.port) · \(audioLabel(profile.audioMode))")
                                        .font(.system(size: 10.5, design: .monospaced))
                                        .foregroundStyle(Theme.muted)
                                        .lineLimit(1)
                                }
                                Spacer()
                                if vm.snap.activeProfileId == profile.id {
                                    Image(systemName: "checkmark.circle.fill")
                                        .foregroundStyle(Theme.green)
                                }
                            }
                        }
                        .buttonStyle(.plain)
                        .listRowBackground(Theme.surface)
                    }
                }
            }
            .scrollContentBackground(.hidden)
            .background(Theme.bg)
            .navigationTitle(loc.t("host_connect_title"))
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .confirmationAction) {
                    Button(loc.t("action_done")) { dismiss() }
                }
            }
        }
    }

    private func audioLabel(_ mode: String) -> String {
        switch mode {
        case "ws_pull": return loc.t("host_audio_ws")
        case "http_pull": return loc.t("host_audio_http")
        case "rtp_push": return loc.t("host_audio_rtp")
        default: return loc.t("host_audio_none")
        }
    }
}
