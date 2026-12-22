package io.casey.musikcube.remote.service.playback.impl.remote

import android.os.Handler
import android.os.Looper
import io.casey.musikcube.remote.Application
import io.casey.musikcube.remote.injection.DaggerServiceComponent
import io.casey.musikcube.remote.service.playback.IPlaybackService
import io.casey.musikcube.remote.service.playback.PlaybackTransportState
import io.casey.musikcube.remote.service.playback.QueryContext
import io.casey.musikcube.remote.service.playback.RepeatMode
import io.casey.musikcube.remote.service.websocket.Messages
import io.casey.musikcube.remote.service.websocket.SocketMessage
import io.casey.musikcube.remote.service.websocket.WebSocketService
import io.casey.musikcube.remote.service.websocket.model.IMetadataProxy
import io.casey.musikcube.remote.service.websocket.model.ITrack
import io.casey.musikcube.remote.service.websocket.model.ITrackListQueryFactory
import io.casey.musikcube.remote.service.websocket.model.impl.remote.RemoteTrack
import io.casey.musikcube.remote.service.playback.impl.streaming.StreamingPlaybackService
import org.json.JSONObject
import javax.inject.Inject

class RemotePlaybackService : IPlaybackService {
    private interface Key {
        companion object {
            const val PLAYBACK_STATE = "playback_state"
            const val REPEAT_MODE = "repeat_mode"
            const val VOLUME = "volume"
            const val SHUFFLED = "shuffled"
            const val MUTED = "muted"
            const val PLAY_QUEUE_COUNT = "track_count"
            const val PLAY_QUEUE_POSITION = "play_queue_position"
            const val PLAYING_DURATION = "playing_duration"
            const val PLAYING_CURRENT_TIME = "playing_current_time"
            const val PLAYING_TRACK = "playing_track"
        }
    }

    @Inject lateinit var wss: WebSocketService
    @Inject lateinit var metadataProxy: IMetadataProxy

    private val handler = Handler(Looper.getMainLooper())
    private val listeners = HashSet<() -> Unit>()
    private var reportedSeconds = 0.0
    private var reportedAt = 0L
    private var pendingTimeRequest: String? = null

    override var state = PlaybackTransportState.Stopped
        private set

    override val currentTime: Double
        get() = if (state == PlaybackTransportState.Playing) {
            reportedSeconds + (System.nanoTime() - reportedAt) / NANOSECONDS_PER_SECOND
        } else {
            reportedSeconds
        }

    override var repeatMode: RepeatMode = RepeatMode.None
        private set

    override var shuffled: Boolean = false
        private set

    override var muted: Boolean = false
        private set

    override var volume: Double = 0.0
        private set

    override var queueCount: Int = 0
        private set

    internal var queueVersion: Long? = null
        private set
    var currentQueueIndex = -1
        private set
    var queueUsesServerLibrary = false
        private set
    internal val canCopyQueueToPhone: Boolean
        get() = queueUsesServerLibrary && queueVersion != null && currentQueueIndex in 0 until queueCount

    override var queuePosition: Int = 0
        private set

    override var duration: Double = 0.0
        private set

    private var track: JSONObject = JSONObject()

    init {
        DaggerServiceComponent.builder()
            .appComponent(Application.appComponent)
            .build().inject(this)

        reset()
    }

    private fun send(message: SocketMessage) {
        if (wss.supportsRemotePlayback) {
            wss.send(message)
        }
    }

    override fun playAll() {
        playAll(0, "")
    }

    override fun playAll(index: Int, filter: String) {
        send(SocketMessage.Builder
            .request(Messages.Request.PlayAllTracks)
            .addOption(Messages.Key.INDEX, index)
            .addOption(Messages.Key.FILTER, filter)
            .build())
    }

    override fun play(category: String, categoryId: Long, index: Int, filter: String) {
        send(SocketMessage.Builder
            .request(Messages.Request.PlayTracksByCategory)
            .addOption(Messages.Key.CATEGORY, category)
            .addOption(Messages.Key.ID, categoryId)
            .addOption(Messages.Key.INDEX, index)
            .addOption(Messages.Key.FILTER, filter)
            .build())
    }

    internal suspend fun copyQueueFrom(phone: StreamingPlaybackService): Boolean {
        val context = phone.queryContext ?: return false
        val type = when (context.type) {
            Messages.Request.PlaySnapshotTracks -> Messages.Request.PlaySnapshotTracks
            Messages.Request.QueryTracks -> Messages.Request.PlayAllTracks
            Messages.Request.QueryTracksByCategory -> Messages.Request.PlayTracksByCategory
            else -> return false
        }
        val message = SocketMessage.Builder.request(type)
            .addOption(Messages.Key.INDEX, phone.queuePosition)
            .addOption(Messages.Key.TIME, phone.currentTime)
        if (type != Messages.Request.PlaySnapshotTracks) {
            message.addOption(Messages.Key.CATEGORY, context.category)
                .addOption(Messages.Key.ID, context.categoryId)
                .addOption(Messages.Key.FILTER, context.filter)
        }
        return wss.request(message.build(), client).getBooleanOption(Messages.Key.SUCCESS)
    }

