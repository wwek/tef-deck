import SwiftUI

struct FavoritesServersView: View {
    @EnvironmentObject var vm: RadioViewModel
    @EnvironmentObject var loc: LocalizationManager
    @Binding var selectedTab: Int
    @State private var segment = 0
    @State private var searchText = ""
    @State private var editingServer: ServerProfile?
    @State private var showNewServer = false

    var body: some View {
        NavigationStack {
            VStack(spacing: 6) {
                HStack(spacing: 8) {
                    CompactSegmented(items: [loc.t("seg_hosts"), loc.t("seg_favorites")],
                                     selected: segment == 0 ? loc.t("seg_hosts") : loc.t("seg_favorites"),
                                     tint: Theme.accent) { value in
                        segment = value == loc.t("seg_favorites") ? 1 : 0
                    }
                    Button {
                        if segment == 0 {
                            showNewServer = true
                        } else {
                            vm.addCurrentFavorite()
                        }
                    } label: {
                        Image(systemName: "plus")
                            .font(.system(size: 15, weight: .bold))
                            .foregroundStyle(Theme.accent)
                            .frame(width: 36, height: 36)
                            .background(RoundedRectangle(cornerRadius: 11, style: .continuous).fill(Theme.surface))
                            .overlay(RoundedRectangle(cornerRadius: 11, style: .continuous).strokeBorder(Theme.stroke, lineWidth: 0.8))
                    }
                    .buttonStyle(.plain)
                    .accessibilityLabel(loc.t("action_add"))
                }
                .padding(.horizontal, 14)
                .padding(.top, 4)

                if segment == 1 {
                    HStack(spacing: 6) {
                        Image(systemName: "magnifyingglass")
                            .font(.system(size: 12, weight: .semibold))
                            .foregroundStyle(Theme.muted)
                        TextField(loc.t("fav_search_prompt"), text: $searchText)
                            .font(.system(size: 12, design: .rounded))
                            .textInputAutocapitalization(.never)
                            .autocorrectionDisabled()
                            .foregroundStyle(Theme.textPrimary)
                        if !searchText.isEmpty {
                            Button {
                                searchText = ""
                            } label: {
                                Image(systemName: "xmark.circle.fill")
                                    .font(.system(size: 12))
                                    .foregroundStyle(Theme.muted)
                            }
                            .buttonStyle(.plain)
                        }
                    }
                    .padding(.horizontal, 10)
                    .frame(height: 34)
                    .background(RoundedRectangle(cornerRadius: 10, style: .continuous).fill(Theme.surface))
                    .overlay(RoundedRectangle(cornerRadius: 10, style: .continuous).strokeBorder(Theme.stroke, lineWidth: 0.8))
                    .padding(.horizontal, 14)
                }

                if segment == 0 {
                    serversList
                } else {
                    favoritesList
                }
            }
            .background(Theme.bg.ignoresSafeArea())
            .toolbar(.hidden, for: .navigationBar)
            .sheet(item: $editingServer) { profile in
                ServerEditorSheet(profile: profile)
            }
            .sheet(isPresented: $showNewServer) {
                ServerEditorSheet(profile: nil)
            }
        }
    }

    // MARK: - 主机列表

    private var serversList: some View {
        List {
            Section {
                ForEach(vm.snap.servers) { profile in
                    Button {
                        vm.connect(profile: profile)
                    } label: {
                        serverRow(profile)
                    }
                    .buttonStyle(.plain)
                    .listRowBackground(Theme.surface)
                    .listRowInsets(EdgeInsets(top: 7, leading: 14, bottom: 7, trailing: 14))
                    .swipeActions(edge: .trailing, allowsFullSwipe: false) {
                        Button(role: .destructive) {
                            vm.removeServer(id: profile.id)
                        } label: {
                            Label(loc.t("server_delete"), systemImage: "trash")
                        }
                        Button {
                            editingServer = profile
                        } label: {
                            Label(loc.t("server_edit"), systemImage: "pencil")
                        }
                        .tint(Theme.accent)
                    }
                }
            } header: {
                Text(loc.t("servers_header"))
                    .font(.system(size: 10.5, weight: .medium, design: .rounded))
                    .foregroundStyle(Theme.muted)
                    .textCase(nil)
            } footer: {
                Text(loc.t("servers_footer"))
                    .font(.system(size: 10.5))
                    .foregroundStyle(Theme.muted)
            }
        }
        .listStyle(.insetGrouped)
        .scrollContentBackground(.hidden)
        .background(Theme.bg)
    }

