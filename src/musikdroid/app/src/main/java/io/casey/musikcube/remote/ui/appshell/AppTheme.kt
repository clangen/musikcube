package io.casey.musikcube.remote.ui.appshell

import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.*
import androidx.compose.runtime.*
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
    val green = colorResource(R.color.color_primary)
    val accent = colorResource(R.color.color_accent)
    val colors = if (dark) {
        darkColorScheme(
            primary = accent, onPrimary = colorResource(R.color.color_primary_dark),
            primaryContainer = green, onPrimaryContainer = Color.White,
            secondaryContainer = colorResource(R.color.theme_selected_background), onSecondaryContainer = accent,
            surface = colorResource(R.color.theme_background), background = colorResource(R.color.theme_background),
        )
    } else {
        lightColorScheme(
            primary = green, onPrimary = Color.White,
            primaryContainer = accent, onPrimaryContainer = colorResource(R.color.color_primary_dark),
            secondaryContainer = Color(0xffdce8d1), onSecondaryContainer = Color(0xff203219),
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
