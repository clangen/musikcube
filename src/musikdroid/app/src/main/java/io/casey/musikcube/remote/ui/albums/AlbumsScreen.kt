package io.casey.musikcube.remote.ui.albums

import androidx.compose.runtime.Composable
import io.casey.musikcube.remote.R
import io.casey.musikcube.remote.service.playback.impl.remote.Metadata
import io.casey.musikcube.remote.service.websocket.model.IAlbum
import io.casey.musikcube.remote.ui.browse.browseEmptyMessage
import io.casey.musikcube.remote.ui.navigation.Destination
import io.casey.musikcube.remote.ui.navigation.Router
import io.casey.musikcube.remote.ui.tracks.CategoryTracks

@Composable
internal fun AlbumsScreen(filter: String, onAlbum: (String, IAlbum) -> Unit) {
    AlbumList(browseEmptyMessage(filter, R.string.library_albums_empty), onAlbum, filter = filter)
}

@Composable
internal fun AlbumTracksScreen(endpointId: String, albumId: Long) {
    CategoryTracks(endpointId, Metadata.Category.ALBUM, albumId, R.string.library_album_tracks_empty)
}

internal fun Router.openAlbum(endpointId: String, album: IAlbum) =
    openDetail(Destination.Album(endpointId, album.id), album.name, album.albumArtist.ifBlank { album.artist })