    private func serverRow(_ profile: ServerProfile) -> some View {
        VStack(alignment: .leading, spacing: 4) {
            HStack(spacing: 5) {
                Text(verbatim: profile.name.isEmpty ? "\(profile.host):\(profile.port)" : profile.name)
                    .font(.system(size: 14, weight: .semibold, design: .rounded))
                    .foregroundStyle(Theme.textPrimary)
                    .lineLimit(1)
                if vm.snap.activeProfileId == profile.id {
                    InfoPill(text: vm.snap.isReady ? loc.t("server_connected") : loc.t("server_current"),
                             color: vm.snap.isReady ? Theme.green : Theme.amber,
                             filled: vm.snap.isReady)
                }
                if profile.guestOnly {
                    InfoPill(text: loc.t("server_guest"), color: Theme.muted)
                }
                if !profile.password.isEmpty {
                    Image(systemName: "lock.fill")
                        .font(.system(size: 9, weight: .semibold))
                        .foregroundStyle(Theme.green)
                }
                Spacer(minLength: 0)
                Image(systemName: "chevron.right")
                    .font(.system(size: 10, weight: .semibold))
                    .foregroundStyle(Theme.muted)
            }
            HStack(spacing: 6) {
                Text(verbatim: "\(profile.host):\(profile.port)")
                    .font(.system(size: 11.5, weight: .medium, design: .monospaced))
                    .foregroundStyle(Theme.textSecondary)
                    .lineLimit(1)
                Spacer(minLength: 4)
                InfoPill(text: audioLabel(profile.audioMode),
                         color: profile.audioMode == "none" ? Theme.muted : Theme.accent)
            }
            if let extra = serverExtraLine(profile) {
                Text(extra)
                    .font(.system(size: 9.5, weight: .medium, design: .monospaced))
                    .foregroundStyle(Theme.muted)
                    .lineLimit(1)
            }
        }
        .contentShape(Rectangle())
    }

    private func serverExtraLine(_ profile: ServerProfile) -> String? {
        if profile.audioMode == "http_pull", !profile.audioStreamURL.isEmpty {
            return profile.audioStreamURL
        }
        if profile.audioMode == "rtp_push" {
            return "UDP \(profile.rtpPort)"
        }
        return profile.note.isEmpty ? nil : profile.note
    }

    private func audioLabel(_ mode: String) -> String {
        switch mode {
        case "http_pull": return loc.t("host_audio_http")
        case "rtp_push": return loc.t("host_audio_rtp")
        default: return loc.t("server_no_audio")
        }
    }

    // MARK: - 收藏夹

    private var filteredFavorites: [FavoriteItem] {
        let query = searchText.trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
        guard !query.isEmpty else { return vm.snap.favorites }
        return vm.snap.favorites.filter { fav in
            let freq = "\(fav.freqKhz)"
            return fav.name.lowercased().contains(query) ||
                freq.contains(query) || fav.demod.lowercased().contains(query)
        }
    }

    private var favoritesList: some View {
        List {
            if filteredFavorites.isEmpty {
                EmptyHint(icon: "star",
                          title: searchText.isEmpty ? loc.t("fav_empty_title") : loc.t("fav_no_match_title"),
                          subtitle: searchText.isEmpty ? loc.t("fav_empty_sub") : loc.t("fav_no_match_sub"))
                    .listRowBackground(Color.clear)
                    .listRowSeparator(.hidden)
            } else {
                ForEach(filteredFavorites) { fav in
                    Button {
                        vm.tuneFavorite(fav)
                        selectedTab = 0
                    } label: {
                        favoriteRow(fav)
                    }
                    .buttonStyle(.plain)
                    .listRowBackground(Theme.surface)
                    .listRowInsets(EdgeInsets(top: 7, leading: 14, bottom: 7, trailing: 14))
                    .swipeActions(edge: .trailing, allowsFullSwipe: true) {
                        Button(role: .destructive) {
                            vm.removeFavorite(id: fav.id)
                        } label: {
                            Label(loc.t("fav_delete"), systemImage: "trash")
                        }
                    }
                }
            }
        }
        .listStyle(.insetGrouped)
        .scrollContentBackground(.hidden)
        .background(Theme.bg)
    }

    private func favoriteRow(_ fav: FavoriteItem) -> some View {
        HStack(spacing: 10) {
            VStack(alignment: .leading, spacing: 3) {
                Text(fav.name.isEmpty ? loc.t("fav_unnamed") : fav.name)
                    .font(.system(size: 14, weight: .semibold, design: .rounded))
                    .foregroundStyle(Theme.textPrimary)
                    .lineLimit(1)
                Text(favoriteSubtitle(fav))
                    .font(.system(size: 10.5, weight: .medium, design: .monospaced))
                    .foregroundStyle(Theme.muted)
                    .lineLimit(1)
            }
            Spacer(minLength: 0)
            Image(systemName: "play.circle.fill")
                .font(.system(size: 20))
                .foregroundStyle(Theme.accent)
        }
        .contentShape(Rectangle())
    }

