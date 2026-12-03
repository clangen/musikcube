package io.casey.musikcube.remote.ui.tracks

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.size
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.unit.dp

@Composable
internal fun TrackNumber(number: Int) {
    val label = number.toString()
    val style = MaterialTheme.typography.labelMedium
    val side = with(LocalDensity.current) { maxOf(32.dp, style.fontSize.toDp() * label.length * .65f + 8.dp) }
    Box(
        Modifier.size(side).background(MaterialTheme.colorScheme.onSurface.copy(alpha = .08f), MaterialTheme.shapes.small),
        contentAlignment = Alignment.Center,
    ) { Text(label, style = style, maxLines = 1) }
}
