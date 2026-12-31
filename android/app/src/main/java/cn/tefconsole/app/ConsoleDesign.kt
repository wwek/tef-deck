package cn.tefconsole.app

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.RowScope
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.defaultMinSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextFieldDefaults
import androidx.compose.material3.SliderColors
import androidx.compose.material3.SliderDefaults
import androidx.compose.material3.Text
import androidx.compose.material3.TextFieldColors
import androidx.compose.material3.darkColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.TextUnit
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import java.util.Locale
import kotlin.math.roundToInt

// Shared Precision Instrument palette aligned with TEF Console Design System v1.0.
object ConsoleColors {
    val Bg = Color(0xFF0A0E14)
    val Surface = Color(0xFF121820)
    val SurfaceHigh = Color(0xFF1A222D)
    val Inset = Color(0xFF0B1016)
    val Outline = Color(0xFF25303E)
    val TextPrimary = Color(0xFFF2F5F9)
    val TextSecondary = Color(0xFF8A99AC)
    val TextMuted = Color(0xFF546273)
    val Accent = Color(0xFF38BDF8)
    val AccentInk = Color(0xFF05141D)
    val AccentSoft = Color(0x2838BDF8)
    val Success = Color(0xFF34D399)
    val Warning = Color(0xFFF59E0B)
    val WarningSoft = Color(0x24F59E0B)
    val Danger = Color(0xFFF87171)
    val DangerSoft = Color(0x24F87171)
    val SegMuted = Color(0xFF1C2632)
}

@Composable
fun ConsoleTheme(content: @Composable () -> Unit) {
    MaterialTheme(
        colorScheme = darkColorScheme(
            primary = ConsoleColors.Accent,
            onPrimary = ConsoleColors.AccentInk,
            primaryContainer = ConsoleColors.AccentSoft,
            onPrimaryContainer = ConsoleColors.Accent,
            secondary = ConsoleColors.Accent,
            onSecondary = ConsoleColors.AccentInk,
            secondaryContainer = ConsoleColors.SurfaceHigh,
            onSecondaryContainer = ConsoleColors.TextPrimary,
            background = ConsoleColors.Bg,
            onBackground = ConsoleColors.TextPrimary,
            surface = ConsoleColors.Surface,
            onSurface = ConsoleColors.TextPrimary,
            surfaceVariant = ConsoleColors.SurfaceHigh,
            onSurfaceVariant = ConsoleColors.TextSecondary,
            outline = ConsoleColors.Outline,
            outlineVariant = ConsoleColors.Outline,
            error = ConsoleColors.Danger,
            onError = ConsoleColors.AccentInk,
        ),
        content = content,
    )
}

@Composable
fun consoleSliderColors(): SliderColors = SliderDefaults.colors(
    thumbColor = ConsoleColors.Accent,
    activeTrackColor = ConsoleColors.Accent,
    inactiveTrackColor = ConsoleColors.SurfaceHigh,
    activeTickColor = ConsoleColors.Accent,
    inactiveTickColor = ConsoleColors.Outline,
    disabledThumbColor = ConsoleColors.TextMuted,
    disabledActiveTrackColor = ConsoleColors.Outline,
    disabledInactiveTrackColor = ConsoleColors.Inset,
)

@Composable
fun consoleTextFieldColors(): TextFieldColors = OutlinedTextFieldDefaults.colors(
    focusedTextColor = ConsoleColors.TextPrimary,
    unfocusedTextColor = ConsoleColors.TextPrimary,
    disabledTextColor = ConsoleColors.TextMuted,
    focusedContainerColor = ConsoleColors.Inset,
    unfocusedContainerColor = ConsoleColors.Inset,
    disabledContainerColor = ConsoleColors.Inset,
    focusedBorderColor = ConsoleColors.Accent,
    unfocusedBorderColor = ConsoleColors.Outline,
    disabledBorderColor = ConsoleColors.Outline.copy(alpha = 0.5f),
    focusedLabelColor = ConsoleColors.Accent,
    unfocusedLabelColor = ConsoleColors.TextSecondary,
    cursorColor = ConsoleColors.Accent,
)

@Composable
fun ConsoleCard(
    modifier: Modifier = Modifier,
    content: @Composable ColumnScope.() -> Unit,
) {
    Column(
        modifier = modifier
            .fillMaxWidth()
            .clip(RoundedCornerShape(18.dp))
            .background(ConsoleColors.Surface)
            .border(1.dp, ConsoleColors.Outline, RoundedCornerShape(18.dp))
            .padding(horizontal = 16.dp, vertical = 14.dp),
        content = content,
    )
}

