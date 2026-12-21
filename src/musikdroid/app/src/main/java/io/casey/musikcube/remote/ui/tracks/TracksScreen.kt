package io.casey.musikcube.remote.ui.tracks

import androidx.compose.runtime.Composable
import io.casey.musikcube.remote.R
import io.casey.musikcube.remote.service.playback.impl.remote.Metadata
import io.casey.musikcube.remote.ui.browse.browseEmptyMessage

@Composable
internal fun TracksScreen(filter: String) {
    TrackList(null, browseEmptyMessage(filter, R.string.library_tracks_empty),
        count = { getTrackCount(filter) },
        load = { offset, limit -> getTracks(limit, offset, filter) },
        playTrackAt = { playAll(it, filter) },
    )
}

@Composable
internal fun CategoryTracks(endpointId: String, category: String, id: Long, emptyMessage: Int) {
    TrackList(endpointId, emptyMessage, albumNumbers = category == Metadata.Category.ALBUM,
        playlistId = id.takeIf { category == Metadata.Category.PLAYLISTS },
        count = { getTrackCountByCategory(category, id) },
        load = { offset, limit -> getTracksByCategory(category, id, limit, offset) },
        playTrackAt = { play(category, id, it) },
    )
}
