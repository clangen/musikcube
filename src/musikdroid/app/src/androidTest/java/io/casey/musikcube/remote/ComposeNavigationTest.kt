package io.casey.musikcube.remote

import android.app.SearchManager
import android.content.Context
import android.content.Intent
import android.graphics.Bitmap
import androidx.compose.ui.graphics.toPixelMap
import com.bumptech.glide.Glide
import java.io.ByteArrayOutputStream
import okio.Buffer
import androidx.compose.ui.semantics.SemanticsActions
import androidx.compose.ui.semantics.SemanticsProperties
import androidx.compose.ui.test.*
import androidx.compose.ui.test.junit4.v2.createEmptyComposeRule
import androidx.test.core.app.ActivityScenario
import androidx.test.platform.app.InstrumentationRegistry
import io.casey.musikcube.remote.ui.home.activity.MainActivity
import io.casey.musikcube.remote.ui.settings.constants.Prefs
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import okhttp3.WebSocket
import okhttp3.WebSocketListener
import okhttp3.mockwebserver.MockResponse
import okhttp3.mockwebserver.MockWebServer
import org.json.JSONArray
import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import java.util.concurrent.TimeUnit
import java.util.concurrent.LinkedBlockingQueue
import java.util.concurrent.atomic.AtomicInteger

class ComposeNavigationTest {
    @get:Rule val ui = createEmptyComposeRule()

    @Test fun settingsPreselectsTheActiveConnectionProfile() = withLibrary { _, _ ->
        val prefs = InstrumentationRegistry.getInstrumentation().targetContext
            .getSharedPreferences(Prefs.NAME, Context.MODE_PRIVATE)
        val dao = Application.appComponent.connectionsDb().connectionsDao()
        val profile = io.casey.musikcube.remote.ui.settings.model.Connection().apply {
            name = "Active test server"
            hostname = prefs.getString(Prefs.Key.ADDRESS, "")!!
            wssPort = prefs.getInt(Prefs.Key.MAIN_PORT, Prefs.Default.MAIN_PORT)
            httpPort = prefs.getInt(Prefs.Key.AUDIO_PORT, Prefs.Default.AUDIO_PORT)
            password = prefs.getString(Prefs.Key.PASSWORD, "").orEmpty()
            ssl = false
        }
        dao.insert(profile)
        try {
            ui.onNodeWithContentDescription("settings").performClick()
            awaitText("Profile: Active test server").assertExists()
            ui.onNodeWithContentDescription("Back").performClick()

            profile.name = "Second test server"
            dao.insert(profile)
            ui.onNodeWithContentDescription("settings").performClick()
            awaitText("Connection profiles").performScrollTo().performClick()
            awaitText(profile.name).performClick()
            ui.onNode(hasText("save") and !hasContentDescription("Save profile ${profile.name}")).performClick()
            ui.onNodeWithContentDescription("settings").performClick()
            awaitText("Profile: Second test server").assertExists()
        } finally {
            dao.delete("Active test server")
            dao.delete("Second test server")
        }
    }

    @Test fun accentHueSurvivesRelaunchAndResetsToGreen() {
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val prefs = context.getSharedPreferences(Prefs.NAME, Context.MODE_PRIVATE)
        val previous = prefs.all[Prefs.Key.ACCENT_HUE] as? Int
        try {
            prefs.edit().remove(Prefs.Key.ACCENT_HUE).apply()
            ActivityScenario.launch(MainActivity::class.java).use {
                ui.onNodeWithContentDescription("settings").performClick()
                ui.onNodeWithText("reset").performScrollTo().assertIsNotEnabled()
                ui.onNodeWithContentDescription("accent hue")
                    .performSemanticsAction(SemanticsActions.SetProgress) { set -> set(225f) }
                ui.onNodeWithText("225°").performScrollTo().assertIsDisplayed()
                assertEquals(225, prefs.getInt(Prefs.Key.ACCENT_HUE, -1))
            }
            ActivityScenario.launch(MainActivity::class.java).use {
                ui.onNodeWithContentDescription("settings").performClick()
                ui.onNodeWithText("225°").performScrollTo().assertIsDisplayed()
                awaitText("reset").performClick()
                ui.onNodeWithText("reset").performScrollTo().assertIsNotEnabled()
                assertEquals(Prefs.Default.ACCENT_HUE, prefs.getInt(Prefs.Key.ACCENT_HUE, -1))
            }
        } finally {
            val edit = prefs.edit()
            if (previous == null) edit.remove(Prefs.Key.ACCENT_HUE) else edit.putInt(Prefs.Key.ACCENT_HUE, previous)
            edit.apply()
        }
    }

