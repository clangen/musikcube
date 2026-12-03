package io.casey.musikcube.remote.ui.shared

import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.*
import androidx.compose.material3.*
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.unit.dp

@Composable
internal fun PressableRow(
    onClick: () -> Unit,
    enabled: Boolean = true,
    selected: Boolean? = null,
    leadingContent: (@Composable () -> Unit)? = null,
    supportingContent: (@Composable () -> Unit)? = null,
    content: @Composable () -> Unit,
) {
    val colors = MaterialTheme.colorScheme
    val background = if (selected == true) colors.secondaryContainer else colors.surface
    val foreground = if (selected == true) colors.onSecondaryContainer else colors.onSurface
    Row(
        Modifier.fillMaxWidth().background(background).clickable(enabled = enabled, onClick = onClick)
            .semantics { if (selected != null) { this.selected = selected } }
            .heightIn(min = if (supportingContent == null) 52.dp else 56.dp).padding(horizontal = 14.dp, vertical = 5.dp),
        horizontalArrangement = Arrangement.spacedBy(12.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        leadingContent?.invoke()
        CompositionLocalProvider(LocalContentColor provides foreground.copy(alpha = if (enabled) 1f else .38f)) {
            Column {
                ProvideTextStyle(MaterialTheme.typography.bodyMedium, content)
                if (supportingContent != null) {
                    CompositionLocalProvider(LocalContentColor provides LocalContentColor.current.copy(alpha = if (enabled) .74f else .38f)) {
                        ProvideTextStyle(MaterialTheme.typography.bodySmall, supportingContent)
                    }
                }
            }
        }
    }
}
