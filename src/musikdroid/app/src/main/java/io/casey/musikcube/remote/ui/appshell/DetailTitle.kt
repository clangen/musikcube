package io.casey.musikcube.remote.ui.appshell

import androidx.compose.foundation.layout.Column
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import io.casey.musikcube.remote.ui.settings.LocalTitleOverflow

@Composable
internal fun DetailTitle(title: String, subtitle: String = "") {
    Column {
        Text(title, style = MaterialTheme.typography.titleMedium,
            maxLines = 1, overflow = LocalTitleOverflow.current)
        if (subtitle.isNotBlank()) {
            Text(subtitle, style = MaterialTheme.typography.bodySmall, maxLines = 1, overflow = LocalTitleOverflow.current)
        }
    }
}
