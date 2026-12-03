package io.casey.musikcube.remote.ui.home

import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import io.casey.musikcube.remote.R
import io.casey.musikcube.remote.service.playback.PlaybackState
import io.casey.musikcube.remote.service.playback.impl.remote.RemotePlaybackService
import io.casey.musikcube.remote.ui.playback.ArtworkLayout
import io.casey.musikcube.remote.ui.playback.LocalPlaybackService
import io.casey.musikcube.remote.ui.playback.LocalPlaybackSnapshot
import io.casey.musikcube.remote.ui.playback.PlaybackModeChangeTransition
import io.casey.musikcube.remote.ui.playback.playbackConnectionStatus

@Composable
internal fun HomeContent(onOpenQueue: () -> Unit, navigationControls: @Composable () -> Unit) {
    val service = LocalPlaybackService.current
    val snapshot = LocalPlaybackSnapshot.current
    val label = stringResource(R.string.nav_queue)
    val remote = service is RemotePlaybackService
    val active = snapshot.state != PlaybackState.Stopped

    ArtworkLayout(
        artworkModifier = Modifier.clickable(role = Role.Button, onClick = onOpenQueue)
            .semantics { contentDescription = label },
        artwork = { side -> PlaybackModeChangeTransition(remote, snapshot, side) },
        header = {
            if (remote || !active) {
                Text(playbackConnectionStatus(service), modifier = Modifier.padding(bottom = 8.dp),
                    style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant,
                    textAlign = TextAlign.Center)
            }
        },
        caption = {
            val track = snapshot.track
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
