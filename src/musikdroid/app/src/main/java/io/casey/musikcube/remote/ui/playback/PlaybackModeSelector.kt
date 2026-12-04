package io.casey.musikcube.remote.ui.playback

import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.spring
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.selection.selectable
import androidx.compose.foundation.selection.selectableGroup
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.LayoutDirection
import androidx.compose.ui.unit.dp
import io.casey.musikcube.remote.R
import io.casey.musikcube.remote.service.playback.Playback
import io.casey.musikcube.remote.service.playback.impl.remote.RemotePlaybackService

/* switch the transport between streaming audio on the phone and controlling
playback on the server. each player keeps its own queue when switching modes. */
@Composable
internal fun PlaybackModeSelector(modifier: Modifier = Modifier) {
    val context = LocalContext.current.applicationContext
    val activeOutput = if (LocalPlaybackService.current is RemotePlaybackService) {
        Playback.Output.Server
    } else {
        Playback.Output.Phone
    }

    val labelStyle = MaterialTheme.typography.labelMedium
    var phoneWidth by remember { mutableIntStateOf(0) }
    val highlight = MaterialTheme.colorScheme.secondaryContainer
    val position = animateFloatAsState(
        targetValue = if (activeOutput == Playback.Output.Phone) 0f else 1f,
        animationSpec = spring(dampingRatio = 0.78f, stiffness = 420f),
        label = "Playback output",
    )

    Row(
        modifier.clip(CircleShape).border(1.dp, MaterialTheme.colorScheme.outline, CircleShape)
            .selectableGroup().drawBehind {
                val progress = position.value
                val start = phoneWidth * progress
                val width = phoneWidth + (size.width - 2 * phoneWidth) * progress
                val x = if (layoutDirection == LayoutDirection.Ltr) start else size.width - start - width
                drawRect(highlight, Offset(x, 0f), Size(width, size.height))
            },
        verticalAlignment = Alignment.CenterVertically,
    ) {
        for (output in Playback.Output.entries) {
            val phone = output == Playback.Output.Phone
            val selected = output == activeOutput
            val segment = if (phone) Modifier.onSizeChanged { phoneWidth = it.width } else Modifier
            Box(
                segment.selectable(selected = selected, role = Role.RadioButton) {
                    if (!selected) {
                        Playback.select(context, output, Playback.SwitchMode.Swap) {}
                    }
                }.heightIn(min = 26.dp).padding(horizontal = 12.dp, vertical = 2.dp),
                contentAlignment = Alignment.Center,
            ) {
                Text(
                    text = stringResource(if (phone) R.string.playback_phone else R.string.playback_server),
                    color = if (selected) MaterialTheme.colorScheme.onSecondaryContainer else MaterialTheme.colorScheme.onSurface,
                    style = labelStyle,
                    maxLines = 1,
                )
            }
        }
    }
}
