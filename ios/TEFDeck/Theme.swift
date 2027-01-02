import SwiftUI
import UIKit

enum Theme {
    static let bg = Color(uiColor: UIColor { trait in
        trait.userInterfaceStyle == .dark
            ? UIColor(red: 0.027, green: 0.043, blue: 0.063, alpha: 1)
            : UIColor(red: 0.945, green: 0.957, blue: 0.972, alpha: 1)
    })

    static let surface = Color(uiColor: UIColor { trait in
        trait.userInterfaceStyle == .dark
            ? UIColor(red: 0.055, green: 0.082, blue: 0.122, alpha: 1)
            : UIColor(red: 1.0, green: 1.0, blue: 1.0, alpha: 1)
    })

    static let surface2 = Color(uiColor: UIColor { trait in
        trait.userInterfaceStyle == .dark
            ? UIColor(red: 0.082, green: 0.122, blue: 0.176, alpha: 1)
            : UIColor(red: 0.925, green: 0.941, blue: 0.961, alpha: 1)
    })

    static let surface3 = Color(uiColor: UIColor { trait in
        trait.userInterfaceStyle == .dark
            ? UIColor(red: 0.035, green: 0.055, blue: 0.082, alpha: 1)
            : UIColor(red: 0.90, green: 0.92, blue: 0.945, alpha: 1)
    })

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

    static let accent = Color(red: 0.22, green: 0.74, blue: 0.97)
    static let green = Color(red: 0.20, green: 0.83, blue: 0.60)
    static let amber = Color(red: 0.98, green: 0.75, blue: 0.14)
    static let red = Color(red: 0.97, green: 0.44, blue: 0.44)
    static let purple = Color(red: 0.65, green: 0.55, blue: 0.98)
    static let muted = Color(uiColor: UIColor { trait in
        trait.userInterfaceStyle == .dark
            ? UIColor(red: 0.56, green: 0.63, blue: 0.72, alpha: 1)
            : UIColor(red: 0.36, green: 0.42, blue: 0.50, alpha: 1)
    })
}

struct CardModifier: ViewModifier {
    var padding: CGFloat = 14

    func body(content: Content) -> some View {
        content
            .padding(padding)
            .background(
                RoundedRectangle(cornerRadius: 16, style: .continuous)
                    .fill(Theme.surface)
            )
            .overlay(
                RoundedRectangle(cornerRadius: 16, style: .continuous)
                    .stroke(Theme.stroke, lineWidth: 1)
            )
    }
}

extension View {
    func card(padding: CGFloat = 14) -> some View {
        modifier(CardModifier(padding: padding))
    }
}
