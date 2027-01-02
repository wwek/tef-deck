import SwiftUI
import UIKit

struct TunerView: View {
    @EnvironmentObject var vm: RadioViewModel
    @EnvironmentObject var loc: LocalizationManager
    @State private var showKeypad = false
    @State private var showServerPicker = false
    @State private var showSettings = false
    @State private var showIqDetails = false
    @State private var showScanSettings = false
    @State private var showIqFullscreen = false
    @State private var showSweepFullscreen = false

    var body: some View {
        NavigationStack {
            ScrollView {
                VStack(spacing: 8) {
                    topBar
                    mainPanel
                    mainViewportCard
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
        .sheet(isPresented: $showIqDetails) {
            IqDetailsSheet()
                .presentationDetents([.height(520)])
                .presentationDragIndicator(.visible)
        }
        .sheet(isPresented: $showScanSettings) {
            ScanSettingsSheet()
                .presentationDetents([.height(440)])
                .presentationDragIndicator(.visible)
        }
        .fullScreenCover(isPresented: $showIqFullscreen) {
            IqFullscreenView()
                .environmentObject(vm)
                .environmentObject(loc)
        }
        .fullScreenCover(isPresented: $showSweepFullscreen) {
            SweepFullscreenView()
                .environmentObject(vm)
                .environmentObject(loc)
        }
        .onAppear {
            if LaunchConfig.openSettings { showSettings = true }
            if LaunchConfig.openIqDetails { showIqDetails = true }
            if let full = LaunchConfig.initialFullscreen {
                DispatchQueue.main.asyncAfter(deadline: .now() + 0.35) {
                    if full == "iq" {
                        showIqFullscreen = true
                    } else if full == "sweep" && vm.homePanel == .sweep {
                        showSweepFullscreen = true
                    }
                }
            }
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
                .frame(height: 36)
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
        VStack(spacing: 6) {
            frequencyRow
            infoBar
            // RDS/ST 仅在宽带 FM（WFM）解调下存在；其余模式彻底收起，不占高度
            if isWfmMode {
                compactRdsRow
            }
        }
        .card(padding: 10, radius: 16)
    }

    // MARK: - 首页原位主视窗卡片（频谱 / 扫频 / 仪表）

    private var mainViewportCard: some View {
        VStack(spacing: 6) {
            viewportToolbar
            switch vm.homePanel {
            case .iq:
                IqInlineContent()
            case .sweep:
                SweepInlineContent()
            case .meter:
                MeterInlineContent()
            }
        }
        .card(padding: 10, radius: 16)
    }

    private var viewportToolbar: some View {
        VStack(spacing: 5) {
            // 第一行：首页视图切换 Tab + 详情/全屏图标，保证多语言下 Tab 文案完整显示
            HStack(spacing: 4) {
                CompactSegmented(items: HomePanel.allCases.map { loc.t($0.titleKey) },
                                 selected: loc.t(vm.homePanel.titleKey),
                                 tint: Theme.accent) { title in
                    if let panel = HomePanel.allCases.first(where: { loc.t($0.titleKey) == title }) {
                        vm.setHomePanel(panel)
                    }
                }
                Spacer(minLength: 2)
                switch vm.homePanel {
                case .iq:
                    CompactIconButton(icon: "slider.horizontal.3") {
                        showIqDetails = true
                    }
                    .accessibilityLabel(loc.t("a11y_iq_params"))
                    CompactIconButton(icon: "arrow.up.left.and.arrow.down.right") {
                        showIqFullscreen = true
                    }
                    .accessibilityLabel(loc.t("a11y_fullscreen"))
                case .sweep:
                    CompactIconButton(icon: "slider.horizontal.3") {
                        showScanSettings = true
                    }
                    .accessibilityLabel(loc.t("scan_settings_title"))
                    CompactIconButton(icon: "arrow.up.left.and.arrow.down.right") {
                        showSweepFullscreen = true
                    }
                    .accessibilityLabel(loc.t("a11y_fullscreen"))
                case .meter:
                    Text(loc.t("meter_title_short"))
                        .font(.system(size: 10.5, weight: .semibold, design: .rounded))
                        .foregroundStyle(Theme.muted)
                        .lineLimit(1)
                }
            }
            // 第二行：当前视窗的主要操作按钮（实时 / 抓拍 / 暂停 或 开始扫频）
            switch vm.homePanel {
            case .iq:
                HStack(spacing: 5) {
                    CompactActionButton(title: loc.t("iq_live_short"), icon: "play.fill",
                                        tint: Theme.green, active: vm.iqLiveRunning,
                                        enabled: vm.snap.canControl && !vm.iqLiveRunning) {
                        vm.startIqLive()
                    }
                    CompactActionButton(title: loc.t("iq_snapshot"), icon: "camera",
                                        tint: Theme.accent,
                                        enabled: vm.snap.canControl && !vm.iqLiveRunning) {
                        vm.requestIqRead()
                    }
                    .accessibilityLabel(loc.t("a11y_iq_snapshot"))
                    CompactActionButton(title: loc.t("iq_pause"), icon: "pause.fill",
                                        tint: Theme.amber,
                                        enabled: vm.iqLiveRunning || vm.iqPendingActive || vm.iqStreamActive) {
                        vm.stopIqLiveAndRelease()
                    }
                    Spacer(minLength: 0)
                }
            case .sweep:
                HStack(spacing: 5) {
                    if vm.snap.scan.active {
                        CompactActionButton(title: loc.t("scan_stop"), icon: "stop.fill", tint: Theme.red) {
                            vm.stopScan()
                        }
                    } else {
                        CompactActionButton(title: loc.t("home_panel_sweep"), icon: "play.fill", tint: Theme.accent,
                                            enabled: vm.snap.canControl) {
                            vm.startScan()
                        }
                    }
                    Spacer(minLength: 0)
                }
            case .meter:
                EmptyView()
            }
        }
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
        }
    }

    private var frequencyRow: some View {
        HStack(spacing: 6) {
            stepButton(icon: "minus") { vm.stepTune(-1) }
            Button {
                showKeypad = true
            } label: {
                HStack(alignment: .firstTextBaseline, spacing: 3) {
                    Text(vm.snap.frequencyText)
                        .font(.system(size: 36, weight: .bold, design: .rounded))
                        .monospacedDigit()
                        .foregroundStyle(vm.snap.isReady ? Theme.textPrimary : Theme.muted)
                        .lineLimit(1)
                        .minimumScaleFactor(0.5)
                    Text(vm.snap.frequencyUnit)
                        .font(.system(size: 12, weight: .semibold, design: .rounded))
                        .foregroundStyle(Theme.muted)
                }
                .frame(maxWidth: .infinity)
                .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .accessibilityLabel(loc.t("a11y_frequency_tap"))
            stepButton(icon: "plus") { vm.stepTune(1) }
            compactSignalReadout
        }
    }

    private var compactSignalReadout: some View {
        VStack(alignment: .leading, spacing: 2) {
            HStack(alignment: .firstTextBaseline, spacing: 3) {
                Text(levelValueText)
                    .font(.system(size: 13, weight: .bold, design: .rounded))
                    .monospacedDigit()
                    .foregroundStyle(vm.snap.isReady && vm.snap.hasLevel ? Theme.textPrimary : Theme.muted)
                    .lineLimit(1)
                    .minimumScaleFactor(0.7)
                Text("dBf")
                    .font(.system(size: 8, weight: .semibold, design: .rounded))
                    .foregroundStyle(Theme.muted)
            }
            HStack(alignment: .firstTextBaseline, spacing: 3) {
                Text("SNR")
                    .font(.system(size: 8, weight: .semibold, design: .monospaced))
                    .foregroundStyle(Theme.muted)
                Text(vm.snrDb.map { "\($0)" } ?? "--")
                    .font(.system(size: 11, weight: .bold, design: .monospaced))
                    .foregroundStyle(Theme.green)
                    .lineLimit(1)
                Text("dB")
                    .font(.system(size: 8, weight: .semibold, design: .monospaced))
                    .foregroundStyle(Theme.muted)
            }
            MiniSignalBar(levelDbf: vm.snap.levelDbf, hasLevel: vm.snap.hasLevel && vm.snap.isReady)
                .frame(height: 5)
        }
        .frame(width: 82)
        .padding(.horizontal, 6)
        .padding(.vertical, 5)
        .background(RoundedRectangle(cornerRadius: 9, style: .continuous).fill(Theme.surface2.opacity(0.72)))
        .overlay(RoundedRectangle(cornerRadius: 9, style: .continuous).strokeBorder(Theme.stroke, lineWidth: 0.6))
        .accessibilityElement(children: .combine)
    }

    private func stepButton(icon: String, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Image(systemName: icon)
                .font(.system(size: 13, weight: .bold))
                .foregroundStyle(Theme.textPrimary)
                .frame(width: 32, height: 42)
                .background(RoundedRectangle(cornerRadius: 10, style: .continuous).fill(Theme.surface2))
                .overlay(RoundedRectangle(cornerRadius: 10, style: .continuous).strokeBorder(Theme.stroke, lineWidth: 0.8))
        }
        .buttonStyle(.plain)
    }

    // MARK: - 信号与遥测

    private var levelValueText: String {
        (vm.snap.hasLevel && vm.snap.isReady) ? String(format: "%.1f", vm.snap.levelDbf) : "--.-"
    }

    private var compactRdsRow: some View {
        let ready = vm.snap.isReady
        let rds = vm.snap.rds
        let ps = rds.ps.trimmingCharacters(in: .whitespacesAndNewlines)
        let rt = rds.rt.trimmingCharacters(in: .whitespacesAndNewlines)
        return HStack(spacing: 5) {
            StatusLamp(text: "ST", on: vm.snap.isStereo, color: Theme.green)
            StatusLamp(text: "RDS", on: rds.hasAny && ready, color: Theme.accent)
            if ready && rds.hasAny {
                if !ps.isEmpty {
                    Text(ps)
                        .font(.system(size: 11, weight: .bold, design: .rounded))
                        .foregroundStyle(Theme.textPrimary)
                        .lineLimit(1)
                }
                if rds.pi >= 0 {
                    InfoPill(text: String(format: "PI %04X", rds.pi), color: Theme.green)
                }
                if !rt.isEmpty {
                    Text(rt)
                        .font(.system(size: 10.5, weight: .medium, design: .rounded))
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
                    .font(.system(size: 10.5, weight: .medium, design: .rounded))
                    .foregroundStyle(Theme.muted)
                    .lineLimit(1)
                    .minimumScaleFactor(0.75)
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
        .frame(height: 24)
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
