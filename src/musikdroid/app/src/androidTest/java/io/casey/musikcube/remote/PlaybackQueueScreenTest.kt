package io.casey.musikcube.remote

import android.content.Context
import android.content.SharedPreferences
import android.view.KeyEvent
import androidx.compose.ui.test.SemanticsNodeInteraction
import androidx.compose.ui.test.assertIsSelected
import androidx.compose.ui.test.isEnabled
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.junit4.v2.createEmptyComposeRule
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.performClick
import androidx.test.core.app.ActivityScenario
import androidx.test.platform.app.InstrumentationRegistry
import io.casey.musikcube.remote.service.playback.PlaybackServiceFactory
import io.casey.musikcube.remote.service.websocket.SocketMessage
import io.casey.musikcube.remote.service.websocket.WebSocketService
import io.casey.musikcube.remote.ui.home.activity.MainActivity
import io.casey.musikcube.remote.ui.settings.constants.Prefs
import okhttp3.WebSocket
import okhttp3.WebSocketListener
import okhttp3.mockwebserver.MockResponse
import okhttp3.mockwebserver.MockWebServer
import org.json.JSONArray
import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import java.util.concurrent.LinkedBlockingQueue
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicInteger
import java.util.concurrent.atomic.AtomicLong

class PlaybackQueueScreenTest {
    @get:Rule
    val compose = createEmptyComposeRule()

    @Test
    fun playFromAnEmptyQueueStartsTheRemoteLibrary() = withPlaybackServer(emptyQueue = true) { server, _ ->
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val play = hasText(context.getString(R.string.button_play)) and isEnabled()
        compose.waitUntil(5_000) { compose.onAllNodes(play).fetchSemanticsNodes().size == 1 }
        compose.onNode(play).assertIsDisplayed().performClick()
        assertEquals(0 to "", server.playAll.poll(5, TimeUnit.SECONDS))
    }

    @Test
    fun sameSizeQueueReplacementRefreshesRowsAndSelectsTheDisplayedVersion() = withPlaybackServer { server, _ ->
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        awaitText(context.getString(R.string.playback_transfer_move_from_server))
        awaitText(context.getString(R.string.nav_queue)).assertIsDisplayed()
        awaitText("A")
        val socket = requireNotNull(server.sockets.poll(5, TimeUnit.SECONDS))
        server.queueVersion.set(2)
        socket.send(JSONObject().put("id", "-1").put("type", "broadcast")
            .put("name", "play_queue_changed").put("options", JSONObject()).toString())

        awaitText("C")
        compose.onNodeWithText("B").performClick()
        assertEquals(0 to 2L, server.plays.poll(5, TimeUnit.SECONDS))
    }

    @Test
    fun mixedQueueCanPlayByPositionButCannotMoveToThePhone() = withPlaybackServer { server, prefs ->
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val move = context.getString(R.string.playback_transfer_move_from_server)
        awaitText(move).performClick()
        val reply = requireNotNull(server.snapshotReplies.poll(5, TimeUnit.SECONDS))
        val socket = requireNotNull(server.sockets.poll(5, TimeUnit.SECONDS))
        server.queueVersion.set(2)
        server.foreignOverview(socket, 0)
        awaitText("C")
        reply(true)
        awaitText(context.getString(R.string.playback_transfer_failed))

        awaitText(move).performClick()
        awaitText(context.getString(R.string.playback_queue_not_portable))
        assertTrue(server.snapshotReplies.isEmpty())
        assertFalse(prefs.getBoolean(Prefs.Key.STREAMING_PLAYBACK, false))
        assertEquals(0, server.pauses.get())
        compose.onNodeWithText("C").performClick()
        assertEquals(1 to 2L, server.plays.poll(5, TimeUnit.SECONDS))
    }

