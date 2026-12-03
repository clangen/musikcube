package io.casey.musikcube.remote.ui.playback

import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.spring
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.SegmentedButton
import androidx.compose.material3.SegmentedButtonDefaults
import androidx.compose.material3.SingleChoiceSegmentedButtonRow
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.LocalLayoutDirection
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
    val width = 132.dp * LocalDensity.current.fontScale.coerceAtLeast(1f)
    val height = with(LocalDensity.current) {
        maxOf(26.dp, labelStyle.lineHeight.toDp() + 4.dp)
    }

    val direction = if (LocalLayoutDirection.current == LayoutDirection.Ltr) 1 else -1
    val position = animateFloatAsState(
        targetValue = if (activeOutput == Playback.Output.Phone) 0f else 1f,
        animationSpec = spring(dampingRatio = 0.78f, stiffness = 420f),
        label = "Playback output",
    )

    Box(modifier.width(width).height(height).clip(CircleShape)) {
        Box(
            Modifier
                .width(width / 2)
                .height(height)
                .graphicsLayer {
                    translationX = direction * size.width * position.value
                }
                .background(MaterialTheme.colorScheme.secondaryContainer)
        )

        SingleChoiceSegmentedButtonRow(Modifier.fillMaxSize()) {
            for ((index, output) in Playback.Output.entries.withIndex()) {
                val selected = output == activeOutput
                val label = when (output) {
                    Playback.Output.Phone -> R.string.playback_phone
                    Playback.Output.Server -> R.string.playback_server
                }

                SegmentedButton(
                    selected = selected,
                    onClick = {
                        if (!selected) {
                            Playback.select(context, output, Playback.SwitchMode.Swap) {}
                        }
                    },
                    shape = SegmentedButtonDefaults.itemShape(index, Playback.Output.entries.size),
                    contentPadding = PaddingValues(horizontal = 2.dp),
                    colors = SegmentedButtonDefaults.colors(
                        activeContainerColor = Color.Transparent,
                        inactiveContainerColor = Color.Transparent,
                    ),
                    icon = {},
                ) {
                    Text(
                        text = stringResource(label),
                        style = labelStyle,
                        maxLines = 1,
                    )
                }
            }
        }
    }
}
