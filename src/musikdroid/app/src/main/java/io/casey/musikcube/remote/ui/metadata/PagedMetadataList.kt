package io.casey.musikcube.remote.ui.metadata

import androidx.compose.runtime.Composable
import androidx.compose.runtime.key
import io.casey.musikcube.remote.R
import io.casey.musikcube.remote.service.websocket.model.IMetadataProxy
import io.casey.musikcube.remote.service.websocket.model.MetadataPage
import io.casey.musikcube.remote.ui.shared.PAGE_SIZE
import io.casey.musikcube.remote.ui.shared.PagedList
import io.reactivex.Observable

/* keep the first page from the query that established the list length. later
pages use the same metadata session so disconnecting cancels outstanding work. */
@Composable
internal fun <T> PagedMetadataList(
    endpointId: String?,
    emptyMessage: Int,
    fetch: IMetadataProxy.(offset: Int, limit: Int) -> Observable<MetadataPage<T>>,
    row: @Composable (MetadataSession, Int, T?) -> Unit,
) {
    val state = metadataQuery(endpointId, "paged-list") {
        fetch(0, PAGE_SIZE).map { first ->
            require(first.total >= 0 && first.items.size == minOf(first.total, PAGE_SIZE))
            if (first.total == 0) emptyList() else listOf(first to this)
        }
    }
    MetadataQueryView(state, emptyMessage) { result ->
        val (first, proxy) = result.rows.single()
        key(result.session) {
            PagedList(first.total, 0, result.session, R.string.library_request_failed, first.items,
                load = { offset, limit ->
                    result.session.observe { proxy.fetch(offset, limit).map { it.items } }
                },
            ) { index, item -> row(result.session, index, item) }
        }
    }
}