@Composable
fun CardTitle(
    text: String,
    trailing: (@Composable RowScope.() -> Unit)? = null,
) {
    Row(
        modifier = Modifier.fillMaxWidth(),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.SpaceBetween,
    ) {
        Text(
            text,
            color = ConsoleColors.TextSecondary,
            fontSize = 12.sp,
            fontWeight = FontWeight.SemiBold,
            letterSpacing = 0.6.sp,
        )
        if (trailing != null) {
            Row(verticalAlignment = Alignment.CenterVertically, content = trailing)
        }
    }
}

@Composable
fun AccentButton(
    text: String,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    enabled: Boolean = true,
    height: Dp = 46.dp,
) {
    Box(
        modifier = modifier
            .height(height)
            .clip(RoundedCornerShape(12.dp))
            .background(if (enabled) ConsoleColors.Accent else ConsoleColors.SurfaceHigh)
            .clickable(enabled = enabled, onClick = onClick)
            .padding(horizontal = 16.dp),
        contentAlignment = Alignment.Center,
    ) {
        Text(
            text,
            color = if (enabled) ConsoleColors.AccentInk else ConsoleColors.TextMuted,
            fontSize = 14.sp,
            fontWeight = FontWeight.SemiBold,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis,
        )
    }
}

@Composable
fun SecondaryButton(
    text: String,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    enabled: Boolean = true,
    height: Dp = 42.dp,
    selected: Boolean = false,
) {
    Box(
        modifier = modifier
            .height(height)
            .clip(RoundedCornerShape(12.dp))
            .background(if (selected) ConsoleColors.AccentSoft else ConsoleColors.SurfaceHigh)
            .border(
                1.dp,
                if (selected) ConsoleColors.Accent.copy(alpha = 0.65f) else ConsoleColors.Outline,
                RoundedCornerShape(12.dp),
            )
            .clickable(enabled = enabled, onClick = onClick)
            .padding(horizontal = 13.dp),
        contentAlignment = Alignment.Center,
    ) {
        Text(
            text,
            color = when {
                !enabled -> ConsoleColors.TextMuted
                selected -> ConsoleColors.Accent
                else -> ConsoleColors.TextPrimary
            },
            fontSize = 13.sp,
            fontWeight = FontWeight.Medium,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis,
        )
    }
}

@Composable
fun Chip(
    label: String,
    selected: Boolean,
    onClick: () -> Unit,
    enabled: Boolean = true,
) {
    Box(
        modifier = Modifier
            .defaultMinSize(minHeight = 36.dp)
            .clip(RoundedCornerShape(10.dp))
            .background(if (selected) ConsoleColors.AccentSoft else ConsoleColors.SurfaceHigh)
            .border(
                1.dp,
                if (selected) ConsoleColors.Accent.copy(alpha = 0.65f) else ConsoleColors.Outline,
                RoundedCornerShape(10.dp),
            )
            .clickable(enabled = enabled, onClick = onClick)
            .padding(horizontal = 12.dp, vertical = 7.dp),
        contentAlignment = Alignment.Center,
    ) {
        Text(
            label,
            color = when {
                !enabled -> ConsoleColors.TextMuted
                selected -> ConsoleColors.Accent
                else -> ConsoleColors.TextPrimary
            },
            fontSize = 13.sp,
            fontWeight = if (selected) FontWeight.SemiBold else FontWeight.Normal,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis,
        )
    }
}

@Composable
fun SegmentedToggle(
    options: List<String>,
    selectedIndex: Int,
    onSelect: (Int) -> Unit,
    modifier: Modifier = Modifier,
) {
    Row(
        modifier = modifier
            .fillMaxWidth()
            .clip(RoundedCornerShape(12.dp))
            .background(ConsoleColors.Inset)
            .border(1.dp, ConsoleColors.Outline, RoundedCornerShape(12.dp))
            .padding(3.dp),
        horizontalArrangement = Arrangement.spacedBy(4.dp),
    ) {
        options.forEachIndexed { idx, label ->
            val selected = idx == selectedIndex
            Box(
                modifier = Modifier
                    .weight(1f)
                    .height(36.dp)
                    .clip(RoundedCornerShape(9.dp))
                    .background(if (selected) ConsoleColors.AccentSoft else Color.Transparent)
                    .border(
                        width = if (selected) 1.dp else 0.dp,
                        color = if (selected) ConsoleColors.Accent.copy(alpha = 0.6f) else Color.Transparent,
                        shape = RoundedCornerShape(9.dp),
                    )
                    .clickable { onSelect(idx) },
                contentAlignment = Alignment.Center,
            ) {
                Text(
                    label,
                    color = if (selected) ConsoleColors.Accent else ConsoleColors.TextSecondary,
                    fontSize = 13.sp,
                    fontWeight = if (selected) FontWeight.SemiBold else FontWeight.Medium,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                )
            }
        }
    }
}

