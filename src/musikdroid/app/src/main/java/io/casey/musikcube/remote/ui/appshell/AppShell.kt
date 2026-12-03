package io.casey.musikcube.remote.ui.appshell

import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSerializable
import io.casey.musikcube.remote.ui.navigation.Router
import io.casey.musikcube.remote.ui.playback.PlaybackObserver
import kotlinx.coroutines.channels.ReceiveChannel

@Composable
internal fun AppShell(navigation: ReceiveChannel<String>, dark: Boolean) {
    val router = rememberSerializable(serializer = Router.serializer()) { Router() }

    LaunchedEffect(router, navigation) {
        for (uri in navigation) {
            router.openUri(uri)
        }
    }

    AppTheme(dark) {
        PlaybackObserver {
            NavigationLayers(router)
        }
    }
}