    @Test fun toolbarFilterFollowsTheSelectedTabAndSurvivesRotation() = withLibrary { _, scenario ->
        ui.onNodeWithText("Albums").performClick()
        ui.onNodeWithContentDescription("Search", ignoreCase = true).performClick()
        ui.onNode(hasSetTextAction()).performTextInput("A+B / live")
        awaitText("Filtered record").assertIsDisplayed()
        ui.onNodeWithText("Artists").performClick()
        awaitText("Filtered artist").assertIsDisplayed()
        scenario.recreate()
        awaitText("Filtered artist").assertIsDisplayed()
        ui.onNode(hasSetTextAction()).assertTextContains("A+B / live")
        ui.onNodeWithContentDescription("Back").performClick()
        ui.onNode(hasSetTextAction()).assertDoesNotExist()
        ui.onNodeWithText("Albums").performClick()
        awaitText("Browse record 0").assertIsDisplayed()
    }

    @Test fun homeShortcutsStayLevelDuringBrowseNavigation() = withLibrary { _, scenario ->
        val shortcut = ui.onNode(hasText("Albums") and hasClickAction() and
            SemanticsMatcher.keyNotDefined(SemanticsProperties.Selected))
        val top = shortcut.fetchSemanticsNode().boundsInRoot.top
        fun buttonTop() = ui.onNodeWithText("prev", ignoreCase = true).fetchSemanticsNode().boundsInRoot.top
        val homeButton = buttonTop()
        fun sample(): Float {
            ui.mainClock.advanceTimeBy(96)
            assertEquals(top, shortcut.fetchSemanticsNode().boundsInRoot.top, 1f)
            return buttonTop()
        }
        ui.mainClock.autoAdvance = false
        try {
            shortcut.performClick()
            val closing = sample()
            ui.mainClock.advanceTimeBy(600)
            val compactButton = buttonTop()
            assertTrue("transport should be moving down: $homeButton, $closing, $compactButton",
                closing > homeButton + 1 && closing < compactButton - 1)
            scenario.onActivity { it.onBackPressedDispatcher.onBackPressed() }
            val opening = sample()
            assertTrue("transport should be moving up: $compactButton, $opening, $homeButton",
                opening < compactButton - 1 && opening > homeButton + 1)
        } finally {
            ui.mainClock.autoAdvance = true
        }
    }

    @Test fun homeArtworkFlipsToQueueAndReturnsInOneBackPress() = withLibrary { _, scenario ->
        val artwork = ui.onNodeWithContentDescription("Queue")
        artwork.assertHasClickAction()
        val homeShortcut = ui.onNodeWithText("Artists")
        val homeWidth = homeShortcut.fetchSemanticsNode().boundsInRoot.width
        ui.mainClock.autoAdvance = false
        try {
            artwork.performClick()
            val opening = transitionWidths(hasText("Queue"))
            val queue = ui.onNodeWithText("Queue")
            queue.assertIsDisplayed()
            val queueWidth = queue.fetchSemanticsNode().boundsInRoot.width
            assertTrue("incoming Queue should widen during the flip: $opening",
                opening.any { it > 0f && it < queueWidth * 0.9f })

            scenario.onActivity { it.onBackPressedDispatcher.onBackPressed() }
            val returning = transitionWidths(hasText("Artists"))
            artwork.assertIsDisplayed()
            assertTrue("returning Home should widen during the flip: $returning",
                returning.any { it > 0f && it < homeWidth * 0.9f })
            assertEquals(homeWidth, homeShortcut.fetchSemanticsNode().boundsInRoot.width, 1f)
            queue.assertDoesNotExist()
            ui.onNodeWithContentDescription("Back").assertDoesNotExist()
        } finally {
            ui.mainClock.autoAdvance = true
        }
    }

