import SwiftUI
import UIKit

// MARK: - 语义设计令牌（暗色 / 亮色双主题）

extension UIColor {
    convenience init(hex: UInt32, alpha: CGFloat = 1) {
        self.init(
            red: CGFloat((hex >> 16) & 0xFF) / 255.0,
            green: CGFloat((hex >> 8) & 0xFF) / 255.0,
            blue: CGFloat(hex & 0xFF) / 255.0,
            alpha: alpha
        )
    }
}

enum Theme {
    private static func dynamic(light: UInt32, dark: UInt32) -> Color {
        Color(uiColor: UIColor { trait in
            trait.userInterfaceStyle == .dark ? UIColor(hex: dark) : UIColor(hex: light)
        })
    }

    // 背景与表面
    static let bg = dynamic(light: 0xF3F5F8, dark: 0x0B0E14)
    static let surface = dynamic(light: 0xFFFFFF, dark: 0x131924)
    static let surface2 = dynamic(light: 0xE9EEF5, dark: 0x1A2232)
    static let surface3 = dynamic(light: 0xF7F9FC, dark: 0x0E141F)

    // 描边
    static let stroke = Color(uiColor: UIColor { trait in
        trait.userInterfaceStyle == .dark
            ? UIColor(white: 1.0, alpha: 0.10)
            : UIColor(white: 0.0, alpha: 0.08)
    })
    static let strokeStrong = Color(uiColor: UIColor { trait in
        trait.userInterfaceStyle == .dark
            ? UIColor(white: 1.0, alpha: 0.20)
            : UIColor(white: 0.0, alpha: 0.16)
    })

    // 文字
    static let textPrimary = dynamic(light: 0x0F172A, dark: 0xE8EEF7)
    static let textSecondary = dynamic(light: 0x334155, dark: 0xB6C2D4)
    static let muted = dynamic(light: 0x5B6B80, dark: 0x8B9AB0)

    // 强调与状态色（亮色采用高对比深色，避免白底荧光浅字）
    static let accent = dynamic(light: 0x0A6FC2, dark: 0x3CC8FF)
    static let onAccent = dynamic(light: 0xFFFFFF, dark: 0x07121B)
    static let green = dynamic(light: 0x047857, dark: 0x34D399)
    static let amber = dynamic(light: 0xB45309, dark: 0xFBBF24)
    static let red = dynamic(light: 0xDC2626, dark: 0xF87171)
    static let purple = dynamic(light: 0x6D28D9, dark: 0xA78BFA)

    // 刻度与图表
    static let tick = Color(uiColor: UIColor { trait in
        trait.userInterfaceStyle == .dark
            ? UIColor(white: 1.0, alpha: 0.16)
            : UIColor(white: 0.0, alpha: 0.16)
    })
    static let tickStrong = Color(uiColor: UIColor { trait in
        trait.userInterfaceStyle == .dark
            ? UIColor(white: 1.0, alpha: 0.42)
            : UIColor(white: 0.0, alpha: 0.42)
    })
    static let spectrumGrid = Color(uiColor: UIColor { trait in
        trait.userInterfaceStyle == .dark
            ? UIColor(white: 1.0, alpha: 0.08)
            : UIColor(white: 0.0, alpha: 0.07)
    })

    // 瀑布图双套色带（t 为 SNR 归一化强度 0...1；低端严格压暗/压浅，真实载波才点亮）
    static func waterfallStops(dark: Bool) -> [(Float, Float, Float, Float)] {
        if dark {
            return [
                (0.00, 3, 6, 14),
                (0.18, 3, 7, 16),
                (0.26, 5, 14, 36),
                (0.38, 9, 58, 128),
                (0.50, 11, 140, 184),
                (0.65, 36, 196, 134),
                (0.80, 198, 224, 62),
                (0.93, 252, 158, 28),
                (1.00, 255, 240, 190),
            ]
        }
        return [
            (0.00, 247, 250, 253),
            (0.22, 247, 250, 253),
            (0.30, 210, 228, 245),
            (0.42, 132, 186, 230),
            (0.56, 38, 140, 212),
            (0.70, 24, 176, 148),
            (0.84, 150, 190, 34),
            (0.94, 235, 150, 25),
            (1.00, 210, 45, 40),
        ]
    }
}

struct CardModifier: ViewModifier {
    var padding: CGFloat = 12
    var radius: CGFloat = 14

    func body(content: Content) -> some View {
        content
            .padding(padding)
            .background(
                RoundedRectangle(cornerRadius: radius, style: .continuous)
                    .fill(Theme.surface)
            )
            .overlay(
                RoundedRectangle(cornerRadius: radius, style: .continuous)
                    .strokeBorder(Theme.stroke, lineWidth: 0.8)
            )
    }
}

extension View {
    func card(padding: CGFloat = 12, radius: CGFloat = 14) -> some View {
        modifier(CardModifier(padding: padding, radius: radius))
    }
}
