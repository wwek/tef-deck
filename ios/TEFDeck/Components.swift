import SwiftUI

// MARK: - 基础小组件

struct SectionLabel: View {
    let text: String

    init(_ text: String) {
        self.text = text
    }

    var body: some View {
        Text(text)
            .font(.system(size: 10, weight: .semibold, design: .rounded))
            .tracking(0.5)
            .foregroundStyle(Theme.muted)
    }
}

struct InfoPill: View {
    let text: String
    var color: Color = Theme.accent
    var filled: Bool = false

    var body: some View {
        Text(text)
            .font(.system(size: 10, weight: .semibold, design: .monospaced))
            .foregroundStyle(color)
            .lineLimit(1)
            .padding(.horizontal, 6)
            .padding(.vertical, 3)
            .background(
                Capsule(style: .continuous)
                    .fill(color.opacity(filled ? 0.28 : 0.13))
            )
            .overlay(
                Capsule(style: .continuous)
                    .strokeBorder(color.opacity(filled ? 0.75 : 0.34), lineWidth: 0.8)
            )
    }
}

struct StatusLamp: View {
    let text: String
    let on: Bool
    var color: Color = Theme.green
    var loc: LocalizationManager? = nil

    var body: some View {
        HStack(spacing: 3) {
            Circle()
                .fill(on ? color : Theme.muted.opacity(0.35))
                .frame(width: 5, height: 5)
            Text(text)
                .font(.system(size: 9, weight: .bold, design: .monospaced))
                .foregroundStyle(on ? color : Theme.muted.opacity(0.75))
                .lineLimit(1)
        }
        .fixedSize()
    }
}

struct IconCapsuleButton: View {
    let icon: String
    var tint: Color = Theme.textPrimary
    var active: Bool = false
    let action: () -> Void

    var body: some View {
        Button(action: action) {
            Image(systemName: icon)
                .font(.system(size: 14, weight: .semibold))
                .foregroundStyle(active ? Theme.amber : tint)
                .frame(width: 36, height: 36)
                .background(
                    RoundedRectangle(cornerRadius: 11, style: .continuous)
                        .fill(Theme.surface)
                )
                .overlay(
                    RoundedRectangle(cornerRadius: 11, style: .continuous)
                        .strokeBorder(Theme.stroke, lineWidth: 0.8)
                )
        }
        .buttonStyle(.plain)
    }
}

struct ChipButton: View {
    let title: String
    var selected: Bool = false
    var enabled: Bool = true
    var tint: Color = Theme.accent
    let action: () -> Void

    var body: some View {
        Button(action: action) {
            Text(title)
                .font(.system(size: 12, weight: selected ? .semibold : .medium, design: .rounded))
                .foregroundStyle(selected ? tint : Theme.textPrimary)
                .padding(.horizontal, 10)
                .padding(.vertical, 6)
                .background(
                    RoundedRectangle(cornerRadius: 9, style: .continuous)
                        .fill(selected ? tint.opacity(0.18) : Theme.surface2)
                )
                .overlay(
                    RoundedRectangle(cornerRadius: 9, style: .continuous)
                        .strokeBorder(selected ? tint.opacity(0.65) : Theme.stroke, lineWidth: 0.8)
                )
        }
        .buttonStyle(.plain)
        .disabled(!enabled)
        .opacity(enabled ? 1 : 0.4)
    }
}

// MARK: - 紧凑分段控件

struct CompactSegmented: View {
    let items: [String]
    let selected: String
    var tint: Color = Theme.accent
    var enabled: (String) -> Bool = { _ in true }
    let onSelect: (String) -> Void

    var body: some View {
        HStack(spacing: 2) {
            ForEach(items, id: \.self) { item in
                let isSelected = item == selected
                let isEnabled = enabled(item)
                Button {
                    onSelect(item)
                } label: {
                    Text(item)
                        .font(.system(size: 11.5, weight: isSelected ? .bold : .semibold, design: .rounded))
                        .foregroundStyle(isSelected ? tint : Theme.textSecondary)
                        .lineLimit(1)
                        .minimumScaleFactor(0.65)
                        .frame(maxWidth: .infinity)
                        .frame(height: 30)
                        .background(
                            RoundedRectangle(cornerRadius: 7, style: .continuous)
                                .fill(isSelected ? tint.opacity(0.16) : Color.clear)
                        )
                        .overlay(
                            RoundedRectangle(cornerRadius: 7, style: .continuous)
                                .strokeBorder(isSelected ? tint.opacity(0.55) : Color.clear, lineWidth: 0.8)
                        )
                }
                .buttonStyle(.plain)
                .disabled(!isEnabled)
                .opacity(isEnabled ? 1 : 0.35)
            }
        }
        .padding(3)
        .background(
            RoundedRectangle(cornerRadius: 10, style: .continuous)
                .fill(Theme.surface2.opacity(0.72))
        )
        .overlay(
            RoundedRectangle(cornerRadius: 10, style: .continuous)
                .strokeBorder(Theme.stroke, lineWidth: 0.6)
        )
    }
}