    private func favoriteSubtitle(_ fav: FavoriteItem) -> String {
        let freq: String
        if fav.freqKhz >= 1000 && fav.freqKhz < 30000 {
            freq = String(format: "%.3f MHz", Double(fav.freqKhz) / 1000.0)
        } else if fav.freqKhz >= 64000 {
            freq = String(format: "%.3f MHz", Double(fav.freqKhz) / 1000.0)
        } else {
            freq = "\(fav.freqKhz) kHz"
        }
        var text = "\(freq) · \(fav.demod.uppercased())"
        if fav.bandwidth > 0 {
            text += " · BW \(fav.bandwidth)"
        }
        return text
    }
}

// MARK: - 主机编辑

struct ServerEditorSheet: View {
    @EnvironmentObject var vm: RadioViewModel
    @EnvironmentObject var loc: LocalizationManager
    @Environment(\.dismiss) private var dismiss
    let profile: ServerProfile?

    @State private var name = ""
    @State private var host = ""
    @State private var port = "7373"
    @State private var password = ""
    @State private var guestOnly = false
    @State private var autoReconnect = true
    @State private var note = ""
    @State private var audioMode = "ws_pull"
    @State private var audioFormat = "adpcm"
    @State private var audioURL = ""
    @State private var rtpPort = "5004"
    @State private var showDeleteConfirm = false
    @State private var loaded = false

    private var audioModes: [(String, String)] {
        [
            ("none", loc.t("server_audio_none_option")),
            ("ws_pull", loc.t("server_audio_ws_option")),
            ("http_pull", loc.t("server_audio_http_option")),
            ("rtp_push", loc.t("server_audio_rtp_option")),
        ]
    }