    override fun prev() {
        send(SocketMessage.Builder.request(Messages.Request.Previous).build())
    }

    override fun pauseOrResume() {
        send(SocketMessage.Builder.request(Messages.Request.PauseOrResume).build())
    }

    override fun pause() {
        send(SocketMessage.Builder.request(Messages.Request.Pause).build())
    }

    override fun resume() {
        send(SocketMessage.Builder.request(Messages.Request.Resume).build())
    }

    override fun stop() {
        send(SocketMessage.Builder.request(Messages.Request.Stop).build())
    }

    override fun next() {
        send(SocketMessage.Builder.request(Messages.Request.Next).build())
    }

    override fun playAt(index: Int) {
        playQueueEntry(index, queueVersion)
    }

    fun playQueueEntry(index: Int, queueVersion: Long?) {
        if (queueVersion == null) {
            return
        }
        send(SocketMessage
            .Builder.request(Messages.Request.PlayAtIndex)
            .addOption(Messages.Key.QUEUE_VERSION, queueVersion)
            .addOption(Messages.Key.INDEX, index)
            .build())
    }

    override fun volumeUp() {
        send(SocketMessage.Builder
            .request(Messages.Request.SetVolume)
            .addOption(Messages.Key.RELATIVE, Messages.Value.UP)
            .build())
    }

    override fun volumeDown() {
        send(SocketMessage.Builder
            .request(Messages.Request.SetVolume)
            .addOption(Messages.Key.RELATIVE, Messages.Value.DOWN)
            .build())
    }

    override fun seekForward() {
        send(SocketMessage.Builder
            .request(Messages.Request.SeekRelative)
            .addOption(Messages.Key.DELTA, 5.0f).build())
    }

    override fun seekBackward() {
        send(SocketMessage.Builder
            .request(Messages.Request.SeekRelative)
            .addOption(Messages.Key.DELTA, -5.0f).build())
    }

    override fun seekTo(seconds: Double) {
        send(SocketMessage.Builder
            .request(Messages.Request.SeekTo)
            .addOption(Messages.Key.POSITION, seconds).build())
    }

    @Synchronized override fun connect(listener: () -> Unit) {
        listeners.add(listener)

        if (listeners.size == 1) {
            wss.addClient(client)
            metadataProxy.attach()
            scheduleTimeSyncMessage()
        }
    }

    @Synchronized override fun disconnect(listener: () -> Unit) {
        listeners.remove(listener)

        if (listeners.size == 0) {
            wss.removeClient(client)
            metadataProxy.detach()
            pendingTimeRequest = null
            handler.removeCallbacks(syncTimeRunnable)
        }
    }

    override fun toggleShuffle() {
        send(SocketMessage.Builder
            .request(Messages.Request.ToggleShuffle).build())
    }

    override fun toggleMute() {
        send(SocketMessage.Builder
            .request(Messages.Request.ToggleMute).build())
    }

    override fun toggleRepeatMode() {
        send(SocketMessage.Builder
            .request(Messages.Request.ToggleRepeat)
            .build())
    }

    override val bufferedTime: Double
        get() = duration

    override val playingTrack: ITrack
        get() = RemoteTrack(track)

    private fun reset() {
        pendingTimeRequest = null
        state = PlaybackTransportState.Stopped
        repeatMode = RepeatMode.None
        muted = false
        shuffled = muted
        volume = 0.0
        queueVersion = null
        currentQueueIndex = -1
        queueUsesServerLibrary = false
        queuePosition = -1
        duration = 0.0
        queueCount = 0
        track = JSONObject()
        reportedSeconds = 0.0
    }

    private fun isPlaybackOverviewMessage(socketMessage: SocketMessage?): Boolean {
        if (socketMessage == null) {
            return false
        }

        val name = socketMessage.name

        return Messages.Broadcast.PlaybackOverviewChanged.matches(name) ||
            Messages.Request.GetPlaybackOverview.matches(name)
    }

