package io.casey.musikcube.remote.ui.settings

import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.unit.DpSize
import androidx.compose.ui.unit.dp
import androidx.core.content.edit
import io.casey.musikcube.remote.R
import io.casey.musikcube.remote.ui.settings.constants.Prefs
import kotlin.math.roundToInt

@Composable
internal fun rememberAccentHue() = rememberPreference(Prefs.Key.ACCENT_HUE) {
    it.getInt(Prefs.Key.ACCENT_HUE, Prefs.Default.ACCENT_HUE).takeIf { hue -> hue in 0..359 }
        ?: Prefs.Default.ACCENT_HUE
}

@Composable
internal fun AccentHuePicker() {
    val saved = rememberAccentHue()
    var hue by remember(saved) { mutableIntStateOf(saved) }
    val label = stringResource(R.string.accent_hue)
    val spectrum = remember { Brush.horizontalGradient((0..6).map { Color.hsv(it * 60f, .7f, .85f) }) }
    fun save(value: Int) {
        hue = value
        preferences().edit { putInt(Prefs.Key.ACCENT_HUE, value) }
    }

    Text(label, style = MaterialTheme.typography.bodyMedium)
    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
        Box(Modifier.size(20.dp).background(Color.hsv(hue.toFloat(), .7f, .85f), CircleShape))
        val slider = remember { SliderState(hue.toFloat(), trackRange = 0f..359f) }
        val interactions = remember { MutableInteractionSource() }
        slider.value = hue.toFloat()
        Slider(
            state = slider,
            interactionSource = interactions,
            onValueChange = { hue = it.roundToInt() },
            onValueChangeFinished = { save(hue) },
            modifier = Modifier.weight(1f).padding(horizontal = 8.dp).semantics { contentDescription = label },
            thumb = { SliderDefaults.Thumb(interactionSource = interactions, thumbSize = DpSize(4.dp, 18.dp)) },
            track = { Spacer(Modifier.fillMaxWidth().height(6.dp).background(spectrum, CircleShape)) },
        )
        Text(stringResource(R.string.hue_degrees, hue), style = MaterialTheme.typography.bodySmall)
        TextButton(
            onClick = { save(Prefs.Default.ACCENT_HUE) },
            enabled = hue != Prefs.Default.ACCENT_HUE,
            modifier = Modifier.padding(start = 8.dp),
        ) {
            Text(stringResource(R.string.reset_accent_hue))
        }
    }
}