    @Test fun returningFromSettingsRevealsQueueWithoutFlipping() = withLibrary { _, scenario ->
        ui.onNodeWithContentDescription("Queue").performClick()
        val empty = InstrumentationRegistry.getInstrumentation().targetContext.getString(R.string.playback_queue_empty)
        val width = awaitText(empty).fetchSemanticsNode().boundsInRoot.width
        ui.onNodeWithContentDescription("settings").performClick()
        awaitText("Connection profiles").assertExists()

        ui.mainClock.autoAdvance = false
        try {
            scenario.onActivity { it.onBackPressedDispatcher.onBackPressed() }
            val widths = transitionWidths(hasText(empty))
            assertTrue("expected to see the queue during Back", widths.isNotEmpty())
            widths.forEach { assertEquals("queue rotated while returning from Settings", width, it, 1f) }
        } finally {
            ui.mainClock.autoAdvance = true
        }
    }

    private fun transitionWidths(face: SemanticsMatcher): List<Float> = buildList {
        repeat(17) {
            ui.mainClock.advanceTimeBy(32)
            ui.onAllNodes(face).fetchSemanticsNodes().singleOrNull()?.let { add(it.boundsInRoot.width) }
        }
    }

    @Test fun playbackSheetMovesDownOverTheStationaryBrowseToolbar() = withLibrary { _, scenario ->
        ui.onNodeWithText("Albums").performClick()
        val browseTitle = ui.onNodeWithText("musikdroid")
        val browseTop = browseTitle.fetchSemanticsNode().boundsInRoot.top
        ui.onNodeWithContentDescription("Queue").performClick()
        val sheetTitle = awaitText("Queue")
        val start = sheetTitle.fetchSemanticsNode().boundsInRoot.top
        scenario.onActivity { assertTrue(it.window.decorView.isHardwareAccelerated) }
        ui.mainClock.autoAdvance = false
        try {
            scenario.onActivity { it.onBackPressedDispatcher.onBackPressed() }
            ui.mainClock.advanceTimeBy(80)
            val early = sheetTitle.fetchSemanticsNode().boundsInRoot.top
            assertTrue("sheet should already be moving downward", early > start + 5f)
            assertEquals(browseTop, browseTitle.fetchSemanticsNode().boundsInRoot.top, 1f)
            ui.mainClock.advanceTimeBy(96)
            assertTrue("sheet should keep moving downward", sheetTitle.fetchSemanticsNode().boundsInRoot.top > early)
            assertEquals(browseTop, browseTitle.fetchSemanticsNode().boundsInRoot.top, 1f)
            ui.mainClock.advanceTimeBy(200)
            sheetTitle.assertDoesNotExist()
        } finally {
            ui.mainClock.autoAdvance = true
        }
    }

    private fun loadAlbum(server: Library) {
        /* the query starts when compose renders the new connection. */
        ui.waitUntil(5_000) { server.albumReplies.isNotEmpty() }
        server.albumReplies.remove().invoke()
        awaitText("Opening track").assertIsDisplayed()
    }

    private fun restoreAlbum(server: Library, scenario: ActivityScenario<MainActivity>) {
        ui.onNodeWithText("Albums").performClick()
        awaitText("Browse record 0")
        listContaining("Browse record 0").performScrollToIndex(35)
        awaitText("Test record").performClick()
        loadAlbum(server)
        scenario.recreate()
        awaitText("Opening track").assertIsDisplayed()
    }

