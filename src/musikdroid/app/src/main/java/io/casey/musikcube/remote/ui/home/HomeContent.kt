package io.casey.musikcube.remote.ui.home

import androidx.compose.foundation.layout.padding
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import io.casey.musikcube.remote.R
import io.casey.musikcube.remote.service.playback.PlaybackTransportState
import io.casey.musikcube.remote.service.playback.impl.remote.RemotePlaybackService
import io.casey.musikcube.remote.ui.playback.ArtworkLayout
import io.casey.musikcube.remote.ui.playback.LocalPlaybackService
import io.casey.musikcube.remote.ui.playback.LocalPlaybackState
import io.casey.musikcube.remote.ui.playback.PlaybackModeChangeTransition
import io.casey.musikcube.remote.ui.playback.playbackConnectionStatus

@Composable
internal fun HomeContent(onOpenQueue: () -> Unit, navigationControls: @Composable () -> Unit) {
    val service = LocalPlaybackService.current
    val playbackState = LocalPlaybackState.current
    val remote = service is RemotePlaybackService
    val active = playbackState.transportState != PlaybackTransportState.Stopped

    ArtworkLayout(
        onArtworkClick = onOpenQueue,
        artworkLabel = stringResource(R.string.nav_queue),
        artwork = { side -> PlaybackModeChangeTransition(remote, playbackState, side) },
        header = {
            if (remote || !active) {
                Text(playbackConnectionStatus(service), modifier = Modifier.padding(bottom = 8.dp),
                    style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant,
                    textAlign = TextAlign.Center)
            }
        },
        caption = {
            val track = playbackState.track
            val title = if (active) {
                track.title.ifBlank { stringResource(R.string.unknown_title) }
            } else {
                stringResource(R.string.transport_not_playing)
            }

            Text(
                title,
                style = MaterialTheme.typography.titleSmall,
                textAlign = TextAlign.Center,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
            )

            val byline = listOf(track.artist.ifBlank { track.albumArtist }, track.album)
                .filter { it.isNotBlank() }
                .joinToString(" · ")

            if (active && byline.isNotBlank()) {
                Text(
                    byline,
                    style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                    textAlign = TextAlign.Center,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                )
            }
        },
        details = navigationControls,
    )
}
