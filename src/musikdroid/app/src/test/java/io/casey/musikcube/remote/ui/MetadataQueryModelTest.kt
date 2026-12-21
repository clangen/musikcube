package io.casey.musikcube.remote.ui

import kotlinx.coroutines.*
import kotlinx.coroutines.flow.*
import kotlinx.coroutines.test.*
import org.junit.After
import org.junit.Before
import io.casey.musikcube.remote.ui.metadata.MetadataQueryModel
import io.casey.musikcube.remote.ui.metadata.MetadataQueryState
import io.casey.musikcube.remote.ui.navigation.Destination

import androidx.lifecycle.ViewModelProvider
import androidx.lifecycle.ViewModelStore
import androidx.lifecycle.viewmodel.initializer
import androidx.lifecycle.viewmodel.viewModelFactory
import io.casey.musikcube.remote.service.websocket.model.IMetadataProxy
import io.casey.musikcube.remote.service.websocket.model.IMetadataProxy.State
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotSame
import org.junit.Assert.assertSame
import org.junit.Assert.assertTrue
import org.junit.Test
import java.lang.reflect.Proxy

@OptIn(ExperimentalCoroutinesApi::class)
class MetadataQueryModelTest {
    @Before fun setupDispatcher() = Dispatchers.setMain(UnconfinedTestDispatcher())
    @After fun resetDispatcher() = Dispatchers.resetMain()

    @Test
    fun legacyAddressUriRestoresWithoutQueryingTheCurrentLibrary() {
        val oldUri = "musikcube://app/libraries/20226e52-3a2d-32a6-85d2-7380051501ad/albums/42"
        val saved = Destination.resolve(oldUri) as Destination.Album
        val library = Library()
        val model = MetadataQueryModel(library.metadata, { library.id }, saved.libraryId) { library.rows.first() }

        library.connect("20226e52-3a2d-42a6-85d2-7380051501ad")
        assertSame(MetadataQueryState.DifferentLibrary, model.state())
        assertEquals(0, library.rows.subscriptionCount.value)
    }

    @Test
    fun restoredDetailQueriesOnlyItsOriginAndDropsLateResults() {
        val library = Library()
        val model = MetadataQueryModel(library.metadata, { library.id }, "original") { library.rows.first() }
        library.connect("other")
        assertSame(MetadataQueryState.DifferentLibrary, model.state())
        assertFalse(library.rows.subscriptionCount.value > 0)

        library.disconnect()
        library.connect("original")
        assertSame(MetadataQueryState.Loading, model.state())
        assertTrue(library.rows.subscriptionCount.value > 0)
        library.rows.tryEmit(listOf(42))
        val original = (model.state() as MetadataQueryState.Loaded).session
        var commands = 0
        original.dispatch { commands++ }

        library.disconnect()
        assertFalse(library.rows.subscriptionCount.value > 0)
        assertSame(MetadataQueryState.Offline, model.state())
        library.rows.tryEmit(listOf(99))
        library.connect("original")
        original.dispatch { commands++ }
        runBlocking {
            try {
                original.read<Unit> { error("late page request") }
                error("closed session accepted request")
            } catch (_: CancellationException) {
                /* a closed session cancels before starting another read. */
            }
        }
        assertEquals(1, commands)
        assertSame(MetadataQueryState.Loading, model.state())
        library.rows.tryEmit(listOf(17))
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
                MetadataQueryModel(library.metadata, { library.id }, null) { library.rows.first() }
            }
        }

        val model = ViewModelProvider.create(store, factory)[MetadataQueryModel::class]
        library.connect("original")
        assertSame(MetadataQueryState.Loading, model.state())
        assertTrue(library.rows.subscriptionCount.value > 0)
        assertSame(model, ViewModelProvider.create(store, factory)[MetadataQueryModel::class])
        assertEquals(1, library.attachments)
        library.rows.tryEmit(listOf(42))
        assertEquals(listOf(42), (model.state() as MetadataQueryState.Loaded).rows)

        store.clear()
        assertFalse(library.rows.subscriptionCount.value > 0)
        assertFalse(library.states.subscriptionCount.value > 0)
        assertEquals(1, library.destructions)
    }

    @Test
    fun playlistChangesRetireOnlyMatchingResults() {
        val library = Library()
        val model = MetadataQueryModel(library.metadata, { library.id }, "original", { it == 7L }) {
            library.rows.first()
        }
        library.connect("original")
        assertSame(MetadataQueryState.Loading, model.state())
        library.rows.tryEmit(listOf(1))
        val original = model.state() as MetadataQueryState.Loaded
        library.changes.tryEmit(9)
        assertSame(original, model.state())
        library.changes.tryEmit(7)
        original.session.dispatch { error("retired playlist accepted a command") }
        assertSame(MetadataQueryState.Loading, model.state())
        library.rows.tryEmit(emptyList())
        assertTrue((model.state() as MetadataQueryState.Loaded).rows.isEmpty())
        library.disconnect()
        library.changes.tryEmit(7)
        assertSame(MetadataQueryState.Offline, model.state())
    }

    private class Library {
        val changes = MutableSharedFlow<Long>(extraBufferCapacity = 1)
        val states = MutableSharedFlow<Pair<State, State>>(extraBufferCapacity = 8)
        val rows = MutableSharedFlow<List<Int>>(extraBufferCapacity = 1)
        var id: String? = null
        var attachments = 0
        var destructions = 0

        val metadata = Proxy.newProxyInstance(
            IMetadataProxy::class.java.classLoader, arrayOf(IMetadataProxy::class.java),
        ) { _, method, _ ->
            when (method.name) {
                "observeState" -> states
                "observePlaylistChanges" -> changes
                "attach" -> { attachments++; null }
                "destroy" -> { destructions++; null }
                else -> error("Unexpected metadata call ${method.name}")
            }
        } as IMetadataProxy

        fun connect(value: String) {
            id = value
            states.tryEmit(State.Connected to State.Disconnected)
        }

        fun disconnect() {
            id = null
            states.tryEmit(State.Disconnected to State.Connected)
        }
    }
}