    private fun reconnect(scenario: ActivityScenario<MainActivity>, port: Int? = null) {
        scenario.onActivity { activity ->
            val socket = Application.appComponent.webSocketService()
            socket.disconnect()
            if (port != null) {
                activity.getSharedPreferences(Prefs.NAME, Context.MODE_PRIVATE)
                    .edit().putInt(Prefs.Key.MAIN_PORT, port).apply()
            }
            socket.reconnect()
        }
    }

    @Test fun restoredDetailFollowsTheSameDatabaseToAnotherPort() {
        val moved = Library(false)
        MockWebServer().use { server ->
            server.enqueue(MockResponse().withWebSocketUpgrade(moved))
            server.start()
            withLibrary { original, scenario ->
                restoreAlbum(original, scenario)
                reconnect(scenario, server.port)
                loadAlbum(moved)
            }
        }
    }

    @Test fun restoredDetailRejectsReplacementDatabaseAtSameAddress() {
        val replacement = Library(false, "e17b707f-dc77-4b81-8ba9-0fc9cb8307af")
        withLibrary(reconnectTo = replacement) { original, scenario ->
            restoreAlbum(original, scenario)
            reconnect(scenario)
            val message = InstrumentationRegistry.getInstrumentation().targetContext
                .getString(R.string.library_server_changed)
            ui.waitUntil(10_000) {
                replacement.albumRequests.get() > 0 ||
                    ui.onAllNodesWithText(message).fetchSemanticsNodes().isNotEmpty()
            }
            assertEquals("sent the saved album ID to a different database", 0, replacement.albumRequests.get())
            ui.onNodeWithText(message).assertIsDisplayed()
            ui.onNodeWithText("Opening track").assertDoesNotExist()
        }
    }