    @Test
    fun lateTimeSampleCannotSeekAnotherZeroIdTrack() = withPlaybackServer { server, _ ->
        val instrumentation = InstrumentationRegistry.getInstrumentation()
        awaitText("A")
        val playback = PlaybackServiceFactory.remote(instrumentation.targetContext)
        val socket = requireNotNull(server.sockets.poll(5, TimeUnit.SECONDS))
        val delivered = LinkedBlockingQueue<String>()
        val observer = object : WebSocketService.Client {
            override fun onStateChanged(newState: WebSocketService.State, oldState: WebSocketService.State) {}
            override fun onInvalidPassword() {}
            override fun onMessageReceived(message: SocketMessage) {
                if (message.name == "get_current_time") {
                    delivered.offer(message.id)
                }
            }
        }
        instrumentation.runOnMainSync { playback.wss.addClient(observer) }
        try {
            server.foreignOverview(socket, 0)
            val old = requireNotNull(server.timeReplies.poll(12, TimeUnit.SECONDS))
            server.foreignOverview(socket, 1)
            val fresh = requireNotNull(server.timeReplies.poll(12, TimeUnit.SECONDS))
            old(200)
            requireNotNull(delivered.poll(5, TimeUnit.SECONDS))
            instrumentation.runOnMainSync {
                assertEquals(1, playback.currentQueueIndex)
                assertTrue(playback.currentTime < 60)
            }
            fresh(90)
            requireNotNull(delivered.poll(5, TimeUnit.SECONDS))
            instrumentation.runOnMainSync { assertTrue(playback.currentTime in 90.0..110.0) }
        } finally {
            instrumentation.runOnMainSync { playback.wss.removeClient(observer) }
        }
    }

    @Test
    fun rejectedHandoffKeepsControlAndPlaybackOnTheServer() = withPlaybackServer { server, prefs ->
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        awaitText(context.getString(R.string.playback_transfer_move_from_server)).assertIsDisplayed().performClick()
        compose.waitForIdle()
        val reply = requireNotNull(server.snapshotReplies.poll(5, TimeUnit.SECONDS)) { "expected a handoff request" }
        assertFalse(prefs.getBoolean(Prefs.Key.STREAMING_PLAYBACK, false))
        assertEquals(0, server.pauses.get())
        reply(false)

        awaitText(context.getString(R.string.playback_transfer_failed))
        assertFalse(prefs.getBoolean(Prefs.Key.STREAMING_PLAYBACK, false))
        assertEquals(0, server.pauses.get())

        androidx.test.espresso.Espresso.pressBack()
        awaitText("Streaming").performClick()
        compose.onNodeWithText("Streaming").assertIsSelected()
        assertTrue(prefs.getBoolean(Prefs.Key.STREAMING_PLAYBACK, false))
        assertEquals(0, server.pauses.get())
    }

    @Test
    fun hardwareVolumeKeysSendRelativeCommandsToTheSelectedServer() = withPlaybackServer { server, _ ->
        val instrumentation = InstrumentationRegistry.getInstrumentation()
        awaitText(instrumentation.targetContext.getString(R.string.playback_transfer_move_from_server))
        instrumentation.sendKeyDownUpSync(KeyEvent.KEYCODE_VOLUME_UP)
        instrumentation.sendKeyDownUpSync(KeyEvent.KEYCODE_VOLUME_DOWN)
        assertEquals("up", server.volume.poll(5, TimeUnit.SECONDS))
        assertEquals("down", server.volume.poll(5, TimeUnit.SECONDS))
    }

    private fun awaitText(text: String): SemanticsNodeInteraction {
        compose.waitUntil(5_000) { compose.onAllNodes(hasText(text)).fetchSemanticsNodes().size == 1 }
        return compose.onNodeWithText(text)
    }

