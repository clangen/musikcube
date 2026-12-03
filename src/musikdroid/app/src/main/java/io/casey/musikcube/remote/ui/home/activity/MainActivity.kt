package io.casey.musikcube.remote.ui.home.activity

import android.app.SearchManager
import android.content.Context
import android.content.Intent
import android.media.AudioManager
import android.os.Bundle
import android.view.KeyEvent
import androidx.core.net.toUri
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.SystemBarStyle
import androidx.activity.enableEdgeToEdge
import androidx.compose.runtime.DisposableEffect
import io.casey.musikcube.remote.ui.settings.useDarkTheme
import io.casey.musikcube.remote.service.playback.PlaybackServiceFactory
import io.casey.musikcube.remote.service.playback.impl.remote.RemotePlaybackService
import io.casey.musikcube.remote.ui.navigation.Destination
import io.casey.musikcube.remote.ui.appshell.AppShell
import kotlinx.coroutines.channels.Channel

class MainActivity : ComponentActivity() {
    private val navigation = Channel<String>(Channel.UNLIMITED)

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        volumeControlStream = AudioManager.STREAM_MUSIC
        if (savedInstanceState == null) {
            receiveNavigation(intent)
        }
        setContent {
            val dark = useDarkTheme()
            DisposableEffect(dark) {
                val bars = SystemBarStyle.auto(android.graphics.Color.TRANSPARENT, android.graphics.Color.TRANSPARENT) { dark }
                enableEdgeToEdge(statusBarStyle = bars, navigationBarStyle = bars)
                onDispose {}
            }
            AppShell(navigation, dark)
        }
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        receiveNavigation(intent)
    }

    override fun onKeyDown(keyCode: Int, event: KeyEvent): Boolean {
        val remote = remoteVolumeTarget(keyCode) ?: return super.onKeyDown(keyCode, event)
        if (keyCode == KeyEvent.KEYCODE_VOLUME_UP) {
            remote.volumeUp()
        } else {
            remote.volumeDown()
        }
        return true
    }

    override fun onKeyUp(keyCode: Int, event: KeyEvent): Boolean {
        return remoteVolumeTarget(keyCode) != null || super.onKeyUp(keyCode, event)
    }

    private fun remoteVolumeTarget(keyCode: Int): RemotePlaybackService? {
        if (keyCode != KeyEvent.KEYCODE_VOLUME_UP && keyCode != KeyEvent.KEYCODE_VOLUME_DOWN) {
            return null
        }
        val remote = PlaybackServiceFactory.instance(applicationContext) as? RemotePlaybackService
        return remote?.takeIf { it.wss.supportsRemotePlayback }
    }

    private fun receiveNavigation(intent: Intent) {
        val uri = when (intent.action) {
            ACTION_OPEN -> intent.dataString
            Intent.ACTION_SEARCH -> Destination.Search(intent.getStringExtra(SearchManager.QUERY).orEmpty()).uri
            else -> null
        }
        if (uri != null) {
            navigation.trySend(uri)
        }
    }

    companion object {
        private const val ACTION_OPEN = "io.casey.musikcube.remote.OPEN"

        fun nowPlayingIntent(context: Context): Intent =
            Intent(context, MainActivity::class.java)
                .setAction(ACTION_OPEN)
                .setData(Destination.Queue.uri.toUri())
                .addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP or Intent.FLAG_ACTIVITY_CLEAR_TOP)
    }
}