    @Test fun scopedAlbumRequestSurvivesRecreationAndPlaybackReturnsToItsOrigin() = withLibrary { server, scenario ->
        scenario.onActivity { assertTrue(it.window.decorView.isHardwareAccelerated) }
        ui.onNodeWithContentDescription("Playback position").assertIsDisplayed()
        ui.onNodeWithText("Albums").performClick()
        ui.onNodeWithContentDescription("Playback position").assertDoesNotExist()
        awaitText("Browse record 0")
        listContaining("Browse record 0").performScrollToIndex(35)
        awaitText("Browse record 35").assertIsDisplayed()
        awaitText("Test record").performClick()
        /* let Compose open the detail page before blocking on its server request. */
        ui.waitForIdle()
        val reply = server.albumReplies.poll(5, TimeUnit.SECONDS)
        assertNotNull("expected a request scoped to album 42", reply)
        scenario.recreate()
        awaitText("Test record").assertIsDisplayed()
        awaitText("Record artist").assertIsDisplayed()
        reply!!()
        awaitText("Opening track").assertIsDisplayed()
        ui.onNodeWithContentDescription("Queue").performClick()
        awaitText("Queue").assertIsDisplayed()
        scenario.recreate()
        awaitText("Queue").assertIsDisplayed()
        androidx.test.espresso.Espresso.pressBack()
        awaitText("Opening track").assertIsDisplayed()
        ui.onNodeWithContentDescription("Back").performClick()
        awaitText("Browse record 35").assertIsDisplayed()
        awaitText("Test record").assertIsDisplayed()
        ui.onNodeWithText("Browse record 0").assertDoesNotExist()
        ui.onNodeWithText("Artists").performClick()
        scenario.onActivity { it.onBackPressedDispatcher.onBackPressed() }
        awaitText("musikdroid").assertIsDisplayed()
        ui.onNodeWithContentDescription("Playback position").assertIsDisplayed()
        assertEquals(1, server.albumRequests.get())

        scenario.onActivity {
            it.startActivity(Intent(it, MainActivity::class.java).setAction(Intent.ACTION_SEARCH)
                .putExtra(SearchManager.QUERY, "A+B / live"))
        }
        awaitText("Filtered record").performClick()
        ui.waitForIdle()
        requireNotNull(server.albumReplies.poll(5, TimeUnit.SECONDS)) { "expected a filtered album request" }.invoke()
        awaitText("Opening track").assertIsDisplayed()
        scenario.onActivity { it.startActivity(MainActivity.nowPlayingIntent(it)) }
        awaitText("Queue").assertIsDisplayed()
        ui.onNodeWithContentDescription("Back").performClick()
        awaitText("Opening track").assertIsDisplayed()
        ui.onNodeWithContentDescription("Back").performClick()
        awaitText("Filtered record").assertIsDisplayed()
        ui.onNodeWithContentDescription("settings").performClick()
        awaitText("connection info").assertIsDisplayed()
        awaitText("ip address or hostname").assertIsDisplayed()
        val host = ui.onNode(hasSetTextAction() and hasText("ip address or hostname"))
        host.performTextReplacement("draft.example")
        scenario.recreate()
        ui.onNode(hasSetTextAction() and hasText("draft.example")).assertExists()
        awaitText("Connection profiles").performScrollTo().performClick()
        ui.onNode(isPopup()).assertExists()
        awaitText("Save as new profile").performClick()
        val name = "Compose test profile"
        val db = Application.appComponent.connectionsDb()
        val dao = db.connectionsDao()
        try {
            ui.onNode(hasSetTextAction() and hasText(
                InstrumentationRegistry.getInstrumentation().targetContext.getString(R.string.connection_name)
            )).performTextInput(name)
            ui.onNodeWithText("Create profile").performClick()
            awaitText("Profile: $name").performScrollTo().assertIsDisplayed()
            ui.onNodeWithText("rename").assertExists()
            ui.onNodeWithText("delete").assertExists()
            assertEquals("draft.example", dao.query(name)?.hostname)
            host.performScrollTo().performTextReplacement("updated.example")
            ui.onNodeWithContentDescription("Save profile $name").performScrollTo().performClick()
            runBlocking {
                withTimeout(5_000) {
                    db.invalidationTracker.createFlow("Connection").first {
                        dao.query(name)?.hostname == "updated.example"
                    }
                }
            }
            host.performScrollTo().performTextReplacement("another.example")
            ui.onNodeWithText("Profile: $name").performScrollTo().performClick()
            awaitText(name).performScrollTo().performClick()
            ui.onNode(hasSetTextAction() and hasText("updated.example")).assertExists()
        } finally {
            dao.delete(name)
        }
        ui.onNodeWithContentDescription("Back").performClick()
        scenario.onActivity {
            assertEquals("127.0.0.1", it.getSharedPreferences(Prefs.NAME, Context.MODE_PRIVATE)
                .getString(Prefs.Key.ADDRESS, null))
        }
        awaitText("Filtered record").assertIsDisplayed()
    }

    @Test fun selectingARepeatedPlaylistTrackPlaysThatOccurrence() = withLibrary { server, _ ->
        ui.onNodeWithText("Albums").performClick()
        awaitText("Playlists").performScrollTo().performClick()
        awaitText("Road music").performClick()
        ui.waitUntil(5_000) { ui.onAllNodesWithText("Same track").fetchSemanticsNodes().size == 2 }
        awaitText("Road music").assertIsDisplayed()
        ui.onNode(hasText("Same track") and hasText("2")).performClick()
        val command = server.playCommands.poll(5, TimeUnit.SECONDS)
        assertNotNull("expected a playback command for the selected occurrence", command)
        assertEquals("playlists", command!!.getString("category"))
        assertEquals(71, command.getInt("id"))
        assertEquals(1, command.getInt("index"))
    }