    private fun updatePlaybackOverview(message: SocketMessage?): Boolean {
        if (message == null) {
            reset()
            return false
        }

        if (!isPlaybackOverviewMessage(message)) {
            throw IllegalArgumentException("invalid message!")
        }

        /* Every overview supplies a fresh position. Two successive tracks can
           share an ID, and every foreign track reports zero. */
        pendingTimeRequest = null
        state = PlaybackTransportState.from(message.getStringOption(Key.PLAYBACK_STATE))

        if (state == PlaybackTransportState.Playing && message.getIntOption("stream_state") == STREAM_BUFFERING) {
            state = PlaybackTransportState.Buffering
        }

        scheduleTimeSyncMessage()

        repeatMode = RepeatMode.from(message.getStringOption(Key.REPEAT_MODE))
        shuffled = message.getBooleanOption(Key.SHUFFLED)
        muted = message.getBooleanOption(Key.MUTED)
        volume = message.getDoubleOption(Key.VOLUME)
        currentQueueIndex = message.getIntOption("current_queue_index", -1)
        queueVersion = message.getLongOption(Messages.Key.QUEUE_VERSION, -1).takeIf { it >= 0 }
        queueUsesServerLibrary = message.getBooleanOption("queue_uses_server_library")
        queueCount = message.getIntOption(Key.PLAY_QUEUE_COUNT)
        queuePosition = message.getIntOption(Key.PLAY_QUEUE_POSITION, -1)
        duration = message.getDoubleOption(Key.PLAYING_DURATION)
        track = message.getJsonObjectOption(Key.PLAYING_TRACK, JSONObject()) ?: JSONObject()

        reportedSeconds = message.getDoubleOption(Key.PLAYING_CURRENT_TIME).coerceAtLeast(0.0)
        reportedAt = System.nanoTime()

        notifyStateUpdated()

        return true
    }

    @Synchronized private fun notifyStateUpdated() {
        for (listener in listeners) {
            listener()
        }
    }

    private fun scheduleTimeSyncMessage() {
        handler.removeCallbacks(syncTimeRunnable)

        if (state == PlaybackTransportState.Playing) {
            handler.postDelayed(syncTimeRunnable, SYNC_TIME_INTERVAL_MS)
        }
    }

    private val syncTimeRunnable: Runnable = object : Runnable {
        override fun run() {
            if (wss.hasClient(client) && state == PlaybackTransportState.Playing) {
                val request = SocketMessage.Builder.request(Messages.Request.GetCurrentTime).build()
                pendingTimeRequest = request.id
                send(request)
                scheduleTimeSyncMessage()
            }
        }
    }

    override val queryContext: QueryContext
        get() = QueryContext(Messages.Request.QueryPlayQueueTracks)

    override val playlistQueryFactory: ITrackListQueryFactory = object : ITrackListQueryFactory {
        override suspend fun count(): Int = metadataProxy.getPlayQueueTracksCount()
        override suspend fun page(offset: Int, limit: Int): List<ITrack> = metadataProxy.getPlayQueueTracks(limit, offset, queueVersion = queueVersion)
        override fun offline(): Boolean  = false
    }

    private val client = object : WebSocketService.Client {
        override fun onStateChanged(newState: WebSocketService.State, oldState: WebSocketService.State) {
            if (newState === WebSocketService.State.Connected && wss.supportsRemotePlayback) {
                notifyStateUpdated()
                send(SocketMessage.Builder.request(
                    Messages.Request.GetPlaybackOverview.toString()).build())
            }
            else {
                reset()
                notifyStateUpdated()
            }
        }

        override fun onMessageReceived(message: SocketMessage) {
            if (!wss.supportsRemotePlayback) {
                return
            }
            if (isPlaybackOverviewMessage(message)) {
                updatePlaybackOverview(message)
            }
            else if (Messages.Broadcast.PlayQueueChanged.matches(message.name)) {
                /* the queue notification omits its new version and count. */
                handler.removeCallbacks(syncTimeRunnable)
                pendingTimeRequest = null
                queueUsesServerLibrary = false
                send(SocketMessage.Builder.request(Messages.Request.GetPlaybackOverview).build())
            }
            else if (Messages.Request.GetCurrentTime.matches(message.name) && message.id == pendingTimeRequest) {
                pendingTimeRequest = null
                val id = message.getLongOption(Messages.Key.ID, -1)
                val seconds = message.getDoubleOption(Messages.Key.PLAYING_CURRENT_TIME, Double.NaN)
                val knownPosition = queueVersion != null && currentQueueIndex in 0 until queueCount
                if (state == PlaybackTransportState.Playing && seconds.isFinite() &&
                    (id > 0 || (id == 0L && knownPosition)) && id == track.optLong(Metadata.Track.ID, -1)) {
                    reportedSeconds = seconds.coerceAtLeast(0.0)
                    reportedAt = System.nanoTime()
                }
            }
        }

        override fun onInvalidPassword() {
        }
    }

    companion object {
        private const val NANOSECONDS_PER_SECOND = 1000000000.0
        private const val STREAM_BUFFERING = 1
        private const val SYNC_TIME_INTERVAL_MS = 5000L
    }
}