@Composable
fun RoundIconButton(
    label: String,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    enabled: Boolean = true,
    fontSize: TextUnit = 19.sp,
    size: Dp = 48.dp,
) {
    Box(
        modifier = modifier
            .size(size)
            .clip(RoundedCornerShape(14.dp))
            .background(ConsoleColors.SurfaceHigh)
            .border(1.dp, ConsoleColors.Outline, RoundedCornerShape(14.dp))
            .clickable(enabled = enabled, onClick = onClick),
        contentAlignment = Alignment.Center,
    ) {
        Text(
            label,
            color = if (enabled) ConsoleColors.TextPrimary else ConsoleColors.TextMuted,
            fontSize = fontSize,
            fontWeight = FontWeight.Medium,
        )
    }
}

@Composable
fun SubtleButton(
    text: String,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    enabled: Boolean = true,
    color: Color = ConsoleColors.Accent,
) {
    Box(
        modifier = modifier
            .defaultMinSize(minHeight = 36.dp)
            .clip(RoundedCornerShape(8.dp))
            .clickable(enabled = enabled, onClick = onClick)
            .padding(horizontal = 8.dp, vertical = 6.dp),
        contentAlignment = Alignment.Center,
    ) {
        Text(
            text,
            color = if (enabled) color else ConsoleColors.TextMuted,
            fontSize = 13.sp,
            fontWeight = FontWeight.Medium,
        )
    }
}

