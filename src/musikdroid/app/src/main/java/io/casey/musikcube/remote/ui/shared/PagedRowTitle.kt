package io.casey.musikcube.remote.ui.shared

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.width
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.unit.dp
import io.casey.musikcube.remote.ui.settings.LocalTitleOverflow

@Composable
internal fun PagedRowTitle(index: Int, title: String?) {
    if (title != null) {
        Text(title, maxLines = 1, overflow = LocalTitleOverflow.current)
        return
    }

    val lineHeight = with(LocalDensity.current) { MaterialTheme.typography.bodyMedium.lineHeight.toDp() }
    val width = (80 + ((index % 11) * 7 % 11) * 12).dp

    Box(Modifier.height(lineHeight), contentAlignment = Alignment.CenterStart) {
        Spacer(Modifier.width(width).height(8.dp).background(
            MaterialTheme.colorScheme.onSurface.copy(alpha = .12f), MaterialTheme.shapes.extraSmall,
        ))
    }
}
