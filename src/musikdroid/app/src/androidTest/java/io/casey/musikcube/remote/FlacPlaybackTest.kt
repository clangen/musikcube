package io.casey.musikcube.remote

import android.net.Uri
import androidx.media3.common.MediaItem
import androidx.media3.common.PlaybackException
import androidx.media3.common.Player
import androidx.media3.exoplayer.ExoPlayer
import androidx.test.platform.app.InstrumentationRegistry
import java.io.File
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class FlacPlaybackTest {
    @Test
    fun plays24BitFlacToCompletion() {
        val instrumentation = InstrumentationRegistry.getInstrumentation()
        val context = instrumentation.targetContext
        val track = File.createTempFile("flac-test", ".flac", context.cacheDir)
        val finished = CountDownLatch(1)
        var error: PlaybackException? = null
        var player: ExoPlayer? = null
        try {
            instrumentation.context.assets.open("tone-24bit.flac").use { input ->
                track.outputStream().use { output -> input.copyTo(output) }
            }
            instrumentation.runOnMainSync {
                player = ExoPlayer.Builder(context).build().apply {
                    addListener(object : Player.Listener {
                        override fun onPlayerError(playbackError: PlaybackException) {
                            error = playbackError
                            finished.countDown()
                        }

                        override fun onPlaybackStateChanged(state: Int) {
                            if (state == Player.STATE_ENDED) {
                                finished.countDown()
                            }
                        }
                    })
                    setMediaItem(MediaItem.fromUri(Uri.fromFile(track)))
                    prepare()
                    play()
                }
            }
            assertTrue("FLAC playback did not finish", finished.await(15, TimeUnit.SECONDS))
            assertNull("FLAC decoder failed: ${error?.cause}", error)
        } finally {
            instrumentation.runOnMainSync { player?.release() }
            track.delete()
        }
    }
}
