package io.casey.musikcube.remote.service.playback

import android.content.Context
import android.util.Log
import androidx.core.content.edit
import io.casey.musikcube.remote.service.playback.impl.remote.RemotePlaybackService
import io.casey.musikcube.remote.service.playback.impl.streaming.StreamingPlaybackService
import io.casey.musikcube.remote.ui.settings.constants.Prefs
import io.casey.musikcube.remote.service.websocket.WebSocketService
import io.reactivex.Single
import io.reactivex.android.schedulers.AndroidSchedulers
import io.reactivex.disposables.Disposable

internal object Playback {
    enum class Output { Phone, Server }
    enum class SwitchMode { Swap, Copy, Transfer }
    enum class SwitchResult { Selected, ServerUnavailable, IncompatibleServer, QueueUnavailable, TransferFailed }

    private var pending: Disposable? = null

    fun select(context: Context, target: Output, mode: SwitchMode, complete: (SwitchResult) -> Unit) {
        pending?.dispose()
        pending = null
        val phone = PlaybackServiceFactory.streaming(context)
        val server = PlaybackServiceFactory.remote(context)
        val source = PlaybackServiceFactory.instance(context)
        val toPhone = target == Output.Phone
        val destination = if (toPhone) phone else server

        if (source === destination) {
            complete(SwitchResult.Selected)
            return
        }
        if (mode != SwitchMode.Swap && !server.wss.supportsRemotePlayback) {
            complete(if (server.wss.state == WebSocketService.State.Connected) {
                SwitchResult.IncompatibleServer
            } else {
                SwitchResult.ServerUnavailable
            })
            return
        }

        fun selectOutput() {
            context.getSharedPreferences(Prefs.NAME, Context.MODE_PRIVATE).edit {
                putBoolean(Prefs.Key.STREAMING_PLAYBACK, toPhone)
            }
            complete(SwitchResult.Selected)
        }
        if (mode == SwitchMode.Swap) {
            if (!toPhone && phone.state != PlaybackState.Stopped) {
                phone.pause()
            }
            selectOutput()
            return
        }

        if (source.queueCount == 0 ||
            (toPhone && (!server.queueUsesServerLibrary || server.currentQueueIndex < 0)) ||
            (!toPhone && !canSendQueue(phone, server))) {
            complete(SwitchResult.QueueUnavailable)
            return
        }

        val endpoint = server.wss.connectedEndpoint
        val sourceTrack = source.playingTrack.externalId
        val sourceIndex = if (toPhone) server.currentQueueIndex else phone.queuePosition
        val copy = if (toPhone) {
            { phone.copyQueueFrom(server) }
        } else {
            { server.copyQueueFrom(phone) }
        }
        copyQueue(destination, copy) { accepted ->
            if (accepted && endpoint == server.wss.connectedEndpoint) {
                val currentIndex = if (toPhone) server.currentQueueIndex else phone.queuePosition
                if (mode == SwitchMode.Transfer && currentIndex == sourceIndex &&
                    source.playingTrack.externalId == sourceTrack) {
                    source.pause()
                }
                selectOutput()
            } else {
                complete(SwitchResult.TransferFailed)
            }
        }
    }

    /* unplugging a headset already paused the phone. keep the user's selected
       control destination independent of this automatic handoff. */
    fun copyPhoneQueueToServer(context: Context) {
        val phone = PlaybackServiceFactory.streaming(context)
        val server = PlaybackServiceFactory.remote(context)
        if (server.wss.supportsRemotePlayback && canSendQueue(phone, server)) {
            copyQueue(server, { server.copyQueueFrom(phone) }) { accepted ->
                if (!accepted) {
                    Log.w("Playback", "server declined headset handoff")
                }
            }
        }
    }

    private fun canSendQueue(phone: StreamingPlaybackService, server: RemotePlaybackService): Boolean =
        phone.queueEndpoint != null && phone.queueEndpoint == server.wss.connectedEndpoint &&
            !phone.playlistQueryFactory.offline()

    private fun copyQueue(target: IPlaybackService, copy: () -> Single<Boolean>, complete: (Boolean) -> Unit) {
        pending?.dispose()
        pending = null
        val listener = {}
        target.connect(listener)
        pending = Single.defer(copy)
            .onErrorReturnItem(false)
            .observeOn(AndroidSchedulers.mainThread())
            .doOnDispose { target.disconnect(listener) }
            .subscribe { accepted ->
                pending = null
                target.disconnect(listener)
                complete(accepted)
            }
    }
}
