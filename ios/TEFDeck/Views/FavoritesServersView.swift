import SwiftUI

struct FavoritesServersView: View {
    @EnvironmentObject var vm: RadioViewModel
    @Binding var selectedTab: Int
    @State private var segment = 0
    @State private var searchText = ""
    @State private var editingServer: ServerProfile?
    @State private var showNewServer = false

    var body: some View {
        NavigationStack {
            VStack(spacing: 0) {
                Picker("页面", selection: $segment) {
                    Text("主机").tag(0)
                    Text("收藏夹").tag(1)
                }
                .pickerStyle(.segmented)
                .padding(.horizontal, 16)
                .padding(.top, 8)
                .padding(.bottom, 6)

                if segment == 0 {
                    serversList
                } else {
                    favoritesList
                }
            }
            .background(Theme.bg.ignoresSafeArea())
            .navigationTitle("收藏与主机")
            .navigationBarTitleDisplayMode(.inline)
            .toolbarBackground(Theme.bg, for: .navigationBar)
            .toolbar {
                ToolbarItem(placement: .primaryAction) {
                    if segment == 0 {
                        Button {
                            showNewServer = true
                        } label: {
                            Image(systemName: "plus")
                        }
                    } else {
                        Button {
                            vm.addCurrentFavorite()
                        } label: {
                            Image(systemName: "plus")
                        }
                    }
                }
            }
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
                    .swipeActions(edge: .trailing, allowsFullSwipe: false) {
                        Button(role: .destructive) {
                            vm.removeServer(id: profile.id)
                        } label: {
                            Label("删除", systemImage: "trash")
                        }
                        Button {
                            editingServer = profile
                        } label: {
                            Label("编辑", systemImage: "pencil")
                        }
                        .tint(Theme.accent)
                    }
                }
            } header: {
                Text("点按主机即刻连接 · 左滑编辑或删除")
            } footer: {
                Text("默认预置本地 10.8.8.56 模板；XDR 控制走 TCP（默认 7373），音频支持 HTTP Pull（/audio）或 RTP Push。")
            }
        }
        .listStyle(.insetGrouped)
        .scrollContentBackground(.hidden)
        .background(Theme.bg)
    }

    private func serverRow(_ profile: ServerProfile) -> some View {
        VStack(alignment: .leading, spacing: 6) {
            HStack(spacing: 8) {
                Text(profile.name.isEmpty ? "\(profile.host):\(profile.port)" : profile.name)
                    .font(.system(size: 15, weight: .semibold, design: .rounded))
                    .foregroundStyle(Color.primary)
                    .lineLimit(1)
                if vm.snap.activeProfileId == profile.id {
                    InfoPill(text: vm.snap.isReady ? "已连接" : "当前",
                             color: vm.snap.isReady ? Theme.green : Theme.amber)
                }
                if profile.guestOnly {
                    InfoPill(text: "访客", color: Theme.muted)
                }
                Spacer(minLength: 0)
                Image(systemName: "chevron.right")
                    .font(.system(size: 11, weight: .semibold))
                    .foregroundStyle(Theme.muted)
            }
            Text("\(profile.host):\(profile.port)")
                .font(.system(size: 13, weight: .medium, design: .monospaced))
                .foregroundStyle(Theme.muted)
            HStack(spacing: 6) {
                InfoPill(text: audioLabel(profile.audioMode),
                         color: profile.audioMode == "none" ? Theme.muted : Theme.accent)
                if profile.audioMode == "http_pull", !profile.audioStreamURL.isEmpty {
                    Text(profile.audioStreamURL)
                        .font(.system(size: 10, weight: .medium, design: .monospaced))
                        .foregroundStyle(Theme.muted)
                        .lineLimit(1)
                } else if profile.audioMode == "rtp_push" {
                    Text("UDP \(profile.rtpPort)")
                        .font(.system(size: 10, weight: .medium, design: .monospaced))
                        .foregroundStyle(Theme.muted)
                }
            }
            if !profile.note.isEmpty {
                Text(profile.note)
                    .font(.system(size: 11, design: .rounded))
                    .foregroundStyle(Theme.muted)
                    .lineLimit(1)
            }
        }
        .padding(.vertical, 4)
    }

    private func audioLabel(_ mode: String) -> String {
        switch mode {
        case "http_pull": return "HTTP Pull"
        case "rtp_push": return "RTP Push"
        default: return "无音频"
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
                          title: searchText.isEmpty ? "还没有收藏电台" : "没有匹配的收藏",
                          subtitle: searchText.isEmpty
                              ? "在调谐页点按星标，或点右上角 + 收藏当前频率"
                              : "换个关键词试试")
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
                    .swipeActions(edge: .trailing, allowsFullSwipe: true) {
                        Button(role: .destructive) {
                            vm.removeFavorite(id: fav.id)
                        } label: {
                            Label("删除", systemImage: "trash")
                        }
                    }
                }
            }
        }
        .listStyle(.insetGrouped)
        .scrollContentBackground(.hidden)
        .background(Theme.bg)
        .searchable(text: $searchText, placement: .navigationBarDrawer(displayMode: .always),
                    prompt: "搜索名称 / 频率 / 模式")
    }

    private func favoriteRow(_ fav: FavoriteItem) -> some View {
        HStack(spacing: 12) {
            VStack(alignment: .leading, spacing: 3) {
                Text(fav.name.isEmpty ? "未命名收藏" : fav.name)
                    .font(.system(size: 15, weight: .semibold, design: .rounded))
                    .foregroundStyle(Color.primary)
                    .lineLimit(1)
                Text(favoriteSubtitle(fav))
                    .font(.system(size: 11, weight: .medium, design: .monospaced))
                    .foregroundStyle(Theme.muted)
                    .lineLimit(1)
            }
            Spacer(minLength: 0)
            Image(systemName: "play.circle.fill")
                .font(.system(size: 22))
                .foregroundStyle(Theme.accent)
        }
        .padding(.vertical, 4)
    }

    private func favoriteSubtitle(_ fav: FavoriteItem) -> String {
        let freq: String
        if fav.freqKhz >= 64000 {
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
    @Environment(\.dismiss) private var dismiss
    let profile: ServerProfile?

    @State private var name = ""
    @State private var host = ""
    @State private var port = "7373"
    @State private var password = ""
    @State private var guestOnly = false
    @State private var autoReconnect = true
    @State private var note = ""
    @State private var audioMode = "http_pull"
    @State private var audioURL = ""
    @State private var rtpPort = "5004"
    @State private var showDeleteConfirm = false
    @State private var loaded = false

    private let audioModes: [(String, String)] = [
        ("none", "无音频"),
        ("http_pull", "HTTP Pull（/audio）"),
        ("rtp_push", "RTP Push（UDP）"),
    ]

    var body: some View {
        NavigationStack {
            Form {
                Section("基本信息") {
                    HStack {
                        Text("名称")
                        Spacer()
                        TextField("ESP32 本地", text: $name)
                            .multilineTextAlignment(.trailing)
                    }
                    HStack {
                        Text("Host / IP")
                        Spacer()
                        TextField("10.8.8.56", text: $host)
                            .textInputAutocapitalization(.never)
                            .autocorrectionDisabled()
                            .multilineTextAlignment(.trailing)
                            .keyboardType(.URL)
                    }
                    HStack {
                        Text("XDR TCP 端口")
                        Spacer()
                        TextField("7373", text: $port)
                            .keyboardType(.numberPad)
                            .multilineTextAlignment(.trailing)
                            .monospacedDigit()
                            .frame(width: 90)
                    }
                    HStack {
                        Text("认证密码（可选）")
                        Spacer()
                        SecureField("留空表示无密码", text: $password)
                            .textInputAutocapitalization(.never)
                            .autocorrectionDisabled()
                            .multilineTextAlignment(.trailing)
                    }
                }

                Section("会话选项") {
                    Toggle("仅访客只读", isOn: $guestOnly)
                    Toggle("断线自动重连", isOn: $autoReconnect)
                    TextField("备注", text: $note)
                }

                Section("网络音频") {
                    Picker("音频模式", selection: $audioMode) {
                        ForEach(audioModes, id: \.0) { item in
                            Text(item.1).tag(item.0)
                        }
                    }
                    if audioMode == "http_pull" {
                        HStack {
                            Text("音频 URL")
                            Spacer()
                            TextField("http://10.8.8.56/audio", text: $audioURL)
                                .textInputAutocapitalization(.never)
                                .autocorrectionDisabled()
                                .keyboardType(.URL)
                                .multilineTextAlignment(.trailing)
                        }
                    }
                    if audioMode == "rtp_push" {
                        HStack {
                            Text("RTP UDP 端口")
                            Spacer()
                            TextField("5004", text: $rtpPort)
                                .keyboardType(.numberPad)
                                .multilineTextAlignment(.trailing)
                                .monospacedDigit()
                                .frame(width: 90)
                        }
                    }
                    Text(audioHint)
                        .font(.system(size: 12))
                        .foregroundStyle(Theme.muted)
                }

                if profile != nil {
                    Section {
                        Button(role: .destructive) {
                            showDeleteConfirm = true
                        } label: {
                            Label("删除该主机", systemImage: "trash")
                        }
                    }
                }
            }
            .navigationTitle(profile == nil ? "新增主机" : "编辑主机")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) {
                    Button("取消") { dismiss() }
                }
                ToolbarItem(placement: .confirmationAction) {
                    Button("保存") { save() }
                }
            }
            .onAppear {
                guard !loaded else { return }
                loaded = true
                load()
            }
            .confirmationDialog("删除该主机？", isPresented: $showDeleteConfirm, titleVisibility: .visible) {
                Button("删除", role: .destructive) {
                    if let p = profile {
                        vm.removeServer(id: p.id)
                    }
                    dismiss()
                }
                Button("取消", role: .cancel) {}
            }
        }
    }

    private var audioHint: String {
        switch audioMode {
        case "http_pull":
            return "HTTP Pull 地址留空时默认使用 http://<host>/audio（48 kHz 立体声 PCM16 WAV 流）。"
        case "rtp_push":
            return "由主机向本机 UDP 端口推送 48 kHz L16 RTP 音频。"
        default:
            return "仅控制调谐与频谱，不播放网络音频。"
        }
    }

    private func load() {
        guard let p = profile else {
            audioMode = "http_pull"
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
        rtpPort = String(p.rtpPort)
    }

    private func save() {
        let tcpPort = Int(port) ?? 0
        guard tcpPort >= 1 && tcpPort <= 65535 else {
            vm.showToast("TCP 端口范围 1..65535")
            return
        }
        let rtp = Int(rtpPort) ?? 5004
        guard rtp >= 1 && rtp <= 65535 else {
            vm.showToast("RTP 端口范围 1..65535")
            return
        }
        let trimmedHost = host.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmedHost.isEmpty else {
            vm.showToast("Host/IP 不能为空")
            return
        }
        var url = audioURL.trimmingCharacters(in: .whitespacesAndNewlines)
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
