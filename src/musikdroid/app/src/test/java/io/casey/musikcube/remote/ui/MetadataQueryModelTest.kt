package io.casey.musikcube.remote.ui

import io.casey.musikcube.remote.ui.metadata.MetadataQueryModel
import io.casey.musikcube.remote.ui.metadata.MetadataQueryState
import io.casey.musikcube.remote.ui.metadata.endpointId

import androidx.lifecycle.ViewModelProvider
import androidx.lifecycle.ViewModelStore
import androidx.lifecycle.viewmodel.initializer
import androidx.lifecycle.viewmodel.viewModelFactory
import io.casey.musikcube.remote.service.websocket.model.IMetadataProxy
import io.casey.musikcube.remote.service.websocket.model.IMetadataProxy.State
import io.reactivex.subjects.PublishSubject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotSame
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertSame
import org.junit.Assert.assertTrue
import org.junit.Test
import java.lang.reflect.Proxy
import java.net.URI

class MetadataQueryModelTest {
    @Test
    fun endpointIdsNormalizeHostCaseAndExcludeCredentials() {
        val original = URI("wss://music.example:7905")
        assertEquals(original.endpointId(), URI("wss://user:secret@MUSIC.EXAMPLE:7905").endpointId())
        assertNotEquals(original.endpointId(), URI("wss://music.example:7906").endpointId())
        assertNotEquals(original.endpointId(), URI("ws://music.example:7905").endpointId())
    }

    @Test
    fun restoredDetailQueriesOnlyItsOriginAndDropsLateResults() {
        val library = Library()
        val model = MetadataQueryModel(library.metadata, { library.endpoint }, "original") { library.rows }
        library.connect("other")
        assertSame(MetadataQueryState.DifferentEndpoint, model.state())
        assertFalse(library.rows.hasObservers())

        library.disconnect()
        library.connect("original")
        assertSame(MetadataQueryState.Loading, model.state())
        assertTrue(library.rows.hasObservers())
        library.rows.onNext(listOf(42))
        val original = (model.state() as MetadataQueryState.Loaded).session
        var commands = 0
        original.dispatch { commands++ }

        library.disconnect()
        assertFalse(library.rows.hasObservers())
        assertSame(MetadataQueryState.Offline, model.state())
        library.rows.onNext(listOf(99))
        library.connect("original")
        original.dispatch { commands++ }
        original.observe<Int> { error("late page request") }.test().assertComplete().assertNoErrors()
        assertEquals(1, commands)
        assertSame(MetadataQueryState.Loading, model.state())
        library.rows.onNext(listOf(17))
        val replacement = model.state() as MetadataQueryState.Loaded
        assertNotSame(original, replacement.session)
        assertEquals(listOf(17), replacement.rows)
    }

    @Test
    fun keepingTheEntryRetainsTheRequestAndRemovingItReleasesTheClient() {
        val library = Library()
        val store = ViewModelStore()
        val factory = viewModelFactory {
            initializer {
                MetadataQueryModel(library.metadata, { library.endpoint }, null) { library.rows }
            }
        }

        val model = ViewModelProvider.create(store, factory)[MetadataQueryModel::class]
        library.connect("original")
        assertSame(MetadataQueryState.Loading, model.state())
        assertTrue(library.rows.hasObservers())
        assertSame(model, ViewModelProvider.create(store, factory)[MetadataQueryModel::class])
        assertEquals(1, library.attachments)
        library.rows.onNext(listOf(42))
        assertEquals(listOf(42), (model.state() as MetadataQueryState.Loaded).rows)

        store.clear()
        assertFalse(library.rows.hasObservers())
        assertFalse(library.states.hasObservers())
        assertEquals(1, library.destructions)
    }

    private class Library {
        val states = PublishSubject.create<Pair<State, State>>()
        val rows = PublishSubject.create<List<Int>>()
        var endpoint: String? = null
        var attachments = 0
        var destructions = 0

        val metadata = Proxy.newProxyInstance(
            IMetadataProxy::class.java.classLoader, arrayOf(IMetadataProxy::class.java),
        ) { _, method, _ ->
            when (method.name) {
                "observeState" -> states
                "attach" -> { attachments++; null }
                "destroy" -> { destructions++; null }
                else -> error("Unexpected metadata call ${method.name}")
            }
        } as IMetadataProxy

        fun connect(value: String) {
            endpoint = value
            states.onNext(State.Connected to State.Disconnected)
        }

        fun disconnect() {
            endpoint = null
            states.onNext(State.Disconnected to State.Connected)
        }
    }
}
