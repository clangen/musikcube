package io.casey.musikcube.remote.ui.metadata

import androidx.annotation.StringRes
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import io.casey.musikcube.remote.R

/* renders the current query state. each slot owns its layout so a screen can
replace a centered status message with its own presentation. */
@Composable
internal fun <T> MetadataQueryView(
    state: MetadataQueryState<T>,
    @StringRes emptyMessage: Int = R.string.metadata_query_empty,
    loading: @Composable () -> Unit = { QueryStatus { CircularProgressIndicator() } },
    offline: @Composable () -> Unit = { QueryStatus { Text(stringResource(R.string.library_disconnected)) } },
    differentEndpoint: @Composable () -> Unit = { QueryStatus { Text(stringResource(R.string.library_server_changed)) } },
    failed: @Composable (retry: () -> Unit) -> Unit = { retry ->
        QueryStatus {
            Column(horizontalAlignment = Alignment.CenterHorizontally) {
                Text(stringResource(R.string.library_request_failed))
                TextButton(onClick = retry) { Text(stringResource(R.string.library_retry)) }
            }
        }
    },
    empty: @Composable () -> Unit = { QueryStatus { Text(stringResource(emptyMessage)) } },
    loaded: @Composable (MetadataQueryState.Loaded<T>) -> Unit,
) {
    when (state) {
        MetadataQueryState.Loading -> loading()
        MetadataQueryState.Offline -> offline()
        MetadataQueryState.DifferentEndpoint -> differentEndpoint()
        is MetadataQueryState.Failed -> failed(state.retry)
        is MetadataQueryState.Loaded -> if (state.rows.isEmpty()) { empty() } else { loaded(state) }
    }
}

@Composable
private fun QueryStatus(content: @Composable () -> Unit) {
    Box(Modifier.fillMaxSize().padding(16.dp), contentAlignment = Alignment.Center) {
        content()
    }
}
