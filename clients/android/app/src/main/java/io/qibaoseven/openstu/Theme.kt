package io.qibaoseven.openstu

import androidx.compose.foundation.isSystemInDarkTheme
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.darkColorScheme
import androidx.compose.material3.lightColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.ui.graphics.Color

/**
 * 墨绿主题：和网页端那套「作业本 + 墨水」的观感对齐。
 * 主色选深一点的青绿，白天不刺眼；暗色模式把主色提亮保证对比度。
 */
private val LightColors = lightColorScheme(
    primary = Color(0xFF1F6F54),
    onPrimary = Color(0xFFFFFFFF),
    primaryContainer = Color(0xFFC2F0DC),
    onPrimaryContainer = Color(0xFF002014),
    secondary = Color(0xFF4C6358),
    onSecondary = Color(0xFFFFFFFF),
    secondaryContainer = Color(0xFFCFE9DA),
    onSecondaryContainer = Color(0xFF092017),
    tertiary = Color(0xFF8A5A00),
    tertiaryContainer = Color(0xFFFFDDB3),
    background = Color(0xFFF6FAF7),
    onBackground = Color(0xFF171D1A),
    surface = Color(0xFFF6FAF7),
    onSurface = Color(0xFF171D1A),
    surfaceVariant = Color(0xFFDBE5DD),
    onSurfaceVariant = Color(0xFF3F4943),
    outline = Color(0xFF6F7972),
    error = Color(0xFFBA1A1A),
)

private val DarkColors = darkColorScheme(
    primary = Color(0xFF8FD6B7),
    onPrimary = Color(0xFF00382A),
    primaryContainer = Color(0xFF00513D),
    onPrimaryContainer = Color(0xFFAAF3D2),
    secondary = Color(0xFFB3CCBE),
    secondaryContainer = Color(0xFF354B41),
    background = Color(0xFF0F1512),
    onBackground = Color(0xFFDEE4DF),
    surface = Color(0xFF0F1512),
    onSurface = Color(0xFFDEE4DF),
    surfaceVariant = Color(0xFF3F4943),
    onSurfaceVariant = Color(0xFFBFC9C2),
    outline = Color(0xFF89938C),
    error = Color(0xFFFFB4AB),
)

@Composable
fun OpenStuTheme(content: @Composable () -> Unit) {
    MaterialTheme(
        colorScheme = if (isSystemInDarkTheme()) DarkColors else LightColors,
        content = content,
    )
}