    @Test fun albumPageSurvivesDetailAndDistantTab() = withLibrary { server, _ ->
        ui.onNodeWithText("Albums").performClick()
        awaitText("Browse record 0")
        listContaining("Browse record 0").performScrollToIndex(35)
        awaitText("Browse record 35").assertIsDisplayed()
        val requests = server.albumPageRequests.get()
        awaitText("Test record").performClick()
        ui.waitForIdle()
        requireNotNull(server.albumReplies.poll(5, TimeUnit.SECONDS)).invoke()
        awaitText("Opening track").assertIsDisplayed()
        ui.onNodeWithContentDescription("Back").performClick()
        awaitText("Browse record 35").assertIsDisplayed()
        assertEquals("return from detail reloaded albums", requests, server.albumPageRequests.get())

        awaitText("Playlists").performScrollTo().performClick()
        awaitText("Road music").assertIsDisplayed()
        awaitText("Albums").performScrollTo().performClick()
        awaitText("Browse record 35").assertIsDisplayed()
        assertEquals("return from playlists reloaded albums", requests, server.albumPageRequests.get())
    }

    @Test fun browseTabsSwipeInBothDirectionsAndPlayTheSelectedLibraryIndex() = withLibrary { server, scenario ->
        ui.onNodeWithText("Albums").performClick()
        awaitText("Albums").assertIsSelected()
        val pager = ui.onNode(hasScrollToIndexAction() and
            SemanticsMatcher.keyIsDefined(SemanticsProperties.HorizontalScrollAxisRange))
        pager.performTouchInput { swipeRight() }
        awaitText("Artists").assertIsSelected()
        pager.performTouchInput { swipeLeft() }
        awaitText("Albums").assertIsSelected()
        ui.onNodeWithText("Tracks").performClick()
        awaitText("Library song 0").assertIsDisplayed()
        listContaining("Library song 0").performScrollToIndex(40)
        awaitText("Library song 40").performClick()
        val command = server.allTrackCommands.poll(5, TimeUnit.SECONDS)
        assertNotNull(command)
        assertEquals(40, command!!.getInt("index"))
        scenario.recreate()
        awaitText("Tracks").assertIsSelected()
        awaitText("Library song 40").assertIsDisplayed()
        scenario.onActivity { it.onBackPressedDispatcher.onBackPressed() }
        awaitText("Albums").assertIsDisplayed()
        ui.onNodeWithContentDescription("Back").assertDoesNotExist()
    }

    @Test fun loadedHomeArtworkIsVisibleDuringTheReturnFromBrowse() {
        val image = Bitmap.createBitmap(32, 32, Bitmap.Config.ARGB_8888)
        image.eraseColor(android.graphics.Color.MAGENTA)
        val bytes = ByteArrayOutputStream().use {
            image.compress(Bitmap.CompressFormat.PNG, 100, it)
            it.toByteArray()
        }
        image.recycle()
        MockWebServer().use { artwork ->
            artwork.enqueue(MockResponse().setHeader("Content-Type", "image/png").setBody(Buffer().write(bytes)))
            artwork.start()
            withLibrary(playingArtworkPort = artwork.port) { _, scenario ->
                awaitText("Artwork fixture").assertIsDisplayed()
                ui.waitUntil(5_000) { artworkSamples() > 50 }
                assertEquals("/thumbnail/7754", artwork.takeRequest(3, TimeUnit.SECONDS)?.path)
                val loaded = artworkSamples()
                ui.onNodeWithText("Albums").performClick()
                awaitText("Browse record 0").assertIsDisplayed()
                ui.waitForIdle()
                assertEquals(0, artworkSamples())

                /* a fresh Glide request cannot complete while returning Home. only artwork
                   already owned by the playback host can paint the incoming frames. */
                scenario.onActivity { Glide.with(it.window.decorView).pauseRequests() }
                ui.mainClock.autoAdvance = false
                try {
                    scenario.onActivity { it.onBackPressedDispatcher.onBackPressed() }
                    ui.mainClock.advanceTimeBy(144)
                    assertTrue("cover missing halfway through Back", artworkSamples() > loaded / 12)
                    ui.mainClock.advanceTimeBy(64)
                    assertTrue("cover missing in the next return frame", artworkSamples() > loaded / 4)
                    ui.mainClock.advanceTimeBy(160)
                    assertTrue("cover missing on Home", artworkSamples() > loaded * 9 / 10)
                } finally {
                    ui.mainClock.autoAdvance = true
                    scenario.onActivity { Glide.with(it.window.decorView).resumeRequests() }
                }
            }
        }
    }

