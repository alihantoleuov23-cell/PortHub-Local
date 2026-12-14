package dev.porthub.ui

import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.LocalRippleConfiguration
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.RippleConfiguration
import androidx.compose.material3.darkColorScheme
import androidx.compose.material.ripple.RippleAlpha
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.ui.graphics.Color

private val Colors = darkColorScheme(
    primary = Color(0xFFBD91FF),
    onPrimary = Color(0xFF1B092D),
    secondary = Color(0xFFA4D007),
    background = Color(0xFF0C0C10),
    surface = Color(0xFF17171E),
    surfaceVariant = Color(0xFF26252F),
    onSurfaceVariant = Color(0xFFC0BDCF),
)

/**
 * Material's focus highlight is a faint 10% tint, easy to lose on a handheld held at arm's length: make the
 * focused button, menu item or list row stand out for D-pad users.
 */
@OptIn(ExperimentalMaterial3Api::class)
private val HandheldRipple = RippleConfiguration(
    rippleAlpha = RippleAlpha(draggedAlpha = 0.16f, focusedAlpha = 0.32f, hoveredAlpha = 0.08f, pressedAlpha = 0.16f),
)

@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun PortHubTheme(content: @Composable () -> Unit) = MaterialTheme(colorScheme = Colors) {
    CompositionLocalProvider(LocalRippleConfiguration provides HandheldRipple, content = content)
}
