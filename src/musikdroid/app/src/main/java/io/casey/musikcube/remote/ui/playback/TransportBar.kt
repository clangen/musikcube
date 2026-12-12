package io.casey.musikcube.remote.ui.playback

import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.tween
import androidx.compose.animation.core.updateTransition
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.material3.LocalMinimumInteractiveComponentSize
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clipToBounds
import androidx.compose.ui.layout.Layout
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.unit.constrainHeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.util.lerp
import io.casey.musikcube.remote.R
import io.casey.musikcube.remote.service.playback.PlaybackTransportState
import io.casey.musikcube.remote.ui.navigation.Destination
import io.casey.musikcube.remote.ui.settings.LocalTitleOverflow

/* draw the persistent transport. home shows the seek bar and mode controls
below the buttons. on other pages, track metadata appears above the buttons. */
@Composable
internal fun TransportBar(page: Destination, onOpen: () -> Unit) {
    val service = LocalPlaybackService.current
    val playbackState = LocalPlaybackState.current
    val home = page == Destination.Home
    val transition = updateTransition(home, label = "Transport")
    val expansion = transition.animateFloat(transitionSpec = { tween(320) }, label = "Expansion") {
        if (it) 1f else 0f
    }
    Surface(Modifier.fillMaxWidth(), color = MaterialTheme.colorScheme.surfaceContainerLow) {
        Layout(
            modifier = Modifier.navigationBarsPadding().clipToBounds().padding(horizontal = 8.dp),
            content = {
                Box {
                    if (!transition.currentState || !home) {
                        CompactTrackMetadata(playbackState, if (page == Destination.Queue) null else onOpen)
                    }
                }
                CompositionLocalProvider(LocalMinimumInteractiveComponentSize provides 36.dp) {
                    TransportButtons(service, playbackState, compact = true)
                    Column(horizontalAlignment = Alignment.CenterHorizontally) {
                        if (transition.currentState || home) {
                            TransportPosition(service, playbackState)
                            TransportModes(service, playbackState)
                        }
                    }
                }
            },
        ) { children, constraints ->
            val loose = constraints.copy(minWidth = 0, minHeight = 0)
            val (metadata, buttons, extras) = children.map { it.measure(loose) }
            /* pages reserve the final height in lookahead. only the transport follows the animation. */
            val t = if (isLookingAhead) { if (home) 1f else 0f } else expansion.value
            val buttonY = lerp(2.dp.roundToPx() + metadata.height, 8.dp.roundToPx(), t)
            val below = lerp(10.dp.roundToPx(), extras.height + 8.dp.roundToPx(), t)
            layout(constraints.maxWidth, constraints.constrainHeight(buttonY + buttons.height + below)) {
                if (t < 1f) {
                    metadata.placeRelativeWithLayer(0, buttonY - metadata.height) { alpha = 1f - t }
                }
                buttons.placeRelative((constraints.maxWidth - buttons.width) / 2, buttonY)
                if (t > 0f) {
                    extras.placeRelativeWithLayer(0, buttonY + buttons.height) { alpha = t }
                }
            }
        }
    }
}

@Composable
private fun CompactTrackMetadata(playbackState: PlaybackState, onOpen: (() -> Unit)?) {
    val label = stringResource(R.string.nav_queue)
    val active = playbackState.transportState != PlaybackTransportState.Stopped
    val track = playbackState.track
    Column(
        Modifier.fillMaxWidth().then(if (onOpen == null) Modifier else
            Modifier.clickable(role = Role.Button, onClick = onOpen).semantics { contentDescription = label })
            .padding(horizontal = 8.dp, vertical = 6.dp),
        verticalArrangement = Arrangement.Center,
        horizontalAlignment = Alignment.CenterHorizontally
    ) {
        val fallback = when (playbackState.transportState) {
            PlaybackTransportState.Stopped -> R.string.transport_not_playing
            PlaybackTransportState.Buffering -> R.string.buffering
            else -> R.string.unknown_title
        }
        Text(track.title.takeIf { active && it.isNotBlank() } ?: stringResource(fallback),
            style = MaterialTheme.typography.titleSmall, maxLines = 1, overflow = LocalTitleOverflow.current)
        val byline = listOf(track.artist.ifBlank { track.albumArtist }, track.album)
            .filter { it.isNotBlank() }.joinToString(" · ")
        if (active && byline.isNotBlank()) {
            Text(byline, style = MaterialTheme.typography.bodySmall, maxLines = 1,
                color = MaterialTheme.colorScheme.onSurfaceVariant, overflow = LocalTitleOverflow.current)
        }
    }
}
