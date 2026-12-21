package io.casey.musikcube.remote.ui.playlists

import io.casey.musikcube.remote.ui.browse.CategoryList
import io.casey.musikcube.remote.ui.browse.browseEmptyMessage
import io.casey.musikcube.remote.ui.tracks.CategoryTracks

import androidx.compose.runtime.Composable
import io.casey.musikcube.remote.R
import io.casey.musikcube.remote.service.playback.impl.remote.Metadata
import io.casey.musikcube.remote.service.websocket.model.ICategoryValue

@Composable
internal fun PlaylistsScreen(filter: String, onPlaylist: (String, ICategoryValue) -> Unit) {
    CategoryList(
        Metadata.Category.PLAYLISTS, filter,
        browseEmptyMessage(filter, R.string.library_playlists_empty), R.string.library_playlist_untitled, onPlaylist,
    )
}

@Composable
internal fun PlaylistTracksScreen(libraryId: String, playlistId: Long) {
    CategoryTracks(libraryId, Metadata.Category.PLAYLISTS, playlistId, R.string.library_playlist_tracks_empty)
}
