package io.casey.musikcube.remote.ui.playback

import android.content.Context
import android.content.SharedPreferences
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.compositionLocalOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.platform.LocalWindowInfo
import androidx.compose.ui.platform.LocalContext
import androidx.lifecycle.compose.LifecycleStartEffect
import io.casey.musikcube.remote.service.playback.IPlaybackService
import io.casey.musikcube.remote.service.playback.PlaybackServiceFactory
import io.casey.musikcube.remote.service.playback.PlaybackTransportState
import io.casey.musikcube.remote.ui.settings.constants.Prefs
import io.casey.musikcube.remote.ui.shared.rememberAlbumArtwork
import io.casey.musikcube.remote.ui.shared.util.Size

@Composable
private fun rememberSelectedPlaybackService(): IPlaybackService {
    val context = LocalContext.current.applicationContext
    var selectedService by remember(context) { mutableStateOf(PlaybackServiceFactory.instance(context)) }

    LifecycleStartEffect(context) {
        val prefs = context.getSharedPreferences(Prefs.NAME, Context.MODE_PRIVATE)

        val listener = SharedPreferences.OnSharedPreferenceChangeListener { _, name ->
            if (name == Prefs.Key.STREAMING_PLAYBACK || name == null) {
                selectedService = PlaybackServiceFactory.instance(context)
            }
        }

        prefs.registerOnSharedPreferenceChangeListener(listener)
        selectedService = PlaybackServiceFactory.instance(context)
        onStopOrDispose { prefs.unregisterOnSharedPreferenceChangeListener(listener) }
    }

    return selectedService
}

@Composable
private fun rememberPlaybackState(service: IPlaybackService): PlaybackState {
    var playbackState by remember(service) { mutableStateOf(PlaybackState(service)) }
    LifecycleStartEffect(service) {
        val refresh = { playbackState = PlaybackState(service) }
        service.connect(refresh)
        refresh()
        onStopOrDispose { service.disconnect(refresh) }
    }
    return playbackState
}

internal val LocalPlaybackService = compositionLocalOf<IPlaybackService> { error("missing playback observer") }
internal val LocalPlaybackState = compositionLocalOf<PlaybackState> { error("missing playback observer") }
internal val LocalPlaybackArtwork = compositionLocalOf<ImageBitmap?> { null }

/* observe the selected player while the UI is started. provide its service,
latest playback state, and artwork to the screens and transport that share it. */
@Composable
internal fun PlaybackObserver(content: @Composable () -> Unit) {
    val service = rememberSelectedPlaybackService()
    val playbackState = rememberPlaybackState(service)
    val window = LocalWindowInfo.current.containerSize
    val pixels = minOf(window.width, window.height).coerceAtLeast(1)
    val url = if (playbackState.transportState != PlaybackTransportState.Stopped) playbackState.artUrl(Size.Mega) else null
    val artwork = rememberAlbumArtwork(url, pixels)

    CompositionLocalProvider(LocalPlaybackService provides service, LocalPlaybackState provides playbackState,
        LocalPlaybackArtwork provides artwork, content = content)
}
