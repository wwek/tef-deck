import SwiftUI

// MARK: - 设置弹窗（原生 Settings 风格：外观 / 语言二级页 / 关于）

private enum SettingsRoute: Hashable {
    case language
}

struct SettingsSheet: View {
    @EnvironmentObject var vm: RadioViewModel
    @EnvironmentObject var loc: LocalizationManager
    @EnvironmentObject var appearance: AppearanceManager
    @Environment(\.dismiss) private var dismiss
    @State private var path: [SettingsRoute] = {
        LaunchConfig.value("-ui-settings")?.lowercased() == "lang" ? [.language] : []
    }()

    private var appVersion: String {
        let version = Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? "0.1.0"
        let build = Bundle.main.object(forInfoDictionaryKey: "CFBundleVersion") as? String ?? "1"
        return "\(version) (\(build))"
    }

    var body: some View {
        NavigationStack(path: $path) {
            Form {
                Section {
                    Picker(loc.t("settings_appearance"), selection: Binding(
                        get: { appearance.mode },
                        set: { appearance.setMode($0) }
                    )) {
                        ForEach(AppearanceManager.Mode.allCases) { mode in
                            Text(loc.t(mode.displayKey)).tag(mode)
                        }
                    }
                    .pickerStyle(.segmented)
                    .labelsHidden()
                    .listRowBackground(Theme.surface)
                } header: {
                    Text(loc.t("settings_appearance"))
                        .textCase(nil)
                }

                Section {
                    Toggle(isOn: $vm.autoPlayAudioOnConnect) {
                        Text(loc.t("settings_auto_audio"))
                            .font(.system(size: 15, weight: .regular, design: .rounded))
                            .foregroundStyle(Theme.textPrimary)
                    }
                    .tint(Theme.accent)
                    .listRowBackground(Theme.surface)
                } header: {
                    Text(loc.t("settings_audio"))
                        .textCase(nil)
                } footer: {
                    Text(loc.t("settings_auto_audio_footer"))
                        .font(.system(size: 11, weight: .regular, design: .rounded))
                        .foregroundStyle(Theme.muted)
                }

                Section {
                    NavigationLink(value: SettingsRoute.language) {
                        HStack(spacing: 8) {
                            Text(loc.t("settings_language"))
                                .font(.system(size: 15, weight: .regular, design: .rounded))
                                .foregroundStyle(Theme.textPrimary)
                            Spacer()
                            Text(loc.t(loc.selection.displayKey))
                                .font(.system(size: 14, weight: .regular, design: .rounded))
                                .foregroundStyle(Theme.muted)
                                .lineLimit(1)
                        }
                    }
                    .listRowBackground(Theme.surface)
                }

                Section {
                    aboutRow(loc.t("about_app"), "TEFDeck")
                    aboutRow(loc.t("about_version"), appVersion)
                    aboutRow(loc.t("about_bundle"), Bundle.main.bundleIdentifier ?? "io.tefdeck.app")
                    aboutRow(loc.t("about_network_mode"), loc.t("about_network_only"))
                } header: {
                    Text(loc.t("settings_about"))
                        .textCase(nil)
                }
                .listRowBackground(Theme.surface)
            }
            .scrollContentBackground(.hidden)
            .background(Theme.bg)
            .navigationTitle(loc.t("settings_title"))
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .confirmationAction) {
                    Button(loc.t("action_done")) { dismiss() }
                }
            }
            .navigationDestination(for: SettingsRoute.self) { route in
                switch route {
                case .language:
                    LanguagePickerView()
                        .environmentObject(loc)
                }
            }
        }
        .preferredColorScheme(appearance.preferredScheme)
    }

    private func aboutRow(_ title: String, _ value: String) -> some View {
        LabeledContent {
            Text(value)
                .font(.system(size: 13, weight: .regular, design: .rounded))
                .foregroundStyle(Theme.muted)
                .multilineTextAlignment(.trailing)
                .fixedSize(horizontal: false, vertical: true)
        } label: {
            Text(title)
                .font(.system(size: 15, weight: .regular, design: .rounded))
                .foregroundStyle(Theme.textPrimary)
        }
        .listRowBackground(Theme.surface)
    }
}

// MARK: - 语言二级选择页（原生 List + 勾选，选中自动返回）

private struct LanguagePickerView: View {
    @EnvironmentObject var loc: LocalizationManager
    @Environment(\.dismiss) private var dismiss

    var body: some View {
        Form {
            Section {
                ForEach(AppLanguage.allCases) { language in
                    Button {
                        loc.setLanguage(language)
                        dismiss()
                    } label: {
                        HStack(spacing: 8) {
                            Text(loc.t(language.displayKey))
                                .font(.system(size: 15, weight: loc.selection == language ? .semibold : .regular, design: .rounded))
                                .foregroundStyle(Theme.textPrimary)
                            Spacer()
                            if loc.selection == language {
                                Image(systemName: "checkmark")
                                    .font(.system(size: 13, weight: .bold))
                                    .foregroundStyle(Theme.accent)
                            }
                        }
                        .contentShape(Rectangle())
                    }
                    .buttonStyle(.plain)
                    .listRowBackground(Theme.surface)
                }
            }
        }
        .scrollContentBackground(.hidden)
        .background(Theme.bg)
        .navigationTitle(loc.t("settings_language"))
        .navigationBarTitleDisplayMode(.inline)
    }
}
