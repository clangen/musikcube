package io.casey.musikcube.remote.ui.appshell

import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.graphics.toArgb
import androidx.core.graphics.ColorUtils
import io.casey.musikcube.remote.ui.settings.rememberAccentHue
import io.casey.musikcube.remote.ui.settings.constants.Prefs
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.res.colorResource
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.unit.Density
import androidx.compose.ui.unit.dp
import io.casey.musikcube.remote.R
import io.casey.musikcube.remote.ui.settings.rememberUiScalePercent

private const val BaseUiScale = 1.05f

private val compactShapes = Shapes(
    extraSmall = RoundedCornerShape(3.dp), small = RoundedCornerShape(6.dp),
    medium = RoundedCornerShape(9.dp), large = RoundedCornerShape(12.dp),
    extraLarge = RoundedCornerShape(21.dp),
)

@Composable
internal fun AppTheme(dark: Boolean, content: @Composable () -> Unit) {
    val hue = rememberAccentHue()
    val primary = colorResource(R.color.color_primary).withAccentHue(hue)
    val accent = colorResource(R.color.color_accent).withAccentHue(hue)
    val darkAccent = colorResource(R.color.color_primary_dark).withAccentHue(hue)
    val colors = if (dark) {
        darkColorScheme(
            primary = accent, onPrimary = darkAccent,
            primaryContainer = primary, onPrimaryContainer = Color.White,
            secondaryContainer = colorResource(R.color.theme_selected_background).withAccentHue(hue), onSecondaryContainer = accent,
            surface = colorResource(R.color.theme_background), background = colorResource(R.color.theme_background),
        )
    } else {
        lightColorScheme(
            primary = primary, onPrimary = Color.White,
            primaryContainer = accent, onPrimaryContainer = darkAccent,
            secondaryContainer = Color(0xffdce8d1).withAccentHue(hue), onSecondaryContainer = Color(0xff203219).withAccentHue(hue),
        )
    }

    val systemDensity = LocalDensity.current
    val scalePercent = rememberUiScalePercent()
    val appDensity = remember(systemDensity, scalePercent) {
        Density(systemDensity.density * BaseUiScale * (scalePercent / 100f), systemDensity.fontScale)
    }
    CompositionLocalProvider(LocalDensity provides appDensity) {
        MaterialExpressiveTheme(colorScheme = colors, shapes = compactShapes, content = content)
    }
}

/* rotate the existing palette together so its light and dark shades stay distinct. */
private fun Color.withAccentHue(hue: Int): Color {
    if (hue == Prefs.Default.ACCENT_HUE) {
        return this
    }
    val hsl = FloatArray(3)
    ColorUtils.colorToHSL(toArgb(), hsl)
    return Color.hsl((hsl[0] + hue - Prefs.Default.ACCENT_HUE + 360f) % 360f, hsl[1], hsl[2])
}
