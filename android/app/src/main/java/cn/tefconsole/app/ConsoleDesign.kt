package cn.tefconsole.app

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
import androidx.compose.material3.Text
import androidx.compose.material3.darkColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.TextUnit
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp

object ConsoleColors {
    val Bg = Color(0xFF090D12)
    val Surface = Color(0xFF11171F)
    val SurfaceHigh = Color(0xFF18212C)
    val Inset = Color(0xFF0C1117)
    val Outline = Color(0xFF222D3A)
    val TextPrimary = Color(0xFFF2F5F9)
    val TextSecondary = Color(0xFF8B98A8)
    val Accent = Color(0xFF5AC8FA)
    val AccentInk = Color(0xFF05141D)
    val AccentSoft = Color(0x1F5AC8FA)
    val Success = Color(0xFF3DD68C)
    val Warning = Color(0xFFF0B35A)
    val Danger = Color(0xFFFF6B6B)
}

@Composable
fun ConsoleTheme(content: @Composable () -> Unit) {
    MaterialTheme(
        colorScheme = darkColorScheme(
            primary = ConsoleColors.Accent,
            onPrimary = ConsoleColors.AccentInk,
            background = ConsoleColors.Bg,
            surface = ConsoleColors.Surface,
            onSurface = ConsoleColors.TextPrimary,
            onBackground = ConsoleColors.TextPrimary,
        ),
        content = content,
    )
}

@Composable
fun ConsoleCard(
    modifier: Modifier = Modifier,
    content: @Composable ColumnScope.() -> Unit,
) {
    Column(
        modifier = modifier
            .fillMaxWidth()
            .clip(RoundedCornerShape(22.dp))
            .background(ConsoleColors.Surface)
            .border(1.dp, ConsoleColors.Outline, RoundedCornerShape(22.dp))
            .padding(horizontal = 18.dp, vertical = 16.dp),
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
            fontSize = 13.sp,
            fontWeight = FontWeight.Medium,
            letterSpacing = 0.4.sp,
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
    height: Dp = 48.dp,
) {
    Box(
        modifier = modifier
            .height(height)
            .clip(RoundedCornerShape(14.dp))
            .background(if (enabled) ConsoleColors.Accent else ConsoleColors.SurfaceHigh)
            .clickable(enabled = enabled, onClick = onClick)
            .padding(horizontal = 18.dp),
        contentAlignment = Alignment.Center,
    ) {
        Text(
            text,
            color = if (enabled) ConsoleColors.AccentInk else ConsoleColors.TextSecondary,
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
                if (selected) ConsoleColors.Accent.copy(alpha = 0.55f) else ConsoleColors.Outline,
                RoundedCornerShape(12.dp),
            )
            .clickable(enabled = enabled, onClick = onClick)
            .padding(horizontal = 14.dp),
        contentAlignment = Alignment.Center,
    ) {
        Text(
            text,
            color = when {
                !enabled -> ConsoleColors.TextSecondary.copy(alpha = 0.55f)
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
            .clip(CircleShape)
            .background(if (selected) ConsoleColors.AccentSoft else ConsoleColors.SurfaceHigh)
            .border(
                1.dp,
                if (selected) ConsoleColors.Accent.copy(alpha = 0.6f) else ConsoleColors.Outline,
                CircleShape,
            )
            .clickable(enabled = enabled, onClick = onClick)
            .padding(horizontal = 13.dp, vertical = 8.dp),
    ) {
        Text(
            label,
            color = when {
                !enabled -> ConsoleColors.TextSecondary.copy(alpha = 0.5f)
                selected -> ConsoleColors.Accent
                else -> ConsoleColors.TextPrimary
            },
            fontSize = 13.sp,
            fontWeight = if (selected) FontWeight.Medium else FontWeight.Normal,
            maxLines = 1,
        )
    }
}

@Composable
fun RoundIconButton(
    label: String,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    enabled: Boolean = true,
    fontSize: TextUnit = 20.sp,
) {
    Box(
        modifier = modifier
            .size(52.dp)
            .clip(CircleShape)
            .background(ConsoleColors.SurfaceHigh)
            .border(1.dp, ConsoleColors.Outline, CircleShape)
            .clickable(enabled = enabled, onClick = onClick),
        contentAlignment = Alignment.Center,
    ) {
        Text(
            label,
            color = if (enabled) ConsoleColors.TextPrimary else ConsoleColors.TextSecondary.copy(alpha = 0.4f),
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
) {
    Box(
        modifier = modifier
            .clip(RoundedCornerShape(8.dp))
            .clickable(enabled = enabled, onClick = onClick)
            .padding(horizontal = 6.dp, vertical = 6.dp),
    ) {
        Text(
            text,
            color = if (enabled) ConsoleColors.Accent else ConsoleColors.TextSecondary.copy(alpha = 0.5f),
            fontSize = 13.sp,
            fontWeight = FontWeight.Medium,
        )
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
            .padding(vertical = 12.dp)
            .height(1.dp)
            .background(ConsoleColors.Outline.copy(alpha = 0.7f)),
    )
}

@Composable
fun StatusDot(color: Color, size: Dp = 6.dp) {
    Box(
        Modifier
            .size(size)
            .clip(CircleShape)
            .background(color),
    )
}

@Composable
fun SignalBar(levelDbf: Double, modifier: Modifier = Modifier) {
    val normalized = ((levelDbf + 100.0) / 80.0).coerceIn(0.0, 1.0).toFloat()
    Box(
        modifier = modifier
            .height(6.dp)
            .fillMaxWidth()
            .clip(CircleShape)
            .background(ConsoleColors.SurfaceHigh),
    ) {
        Box(
            Modifier
                .fillMaxWidth(normalized)
                .height(6.dp)
                .clip(CircleShape)
                .background(if (normalized > 0.6f) ConsoleColors.Success else ConsoleColors.Accent),
        )
    }
}