@Composable
fun FeedbackBanner(
    text: String,
    isError: Boolean,
    onDismiss: (() -> Unit)? = null,
    actionLabel: String? = null,
    onAction: (() -> Unit)? = null,
    modifier: Modifier = Modifier,
) {
    val bg = if (isError) ConsoleColors.DangerSoft else ConsoleColors.WarningSoft
    val border = if (isError) ConsoleColors.Danger else ConsoleColors.Warning
    val ink = if (isError) ConsoleColors.Danger else ConsoleColors.Warning
    Row(
        modifier = modifier
            .fillMaxWidth()
            .clip(RoundedCornerShape(12.dp))
            .background(bg)
            .border(1.dp, border.copy(alpha = 0.7f), RoundedCornerShape(12.dp))
            .padding(horizontal = 12.dp, vertical = 8.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        StatusDot(ink, 7.dp)
        Spacer(Modifier.width(8.dp))
        Text(
            text,
            color = ConsoleColors.TextPrimary,
            fontSize = 12.sp,
            lineHeight = 16.sp,
            modifier = Modifier.weight(1f),
        )
        if (actionLabel != null && onAction != null) {
            Spacer(Modifier.width(6.dp))
            SubtleButton(text = actionLabel, onClick = onAction, color = ink)
        }
        if (onDismiss != null) {
            Spacer(Modifier.width(4.dp))
            SubtleButton(text = "✕", onClick = onDismiss, color = ConsoleColors.TextSecondary)
        }
    }
}

@OptIn(ExperimentalLayoutApi::class)
@Composable
fun ChipFlow(content: @Composable () -> Unit) {
    FlowRow(
        modifier = Modifier.fillMaxWidth(),
        horizontalArrangement = Arrangement.spacedBy(8.dp),
        verticalArrangement = Arrangement.spacedBy(8.dp),
    ) {
        content()
    }
}

@Composable
fun DividerLine() {
    Box(
        Modifier
            .fillMaxWidth()
            .padding(vertical = 10.dp)
            .height(1.dp)
            .background(ConsoleColors.Outline.copy(alpha = 0.7f)),
    )
}

@Composable
fun StatusDot(color: Color, size: Dp = 7.dp) {
    Box(
        Modifier
            .size(size)
            .clip(CircleShape)
            .background(color),
    )
}

/**
 * Pure dBf normalization helper for TEF6686 S-Meter (-10..80 dBf dynamic range).
 * Fixes the legacy dBm offset bug where 0 dBf noise pegged the bar at 100%.
 */
fun normalizeDbfLevel(levelDbf: Double): Float {
    if (!levelDbf.isFinite()) return 0f
    return ((levelDbf + 10.0) / 90.0).coerceIn(0.0, 1.0).toFloat()
}

/**
 * Smart MHz/kHz frequency parser.
 * LW/MW always parse as kHz (including decimal kHz like 531.5).
 * FM/OIRT/AIR or other bands with decimals interpret as MHz; integer values as kHz.
 * In extended mode, rejects dead zones (1..4 kHz, 32.767..45.999 MHz, >327.1 MHz).
 * In standard XDR mode, clamps to the rated broadcast band bounds.
 */
fun parseFrequencyInputToHz(raw: String, bandName: String, extended: Boolean = true): Int? {
    val clean = raw.trim()
    val value = clean.toDoubleOrNull() ?: return null
    if (!value.isFinite() || value <= 0.0) return null
    val upperBand = bandName.uppercase(Locale.US)
    val isKhzBand = upperBand == "LW" || upperBand == "MW"
    val isMhzBand = upperBand == "FM" || upperBand == "OIRT" || upperBand == "AIR"
    val hzDouble = if (isKhzBand) {
        value * 1_000.0
    } else if (clean.contains('.') || (isMhzBand && value < 500.0)) {
        value * 1_000_000.0
    } else {
        value * 1_000.0
    }
    if (!hzDouble.isFinite() || hzDouble <= 0.0 || hzDouble > Int.MAX_VALUE.toDouble()) return null
    val hz = hzDouble.roundToInt()
    if (extended) {
        if (hz < 5_000 || (hz in 32_766_001..45_999_999) || hz > 327_100_000) {
            return null
        }
        return hz
    }
    return when (upperBand) {
        "LW" -> hz.coerceIn(144_000, 519_000)
        "MW" -> hz.coerceIn(520_000, 1_710_000)
        "SW" -> hz.coerceIn(1_711_000, 27_000_000)
        "OIRT" -> hz.coerceIn(65_000_000, 74_000_000)
        "AIR" -> hz.coerceIn(108_000_000, 137_000_000)
        else -> hz.coerceIn(64_000_000, 108_000_000)
    }
}

fun isExtendedFrequencyHz(freqHz: Int): Boolean {
    return freqHz in 1..143_999 ||
        freqHz in 27_000_001..32_766_000 ||
        freqHz in 46_000_000..63_999_999 ||
        freqHz > 137_000_000
}

/**
 * Step a frequency by direction * stepHz while skipping hardware dead zones
 * in extended mode and clamping to rated broadcast band bounds in standard XDR mode.
 */
fun computeSteppedFrequencyHz(
    freqHz: Int,
    direction: Int,
    stepHz: Int,
    bandName: String,
    extended: Boolean,
): Int {
    val safeStep = stepHz.coerceAtLeast(1)
    val delta = direction.toLong() * safeStep.toLong()
    val raw = (freqHz.toLong() + delta)
    if (extended) {
        return when {
            raw < 5_000L -> 5_000
            raw > 327_100_000L -> 327_100_000
            raw in 32_766_001L..45_999_999L -> if (direction >= 0) 46_000_000 else 32_766_000
            else -> raw.toInt()
        }
    }
    val upperBand = bandName.uppercase(Locale.US)
    val (lo, hi) = when (upperBand) {
        "LW" -> 144_000L to 519_000L
        "MW" -> 520_000L to 1_710_000L
        "SW" -> 1_711_000L to 27_000_000L
        "OIRT" -> 65_000_000L to 74_000_000L
        "AIR" -> 108_000_000L to 137_000_000L
        else -> 64_000_000L to 108_000_000L
    }
    return raw.coerceIn(lo, hi).toInt()
}

/**
 * Standard FM-DX 75-ohm signal unit conversions:
 *   0 = dBf (default)
 *   1 = dBµV (75 ohm: dBf - 11.2; 50-ohm reference would be dBf - 9.45)
 *   2 = dBm (dBf - 120.0)
 */
fun convertSignalFromDbf(levelDbf: Double, unit: Int): Double {
    if (!levelDbf.isFinite()) return 0.0
    return when (unit) {
        1 -> levelDbf - 11.2
        2 -> levelDbf - 120.0
        else -> levelDbf
    }
}

fun signalUnitLabel(unit: Int): String = when (unit) {
    1 -> "dB\u00B5V"
    2 -> "dBm"
    else -> "dBf"
}

@Composable
fun PrecisionSMeter(
    levelDbf: Double,
    hasLevel: Boolean,
    modifier: Modifier = Modifier,
    signalUnit: Int = 0,
) {
    val norm = if (hasLevel) normalizeDbfLevel(levelDbf) else 0f
    val segments = 24
    val lit = (norm * segments).roundToInt()
    Column(modifier = modifier.fillMaxWidth()) {
        Canvas(
            modifier = Modifier
                .fillMaxWidth()
                .height(12.dp),
        ) {
            val gap = 2.dp.toPx()
            val segW = ((size.width - gap * (segments - 1)) / segments).coerceAtLeast(2f)
            for (i in 0 until segments) {
                val x = i * (segW + gap)
                val color = when {
                    i >= lit -> ConsoleColors.SegMuted
                    i >= 20 -> ConsoleColors.Warning
                    i >= 12 -> ConsoleColors.Success
                    else -> ConsoleColors.Accent
                }
                drawRoundRect(
                    color = color,
                    topLeft = Offset(x, 0f),
                    size = Size(segW, size.height),
                    cornerRadius = CornerRadius(2.dp.toPx(), 2.dp.toPx()),
                )
            }
        }
        Spacer(Modifier.height(4.dp))
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.SpaceBetween,
        ) {
            val unitLbl = signalUnitLabel(signalUnit)
            val ticks = listOf(0.0, 20.0, 40.0, 60.0, 80.0)
            ticks.forEachIndexed { idx, dbfTick ->
                val v = convertSignalFromDbf(dbfTick, signalUnit)
                val label = if (idx == ticks.lastIndex) {
                    String.format(Locale.US, "%.0f %s", v, unitLbl)
                } else {
                    String.format(Locale.US, "%.0f", v)
                }
                Text(
                    label,
                    color = ConsoleColors.TextMuted,
                    fontSize = 10.sp,
                    fontFamily = FontFamily.Monospace,
                )
            }
        }
    }
}

