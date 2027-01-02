import SwiftUI

// MARK: - 设置弹窗（外观 / 语言 / 关于）

struct SettingsSheet: View {
    @EnvironmentObject var loc: LocalizationManager
    @EnvironmentObject var appearance: AppearanceManager
    @Environment(\.dismiss) private var dismiss

    private var appVersion: String {
        let version = Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? "0.1.0"
        let build = Bundle.main.object(forInfoDictionaryKey: "CFBundleVersion") as? String ?? "1"
        return "\(version) (\(build))"
    }

    var body: some View {
        NavigationStack {
            Form {
                Section(loc.t("settings_appearance")) {
                    Picker(loc.t("settings_appearance"), selection: Binding(
                        get: { appearance.mode },
                        set: { appearance.setMode($0) }
                    )) {
                        ForEach(AppearanceManager.Mode.allCases) { mode in
                            Text(loc.t(mode.displayKey)).tag(mode)
                        }
                    }
                    .pickerStyle(.segmented)
                    .listRowBackground(Color.clear)
                }

                Section(loc.t("settings_language")) {
                    ForEach(AppLanguage.allCases) { language in
                        Button {
                            loc.setLanguage(language)
                        } label: {
                            HStack(spacing: 8) {
                                Text(loc.t(language.displayKey))
                                    .font(.system(size: 14, weight: loc.selection == language ? .semibold : .regular, design: .rounded))
                                    .foregroundStyle(Theme.textPrimary)
                                Spacer()
                                if loc.selection == language {
                                    Image(systemName: "checkmark")
                                        .font(.system(size: 12, weight: .bold))
                                        .foregroundStyle(Theme.accent)
                                }
                            }
                            .contentShape(Rectangle())
                        }
                        .buttonStyle(.plain)
                        .listRowBackground(Theme.surface)
                    }
                }

                Section(loc.t("settings_about")) {
                    infoRow(loc.t("about_version"), appVersion)
                    infoRow(loc.t("about_bundle"), Bundle.main.bundleIdentifier ?? "io.tefdeck.app")
                    infoRow(loc.t("about_network_mode"), loc.t("about_network_only"))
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
        }
        .preferredColorScheme(appearance.preferredScheme)
    }

    private func infoRow(_ title: String, _ value: String) -> some View {
        HStack(spacing: 10) {
            Text(title)
                .font(.system(size: 13, weight: .medium, design: .rounded))
                .foregroundStyle(Theme.textSecondary)
            Spacer(minLength: 6)
            Text(value)
                .font(.system(size: 12, weight: .semibold, design: .monospaced))
                .foregroundStyle(Theme.textPrimary)
                .multilineTextAlignment(.trailing)
                .lineLimit(2)
                .minimumScaleFactor(0.75)
        }
    }
}
