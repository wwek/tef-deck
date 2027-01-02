import SwiftUI
import Combine

// MARK: - 支持语言（与 Android values* 六套语言对齐）

enum AppLanguage: String, CaseIterable, Identifiable {
    case system = "system"
    case zhHans = "zh-Hans"
    case zhHant = "zh-Hant"
    case zhHK = "zh-HK"
    case en = "en"
    case ja = "ja"
    case ko = "ko"

    var id: String { rawValue }

    static let supportedCodes = ["zh-Hans", "zh-Hant", "zh-HK", "en", "ja", "ko"]

    var displayKey: String {
        switch self {
        case .system: return "lang_system"
        case .zhHans: return "lang_zh_hans"
        case .zhHant: return "lang_zh_hant"
        case .zhHK: return "lang_zh_hk"
        case .en: return "lang_en"
        case .ja: return "lang_ja"
        case .ko: return "lang_ko"
        }
    }
}

// MARK: - 首页原位主视窗模式

enum HomePanel: String, CaseIterable {
    case iq
    case sweep
    case meter

    var titleKey: String {
        switch self {
        case .iq: return "home_panel_iq"
        case .sweep: return "home_panel_sweep"
        case .meter: return "home_panel_meter"
        }
    }
}

// MARK: - 启动参数（供自动化截图与调试）

enum LaunchConfig {
    static let homePanelDefaultsKey = "ui_home_panel"

    static func value(_ name: String) -> String? {
        let args = ProcessInfo.processInfo.arguments
        if let idx = args.firstIndex(of: name), idx + 1 < args.count {
            let next = args[idx + 1]
            if !next.hasPrefix("-") { return next }
        }
        return nil
    }

    // 底部仅保留两个 Tab：0 = 调谐，1 = 收藏与主机；旧的 spectrum 参数回落到首页
    static var initialTab: Int {
        switch value("-ui-tab")?.lowercased() ?? "" {
        case "servers", "favorites": return 1
        default: return 0
        }
    }

    static var initialHomePanel: HomePanel {
        if let raw = value("-ui-home-panel")?.lowercased(),
           let panel = HomePanel(rawValue: raw) {
            return panel
        }
        if value("-ui-tab")?.lowercased() == "spectrum" {
            return .iq
        }
        switch value("-ui-spectrum")?.lowercased() ?? "" {
        case "iq": return .iq
        case "scan": return .sweep
        default: break
        }
        if let stored = UserDefaults.standard.string(forKey: homePanelDefaultsKey),
           let panel = HomePanel(rawValue: stored) {
            return panel
        }
        return .iq
    }

    static var initialFullscreen: String? {
        switch value("-ui-fullscreen")?.lowercased() ?? "" {
        case "iq": return "iq"
        case "sweep", "scan": return "sweep"
        default: return nil
        }
    }

    private static func flag(_ name: String) -> Bool {
        guard let v = value(name)?.lowercased() else { return false }
        return v != "0" && v != "false"
    }

    static var openSettings: Bool { flag("-ui-settings") }

    // 自动化截图与离线核验：禁用启动自动连接，避免误连真实主机
    static var noAutoConnect: Bool { flag("-ui-no-autoconnect") }

    // 自动化截图：启动后直接展开「频谱详情」弹窗
    static var openIqDetails: Bool { flag("-ui-iq-details") }

    static var autoIq: Bool {
        let v = value("-ui-iq-auto")?.lowercased() ?? ""
        return v == "1" || v == "true" || v == "iq"
    }
}

// MARK: - 语言管理器（跟随系统 / App 内切换实时刷新）

final class LocalizationManager: ObservableObject {
    static let shared = LocalizationManager()

    private let defaultsKey = "ui_language"

    @Published private(set) var selection: AppLanguage
    @Published private(set) var effectiveCode: String

    private var runtimeOverride: String?
    private var bundle: Bundle = .main

    private init() {
        let stored = UserDefaults.standard.string(forKey: defaultsKey) ?? AppLanguage.system.rawValue
        let initialSelection = AppLanguage(rawValue: stored) ?? .system
        selection = initialSelection
        var overrideCode: String?
        if let override = LaunchConfig.value("-ui-lang"),
           AppLanguage.supportedCodes.contains(override) {
            overrideCode = override
        }
        runtimeOverride = overrideCode
        let resolved = Self.resolve(selection: initialSelection, override: overrideCode)
        effectiveCode = resolved
        bundle = Self.bundle(for: resolved)
    }

    func setLanguage(_ language: AppLanguage) {
        selection = language
        runtimeOverride = nil
        UserDefaults.standard.set(language.rawValue, forKey: defaultsKey)
        refresh()
    }

    private func refresh() {
        let resolved = Self.resolve(selection: selection, override: runtimeOverride)
        effectiveCode = resolved
        bundle = Self.bundle(for: resolved)
    }

    static func resolve(selection: AppLanguage, override: String?) -> String {
        if let override, AppLanguage.supportedCodes.contains(override) {
            return override
        }
        if selection != .system {
            return selection.rawValue
        }
        for lang in Locale.preferredLanguages {
            let lower = lang.lowercased()
            if lower.hasPrefix("zh-hant") || lower.hasPrefix("zh-tw") ||
                lower.hasPrefix("zh-hk") || lower.hasPrefix("zh-mo") {
                if lower.contains("hk") || lower.contains("mo") { return "zh-HK" }
                return "zh-Hant"
            }
            if lower.hasPrefix("zh") { return "zh-Hans" }
            if lower.hasPrefix("ja") { return "ja" }
            if lower.hasPrefix("ko") { return "ko" }
            if lower.hasPrefix("en") { return "en" }
        }
        return "en"
    }

    private static func bundle(for code: String) -> Bundle {
        if let path = Bundle.main.path(forResource: code, ofType: "lproj"),
           let localized = Bundle(path: path) {
            return localized
        }
        return .main
    }

    /// 普通文案
    func t(_ key: String) -> String {
        bundle.localizedString(forKey: key, value: nil, table: "Localizable")
    }

    /// 带格式化参数的文案
    func f(_ key: String, _ args: CVarArg...) -> String {
        String(format: t(key), arguments: args)
    }
}

// MARK: - 外观管理器（跟随系统 / 浅色 / 深色）

final class AppearanceManager: ObservableObject {
    static let shared = AppearanceManager()

    enum Mode: String, CaseIterable, Identifiable {
        case system
        case light
        case dark

        var id: String { rawValue }

        var displayKey: String {
            switch self {
            case .system: return "appearance_system"
            case .light: return "appearance_light"
            case .dark: return "appearance_dark"
            }
        }
    }

    private let defaultsKey = "ui_appearance"

    @Published private(set) var mode: Mode
    private var runtimeOverride: Mode?

    private init() {
        let stored = UserDefaults.standard.string(forKey: defaultsKey) ?? Mode.system.rawValue
        mode = Mode(rawValue: stored) ?? .system
        if let override = LaunchConfig.value("-ui-appearance")?.lowercased(),
           let parsed = Mode(rawValue: override) {
            runtimeOverride = parsed
        }
    }

    var activeMode: Mode {
        runtimeOverride ?? mode
    }

    var preferredScheme: ColorScheme? {
        switch activeMode {
        case .light: return .light
        case .dark: return .dark
        case .system: return nil
        }
    }

    func setMode(_ newMode: Mode) {
        mode = newMode
        runtimeOverride = nil
        UserDefaults.standard.set(newMode.rawValue, forKey: defaultsKey)
        objectWillChange.send()
    }
}
