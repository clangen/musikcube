package io.casey.musikcube.remote

import android.content.Context
import android.content.ContextWrapper
import androidx.test.platform.app.InstrumentationRegistry
import io.casey.musikcube.remote.service.playback.impl.remote.RemotePlaybackService
import io.casey.musikcube.remote.service.playback.PlaybackState
import io.casey.musikcube.remote.service.websocket.model.impl.remote.RemoteMetadataProxy
import io.casey.musikcube.remote.service.websocket.SocketMessage
import io.casey.musikcube.remote.service.websocket.WebSocketService
import io.casey.musikcube.remote.ui.settings.constants.Prefs
import okhttp3.WebSocket
import okhttp3.WebSocketListener
import okhttp3.mockwebserver.MockResponse
import okhttp3.mockwebserver.MockWebServer
import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Test
import java.util.concurrent.CountDownLatch
import java.util.concurrent.LinkedBlockingQueue
import java.util.concurrent.TimeUnit

class RemotePlaybackProtocolTest {
    @Test
    fun onlyAuthenticatedCompatibleConnectionsSendAbsoluteCommands() {
        val instrumentation = InstrumentationRegistry.getInstrumentation()
        val context = object : ContextWrapper(instrumentation.targetContext) {
            override fun getSharedPreferences(name: String, mode: Int) =
                baseContext.getSharedPreferences("test.remote.protocol", mode)
        }
        val service = WebSocketService(context)
        lateinit var playback: RemotePlaybackService
        instrumentation.runOnMainSync {
            playback = RemotePlaybackService()
            playback.wss = service
            playback.metadataProxy = RemoteMetadataProxy(service)
        }

        MockWebServer().use { server ->
            server.start()
            val prefs = context.getSharedPreferences(Prefs.NAME, Context.MODE_PRIVATE)
            prefs.edit().clear().putString(Prefs.Key.ADDRESS, "127.0.0.1")
                .putInt(Prefs.Key.MAIN_PORT, server.port).apply()

            for (version in listOf(21, 20, null, "21")) {
                val commands = LinkedBlockingQueue<String>()
                val updates = LinkedBlockingQueue<PlaybackState>()
                val listener: () -> Unit = {
                    if (service.supportsRemotePlayback) {
                        updates.add(playback.state)
                    }
                }
                val connected = CountDownLatch(1)
                server.enqueue(MockResponse().withWebSocketUpgrade(object : WebSocketListener() {
                    override fun onClosing(webSocket: WebSocket, code: Int, reason: String) {
                        webSocket.close(code, reason)
                    }

                    override fun onMessage(webSocket: WebSocket, text: String) {
                        val message = JSONObject(text)
                        val name = message.getString("name")
                        if (name == "authenticate") {
                            val environment = JSONObject().put("api_version", version)
                            message.put("type", "response").put("options", JSONObject()
                                .put("authenticated", true).put("environment", environment))
                            webSocket.send(message.toString())
                        } else if (name == "get_playback_overview") {
                            val options = JSONObject().put("playback_state", "prepared").put("repeat_mode", "none")
                                .put("current_queue_index", 5).put("play_queue_position", -1)
                                .put("track_count", 6).put("queue_revision", 33)
                            webSocket.send(message.put("type", "response").put("options", options).toString())
                        } else if (name == "play_at_index") {
                            val options = message.getJSONObject("options")
                            commands.add("play ${options.getInt("index")} at revision ${options.getLong("queue_revision")}")
                        } else if (name != "ping") {
                            if (name == "stop") {
                                val stopped = JSONObject().put("playback_state", "stopped").put("repeat_mode", "none")
                                webSocket.send(message.put("name", "playback_overview_changed").put("type", "broadcast")
                                    .put("options", stopped).toString())
                            }
                            commands.add(name)
                        }
                    }
                }))
                val client = object : WebSocketService.Client {
                    override fun onStateChanged(newState: WebSocketService.State, oldState: WebSocketService.State) {
                        if (newState == WebSocketService.State.Connected) {
                            connected.countDown()
                        }
                    }
                    override fun onMessageReceived(message: SocketMessage) {}
                    override fun onInvalidPassword() {}
                }
                instrumentation.runOnMainSync {
                    service.addClient(client)
                    playback.connect(listener)
                }
                try {
                    check(connected.await(5, TimeUnit.SECONDS)) { "authentication did not finish" }
                    if (version == 21) {
                        assertEquals(PlaybackState.Paused, updates.poll(5, TimeUnit.SECONDS))
                    }
                    instrumentation.runOnMainSync {
                        if (version == 21) {
                            assertEquals(-1, playback.queuePosition)
                            assertEquals(5, playback.currentQueueIndex)
                            playback.playAt(4)
                        }
                        assertEquals(version == 21, service.supportsRemotePlayback)
                        playback.pause()
                        playback.resume()
                        playback.stop()
                        service.send(SocketMessage.Builder.request("end_of_test").build())
                    }
                    if (version == 21) {
                        for (expected in listOf("play 4 at revision 33", "pause", "resume", "stop")) {
                            assertEquals(expected, commands.poll(5, TimeUnit.SECONDS))
                        }
                    }
                    if (version == 21) {
                        assertEquals(PlaybackState.Stopped, updates.poll(5, TimeUnit.SECONDS))
                    }
                    assertEquals("end_of_test", commands.poll(5, TimeUnit.SECONDS))
                } finally {
                    instrumentation.runOnMainSync {
                        playback.disconnect(listener)
                        service.removeClient(client)
                        service.disconnect()
                        assertEquals(-1, service.environment.apiVersion)
                    }
                }
            }
        }
    }
}
