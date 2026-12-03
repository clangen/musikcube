package io.casey.musikcube.remote.ui.albums

import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import io.casey.musikcube.remote.R
import io.casey.musikcube.remote.service.playback.impl.remote.Metadata
import io.casey.musikcube.remote.service.websocket.model.IAlbum
import io.casey.musikcube.remote.ui.metadata.PagedMetadataList
import io.casey.musikcube.remote.ui.shared.AlbumArtwork
import io.casey.musikcube.remote.ui.shared.PagedRowTitle
import io.casey.musikcube.remote.ui.shared.PressableRow
import io.casey.musikcube.remote.ui.shared.util.AlbumArtLookup
import io.casey.musikcube.remote.ui.shared.util.Size

@Composable
internal fun AlbumList(
    emptyMessage: Int,
    onAlbum: (String, IAlbum) -> Unit,
    endpointId: String? = null,
    artistId: Long? = null,
    filter: String = "",
) {
    PagedMetadataList(endpointId, emptyMessage, fetch = { offset, limit ->
        if (artistId == null) getAlbumPage(offset, limit, filter)
        else getAlbumPage(offset, limit, filter, Metadata.Category.ARTIST, artistId)
    }) { session, index, album ->
        val title = album?.name?.ifBlank { stringResource(R.string.unknown_album) }
        val artist = album?.run { albumArtist.ifBlank { this.artist } }.orEmpty()
        PressableRow(
            onClick = { if (album != null) { onAlbum(session.endpointId, album) } },
            enabled = album != null && album.id > 0,
            supportingContent = if (artist.isBlank()) null else ({ Text(artist) }),
            leadingContent = {
                val artwork = remember(album) { album?.let { AlbumArtLookup.getUrl(it, Size.Medium) } }
                AlbumArtwork(artwork, 40.dp)
            },
        ) { PagedRowTitle(index, title) }
    }
}