    var body: some View {
        NavigationStack {
            Form {
                Section(loc.t("server_basic_section")) {
                    HStack {
                        Text(loc.t("server_name"))
                        Spacer()
                        TextField(loc.t("server_name_placeholder"), text: $name)
                            .multilineTextAlignment(.trailing)
                    }
                    HStack {
                        Text(loc.t("server_host"))
                        Spacer()
                        TextField("10.8.8.56", text: $host)
                            .textInputAutocapitalization(.never)
                            .autocorrectionDisabled()
                            .multilineTextAlignment(.trailing)
                            .keyboardType(.URL)
                    }
                    HStack {
                        Text(loc.t("server_port"))
                        Spacer()
                        TextField("7373", text: $port)
                            .keyboardType(.numberPad)
                            .multilineTextAlignment(.trailing)
                            .monospacedDigit()
                            .frame(width: 80)
                    }
                    HStack {
                        Text(loc.t("server_password"))
                        Spacer()
                        SecureField(loc.t("server_password_placeholder"), text: $password)
                            .textInputAutocapitalization(.never)
                            .autocorrectionDisabled()
                            .multilineTextAlignment(.trailing)
                    }
                }
                .listRowBackground(Theme.surface)

                Section(loc.t("server_session_section")) {
                    Toggle(loc.t("server_guest_only"), isOn: $guestOnly)
                    Toggle(loc.t("server_autoreconnect"), isOn: $autoReconnect)
                    TextField(loc.t("server_note"), text: $note)
                }
                .listRowBackground(Theme.surface)

                Section(loc.t("server_audio_section")) {
                    Picker(loc.t("server_audio_mode"), selection: $audioMode) {
                        ForEach(audioModes, id: \.0) { item in
                            Text(item.1).tag(item.0)
                        }
                    }
                    if audioMode == "ws_pull" || audioMode == "http_pull" {
                        HStack {
                            Text(loc.t("server_audio_url"))
                            Spacer()
                            TextField(audioMode == "ws_pull" ? "ws://10.8.8.56/ws/audio"
                                                              : "http://10.8.8.56/audio",
                                      text: $audioURL)
                                .textInputAutocapitalization(.never)
                                .autocorrectionDisabled()
                                .keyboardType(.URL)
                                .multilineTextAlignment(.trailing)
                                .lineLimit(1)
                                .minimumScaleFactor(0.7)
                        }
                    }
                    if audioMode == "rtp_push" {
                        HStack {
                            Text(loc.t("server_rtp_port"))
                            Spacer()
                            TextField("5004", text: $rtpPort)
                                .keyboardType(.numberPad)
                                .multilineTextAlignment(.trailing)
                                .monospacedDigit()
                                .frame(width: 80)
                        }
                    }
                    if audioMode == "ws_pull" {
                        Picker(loc.t("server_audio_format"), selection: $audioFormat) {
                            Text(loc.t("server_audio_format_adpcm")).tag("adpcm")
                            Text(loc.t("server_audio_format_pcm")).tag("pcm")
                        }
                    }
                    Text(audioHint)
                        .font(.system(size: 11))
                        .foregroundStyle(Theme.muted)
                }
                .listRowBackground(Theme.surface)

                if profile != nil {
                    Section {
                        Button(role: .destructive) {
                            showDeleteConfirm = true
                        } label: {
                            Label(loc.t("server_delete_button"), systemImage: "trash")
                        }
                    }
                    .listRowBackground(Theme.surface)
                }
            }
            .scrollContentBackground(.hidden)
            .background(Theme.bg)
            .navigationTitle(profile == nil ? loc.t("server_add_title") : loc.t("server_edit_title"))
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) {
                    Button(loc.t("action_cancel")) { dismiss() }
                }
                ToolbarItem(placement: .confirmationAction) {
                    Button(loc.t("action_save")) { save() }
                }
            }
            .onAppear {
                guard !loaded else { return }
                loaded = true
                load()
            }
            .confirmationDialog(loc.t("server_delete_confirm"), isPresented: $showDeleteConfirm, titleVisibility: .visible) {
                Button(loc.t("server_delete"), role: .destructive) {
                    if let p = profile {
                        vm.removeServer(id: p.id)
                    }
                    dismiss()
                }
                Button(loc.t("action_cancel"), role: .cancel) {}
            }
        }
    }

    private var audioHint: String {
        switch audioMode {
        case "ws_pull":
            return loc.t("server_audio_hint_ws")
        case "http_pull":
            return loc.t("server_audio_hint_http")
        case "rtp_push":
            return loc.t("server_audio_hint_rtp")
        default:
            return loc.t("server_audio_hint_none")
        }
    }

    private func load() {
        guard let p = profile else {
            audioMode = "ws_pull"
            audioFormat = "adpcm"
            return
        }
        name = p.name
        host = p.host
        port = String(p.port)
        password = p.password
        guestOnly = p.guestOnly
        autoReconnect = p.autoReconnect
        note = p.note
        audioMode = p.audioMode
        audioURL = p.audioStreamURL
        audioFormat = p.audioStreamURL.lowercased().contains("fmt=pcm") ? "pcm" : "adpcm"
        rtpPort = String(p.rtpPort)
    }

    private func save() {
        let tcpPort = Int(port) ?? 0
        guard tcpPort >= 1 && tcpPort <= 65535 else {
            vm.showToast(loc.t("toast_port_range"))
            return
        }
        let rtp = Int(rtpPort) ?? 5004
        guard rtp >= 1 && rtp <= 65535 else {
            vm.showToast(loc.t("toast_rtp_range"))
            return
        }
        let trimmedHost = host.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmedHost.isEmpty else {
            vm.showToast(loc.t("toast_host_empty"))
            return
        }
        var url = audioURL.trimmingCharacters(in: .whitespacesAndNewlines)
        if audioMode == "ws_pull" {
            if url.isEmpty {
                url = "ws://\(trimmedHost)/ws/audio"
            }
            // 默认 ADPCM 不附加 fmt；仅选择 PCM 时拼 ?fmt=pcm
            if let queryStart = url.firstIndex(of: "?") {
                let base = String(url[..<queryStart])
                let parts = String(url[url.index(after: queryStart)...])
                    .split(separator: "&")
                    .map(String.init)
                    .filter { !$0.hasPrefix("fmt=") }
                var next = parts
                if audioFormat == "pcm" { next.append("fmt=pcm") }
                url = next.isEmpty ? base : base + "?" + next.joined(separator: "&")
            } else if audioFormat == "pcm" {
                url += "?fmt=pcm"
            }
        }
        if audioMode == "http_pull" && url.isEmpty {
            url = "http://\(trimmedHost)/audio"
        }
        let ok = vm.saveServer(id: profile?.id ?? "",
                               name: name,
                               host: trimmedHost,
                               port: tcpPort,
                               password: password,
                               guestOnly: guestOnly,
                               autoReconnect: autoReconnect,
                               note: note,
                               audioMode: audioMode,
                               audioURL: url,
                               rtpPort: rtp)
        if ok {
            dismiss()
        }
    }
}
