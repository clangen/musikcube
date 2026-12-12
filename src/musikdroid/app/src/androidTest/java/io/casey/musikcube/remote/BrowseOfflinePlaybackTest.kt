package io.casey.musikcube.remote

import android.content.Context
import android.content.Intent
import androidx.compose.ui.test.junit4.v2.createEmptyComposeRule
import androidx.compose.ui.test.hasAnyAncestor
import androidx.compose.ui.test.hasScrollToIndexAction
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollTo
import androidx.test.core.app.ActivityScenario
import androidx.test.platform.app.InstrumentationRegistry
import io.casey.musikcube.remote.service.playback.PlaybackServiceFactory
import io.casey.musikcube.remote.service.playback.PlaybackTransportState
import io.casey.musikcube.remote.service.playback.impl.streaming.StreamingPlaybackService
import io.casey.musikcube.remote.service.playback.impl.streaming.db.OfflineTrack
import io.casey.musikcube.remote.ui.home.activity.MainActivity
import io.casey.musikcube.remote.ui.settings.constants.Prefs
import okhttp3.mockwebserver.MockResponse
import okhttp3.mockwebserver.MockWebServer
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import java.io.File
import java.util.UUID
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit

class BrowseOfflinePlaybackTest {
    @get:Rule val ui = createEmptyComposeRule()

    @Test
    fun offlineRowPlaysCachedAudioAndNeverFetchesAnEvictedFile() {
        val instrumentation = InstrumentationRegistry.getInstrumentation()
        val context = instrumentation.targetContext
        val services = Application.appComponent
        val dao = services.offlineDb().trackDao()
        val prefs = context.getSharedPreferences(Prefs.NAME, Context.MODE_PRIVATE)
        val previousHost = prefs.getString(Prefs.Key.ADDRESS, null)
        val previousOutput = prefs.all[Prefs.Key.STREAMING_PLAYBACK] as Boolean?
        val trackId = UUID.randomUUID().toString()

        MockWebServer().use { origin ->
            origin.enqueue(MockResponse().setResponseCode(404))
            origin.start()
            val track = OfflineTrack().apply {
                externalId = trackId
                title = "Offline fixture $trackId"
                uri = origin.url("/audio/external_id/$trackId").toString()
            }
            val file = File(services.streamProxy().getProxyFilename(track.uri))
            fun cacheTone() {
                file.parentFile?.mkdirs()
                instrumentation.context.assets.open("tone-24bit.flac").use { source ->
                    file.outputStream().use { source.copyTo(it) }
                }
            }

            try {
                prefs.edit().remove(Prefs.Key.ADDRESS).putBoolean(Prefs.Key.STREAMING_PLAYBACK, false).apply()
                instrumentation.runOnMainSync { services.webSocketService().disconnect() }
                cacheTone()
                dao.insertTrack(track)
                ActivityScenario.launch<MainActivity>(Intent(context, MainActivity::class.java)).use { scenario ->
                    val evicted = CountDownLatch(1)
                    val playing = CountDownLatch(1)
                    lateinit var phone: StreamingPlaybackService
                    val listener = {
                        if (phone.playingTrack.externalId == trackId) {
                            when (phone.state) {
                                PlaybackTransportState.Paused -> evicted.countDown()
                                PlaybackTransportState.Playing -> playing.countDown()
                                else -> Unit
                            }
                        }
                    }
                    scenario.onActivity {
                        phone = PlaybackServiceFactory.streaming(context)
                        phone.connect(listener)
                    }
                    try {
                        val trackRow = hasText(track.title) and hasAnyAncestor(hasScrollToIndexAction())
                        ui.onNodeWithText(context.getString(R.string.nav_albums)).performClick()
                        ui.onNodeWithText(context.getString(R.string.nav_offline)).performScrollTo().performClick()
                        ui.waitUntil(5_000) {
                            ui.onAllNodes(trackRow).fetchSemanticsNodes().size == 1
                        }
                        assertTrue(file.delete())
                        ui.onNode(trackRow).performClick()
                        assertTrue("an evicted track should fail locally", evicted.await(10, TimeUnit.SECONDS))

                        cacheTone()
                        dao.insertTrack(track)
                        ui.waitUntil(5_000) {
                            ui.onAllNodes(trackRow).fetchSemanticsNodes().size == 1
                        }
                        ui.onNode(trackRow).performClick()
                        assertTrue("expected playback of the cached FLAC", playing.await(10, TimeUnit.SECONDS))
                        assertTrue(prefs.getBoolean(Prefs.Key.STREAMING_PLAYBACK, false))
                        assertEquals(0, origin.requestCount)
                    } finally {
                        scenario.onActivity {
                            phone.disconnect(listener)
                            phone.stop()
                        }
                    }
                }
            } finally {
                dao.deleteByUri(listOf(track.uri))
                file.delete()
                val restore = prefs.edit().putString(Prefs.Key.ADDRESS, previousHost)
                if (previousOutput == null) {
                    restore.remove(Prefs.Key.STREAMING_PLAYBACK)
                } else {
                    restore.putBoolean(Prefs.Key.STREAMING_PLAYBACK, previousOutput)
                }
                restore.apply()
            }
        }
    }
}