    private fun artworkSamples(): Int {
        val frame = ui.onRoot().captureToImage().toPixelMap()
        var samples = 0
        for (y in 0 until frame.height step 12) {
            for (x in 0 until frame.width step 12) {
                val color = frame[x, y]
                if (color.red > 0.9f && color.blue > 0.9f && color.green < 0.1f) { samples++ }
            }
        }
        return samples
    }

    private fun listContaining(text: String) = ui.onNode(
        hasScrollToIndexAction() and
            SemanticsMatcher.keyIsDefined(SemanticsProperties.VerticalScrollAxisRange) and
            hasAnyDescendant(hasText(text)),
    )

    private fun withLibrary(
        playingArtworkPort: Int? = null,
        reconnectTo: Library? = null,
        test: (Library, ActivityScenario<MainActivity>) -> Unit,
    ) {
        val instrumentation = InstrumentationRegistry.getInstrumentation()
        val context = instrumentation.targetContext
        val prefs = context.getSharedPreferences(Prefs.NAME, Context.MODE_PRIVATE)
        val previous = prefs.all
        val library = Library(playingArtworkPort != null)
        MockWebServer().use { server ->
            server.enqueue(MockResponse().withWebSocketUpgrade(library))
            reconnectTo?.let { server.enqueue(MockResponse().withWebSocketUpgrade(it)) }
            server.start()
            prefs.edit().putString(Prefs.Key.ADDRESS, "127.0.0.1")
                .putInt(Prefs.Key.MAIN_PORT, server.port)
                .apply { if (playingArtworkPort != null) { putInt(Prefs.Key.AUDIO_PORT, playingArtworkPort) } }
                .putBoolean(Prefs.Key.SSL_ENABLED, false)
                .putBoolean(Prefs.Key.STREAMING_PLAYBACK, false).apply()
            try {
                ActivityScenario.launch<MainActivity>(Intent(context, MainActivity::class.java))
                    .use { scenario -> test(library, scenario) }
            } finally {
                instrumentation.runOnMainSync { Application.appComponent.webSocketService().disconnect() }
                val restore = prefs.edit()
                for (key in listOf(Prefs.Key.ACTIVE_PROFILE, Prefs.Key.ADDRESS, Prefs.Key.MAIN_PORT, Prefs.Key.AUDIO_PORT, Prefs.Key.SSL_ENABLED, Prefs.Key.STREAMING_PLAYBACK)) {
                    when (val value = previous[key]) {
                        null -> restore.remove(key)
                        is String -> restore.putString(key, value)
                        is Int -> restore.putInt(key, value)
                        is Boolean -> restore.putBoolean(key, value)
                    }
                }
                restore.apply()
            }
        }
    }

