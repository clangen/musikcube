package io.casey.musikcube.remote.ui.tracks

import io.casey.musikcube.remote.ui.browse.browseEmptyMessage
import io.casey.musikcube.remote.ui.shared.PagedList
import androidx.compose.foundation.layout.Column
import io.reactivex.Observable
import io.reactivex.schedulers.Schedulers
import io.reactivex.android.schedulers.AndroidSchedulers
import kotlinx.coroutines.Job
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import io.casey.musikcube.remote.ui.shared.PagedRowTitle
import io.casey.musikcube.remote.ui.shared.PressableRow

import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import kotlinx.coroutines.Dispatchers
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.unit.dp
import androidx.lifecycle.ViewModel
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import androidx.lifecycle.viewModelScope
import androidx.lifecycle.viewmodel.compose.viewModel
import io.casey.musikcube.remote.Application
import io.casey.musikcube.remote.R
import io.casey.musikcube.remote.service.playback.Playback
import io.casey.musikcube.remote.service.playback.PlaybackServiceFactory
import io.casey.musikcube.remote.service.playback.impl.streaming.db.OfflineTrack
import kotlinx.coroutines.flow.catch
import kotlinx.coroutines.flow.map

internal class OfflineTracksModel : ViewModel() {
    private val db = Application.appComponent.offlineDb()
    private var pendingPlay: Job? = null

    fun tracks(filter: String) = db.availableTrackIds(filter)
        .map { Result.success(OfflineIndex(it)) }
        .catch { emit(Result.failure(it)) }

    fun page(ids: List<String>, offset: Int, limit: Int): Observable<List<OfflineTrack>> =
        Observable.fromCallable { db.readTracks(ids.subList(offset, offset + limit)) }
            .subscribeOn(Schedulers.io()).observeOn(AndroidSchedulers.mainThread())

    fun play(ids: List<String>, index: Int) {
        pendingPlay?.cancel()
        pendingPlay = viewModelScope.launch {
            /* playback owns a complete snapshot so eviction or a later download
            cannot reorder skips after the user taps a track. */
            val tracks = withContext(Dispatchers.IO) {
                db.runInTransaction(java.util.concurrent.Callable { ids.chunked(500).flatMap(db::readTracks) })
            }
            val selected = tracks.indexOfFirst { it.externalId == ids[index] }
            if (selected < 0) { return@launch }
            val context = Application.instance
            Playback.select(context, Playback.Output.Phone, Playback.SwitchMode.Swap) { result ->
                if (result == Playback.SwitchResult.Selected) {
                    PlaybackServiceFactory.streaming(context).playOffline(tracks, selected)
                }
            }
        }
    }
}

/* a Room invalidation also refreshes metadata when the ordered ids stay the same. */
internal class OfflineIndex(val ids: List<String>)

@Composable
internal fun OfflineTracksScreen(filter: String) {
    val model = viewModel<OfflineTracksModel>()
    val filtered = remember(model, filter) { model.tracks(filter) }
    val result by filtered.collectAsStateWithLifecycle(initialValue = null)
    val tracks = result?.getOrNull()

    Box(Modifier.fillMaxSize(), contentAlignment = Alignment.Center) {
        when {
            result == null -> CircularProgressIndicator()
            tracks == null -> Text(stringResource(R.string.library_request_failed))
            tracks.ids.isEmpty() -> Text(stringResource(browseEmptyMessage(filter, R.string.library_offline_empty)))
            else -> Column(Modifier.fillMaxSize()) {
                Text(
                    stringResource(R.string.library_offline_play),
                    style = MaterialTheme.typography.titleMedium,
                    modifier = Modifier.padding(horizontal = 16.dp, vertical = 12.dp)
                        .semantics { heading() },
                )
                PagedList(tracks.ids.size, 0, tracks, R.string.library_request_failed,
                    load = { offset, limit -> model.page(tracks.ids, offset, limit) },
                ) { index, track ->
                    PressableRow(
                        enabled = track != null,
                        onClick = { model.play(tracks.ids, index) },
                        leadingContent = { TrackNumber(index + 1) },
                        supportingContent = {
                            Text(listOfNotNull(track?.artist, track?.album).filter { it.isNotBlank() }.joinToString(" · "))
                        },
                    ) {
                        PagedRowTitle(index, track?.title?.ifBlank { stringResource(R.string.unknown_title) })
                    }
                }
            }
        }
    }
}
