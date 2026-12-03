package io.casey.musikcube.remote.ui.playback

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Row
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import io.casey.musikcube.remote.R
import io.casey.musikcube.remote.service.playback.IPlaybackService
import io.casey.musikcube.remote.service.playback.Playback
import io.casey.musikcube.remote.service.playback.PlaybackServiceFactory
import io.casey.musikcube.remote.service.playback.impl.remote.RemotePlaybackService

@Composable
internal fun PlaybackTransfer(service: IPlaybackService) {
    val context = LocalContext.current.applicationContext
    val onPhone = service !is RemotePlaybackService
    val other = if (onPhone) Playback.Output.Server else Playback.Output.Phone
    val socket = PlaybackServiceFactory.remote(context).wss
    var result by remember(service, socket.state, socket.environment.apiVersion) { mutableStateOf(Playback.SwitchResult.Selected) }
    fun select(mode: Playback.SwitchMode) {
        Playback.select(context, other, mode) { result = it }
    }
    Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
        val move = if (onPhone) R.string.playback_transfer_move_to_server else R.string.playback_transfer_move_from_server
        val copy = if (onPhone) R.string.playback_transfer_copy_to_server else R.string.playback_transfer_copy_from_server
        TextButton(onClick = { select(Playback.SwitchMode.Transfer) }) { Text(stringResource(move)) }
        TextButton(onClick = { select(Playback.SwitchMode.Copy) }) { Text(stringResource(copy)) }
    }
    val message = when (result) {
        Playback.SwitchResult.Selected -> null
        Playback.SwitchResult.ServerUnavailable -> stringResource(R.string.playback_connect_first)
        Playback.SwitchResult.IncompatibleServer -> remoteProtocolStatus(socket)
        Playback.SwitchResult.QueueUnavailable -> stringResource(R.string.playback_queue_not_portable)
        Playback.SwitchResult.TransferFailed -> stringResource(R.string.playback_transfer_failed)
    }
    if (message != null) {
        Text(message, color = MaterialTheme.colorScheme.error)
    }
}