    private class Library(
        private val playingArtwork: Boolean,
        private val libraryUuid: String = "20226e52-3a2d-42a6-85d2-7380051501ad",
    ) : WebSocketListener() {
        val albumPageRequests = AtomicInteger()
        val albumRequests = AtomicInteger()
        val albumReplies = LinkedBlockingQueue<() -> Unit>()
        val allTrackCommands = LinkedBlockingQueue<JSONObject>()
        val playCommands = LinkedBlockingQueue<JSONObject>()

        override fun onClosing(webSocket: WebSocket, code: Int, reason: String) {
            webSocket.close(code, reason)
        }

        override fun onMessage(webSocket: WebSocket, text: String) {
            val msg = JSONObject(text)
            fun reply(options: JSONObject) {
                webSocket.send(msg.put("type", "response").put("options", options).toString())
            }
            fun rows(data: JSONArray) = reply(JSONObject().put("data", data))

            val options = msg.optJSONObject("options") ?: JSONObject()
            fun page(all: JSONArray): JSONObject {
                val offset = options.getInt("offset")
                val limit = options.getInt("limit")
                val data = JSONArray()
                for (index in offset until minOf(all.length(), offset + limit)) {
                    data.put(all.get(index))
                }
                return JSONObject().put("data", data).put("offset", offset)
                    .put("limit", limit).put("total", all.length())
            }

            when (msg.getString("name")) {
                "authenticate" -> reply(JSONObject().put("authenticated", true)
                    .put("environment", JSONObject().put("api_version", 23).put("library_uuid", libraryUuid)))
                "query_albums" -> {
                    albumPageRequests.incrementAndGet()
                    val albums = JSONArray()
                    if (options.optString("filter") == "A+B / live") {
                        albums.put(JSONObject().put("id", 42).put("title", "Filtered record"))
                    } else {
                        for (index in 0 until 75) {
                            val selected = index == 36
                            albums.put(JSONObject().put("id", if (selected) 42 else index + 100)
                                .put("album_artist", if (selected) "Record artist" else "")
                                .put("title", if (selected) "Test record" else "Browse record $index"))
                        }
                    }
                    reply(page(albums))
                }
                "query_category" -> {
                    val values = JSONArray()
                    if (options.optString("category") == "artist" && options.optString("filter") == "A+B / live") {
                        values.put(JSONObject().put("id", 31).put("value", "Filtered artist"))
                    } else if (options.optString("category") == "playlists") {
                        values.put(JSONObject().put("id", 71).put("value", "Road music"))
                    }
                    val anchorId = options.optLong("anchor_id", -1L)
                    val anchorIndex = (0 until values.length()).indexOfFirst {
                        values.getJSONObject(it).getLong("id") == anchorId
                    }
                    reply(page(values).put("anchor_index", anchorIndex))
                }
                "query_tracks" -> {
                    if (options.optBoolean("count_only")) {
                        reply(JSONObject().put("count", 80))
                    } else {
                        val offset = options.getInt("offset")
                        val tracks = JSONArray()
                        for (index in offset until minOf(80, offset + options.getInt("limit"))) {
                            tracks.put(JSONObject().put("id", index + 1).put("title", "Library song $index"))
                        }
                        rows(tracks)
                    }
                }
                "play_all_tracks" -> allTrackCommands.add(options)
                "query_tracks_by_category" -> when {
                    options.optString("category") == "album" && options.optLong("id") == 42L -> {
                        if (options.optBoolean("count_only")) {
                            albumRequests.incrementAndGet()
                            albumReplies.add { reply(JSONObject().put("count", 1)) }
                        } else {
                            rows(JSONArray().put(JSONObject().put("id", 11)
                                .put("album", "Test record").put("title", "Opening track")))
                        }
                    }
                    options.optString("category") == "playlists" && options.optLong("id") == 71L -> {
                        val track = JSONObject().put("id", 11).put("title", "Same track")
                        if (options.optBoolean("count_only")) {
                            reply(JSONObject().put("count", 2))
                        } else {
                            reply(page(JSONArray().put(track).put(track)))
                        }
                    }
                }
                "play_tracks_by_category" -> playCommands.add(options)
                "get_playback_overview" -> reply(JSONObject().put("playback_state", if (playingArtwork) "playing" else "stopped")
                    .put("repeat_mode", "none").put("track_count", if (playingArtwork) 1 else 0)
                    .put("queue_uses_server_library", true)
                    .put("playing_track", if (playingArtwork) {
                        JSONObject().put("id", 11).put("title", "Artwork fixture").put("thumbnail_id", 7754)
                    } else {
                        JSONObject()
                    }))
            }
        }
    }

    private fun awaitText(text: String): SemanticsNodeInteraction {
        ui.waitUntil(5_000) { ui.onAllNodesWithText(text).fetchSemanticsNodes().size == 1 }
        return ui.onNodeWithText(text)
    }
}
