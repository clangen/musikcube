package io.casey.musikcube.remote.ui.albums

import androidx.compose.runtime.Composable
import androidx.compose.ui.res.stringResource
import io.casey.musikcube.remote.R
import io.casey.musikcube.remote.service.playback.impl.remote.Metadata
import io.casey.musikcube.remote.ui.appshell.DetailTitle
import io.casey.musikcube.remote.ui.metadata.MetadataQueryState
import io.casey.musikcube.remote.ui.metadata.metadataQuery

@Composable
internal fun AlbumTitle(endpointId: String, albumId: Long, title: String, subtitle: String) {
    val track = if (title.isBlank() || subtitle.isBlank()) {
        val result = metadataQuery(endpointId, "detail-title") {
            getTracksByCategory(Metadata.Category.ALBUM, albumId, limit = 1, offset = 0)
        }
        (result as? MetadataQueryState.Loaded)?.rows?.firstOrNull()
    } else {
        null
    }

    DetailTitle(
        title = title.ifBlank { track?.album.orEmpty() }.ifBlank { stringResource(R.string.unknown_album) },
        subtitle = subtitle.ifBlank { track?.run { albumArtist.ifBlank { artist } }.orEmpty() },
    )
}
