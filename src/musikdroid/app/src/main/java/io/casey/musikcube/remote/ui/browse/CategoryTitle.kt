package io.casey.musikcube.remote.ui.browse

import androidx.annotation.StringRes
import androidx.compose.runtime.Composable
import androidx.compose.ui.res.stringResource
import io.casey.musikcube.remote.service.playback.impl.remote.Metadata
import io.casey.musikcube.remote.ui.appshell.DetailTitle
import io.casey.musikcube.remote.ui.metadata.MetadataQueryState
import io.casey.musikcube.remote.ui.metadata.metadataQuery

@Composable
internal fun CategoryTitle(
    endpointId: String,
    category: String,
    id: Long,
    title: String,
    subtitle: String,
    @StringRes fallback: Int,
) {
    val playlist = category == Metadata.Category.PLAYLISTS
    val label = if (playlist || title.isBlank()) {
        val refresh: ((Long) -> Boolean)? = if (playlist) { changed -> changed == id } else null
        val result = metadataQuery(endpointId, "detail-title", refresh) { getCategoryLabel(category, id) }
        if (result is MetadataQueryState.Loaded) result.rows.firstOrNull().orEmpty() else title
    } else title

    DetailTitle(label.ifBlank { stringResource(fallback) }, subtitle)
}
