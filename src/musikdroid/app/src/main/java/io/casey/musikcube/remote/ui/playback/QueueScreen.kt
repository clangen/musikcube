package io.casey.musikcube.remote.ui.playback

import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.key
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import io.casey.musikcube.remote.service.playback.impl.remote.RemotePlaybackService

@Composable
internal fun QueueScreen() {
    val service = LocalPlaybackService.current
    val playbackState = LocalPlaybackState.current
    Column(Modifier.fillMaxSize(), horizontalAlignment = Alignment.CenterHorizontally) {
        if (service is RemotePlaybackService && !service.wss.supportsRemotePlayback) {
            Text(playbackConnectionStatus(service), modifier = Modifier.padding(8.dp),
                style = MaterialTheme.typography.bodyMedium)
        }
        Box(Modifier.weight(1f).fillMaxWidth()) {
            key(service) {
                QueueList(service, playbackState.queueCount, playbackState.queuePosition, playbackState.queueIdentity)
            }
        }
        if (playbackState.queueCount > 0) {
            PlaybackTransfer(service)
        }
    }
}
