package io.casey.musikcube.remote.ui

import io.casey.musikcube.remote.ui.navigation.Destination
import io.casey.musikcube.remote.ui.navigation.Router

import org.junit.Assert.*
import org.junit.Test

class RouterTest {
    private val router = Router()
    private val history get() = router.entries
    private val album = Destination.Album("server-a", 42)

    @Test fun settingsAndQueueReturnToTheExactVisit() {
        router.open(Destination.Albums)
        router.open(album)
        val origin = history.toList()
        router.open(Destination.Queue)
        router.open(Destination.Settings)
        router.back()
        assertEquals(Destination.Queue, history.last().destination)
        router.back()
        assertEquals(origin, history)
        router.back()
        router.back()
        router.back()
        assertEquals(listOf(origin.first()), history)
    }

    @Test fun legacyNowPlayingUriOpensTheCanonicalQueueAndBackReturnsToTheOrigin() {
        router.open(album)
        val origin = history.toList()
        assertTrue(router.openUri("musikcube://app/playback/now-playing"))
        assertEquals(Destination.Queue, history.last().destination)
        assertEquals("musikcube://app/playback/queue", history.last().destination.uri)
        val queue = history.last()
        router.open(Destination.Queue)
        assertEquals(queue, history.last())
        router.back()
        assertEquals(origin, history)
    }

    @Test fun invalidUrisLeaveAllLayersAlone() {
        router.open(Destination.Queue)
        val before = history.toList()
        for (uri in listOf(
            "musikcube://app/unknown",
            "musikcube://app/connection",
            album.uri + "?id=1",
            album.uri.replace("server-a", ".."),
            album.uri.replace("42", "0"),
            album.uri.replace("42", "042"),
            album.uri.replace("42", "9223372036854775808"),
        )) {
            assertFalse(uri, router.openUri(uri))
            assertEquals(before, history)
        }
    }

    @Test fun restoringAnAlbumUriRetainsItsLibraryAndVisitIdentity() {
        router.openUri(album.uri)
        val firstVisit = history.last()
        router.open(Destination.Album("server-b", 42))
        router.openUri(album.uri)
        assertEquals(album, history.last().destination)
        assertNotEquals(firstVisit.id, history.last().id)
        router.back()
        assertEquals(Destination.Album("server-b", 42), history.last().destination)
        router.back()
        assertEquals(firstVisit, history.last())
    }

    @Test fun selectingBaseDiscardsCoveredLayers() {
        router.open(Destination.Albums)
        val browse = history.last()
        router.open(album)
        router.open(Destination.Queue)
        router.open(Destination.Albums)
        assertEquals(browse, history.last())
        router.back()
        assertEquals(listOf(Destination.Home), history.map { it.destination })
    }

    @Test fun browseSwitchesCategoryWithoutAddingBackSteps() {
        router.open(Destination.Albums)
        val visit = history.last().id
        router.open(Destination.Artists)
        assertEquals(visit, history.last().id)
        router.open(Destination.Albums)
        router.open(Destination.Artists)
        router.back()
        assertEquals(listOf(Destination.Home), history.map { it.destination })
        assertEquals(Destination.Home, history.last().destination)
    }

    @Test fun searchEncodesItsQueryAndRestoresTheResultOrigin() {
        val search = Destination.Search("Björk + AC/DC & 100%")
        assertEquals(search, Destination.resolve(search.uri))
        assertNull(Destination.resolve("musikcube://app/browse/search?q=%XX"))
        router.openUri(search.uri)
        val result = history.last()
        assertEquals(Destination.Albums, result.destination)
        assertEquals(search.query, result.filter)
        router.open(album)
        router.back()
        assertEquals(result, history.last())
        router.open(Destination.Tracks)
        assertEquals(search.query, router.searchQuery)
        router.back()
        assertNull(history.last().filter)
        router.back()
        assertEquals(Destination.Home, history.last().destination)
    }

    @Test fun repeatedNotificationDoesNotDuplicateOrReplacePlayback() {
        router.open(Destination.Queue)
        val before = history.toList()
        router.openUri("musikcube://app/playback/now-playing")
        router.openUri("musikcube://app/playback/now-playing")
        assertEquals(before, history)
    }
}
