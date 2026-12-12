package io.casey.musikcube.remote.ui.playback

import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.widthIn
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.FilterChip
import androidx.compose.material3.FilterChipDefaults
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Slider
import androidx.compose.material3.SliderDefaults
import androidx.compose.material3.SliderState
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.minimumInteractiveComponentSize
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableDoubleStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.unit.DpSize
import androidx.compose.ui.unit.dp
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.compose.LocalLifecycleOwner
import androidx.lifecycle.repeatOnLifecycle
import io.casey.musikcube.remote.R
import io.casey.musikcube.remote.service.playback.IPlaybackService
import io.casey.musikcube.remote.service.playback.PlaybackTransportState
import io.casey.musikcube.remote.service.playback.RepeatMode
import io.casey.musikcube.remote.service.playback.impl.remote.RemotePlaybackService
import io.casey.musikcube.remote.ui.shared.util.Duration
import kotlinx.coroutines.delay

/* show previous, play or pause, and next. when stopped, play starts the
current queue entry or plays the library if the queue is empty. */
@Composable
internal fun TransportButtons(service: IPlaybackService, playbackState: PlaybackState, compact: Boolean) {
    val active = playbackState.transportState != PlaybackTransportState.Stopped
    val hasQueue = playbackState.queueCount > 0
    val target = Modifier.transportButtonSize(compact).widthIn(min = 48.dp)
    val padding = PaddingValues(horizontal = 20.dp)
    val colors = ButtonDefaults.textButtonColors(
        containerColor = MaterialTheme.colorScheme.surfaceContainerHigh,
        disabledContainerColor = MaterialTheme.colorScheme.surfaceContainer,
    )
    Row(horizontalArrangement = Arrangement.spacedBy(4.dp),
        verticalAlignment = Alignment.CenterVertically) {
        TextButton(onClick = service::prev, modifier = target, contentPadding = padding, colors = colors,
            enabled = hasQueue, shape = MaterialTheme.shapes.small) { Text(stringResource(R.string.button_prev)) }
        TextButton(
            modifier = target, contentPadding = padding, colors = colors, shape = MaterialTheme.shapes.small,
            enabled = service !is RemotePlaybackService || service.wss.supportsRemotePlayback,
            onClick = {
                when {
                    active -> service.pauseOrResume()
                    hasQueue -> service.playAt(playbackState.queuePosition.coerceIn(0, playbackState.queueCount - 1))
                    else -> service.playAll()
                }
            }
        ) {
            Text(stringResource(if (active && playbackState.transportState != PlaybackTransportState.Paused) R.string.button_pause else R.string.button_play))
        }
        TextButton(onClick = service::next, modifier = target, contentPadding = padding, colors = colors, enabled = hasQueue, shape = MaterialTheme.shapes.small) { Text(stringResource(R.string.button_next)) }
    }
}

/* show elapsed time, duration, and the seek slider. dragging previews a
position locally and releasing the thumb sends the seek to the player. */
@Composable
internal fun TransportPosition(service: IPlaybackService, playbackState: PlaybackState) {
    val lifecycle = LocalLifecycleOwner.current.lifecycle
    var position by remember(playbackState) { mutableDoubleStateOf(playbackState.time) }
    var seeking by remember(playbackState.track.externalId, playbackState.track.id) { mutableStateOf<Float?>(null) }
    LaunchedEffect(lifecycle, playbackState) {
        if (playbackState.transportState == PlaybackTransportState.Playing) {
            lifecycle.repeatOnLifecycle(Lifecycle.State.STARTED) {
                while (true) {
                    position = service.currentTime
                    delay(500)
                }
            }
        }
    }
    val maximum = playbackState.duration.toFloat()
    val displayed = (seeking ?: position.toFloat()).coerceIn(0f, maximum)
    val label = stringResource(R.string.playback_position)
    Row(
        modifier = Modifier.fillMaxWidth(),
        horizontalArrangement = Arrangement.spacedBy(8.dp),
        verticalAlignment = Alignment.CenterVertically
    ) {
        Text(Duration.formatWithHours(displayed.toDouble()), style = MaterialTheme.typography.labelMedium)
        val slider = remember(maximum) { SliderState(displayed, trackRange = 0f..maximum.coerceAtLeast(1f)) }
        val interactions = remember { MutableInteractionSource() }
        slider.value = displayed
        Slider(
            state = slider,
            interactionSource = interactions,
            thumb = {
                Box(contentAlignment = Alignment.Center) {
                    SliderDefaults.Thumb(interactionSource = interactions, enabled = maximum > 0f,
                        thumbSize = DpSize(4.dp, 18.dp))
                }
            },
            track = { SliderDefaults.Track(sliderState = it, modifier = Modifier.height(8.dp), enabled = maximum > 0f) },
            onValueChange = { seeking = it },
            enabled = maximum > 0f,
            modifier = Modifier.weight(1f).semantics { contentDescription = label },
            onValueChangeFinished = {
                seeking?.let {
                    service.seekTo(it.toDouble())
                    position = it.toDouble()
                }
                seeking = null
            }
        )
        Text(Duration.formatWithHours(playbackState.duration), style = MaterialTheme.typography.labelMedium)
    }
}

/* show the active player's shuffle, mute, and repeat settings as selectable
chips. tapping repeat cycles through off, list, and track. */
@OptIn(ExperimentalLayoutApi::class)
@Composable
internal fun TransportModes(service: IPlaybackService, playbackState: PlaybackState) {
    val available = service !is RemotePlaybackService || service.wss.supportsRemotePlayback

    val target = Modifier.transportButtonSize()
    val padding = PaddingValues(horizontal = 3.dp)
    FlowRow(
        horizontalArrangement = Arrangement.spacedBy(2.dp, Alignment.CenterHorizontally)
    ) {
        FilterChip(modifier = target, contentPadding = padding, selected = playbackState.shuffled, enabled = available, onClick = service::toggleShuffle,
            label = { Text(stringResource(R.string.button_shuffle)) })
        FilterChip(modifier = target, contentPadding = padding, selected = playbackState.muted, enabled = available, onClick = service::toggleMute,
            label = { Text(stringResource(R.string.button_mute)) })
        val repeat = when (playbackState.repeatMode) {
            RepeatMode.None -> R.string.button_repeat_off
            RepeatMode.List -> R.string.button_repeat_list
            RepeatMode.Track -> R.string.button_repeat_track
        }
        FilterChip(modifier = target, contentPadding = padding, selected = playbackState.repeatMode != RepeatMode.None, enabled = available, onClick = service::toggleRepeatMode,
            label = { Text(stringResource(repeat)) })
    }
}

/* give transport buttons and mode chips the same visible height as text scales. */
@Composable
private fun Modifier.transportButtonSize(compact: Boolean = false): Modifier {
    val lineHeight = MaterialTheme.typography.labelLarge.lineHeight
    val height = with(LocalDensity.current) { maxOf(FilterChipDefaults.Height, lineHeight.toDp() + 8.dp) }
    val target = if (compact) this else minimumInteractiveComponentSize()
    return target.height(height)
}
