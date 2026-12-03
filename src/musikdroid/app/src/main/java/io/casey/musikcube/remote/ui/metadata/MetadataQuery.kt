package io.casey.musikcube.remote.ui.metadata

import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewmodel.compose.viewModel
import io.casey.musikcube.remote.Application
import io.casey.musikcube.remote.service.websocket.model.IMetadataProxy
import io.reactivex.Observable
import io.reactivex.subjects.BehaviorSubject
import java.net.URI
import java.util.Locale
import java.util.UUID

/* library row ids are local to a server. use the authenticated socket, since the
saved settings may already describe the next server. */
internal fun URI.endpointId(): String {
    val address = rawAuthority.substringAfterLast('@').lowercase(Locale.ROOT)
    val endpoint = "${scheme.lowercase(Locale.ROOT)}://$address"
    return UUID.nameUUIDFromBytes(endpoint.toByteArray(Charsets.UTF_8)).toString()
}

/* the state a screen renders for one query. a loaded result carries its session so subsequent
commands use the connection that produced it. */
internal sealed interface MetadataQueryState<out T> {
    data object Loading : MetadataQueryState<Nothing>
    data object Offline : MetadataQueryState<Nothing>
    data object DifferentEndpoint : MetadataQueryState<Nothing>
    data class Failed(val retry: () -> Unit) : MetadataQueryState<Nothing>
    data class Loaded<T>(val session: MetadataSession, val rows: List<T>) : MetadataQueryState<T>
}

/* scopes reads and commands to one authenticated connection. reconnecting to the same
endpoint creates a new session because callbacks can still refer to earlier results. */
internal class MetadataSession(val endpointId: String) {
    /* `close()` emits once. `takeUntil()` cancels pending subscriptions, and the subject
    replays that signal to prevent a later subscription from starting its request. */
    private val ended = BehaviorSubject.create<Unit>()

    fun dispatch(command: () -> Unit) {
        if (!ended.hasValue()) { command() }
    }

    fun <T : Any> observe(request: () -> Observable<T>): Observable<T> =
        Observable.defer(request).takeUntil(ended)

    fun close() {
        ended.onNext(Unit)
    }
}

/* retains the metadata client across recomposition and selects a SessionQuery when the
connection can serve the requested endpoint. top-level queries accept any endpoint. */
internal class MetadataQueryModel<T>(
    private val metadata: IMetadataProxy,
    currentEndpointId: () -> String?,
    private val requiredEndpointId: String?,
    private val query: IMetadataProxy.() -> Observable<List<T>>,
) : ViewModel() {
    private var model by mutableStateOf<SessionQuery<T>?>(null)
    private var unavailable by mutableStateOf<MetadataQueryState<Nothing>>(MetadataQueryState.Loading)

    /* keep listening after a query succeeds or fails so a later reconnect can replace it. */
    private val connection = metadata.observeState().map { it.first }.distinctUntilChanged().subscribe { state ->
        /* cancel the old session before publishing a replacement or an unavailable state. */
        model?.close()
        model = null

        val endpoint = if (state == IMetadataProxy.State.Connected) currentEndpointId() else null
        when {
            state == IMetadataProxy.State.Connecting -> unavailable = MetadataQueryState.Loading
            endpoint == null -> unavailable = MetadataQueryState.Offline
            requiredEndpointId != null && requiredEndpointId != endpoint -> unavailable = MetadataQueryState.DifferentEndpoint
            /* bind the caller’s query lambda to this metadata proxy. `SessionQuery.state()`
            starts it on the first read. */
            else -> model = SessionQuery(MetadataSession(endpoint)) { metadata.query() }
        }
    }

    init { metadata.attach() }

    fun state(): MetadataQueryState<T> = model?.state() ?: unavailable

    override fun onCleared() {
        connection.dispose()
        model?.close()
        metadata.destroy()
    }
}

/* owns one query result for one session. compose tracks reads of result, so a reply
redraws the screen without starting the query again. */
private class SessionQuery<T>(
    private val session: MetadataSession,
    private val query: () -> Observable<List<T>>,
) {
    private var result by mutableStateOf<MetadataQueryState<T>?>(null)

    fun state(): MetadataQueryState<T> {
        if (result == null) { load() }
        return checkNotNull(result)
    }

    private fun load() {
        if (result == MetadataQueryState.Loading) { return }
        result = MetadataQueryState.Loading
        session.observe(query).subscribe(
            { rows -> result = MetadataQueryState.Loaded(session, rows) },
            { result = MetadataQueryState.Failed(::load) },
        )
    }

    fun close() = session.close()
}

/* the same owner and key reuse the query and its original lambda across recompositions.
use a different owner or key when the query inputs change. */
@Composable
internal fun <T> metadataQuery(
    endpointId: String? = null,
    key: String = "rows",
    query: IMetadataProxy.() -> Observable<List<T>>,
): MetadataQueryState<T> {
    val owner = viewModel<MetadataQueryModel<T>>(key = key) {
        val app = Application.appComponent
        val socket = app.webSocketService()
        MetadataQueryModel(app.metadataProxy(), { socket.connectedEndpoint?.endpointId() }, endpointId, query)
    }
    return owner.state()
}