    private fun withPlaybackServer(emptyQueue: Boolean = false, test: (QueueServer, SharedPreferences) -> Unit) {
        val instrumentation = InstrumentationRegistry.getInstrumentation()
        val context = instrumentation.targetContext
        val prefs = context.getSharedPreferences(Prefs.NAME, Context.MODE_PRIVATE)
        val previous = prefs.all
        MockWebServer().use { server ->
            val queue = QueueServer(emptyQueue)
            server.enqueue(MockResponse().withWebSocketUpgrade(queue))
            server.start()
            instrumentation.runOnMainSync { Application.appComponent.webSocketService().disconnect() }
            prefs.edit().putString(Prefs.Key.ADDRESS, "127.0.0.1")
                .putInt(Prefs.Key.MAIN_PORT, server.port).putBoolean(Prefs.Key.SSL_ENABLED, false)
                .putBoolean(Prefs.Key.STREAMING_PLAYBACK, false).apply()
            try {
                ActivityScenario.launch<MainActivity>(MainActivity.nowPlayingIntent(context)).use {
                    test(queue, prefs)
                }
            } finally {
                instrumentation.runOnMainSync { Application.appComponent.webSocketService().disconnect() }
                val editor = prefs.edit()
                for (key in listOf(Prefs.Key.ADDRESS, Prefs.Key.MAIN_PORT, Prefs.Key.SSL_ENABLED, Prefs.Key.STREAMING_PLAYBACK)) {
                    when (val old = previous[key]) {
                        is Boolean -> editor.putBoolean(key, old)
                        is String -> editor.putString(key, old)
                        is Int -> editor.putInt(key, old)
                        null -> editor.remove(key)
                    }
                }
                editor.apply()
            }
        }
    }

    private class QueueServer(private val emptyQueue: Boolean) : WebSocketListener() {
        val sockets = LinkedBlockingQueue<WebSocket>()
        val queueVersion = AtomicLong(1)
        val playAll = LinkedBlockingQueue<Pair<Int, String>>()
        val plays = LinkedBlockingQueue<Pair<Int, Long>>()
        val pauses = AtomicInteger()
        val volume = LinkedBlockingQueue<String>()
        val snapshotReplies = LinkedBlockingQueue<(Boolean) -> Unit>()
        val timeReplies = LinkedBlockingQueue<(Int) -> Unit>()

        fun foreignOverview(socket: WebSocket, index: Int) {
            val overview = JSONObject().put("playback_state", "playing").put("repeat_mode", "none")
                .put("playing_track", JSONObject().put("id", 0)).put("playing_current_time", 3.0)
                .put("current_queue_index", index).put("queue_uses_server_library", false)
                .put("track_count", 2).put("queue_version", queueVersion.get())
            socket.send(JSONObject().put("id", "-1").put("type", "broadcast")
                .put("name", "playback_overview_changed").put("options", overview).toString())
        }

        override fun onClosing(webSocket: WebSocket, code: Int, reason: String) {
            webSocket.close(code, reason)
        }

        override fun onMessage(webSocket: WebSocket, text: String) {
            val message = JSONObject(text)
            val options = message.getJSONObject("options")
            fun reply(options: JSONObject) {
                webSocket.send(message.put("type", "response").put("options", options).toString())
            }
            when (message.getString("name")) {
                "authenticate" -> reply(JSONObject().put("authenticated", true)
                    .put("environment", JSONObject().put("api_version", 22)))
                "get_playback_overview" -> {
                    sockets.offer(webSocket)
                    reply(JSONObject().put("playback_state", if (emptyQueue) "stopped" else "playing").put("repeat_mode", "none")
                        .put("current_queue_index", 0).put("queue_uses_server_library", true)
                        .put("track_count", if (emptyQueue) 0 else 2).put("queue_version", queueVersion.get()))
                }
                "query_play_queue_tracks" -> {
                    val titles = if (options.getLong("queue_version") == 1L) listOf("A", "B") else listOf("B", "C")
                    val tracks = JSONArray()
                    titles.forEach { tracks.put(JSONObject().put("title", it)) }
                    reply(JSONObject().put("data", tracks))
                }
                "play_all_tracks" -> {
                    playAll.offer(options.getInt("index") to options.getString("filter"))
                    reply(JSONObject().put("success", true))
                }
                "play_at_index" -> {
                    plays.offer(options.getInt("index") to options.getLong("queue_version"))
                    reply(JSONObject().put("success", true))
                }
                "snapshot_play_queue" -> snapshotReplies.offer { reply(JSONObject().put("success", it)) }
                "get_current_time" -> timeReplies.offer { reply(JSONObject().put("id", 0).put("playing_current_time", it)) }
                "set_volume" -> {
                    volume.offer(options.getString("relative"))
                    reply(JSONObject().put("success", true))
                }
                "pause" -> {
                    pauses.incrementAndGet()
                    reply(JSONObject().put("success", true))
                }
                else -> reply(JSONObject())
            }
        }
    }
}
