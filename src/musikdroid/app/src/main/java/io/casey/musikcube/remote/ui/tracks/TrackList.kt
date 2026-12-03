package io.casey.musikcube.remote.ui.tracks

import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.key
import androidx.compose.ui.res.stringResource
import io.casey.musikcube.remote.Application
import io.casey.musikcube.remote.R
import io.casey.musikcube.remote.service.playback.IPlaybackService
import io.casey.musikcube.remote.service.playback.PlaybackServiceFactory
import io.casey.musikcube.remote.service.websocket.model.IMetadataProxy
import io.casey.musikcube.remote.service.websocket.model.ITrack
import io.casey.musikcube.remote.ui.metadata.MetadataQueryView
import io.casey.musikcube.remote.ui.metadata.MetadataSession
import io.casey.musikcube.remote.ui.metadata.metadataQuery
import io.casey.musikcube.remote.ui.shared.PagedList
import io.casey.musikcube.remote.ui.shared.PagedRowTitle
import io.casey.musikcube.remote.ui.shared.PressableRow
import io.reactivex.Observable

@Composable
internal fun TrackList(
    endpointId: String?,
    emptyMessage: Int,
    albumNumbers: Boolean = false,
    count: IMetadataProxy.() -> Observable<Int>,
    load: IMetadataProxy.(Int, Int) -> Observable<List<ITrack>>,
    playTrackAt: IPlaybackService.(Int) -> Unit,
) {
    val page = metadataQuery(endpointId, "track-list") {
        count().map { size -> if (size > 0) listOf(size to this) else emptyList() }
    }
    MetadataQueryView(page, emptyMessage) { result ->
        val (size, proxy) = result.rows.single()
        key(result.session) {
            PagedList(size, 0, result.session, R.string.library_request_failed,
                load = { offset, limit -> result.session.observe { proxy.load(offset, limit) } },
            ) { index, track ->
                val number = if (albumNumbers && track != null && track.trackNum > 0) track.trackNum else index + 1
                PressableRow(
                    enabled = track != null,
                    onClick = { result.session.play { playTrackAt(index) } },
                    leadingContent = { TrackNumber(number) },
                    supportingContent = { Text(track?.artist.orEmpty(), maxLines = 1) },
                ) {
                    val title = track?.title?.ifBlank { stringResource(R.string.unknown_title) }
                    PagedRowTitle(index, title)
                }
            }
        }
    }
}

private fun MetadataSession.play(command: IPlaybackService.() -> Unit) {
    dispatch { PlaybackServiceFactory.instance(Application.instance).command() }
}
