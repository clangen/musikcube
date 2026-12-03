package io.casey.musikcube.remote.ui.artists

import io.casey.musikcube.remote.ui.albums.AlbumList
import io.casey.musikcube.remote.ui.browse.CategoryList
import io.casey.musikcube.remote.ui.browse.browseEmptyMessage

import androidx.compose.runtime.Composable
import io.casey.musikcube.remote.R
import io.casey.musikcube.remote.service.playback.impl.remote.Metadata
import io.casey.musikcube.remote.service.websocket.model.ICategoryValue
import io.casey.musikcube.remote.service.websocket.model.IAlbum

@Composable
internal fun ArtistsScreen(filter: String, onArtist: (String, ICategoryValue) -> Unit) {
    CategoryList(
        Metadata.Category.ARTIST, filter,
        browseEmptyMessage(filter, R.string.library_artists_empty), R.string.unknown_artist, onArtist,
    )
}

@Composable
internal fun ArtistAlbumsScreen(endpointId: String, artistId: Long, onAlbum: (String, IAlbum) -> Unit) {
    AlbumList(
        R.string.library_artist_albums_empty,
        onAlbum, endpointId, artistId,
    )
}
