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
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.LifecycleStartEffect
import io.casey.musikcube.remote.service.playback.IPlaybackService
import io.casey.musikcube.remote.service.playback.PlaybackServiceFactory
import io.casey.musikcube.remote.service.playback.PlaybackState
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
private fun rememberPlaybackSnapshot(service: IPlaybackService): PlaybackSnapshot {
    var snapshot by remember(service) { mutableStateOf(PlaybackSnapshot(service)) }
    LifecycleStartEffect(service) {
        val refresh = { snapshot = PlaybackSnapshot(service) }
        service.connect(refresh)
        refresh()
        onStopOrDispose { service.disconnect(refresh) }
    }
    return snapshot
}

internal val LocalPlaybackService = compositionLocalOf<IPlaybackService> { error("missing playback observer") }
internal val LocalPlaybackSnapshot = compositionLocalOf<PlaybackSnapshot> { error("missing playback observer") }
internal val LocalPlaybackArtwork = compositionLocalOf<ImageBitmap?> { null }

/* observe the selected player while the UI is started. provide its service,
latest snapshot, and artwork to the screens and transport that share it. */
@Composable
internal fun PlaybackObserver(content: @Composable () -> Unit) {
    val service = rememberSelectedPlaybackService()
    val snapshot = rememberPlaybackSnapshot(service)
    val window = LocalConfiguration.current
    val pixels = with(LocalDensity.current) { minOf(window.screenWidthDp, window.screenHeightDp).dp.roundToPx().coerceAtLeast(1) }
    val url = if (snapshot.state != PlaybackState.Stopped) snapshot.artUrl(Size.Mega) else null
    val artwork = rememberAlbumArtwork(url, pixels)

    CompositionLocalProvider(LocalPlaybackService provides service, LocalPlaybackSnapshot provides snapshot,
        LocalPlaybackArtwork provides artwork, content = content)
}