// MARK: - S 表（刻度线与标签独立分区，避免文字压线）

struct SignalMeter: View {
    let levelDbf: Double
    let hasLevel: Bool

    private let marks: [(ratio: CGFloat, label: String)] = [
        (0.08, "S1"),
        (0.20, "S3"),
        (0.32, "S5"),
        (0.44, "S7"),
        (0.56, "S9"),
        (0.68, "+20"),
        (0.80, "+40"),
        (0.94, "+60"),
    ]

    var body: some View {
        Canvas { context, size in
            let barTop: CGFloat = 2
            let barHeight: CGFloat = 12
            let segments = 48
            let gap: CGFloat = 1.5
            let segWidth = max(1.5, (size.width - gap * CGFloat(segments - 1)) / CGFloat(segments))
            let normalized = hasLevel ? min(max((levelDbf + 10.0) / 90.0, 0), 1) : 0
            let lit = Int((normalized * Double(segments)).rounded())

            for i in 0..<segments {
                let rect = CGRect(x: CGFloat(i) * (segWidth + gap),
                                  y: barTop, width: segWidth, height: barHeight)
                let color: Color
                if i >= lit {
                    color = Theme.stroke
                } else if i >= Int(Double(segments) * 0.72) {
                    color = Theme.amber
                } else if i >= Int(Double(segments) * 0.52) {
                    color = Theme.green
                } else {
                    color = Theme.accent
                }
                context.fill(Path(roundedRect: rect, cornerRadius: 1.5), with: .color(color))
            }

            let tickTop = barTop + barHeight + 1
            let labelCenterY = barTop + barHeight + 12
            for mark in marks {
                let x = min(max(size.width * mark.ratio, 9), size.width - 9)
                var tick = Path()
                tick.move(to: CGPoint(x: x, y: tickTop))
                tick.addLine(to: CGPoint(x: x, y: tickTop + 3))
                context.stroke(tick, with: .color(Theme.tickStrong), lineWidth: 1)
                context.draw(
                    Text(mark.label)
                        .font(.system(size: 8, weight: .medium, design: .monospaced))
                        .foregroundColor(Theme.muted),
                    at: CGPoint(x: x, y: labelCenterY),
                    anchor: .center
                )
            }
        }
        .frame(height: 30)
    }
}

// MARK: - 同行紧凑 S 表条形指示

struct MiniSignalBar: View {
    let levelDbf: Double
    let hasLevel: Bool

    var body: some View {
        Canvas { context, size in
            let segments = 28
            let gap: CGFloat = 1.2
            let segWidth = max(1.0, (size.width - gap * CGFloat(segments - 1)) / CGFloat(segments))
            let normalized = hasLevel ? min(max((levelDbf + 10.0) / 90.0, 0), 1) : 0
            let lit = Int((normalized * Double(segments)).rounded())
            for i in 0..<segments {
                let rect = CGRect(x: CGFloat(i) * (segWidth + gap), y: 0, width: segWidth, height: size.height)
                let color: Color
                if i >= lit {
                    color = Theme.stroke
                } else if i >= Int(Double(segments) * 0.72) {
                    color = Theme.amber
                } else if i >= Int(Double(segments) * 0.52) {
                    color = Theme.green
                } else {
                    color = Theme.accent
                }
                context.fill(Path(roundedRect: rect, cornerRadius: 1), with: .color(color))
            }
        }
    }
}

// MARK: - 四列遥测格

struct TelemetryCell: View {
    let label: String
    let value: String
    var unit: String = ""
    var color: Color = Theme.textPrimary

    var body: some View {
        VStack(alignment: .leading, spacing: 2) {
            Text(label)
                .font(.system(size: 9, weight: .semibold, design: .monospaced))
                .tracking(0.4)
                .foregroundStyle(Theme.muted)
                .lineLimit(1)
            HStack(alignment: .firstTextBaseline, spacing: 2) {
                Text(value)
                    .font(.system(size: 13, weight: .bold, design: .monospaced))
                    .monospacedDigit()
                    .foregroundStyle(color)
                    .lineLimit(1)
                    .minimumScaleFactor(0.6)
                if !unit.isEmpty {
                    Text(unit)
                        .font(.system(size: 8, weight: .medium, design: .monospaced))
                        .foregroundStyle(Theme.muted)
                        .lineLimit(1)
                }
            }
        }
        .padding(.horizontal, 8)
        .padding(.vertical, 6)
        .frame(maxWidth: .infinity, alignment: .leading)
        .background(
            RoundedRectangle(cornerRadius: 8, style: .continuous)
                .fill(Theme.surface2.opacity(0.72))
        )
        .overlay(
            RoundedRectangle(cornerRadius: 8, style: .continuous)
                .strokeBorder(Theme.stroke, lineWidth: 0.6)
        )
    }
}

