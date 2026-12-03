package io.casey.musikcube.remote.ui.browse

import androidx.annotation.StringRes
import androidx.compose.runtime.Composable
import androidx.compose.ui.res.stringResource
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
    val label = title.ifBlank {
        val result = metadataQuery(endpointId, "detail-title") { getCategoryLabel(category, id) }
        (result as? MetadataQueryState.Loaded)?.rows?.firstOrNull().orEmpty()
    }

    DetailTitle(label.ifBlank { stringResource(fallback) }, subtitle)
}