@Composable
fun DxMiniMeter(
    label: String,
    percent: Int,
    modifier: Modifier = Modifier,
) {
    val clamped = percent.coerceIn(0, 100)
    val fillColor = when {
        clamped > 40 -> ConsoleColors.Danger
        clamped > 15 -> ConsoleColors.Warning
        else -> ConsoleColors.Success
    }
    Row(
        modifier = modifier,
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Text(
            label,
            color = ConsoleColors.TextSecondary,
            fontSize = 11.sp,
            fontFamily = FontFamily.Monospace,
            modifier = Modifier.width(30.dp),
        )
        Box(
            modifier = Modifier
                .weight(1f)
                .height(6.dp)
                .clip(CircleShape)
                .background(ConsoleColors.SegMuted),
        ) {
            if (clamped > 0) {
                Box(
                    Modifier
                        .fillMaxWidth(clamped / 100f)
                        .height(6.dp)
                        .clip(CircleShape)
                        .background(fillColor),
                )
            }
        }
        Spacer(Modifier.width(6.dp))
        Text(
            "$clamped%",
            color = ConsoleColors.TextPrimary,
            fontSize = 11.sp,
            fontFamily = FontFamily.Monospace,
            modifier = Modifier.width(32.dp),
        )
    }
}

internal fun computeVisibleSpectrumBins(
    totalBins: Int,
    specIqMode: Boolean,
    sigMode: Int,
    viewMaxHz: Float,
    specFullMaxHz: Float,
): Int {
    if (totalBins < 2) return 0
    if (!specIqMode && sigMode != 2 && specFullMaxHz.isFinite() && viewMaxHz.isFinite() &&
        specFullMaxHz > viewMaxHz && viewMaxHz > 0f
    ) {
        return kotlin.math.round((viewMaxHz / specFullMaxHz) * (totalBins - 1))
            .toInt()
            .plus(1)
            .coerceIn(2, totalBins)
    }
    return totalBins
}

internal fun probeSpectrumBinIndex(probeFrac: Float, visibleBins: Int): Int {
    if (visibleBins <= 1) return 0
    val safeFrac = if (probeFrac.isFinite()) probeFrac.coerceIn(0f, 1f) else 0f
    return kotlin.math.round(safeFrac * (visibleBins - 1)).toInt().coerceIn(0, visibleBins - 1)
}
