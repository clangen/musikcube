package io.casey.musikcube.remote.ui.metadata

import androidx.compose.runtime.Composable
import androidx.compose.runtime.key
import io.casey.musikcube.remote.R
import io.casey.musikcube.remote.service.websocket.model.IMetadataProxy
import io.casey.musikcube.remote.service.websocket.model.MetadataPage
import io.casey.musikcube.remote.ui.shared.PagedRows
import io.casey.musikcube.remote.ui.shared.PAGE_SIZE
import io.casey.musikcube.remote.ui.shared.PagedList

/* keep the first page from the query that established the list length. later
pages use the same metadata session so disconnecting cancels outstanding work. */
@Composable
internal fun <T> PagedMetadataList(
    endpointId: String?,
    emptyMessage: Int,
    playlists: Boolean = false,
    fetch: suspend IMetadataProxy.(offset: Int, limit: Int) -> MetadataPage<T>,
    row: @Composable (MetadataSession, Int, T?) -> Unit,
) {
    val refresh: ((Long) -> Boolean)? = if (playlists) { _ -> true } else null
    val state = metadataQuery(endpointId, "paged-list", refresh) {
        fetch(0, PAGE_SIZE).let { first ->
            require(first.total >= 0 && first.items.size == minOf(first.total, PAGE_SIZE))
            if (first.total == 0) emptyList() else listOf(Triple(first.total, PagedRows(first.items), this))
        }
    }
    MetadataQueryView(state, emptyMessage) { result ->
        val (total, rows, proxy) = result.rows.single()
        key(result.session) {
            PagedList(total, 0, result.session, R.string.library_request_failed, rows,
                load = { offset, limit ->
                    result.session.read { proxy.fetch(offset, limit).items }
                },
            ) { index, item -> row(result.session, index, item) }
        }
    }
}