// MARK: - 流式布局（保留给通用场景）

struct FlowLayout: Layout {
    var spacing: CGFloat = 8
    var lineSpacing: CGFloat = 8

    func sizeThatFits(proposal: ProposedViewSize, subviews: Subviews, cache: inout ()) -> CGSize {
        let width = proposal.width ?? .infinity
        var x: CGFloat = 0
        var y: CGFloat = 0
        var rowHeight: CGFloat = 0
        var maxWidth: CGFloat = 0

        for subview in subviews {
            let size = subview.sizeThatFits(.unspecified)
            if x > 0 && x + size.width > width {
                x = 0
                y += rowHeight + lineSpacing
                rowHeight = 0
            }
            x += size.width + spacing
            maxWidth = max(maxWidth, x - spacing)
            rowHeight = max(rowHeight, size.height)
        }
        return CGSize(width: proposal.width ?? maxWidth, height: y + rowHeight)
    }

    func placeSubviews(in bounds: CGRect, proposal: ProposedViewSize, subviews: Subviews, cache: inout ()) {
        let width = bounds.width
        var x: CGFloat = 0
        var y: CGFloat = 0
        var rowHeight: CGFloat = 0

        for subview in subviews {
            let size = subview.sizeThatFits(.unspecified)
            if x > 0 && x + size.width > width {
                x = 0
                y += rowHeight + lineSpacing
                rowHeight = 0
            }
            subview.place(at: CGPoint(x: bounds.minX + x, y: bounds.minY + y),
                          proposal: ProposedViewSize(size))
            x += size.width + spacing
            rowHeight = max(rowHeight, size.height)
        }
    }
}

struct ToastView: View {
    let text: String

    var body: some View {
        Text(text)
            .font(.system(size: 12, weight: .semibold, design: .rounded))
            .foregroundStyle(Theme.textPrimary)
            .lineLimit(2)
            .multilineTextAlignment(.center)
            .padding(.horizontal, 14)
            .padding(.vertical, 9)
            .background(
                Capsule(style: .continuous)
                    .fill(.regularMaterial)
            )
            .overlay(
                Capsule(style: .continuous)
                    .strokeBorder(Theme.stroke, lineWidth: 0.8)
            )
            .shadow(color: .black.opacity(0.18), radius: 10, y: 3)
    }
}

struct EmptyHint: View {
    let icon: String
    let title: String
    let subtitle: String

    var body: some View {
        VStack(spacing: 8) {
            Image(systemName: icon)
                .font(.system(size: 26, weight: .light))
                .foregroundStyle(Theme.muted)
            Text(title)
                .font(.system(size: 14, weight: .semibold, design: .rounded))
                .foregroundStyle(Theme.textPrimary)
            Text(subtitle)
                .font(.system(size: 12))
                .foregroundStyle(Theme.muted)
                .multilineTextAlignment(.center)
        }
        .frame(maxWidth: .infinity)
        .padding(.vertical, 24)
        .padding(.horizontal, 16)
    }
}

struct TogglePill: View {
    let title: String
    let isOn: Bool
    var enabled: Bool = true
    let action: () -> Void

    var body: some View {
        Button(action: action) {
            HStack(spacing: 5) {
                Circle()
                    .fill(isOn ? Theme.green : Theme.muted.opacity(0.45))
                    .frame(width: 6, height: 6)
                Text(title)
                    .font(.system(size: 12, weight: isOn ? .semibold : .medium, design: .rounded))
                    .foregroundStyle(isOn ? Theme.textPrimary : Theme.muted)
            }
            .padding(.horizontal, 10)
            .padding(.vertical, 6)
            .background(
                RoundedRectangle(cornerRadius: 9, style: .continuous)
                    .fill(isOn ? Theme.green.opacity(0.14) : Theme.surface2)
            )
            .overlay(
                RoundedRectangle(cornerRadius: 9, style: .continuous)
                    .strokeBorder(isOn ? Theme.green.opacity(0.5) : Theme.stroke, lineWidth: 0.8)
            )
        }
        .buttonStyle(.plain)
        .disabled(!enabled)
        .opacity(enabled ? 1 : 0.4)
    }
}
