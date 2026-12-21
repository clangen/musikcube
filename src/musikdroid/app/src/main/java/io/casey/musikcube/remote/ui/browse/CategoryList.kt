package io.casey.musikcube.remote.ui.browse

import androidx.compose.runtime.Composable
import androidx.compose.ui.res.stringResource
import io.casey.musikcube.remote.service.playback.impl.remote.Metadata
import io.casey.musikcube.remote.service.websocket.model.ICategoryValue
import io.casey.musikcube.remote.ui.metadata.PagedMetadataList
import io.casey.musikcube.remote.ui.shared.PagedRowTitle
import io.casey.musikcube.remote.ui.shared.PressableRow

@Composable
internal fun CategoryList(
    category: String,
    filter: String,
    emptyMessage: Int,
    untitled: Int,
    onSelect: (String, ICategoryValue) -> Unit,
) {
    PagedMetadataList(null, emptyMessage, playlists = category == Metadata.Category.PLAYLISTS, fetch = { offset, limit ->
        getCategoryPage(category, offset, limit, filter)
    }) { session, index, item ->
        PressableRow(
            onClick = { if (item != null) { onSelect(session.endpointId, item) } },
            enabled = item != null && item.id > 0,
        ) {
            PagedRowTitle(index, item?.value?.ifBlank { stringResource(untitled) })
        }
    }
}
