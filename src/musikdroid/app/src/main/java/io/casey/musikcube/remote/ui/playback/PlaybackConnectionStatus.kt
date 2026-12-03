package io.casey.musikcube.remote.ui.playback

import androidx.compose.runtime.Composable
import androidx.compose.ui.res.stringResource
import io.casey.musikcube.remote.R
import io.casey.musikcube.remote.service.playback.IPlaybackService
import io.casey.musikcube.remote.service.playback.impl.remote.RemotePlaybackService
import io.casey.musikcube.remote.service.websocket.WebSocketService
import io.casey.musikcube.remote.ui.settings.connectionStatus

@Composable
internal fun playbackConnectionStatus(service: IPlaybackService): String {
    if (service is RemotePlaybackService && service.wss.state == WebSocketService.State.Connected &&
        !service.wss.supportsRemotePlayback) {
        return remoteProtocolStatus(service.wss)
    }
    return connectionStatus()
}

@Composable
internal fun remoteProtocolStatus(socket: WebSocketService): String =
    if (socket.environment.apiVersion >= 0) {
        stringResource(R.string.remote_playback_protocol, socket.environment.apiVersion,
            WebSocketService.MINIMUM_PLAYBACK_API_VERSION)
    } else {
        stringResource(R.string.remote_playback_unknown_protocol, WebSocketService.MINIMUM_PLAYBACK_API_VERSION)
    }
