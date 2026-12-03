package io.casey.musikcube.remote.ui.playback

import io.casey.musikcube.remote.ui.shared.PagedRowTitle
import io.casey.musikcube.remote.ui.shared.PressableRow
import io.casey.musikcube.remote.ui.shared.PagedList
import io.casey.musikcube.remote.ui.tracks.TrackNumber

import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.style.TextOverflow
import io.casey.musikcube.remote.R
import io.casey.musikcube.remote.service.playback.IPlaybackService
import io.casey.musikcube.remote.service.playback.impl.remote.RemotePlaybackService
import io.casey.musikcube.remote.service.websocket.model.impl.remote.RemoteTrack
import io.reactivex.Observable

internal fun IPlaybackService.queueIdentity(): Any? =
    if (this is RemotePlaybackService) wss.connectedEndpoint to queueVersion else queryContext

@Composable
internal fun QueueList(service: IPlaybackService, count: Int, position: Int, queueIdentity: Any?) {
    if (count <= 0) {
        Box(Modifier.fillMaxSize(), contentAlignment = Alignment.Center) {
            Text(stringResource(R.string.playback_queue_empty))
        }
        return
    }

    PagedList(
        count, position, service to queueIdentity, R.string.playback_queue_load_failed,
        load = { offset, length ->
            service.playlistQueryFactory.page(offset, length)
                ?: Observable.error(IllegalStateException("no active play queue"))
        },
    ) { index, track ->
        val playing = index == position
        PressableRow(
            selected = playing,
            enabled = track != null,
            onClick = {
                if (service.queueIdentity() == queueIdentity) {
                    if (service is RemotePlaybackService) {
                        service.playQueueEntry(index, (track as? RemoteTrack)?.queueVersion)
                    } else {
                        service.playAt(index)
                    }
                }
            },
            leadingContent = { TrackNumber(index + 1) },
            content = {
                val title = track?.title?.ifBlank { stringResource(R.string.unknown_title) }
                PagedRowTitle(index, title)
            },
            supportingContent = {
                Text(track?.artist?.ifBlank { track.albumArtist }.orEmpty(),
                    maxLines = 1, overflow = TextOverflow.Ellipsis)
            }
        )
    }
}
