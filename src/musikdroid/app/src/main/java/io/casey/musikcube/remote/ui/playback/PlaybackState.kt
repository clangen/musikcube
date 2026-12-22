package io.casey.musikcube.remote.ui.playback

import io.casey.musikcube.remote.service.playback.IPlaybackService
import io.casey.musikcube.remote.service.playback.impl.remote.RemotePlaybackService
import io.casey.musikcube.remote.ui.shared.util.AlbumArtLookup
import io.casey.musikcube.remote.ui.shared.util.Size

internal class PlaybackState(service: IPlaybackService) {
    val track = service.playingTrack
    val transportState = service.state
    val duration = service.duration.takeIf { it.isFinite() && it > 0 } ?: 0.0
    val time = service.currentTime.takeIf { it.isFinite() } ?: 0.0
    val muted = service.muted
    val shuffled = service.shuffled
    val repeatMode = service.repeatMode
    val queueCount = service.queueCount
    val queuePosition = (service as? RemotePlaybackService)?.currentQueueIndex ?: service.queuePosition
    val queueIdentity = service.queueIdentity()
    private val canUseLibraryArt = service !is RemotePlaybackService || (service.queueUsesServerLibrary && track.id > 0)

    fun artUrl(size: Size): String? = if (canUseLibraryArt) {
        AlbumArtLookup.getUrl(track, size)
    } else {
        AlbumArtLookup.getUrl(track.artist, track.album, size)
    }
}
