package io.casey.musikcube.remote.service.playback.impl.streaming

import androidx.core.content.edit
import android.annotation.SuppressLint
import io.casey.musikcube.remote.service.playback.impl.remote.RemotePlaybackService
import android.content.Context
import android.content.SharedPreferences
import android.database.ContentObserver
import android.media.AudioManager
import android.net.Uri
import android.os.Handler
import android.os.Looper
import android.provider.Settings
import android.util.Log
import io.casey.musikcube.remote.Application
import io.casey.musikcube.remote.R
import io.casey.musikcube.remote.injection.DaggerServiceComponent
import io.casey.musikcube.remote.service.playback.*
import io.casey.musikcube.remote.service.playback.impl.streaming.db.OfflineTrack
import io.casey.musikcube.remote.service.playback.impl.remote.Metadata
import io.casey.musikcube.remote.service.system.SystemService
import io.casey.musikcube.remote.service.websocket.Messages
import io.casey.musikcube.remote.service.websocket.model.IMetadataProxy
import io.casey.musikcube.remote.service.websocket.model.ITrack
import io.casey.musikcube.remote.service.websocket.model.ITrackListQueryFactory
import io.casey.musikcube.remote.service.websocket.model.PlayQueueType
import io.casey.musikcube.remote.service.websocket.model.impl.remote.RemoteTrack
import io.casey.musikcube.remote.ui.settings.constants.Prefs
import io.reactivex.Observable
import io.reactivex.Single
import io.reactivex.android.schedulers.AndroidSchedulers
import io.reactivex.rxkotlin.subscribeBy
import org.json.JSONObject
import java.net.URI
import java.util.*
import javax.inject.Inject
import kotlin.math.roundToInt

class StreamingPlaybackService(context: Context) : IPlaybackService {
    @Inject lateinit var metadataProxy: IMetadataProxy

    private val prefs: SharedPreferences = context.getSharedPreferences(Prefs.NAME, Context.MODE_PRIVATE)
    private val listeners = HashSet<() -> Unit>()
    private var playContext = PlaybackContext()
    private var audioManager: AudioManager? = null
    private var lastSystemVolume: Int = 0
    private var pausedByTransientLoss = false
    private val random = Random()
    private val handler = Handler(Looper.getMainLooper())

    private val trackMetadataCache = object : LinkedHashMap<Int, ITrack>() {
        override fun removeEldestEntry(eldest: MutableMap.MutableEntry<Int, ITrack>): Boolean {
            return size >= MAX_TRACK_METADATA_CACHE_SIZE
        }
    }

    private class PlaybackContext {
        var queueCount: Int = 0
        var currentPlayer: PlayerWrapper? = null
        var nextPlayer: PlayerWrapper? = null
        var currentMetadata: ITrack? = null
        var nextMetadata: ITrack? = null
        var currentIndex = -1
        var nextIndex = -1

        fun stopPlaybackAndReset() {
            reset(currentPlayer)
            reset(nextPlayer)
            nextPlayer = null
            currentPlayer = null
            nextMetadata = null
            currentMetadata = null
            nextIndex = -1
            currentIndex = -1
        }

        fun notifyNextTrackPrepared() {
            if (currentPlayer != null && nextPlayer != null) {
                currentPlayer?.setNextMediaPlayer(nextPlayer)
            }
        }

        fun advanceToNextTrack(currentTrackListener: (PlayerWrapper, PlayerWrapper.State) -> Unit): Boolean {
            var startedNext = false

            if (nextMetadata != null && nextPlayer != null) {
                if (currentPlayer != null) {
                    currentPlayer?.setOnStateChangedListener(null)
                    currentPlayer?.dispose()
                }

                currentMetadata = nextMetadata
                currentIndex = nextIndex
                currentPlayer = nextPlayer
                startedNext = true
            }
            else {
                reset(currentPlayer)
                currentPlayer = null
                currentMetadata = null
                currentIndex = 0
            }

            nextPlayer = null
            nextMetadata = null
            nextIndex = -1

            /* needs to be done after swapping current/next, otherwise event handlers
            will fire, and things may get cleaned up before we have a chance to start */
            if (startedNext) {
                currentPlayer?.setOnStateChangedListener(currentTrackListener)
                currentPlayer?.resume() /* no-op if playing already */
            }

            return startedNext
        }

        fun reset(wrapper: PlayerWrapper?) {
            if (wrapper != null) {
                wrapper.setOnStateChangedListener(null)
                wrapper.dispose()
            }
        }
    }

    init {
        DaggerServiceComponent.builder()
            .appComponent(Application.appComponent)
            .build().inject(this)
    }

    @Synchronized override fun connect(listener: () -> Unit) {
        listeners.add(listener)
        if (listeners.size == 1) {
            handler.removeCallbacks(metadataProxyDisconnectRunnable)
            metadataProxy.attach()
        }
    }

    @Synchronized override fun disconnect(listener: () -> Unit) {
        listeners.remove(listener)
        if (detachable()) {
            /* we don't do this immediately... many UI components attach
            and detach as they are active/inactive. there may be race
            conditions between Activity changes, so we make sure to give
            things a couple seconds to settle... */
            handler.postDelayed(
                metadataProxyDisconnectRunnable,
                DATA_PROVIDER_DISCONNECT_DELAY_MS.toLong())
        }
    }

    override fun playAll() {
        playAll(0, "")
    }

    override fun playAll(index: Int, filter: String) {
        if (requestAudioFocus()) {
            metadataProxy.attach()
            trackMetadataCache.clear()
            metadataProxy.invalidatePlayQueueSnapshot()
            resetPlayContextAndQueryFactory()
            val type = Messages.Request.QueryTracks
            loadQueueAndPlay(QueryContext(filter, type), index)
        }
    }

    override fun play(category: String, categoryId: Long, index: Int, filter: String) {
        if (requestAudioFocus()) {
            metadataProxy.attach()
            trackMetadataCache.clear()
            metadataProxy.invalidatePlayQueueSnapshot()
            resetPlayContextAndQueryFactory()
            val type = Messages.Request.QueryTracksByCategory
            loadQueueAndPlay(QueryContext(category, categoryId, filter, type), index)
        }
    }

    override fun playAt(index: Int) {
        if (queryContext != null) {
            if (requestAudioFocus()) {
                playContext.stopPlaybackAndReset()
                loadQueueAndPlay(queryContext!!, index)
            }
        }
    }

    internal fun playOffline(rows: List<OfflineTrack>, index: Int) {
        require(index in rows.indices)
        if (!requestAudioFocus()) {
            return
        }

        resetPlayContextAndQueryFactory()
        /* a download can change the cache order after a tap. keep the queue
           the user selected for playback and subsequent skips. */
        val tracks = rows.toList()
        snapshotQueryFactory = object : ITrackListQueryFactory {
            override fun count(): Observable<Int> = Observable.just(tracks.size)

            override fun page(offset: Int, limit: Int): Observable<List<ITrack>> {
                val start = offset.coerceIn(0, tracks.size)
                val size = limit.coerceIn(0, tracks.size - start)
                val page = tracks.subList(start, start + size)
                return Observable.just(page.map { RemoteTrack(it.toJSONObject()) })
            }

            override fun offline(): Boolean = true
        }
        val query = QueryContext(Metadata.Category.OFFLINE, 0, "", Messages.Request.QueryTracksByCategory)
        loadQueueAndPlay(query, index)
    }

    internal fun copyQueueFrom(server: RemotePlaybackService): Single<Boolean> {
        val index = server.currentQueueIndex
        val version = server.queueVersion ?: return Single.just(false)
        val endpoint = server.wss.connectedEndpoint
        val offsetMs = (server.currentTime * 1000).toInt()
        return metadataProxy.snapshotPlayQueue().firstOrError().map { accepted ->
            if (!accepted || index < 0 || version != server.queueVersion ||
                endpoint != server.wss.connectedEndpoint) {
                false
            } else {
                resetPlayContextAndQueryFactory()
                snapshotQueryFactory = object : ITrackListQueryFactory {
                    override fun count(): Observable<Int> =
                        metadataProxy.getPlayQueueTracksCount(PlayQueueType.Snapshot)

                    override fun page(offset: Int, limit: Int): Observable<List<ITrack>> =
                        metadataProxy.getPlayQueueTracks(limit, offset, PlayQueueType.Snapshot)

                    override fun offline(): Boolean = false
                }
                loadQueueAndPlay(QueryContext(Messages.Request.PlaySnapshotTracks), index, offsetMs)
                true
            }
        }
    }

    override fun pauseOrResume() {
        if (playContext.currentPlayer != null) {
            if (state === PlaybackState.Playing || state === PlaybackState.Buffering) {
                pause()
            }
            else {
                resume()
            }
        }
    }

    override fun pause() {
        if (state != PlaybackState.Paused) {
            schedulePausedSleep()
            killAudioFocus()

            if (playContext.currentPlayer != null) {
                state = PlaybackState.Paused
                playContext.currentPlayer?.pause()
            }
        }
    }

    override fun resume() {
        if (requestAudioFocus()) {
            cancelScheduledPausedSleep()
            pausedByTransientLoss = false

            if (playContext.currentPlayer != null) {
                playContext.currentPlayer?.resume()
                state = PlaybackState.Playing
            }
        }
    }

    override fun stop() {
        SystemService.shutdown()
        killAudioFocus()
        playContext.stopPlaybackAndReset()
        trackMetadataCache.clear()
        state = PlaybackState.Stopped
    }

    override fun prev() {
        if (requestAudioFocus()) {
            cancelScheduledPausedSleep()

            playContext.currentPlayer?.let { player ->
                if (player.position > PREV_TRACK_GRACE_PERIOD_MILLIS) {
                    /* if it takes too long to start up a player instance (e.g. we have to wait
                    for the backend to transcode, sometimes the duration is a negative number.
                    in that case we'll do this more heavy-weight reset */
                    if (player.duration <= PREV_TRACK_GRACE_PERIOD_MILLIS) {
                        playAt(queuePosition)
                    }
                    else {
                        player.position = 0
                    }
                    return
                }
            }

            moveToPrevTrack()
        }
    }

    override fun next() {
        if (requestAudioFocus()) {
            cancelScheduledPausedSleep()
            moveToNextTrack(true)
        }
    }

    override fun volumeUp() {
        adjustVolume(volumeStep)
    }

    override fun volumeDown() {
        adjustVolume(-volumeStep)
    }

    override fun seekForward() {
        if (requestAudioFocus()) {
            if (playContext.currentPlayer != null) {
                val pos = playContext.currentPlayer?.position ?: 0
                playContext.currentPlayer?.position = pos + 5000
            }
        }
    }

    override fun seekBackward() {
        if (requestAudioFocus()) {
            if (playContext.currentPlayer != null) {
                val pos = playContext.currentPlayer?.position ?: 0
                playContext.currentPlayer?.position = pos - 5000
            }
        }
    }

    override fun seekTo(seconds: Double) {
        if (requestAudioFocus()) {
            playContext.currentPlayer?.position = (seconds * 1000).toInt()
        }
    }

    override val queueCount: Int
        get() = playContext.queueCount

    override val queuePosition: Int
        get() = playContext.currentIndex

    override val volume: Double
        get() {
            if (prefs.getBoolean(Prefs.Key.SOFTWARE_VOLUME, Prefs.Default.SOFTWARE_VOLUME)) {
                return PlayerWrapper.getVolume().toDouble()
            }

            return systemVolume.toDouble()
        }

    override val duration: Double
        get() {
            return (playContext.currentPlayer?.duration?.toDouble() ?: 0.0) / 1000.0
        }

    override val currentTime: Double
        get() {
            return (playContext.currentPlayer?.position?.toDouble() ?: 0.0) / 1000.0
        }

    override var shuffled: Boolean = false
        private set

    override var muted: Boolean = false
        private set

    override var repeatMode = RepeatMode.None
        private set

    override var state = PlaybackState.Stopped
        private set(value) {
            if (field !== value) {
                Log.d(TAG, "state=$state")
                field = value
                notifyEventListeners()
                if (detachable()) {
                    handler.post(metadataProxyDisconnectRunnable)
                }
            }
        }

    override fun toggleShuffle() {
        shuffled = !shuffled
        invalidateAndPrefetchNextTrackMetadata()
        notifyEventListeners()
    }

    override fun toggleMute() {
        muted = !muted
        PlayerWrapper.setMute(muted)
        notifyEventListeners()
    }

    override fun toggleRepeatMode() {
        repeatMode = when (repeatMode) {
            RepeatMode.None -> RepeatMode.List
            RepeatMode.List -> RepeatMode.Track
            else -> RepeatMode.None
        }

        this.prefs.edit { putString(REPEAT_MODE_PREF, repeatMode.toString()) }
        invalidateAndPrefetchNextTrackMetadata()
        notifyEventListeners()
    }

    override val playingTrack: ITrack
        get() {
            val playing: ITrack? = playContext.currentMetadata
            return playing ?: RemoteTrack(JSONObject())
        }

    override val bufferedTime: Double /* ms -> sec */
        get() {
            if (playContext.currentPlayer != null) {
                val percent = playContext.currentPlayer!!.bufferedPercent.toFloat() / 100.0f
                return (percent * playContext.currentPlayer!!.duration.toFloat() / 1000.0f).toDouble()
            }
            return 0.0
        }

    private fun resetPlayContextAndQueryFactory() {
        trackMetadataCache.clear()
        playContext.stopPlaybackAndReset()
        snapshotQueryFactory = null
    }

    private fun pauseTransient() {
        if (state !== PlaybackState.Paused) {
            pausedByTransientLoss = true
            state = PlaybackState.Paused
            playContext.currentPlayer?.pause()
        }
    }

    private val volumeStep: Float
        get() {
            if (prefs.getBoolean(Prefs.Key.SOFTWARE_VOLUME, Prefs.Default.SOFTWARE_VOLUME)) {
                return 0.1f
            }
            return 1.0f / maxSystemVolume
        }

    private fun adjustVolume(delta: Float) {
        if (muted) {
            toggleMute()
        }

        val softwareVolume = prefs.getBoolean(Prefs.Key.SOFTWARE_VOLUME, Prefs.Default.SOFTWARE_VOLUME)
        var current = if (softwareVolume) PlayerWrapper.getVolume() else systemVolume

        current += delta
        if (current > 1.0) current = 1.0f
        if (current < 0.0) current = 0.0f

        if (softwareVolume) {
            PlayerWrapper.setVolume(current)
        }
        else {
            val actual = (current * maxSystemVolume).roundToInt()
            lastSystemVolume = actual
            audioManager?.setStreamVolume(AudioManager.STREAM_MUSIC, actual, 0)
        }

        notifyEventListeners()
    }

    private val systemVolume: Float
        get() {
            val current = audioManager?.getStreamVolume(AudioManager.STREAM_MUSIC)?.toFloat() ?: 0.0f
            return current / maxSystemVolume
        }

    private val maxSystemVolume: Float
        get() = audioManager?.getStreamMaxVolume(AudioManager.STREAM_MUSIC)?.toFloat() ?: 0.0f

    private fun killAudioFocus() {
        @Suppress("deprecation")
        audioManager?.abandonAudioFocus(audioFocusChangeListener)
    }

    private fun requestAudioFocus(): Boolean {
        @Suppress("deprecation")
        return audioManager?.requestAudioFocus(
            audioFocusChangeListener,
            AudioManager.STREAM_MUSIC,
            AudioManager.AUDIOFOCUS_GAIN) == AudioManager.AUDIOFOCUS_REQUEST_GRANTED
    }

    private fun moveToPrevTrack() {
        if (playContext.queueCount > 0) {
            loadQueueAndPlay(queryContext!!, resolvePrevIndex(
                playContext.currentIndex, playContext.queueCount))
        }
    }

    private fun moveToNextTrack(userInitiated: Boolean) {
        val index = playContext.currentIndex
        if (!userInitiated && playContext.advanceToNextTrack(onCurrentPlayerStateChanged)) {
            notifyEventListeners()
            prefetchNextTrackMetadata()
        }
        else {
            /* failed! reset by loading as if the user selected the next track
            manually (this will automatically load the current and next tracks */
            val next = resolveNextIndex(index, playContext.queueCount, userInitiated)
            if (next >= 0 && queryContext != null) {
                loadQueueAndPlay(queryContext!!, next)
            }
            else {
                stop()
            }
        }
    }

    private val onCurrentPlayerStateChanged = { _: PlayerWrapper, newState: PlayerWrapper.State ->
        when (newState) {
            PlayerWrapper.State.Playing -> {
                state = PlaybackState.Playing
                prefetchNextTrackAudio()
                cancelScheduledPausedSleep()
                precacheTrackMetadataPage(playContext.currentIndex)
            }

            PlayerWrapper.State.Buffering -> state = PlaybackState.Buffering

            PlayerWrapper.State.Paused -> pause()

            PlayerWrapper.State.Error -> pause()

            PlayerWrapper.State.Finished -> if (this.state !== PlaybackState.Paused) {
                moveToNextTrack(false)
            }

            else -> { }
        }
    }

    private val onNextPlayerStateChanged = { mpw: PlayerWrapper, state: PlayerWrapper.State ->
        if (state === PlayerWrapper.State.Prepared) {
            if (mpw === playContext.nextPlayer) {
                playContext.notifyNextTrackPrepared()
            }
        }
    }

    @Synchronized private fun notifyEventListeners() {
        for (listener in listeners) {
            listener()
        }
    }

    private fun getUri(track: ITrack?): String? {
        if (track != null) {
            val existingUri = track.uri
            if (existingUri.isNotEmpty()) {
                return existingUri
            }

            val externalId = track.externalId
            if (externalId.isNotEmpty()) {
                val getUrlParam: (Int, String, Int) -> String = { arrayId, prefKey, defaultIndex ->
                    val index = prefs.getInt(prefKey, defaultIndex)
                    Application.instance.resources.getStringArray(arrayId)[index]
                }

                val ssl = prefs.getBoolean(Prefs.Key.SSL_ENABLED, Prefs.Default.SSL_ENABLED)
                val protocol = if (ssl) "https" else "http"
                val port = prefs.getInt(Prefs.Key.AUDIO_PORT, Prefs.Default.AUDIO_PORT)
                val host = prefs.getString(Prefs.Key.ADDRESS, Prefs.Default.ADDRESS)

                val remoteUri = Uri.Builder()
                    .scheme(protocol)
                    .encodedAuthority("$host:$port")
                    .appendPath("audio")
                    .appendPath("external_id")
                    .appendPath(externalId)

                /* transcoding bitrate, if selected by the user */
                val bitrateIndex = prefs.getInt(
                    Prefs.Key.TRANSCODER_BITRATE_INDEX,
                    Prefs.Default.TRANSCODER_BITRATE_INDEX)

                if (bitrateIndex > 0) {
                    val r = Application.instance.resources
                    val bitrate = r.getStringArray(R.array.transcode_bitrate_array)[bitrateIndex]
                    remoteUri.appendQueryParameter("bitrate", bitrate)
                }

                remoteUri.appendQueryParameter("format", getUrlParam(
                    R.array.transcode_format_array,
                    Prefs.Key.TRANSCODER_FORMAT_INDEX,
                    Prefs.Default.TRANSCODER_FORMAT_INDEX))

                return remoteUri.build().toString()
            }
        }
        return null
    }

    private fun resolvePrevIndex(currentIndex: Int, count: Int): Int {
        if (currentIndex - 1 < 0) {
            if (repeatMode === RepeatMode.List) {
                return count - 1
            }
            return 0
        }
        return currentIndex - 1
    }

    private fun resolveNextIndex(currentIndex: Int, count: Int, userInitiated: Boolean): Int {
        if (shuffled) { /* our shuffle is implemented as random for now. */
            if (count <= 1) {
                return currentIndex
            }

            var r = random.nextInt(count)
            while (r == currentIndex) {
                r = random.nextInt(count)
            }
            return r
        }
        else if (!userInitiated && repeatMode === RepeatMode.Track) {
            return currentIndex
        }

        return when (currentIndex + 1 >= count) {
            true -> if (repeatMode === RepeatMode.List) 0 else -1
            false -> currentIndex + 1
        }
    }

    private fun getMetadataQuery(index: Int): Observable<List<ITrack>>? =
        playlistQueryFactory.page(index, 1)

    private fun getCurrentAndNextTrackMessages(context: PlaybackContext, queueCount: Int): Observable<List<ITrack>> {
        val tracks = ArrayList<Observable<List<ITrack>>>()

        if (queueCount > 0) {
            context.queueCount = queueCount

            if (trackMetadataCache.containsKey(context.currentIndex)) {
                context.currentMetadata = trackMetadataCache[context.currentIndex]
            }
            else {
                val query = getMetadataQuery(context.currentIndex)
                if (query != null) {
                    tracks.add(query)
                }
            }

            if (queueCount > 1) { /* let's prefetch the next track as well */
                context.nextIndex = resolveNextIndex(context.currentIndex, queueCount, false)

                if (context.nextIndex >= 0) {
                    if (trackMetadataCache.containsKey(context.nextIndex)) {
                        context.nextMetadata = trackMetadataCache[context.nextIndex]
                    }
                    else {
                        val query = getMetadataQuery(context.nextIndex)
                        if (query != null) {
                            tracks.add(query)
                        }
                    }
                }
            }
        }

        return Observable.concat(tracks)
    }

    private fun prefetchNextTrackAudio() {
        if (playContext.nextMetadata != null) {
            val uri = getUri(playContext.nextMetadata)

            if (uri != null && uri != playContext.nextPlayer?.uri) {
                playContext.reset(playContext.nextPlayer)
                playContext.nextPlayer = PlayerWrapper.newInstance(cacheOnly = playlistQueryFactory.offline())
                playContext.nextPlayer?.setOnStateChangedListener(onNextPlayerStateChanged)
                playContext.nextPlayer?.prefetch(uri, playContext.nextMetadata!!)
            }
        }
    }

    private fun invalidateAndPrefetchNextTrackMetadata() {
        if (playContext.queueCount > 0) {
            if (playContext.nextMetadata != null) {
                playContext.reset(playContext.nextPlayer)
                playContext.nextMetadata = null
                playContext.nextPlayer = null
                playContext.nextIndex = -1
                playContext.currentPlayer?.setNextMediaPlayer(null)
            }

            prefetchNextTrackMetadata()
        }
    }

    @SuppressLint("CheckResult")
    private fun prefetchNextTrackMetadata() {
        if (playContext.nextMetadata == null) {
            val originalParams = queryContext
            val nextIndex = resolveNextIndex(playContext.currentIndex, playContext.queueCount, false)

            if (trackMetadataCache.containsKey(nextIndex)) {
                playContext.nextMetadata = trackMetadataCache[nextIndex]
                playContext.nextIndex = nextIndex
                prefetchNextTrackAudio()
            }
            else if (nextIndex >= 0) {
                val currentIndex = playContext.currentIndex
                val query = getMetadataQuery(nextIndex)

                query?.observeOn(AndroidSchedulers.mainThread())
                    ?.subscribeOn(AndroidSchedulers.mainThread())
                    ?.subscribe(
                        { track ->
                            if (originalParams === queryContext && playContext.currentIndex == currentIndex) {
                                if (playContext.nextMetadata == null) {
                                    playContext.nextIndex = nextIndex
                                    playContext.nextMetadata = track.firstOrNull()
                                    prefetchNextTrackAudio()
                                }
                            }
                        },
                        { error ->
                            Log.e(TAG, "failed to prefetch next track!", error)
                        })
            }
        }
    }

    @SuppressLint("CheckResult")
    private fun loadQueueAndPlay(newParams: QueryContext, startIndex: Int, offsetMs: Int = 0) {
        state = PlaybackState.Buffering

        cancelScheduledPausedSleep()
        SystemService.wakeup()

        pausedByTransientLoss = false

        val newPlayContext = PlaybackContext()
        playContext.stopPlaybackAndReset()
        playContext = newPlayContext
        playContext.currentIndex = startIndex

        if (queryContext !== newParams) {
            queueEndpoint = Application.appComponent.webSocketService().connectedEndpoint
        }
        queryContext = newParams

        val countMessage = playlistQueryFactory.count() ?: return

        countMessage
            .concatMap { count ->
                getCurrentAndNextTrackMessages(playContext, count)
            }
            .subscribeBy(
                onNext = { track ->
                    if (playContext.currentMetadata == null) {
                        playContext.currentMetadata = track.firstOrNull()
                    }
                    else {
                        playContext.nextMetadata = track.firstOrNull()
                    }
                },
                onError = { error ->
                    Log.e(TAG, "failed to load track to play!", error)
                    state = PlaybackState.Stopped
                },
                onComplete = {
                    if (this.queryContext === newParams && playContext === newPlayContext) {
                        notifyEventListeners()

                        val uri = getUri(playContext.currentMetadata)

                        if (uri != null) {
                            playContext.currentPlayer = PlayerWrapper.newInstance(cacheOnly = playlistQueryFactory.offline())
                            playContext.currentPlayer?.setOnStateChangedListener(onCurrentPlayerStateChanged)
                            playContext.currentPlayer?.play(uri, playContext.currentMetadata!!, offsetMs)
                        }
                    }
                    else {
                        Log.d(TAG, "onComplete fired, but queryContext/context changed. discarding!")
                    }
                })
    }

    private fun cancelScheduledPausedSleep() {
        SystemService.wakeup()
        handler.removeCallbacks(pauseServiceSleepRunnable)
    }

    private fun schedulePausedSleep() {
        handler.removeCallbacks(pauseServiceSleepRunnable)
        handler.postDelayed(pauseServiceSleepRunnable, PAUSED_SERVICE_SLEEP_DELAY_MS.toLong())
    }

    @SuppressLint("CheckResult")
    private fun precacheTrackMetadataPage(start: Int) {
        val originalParams = queryContext
        val query = playlistQueryFactory.page(start, PRECACHE_METADATA_SIZE)

        if (query != null) {
            @Suppress("unused")
            query.observeOn(AndroidSchedulers.mainThread())
                .subscribeOn(AndroidSchedulers.mainThread())
                .subscribe(
                    { response ->
                        if (originalParams === this.queryContext) {
                            response.forEachIndexed { i, track ->
                                trackMetadataCache[start + i] = track
                            }
                        }
                    },
                    {
                        error -> Log.e(TAG, "failed to prefetch track metadata!", error)
                    })
        }
    }

    internal var queueEndpoint: URI? = null
        private set

    override var queryContext: QueryContext? = null
        private set

    var snapshotQueryFactory: ITrackListQueryFactory? = null

    val defaultQueryFactory: ITrackListQueryFactory = object : ITrackListQueryFactory {
        override fun count(): Observable<Int>? {
            val params = queryContext
            if (params != null) {
                return if (params.hasCategory()) {
                    metadataProxy.getTrackCountByCategory(
                        params.category ?: "", params.categoryId, params.filter)
                }
                else {
                    metadataProxy.getTrackCount(params.filter)
                }
            }
            return null
        }

        override fun page(offset: Int, limit: Int): Observable<List<ITrack>>? {
            val params = queryContext
            if (params != null) {
                return if (params.hasCategory()) {
                    metadataProxy.getTracksByCategory(
                        params.category ?: "", params.categoryId, limit, offset, params.filter)
                }
                else {
                    metadataProxy.getTracks(limit, offset, params.filter)
                }
            }
            return null
        }

        override fun offline(): Boolean {
            return queryContext?.category == Metadata.Category.OFFLINE
        }
    }

    override val playlistQueryFactory: ITrackListQueryFactory = object : ITrackListQueryFactory {
        override fun count(): Observable<Int>? =
            snapshotQueryFactory?.count() ?: defaultQueryFactory.count()

        override fun page(offset: Int, limit: Int): Observable<List<ITrack>>? =
            snapshotQueryFactory?.page(offset, limit) ?: defaultQueryFactory.page(offset, limit)

        override fun offline(): Boolean =
            snapshotQueryFactory?.offline() ?: defaultQueryFactory.offline()
    }

    init {
        this.audioManager = Application.instance.getSystemService(Context.AUDIO_SERVICE) as AudioManager
        this.lastSystemVolume = audioManager?.getStreamVolume(AudioManager.STREAM_MUSIC) ?: 0
        this.repeatMode = RepeatMode.from(this.prefs.getString(REPEAT_MODE_PREF, RepeatMode.None.toString())!!)
        this.audioManager = context.getSystemService(Context.AUDIO_SERVICE) as AudioManager
        context.contentResolver.registerContentObserver(Settings.System.CONTENT_URI, true, SettingsContentObserver())
    }

    private fun detachable() =
        listeners.size == 0 && state == PlaybackState.Stopped

    private val metadataProxyDisconnectRunnable = object: Runnable {
        override fun run() {
            if (detachable()) {
                metadataProxy.detach()
            }
        }
    }

    private val pauseServiceSleepRunnable = object: Runnable {
        override fun run() {
            SystemService.sleep()
        }
    }

    private val audioFocusChangeListener = AudioManager.OnAudioFocusChangeListener { flag: Int ->
        when (flag) {
            AudioManager.AUDIOFOCUS_GAIN,
            AudioManager.AUDIOFOCUS_GAIN_TRANSIENT,
            AudioManager.AUDIOFOCUS_GAIN_TRANSIENT_EXCLUSIVE,
            AudioManager.AUDIOFOCUS_GAIN_TRANSIENT_MAY_DUCK -> {
                PlayerWrapper.unduck()
                if (pausedByTransientLoss) {
                    pausedByTransientLoss = false
                    resume()
                }
            }

            AudioManager.AUDIOFOCUS_LOSS -> {
                killAudioFocus()
                pause()
            }

            AudioManager.AUDIOFOCUS_LOSS_TRANSIENT -> when (state) {
                PlaybackState.Playing,
                PlaybackState.Buffering -> pauseTransient()
                else -> { }
            }

            AudioManager.AUDIOFOCUS_LOSS_TRANSIENT_CAN_DUCK -> PlayerWrapper.duck()
        }
    }

    private inner class SettingsContentObserver : ContentObserver(Handler(Looper.getMainLooper())) {
        override fun deliverSelfNotifications(): Boolean {
            return false
        }

        override fun onChange(selfChange: Boolean) {
            super.onChange(selfChange)

            val currentVolume = audioManager?.getStreamVolume(AudioManager.STREAM_MUSIC) ?: 0
            if (currentVolume != lastSystemVolume) {
                lastSystemVolume = currentVolume
                notifyEventListeners()
            }
        }
    }

    companion object {
        private const val TAG = "StreamingPlayback"
        private const val REPEAT_MODE_PREF = "streaming_playback_repeat_mode"
        private const val PREV_TRACK_GRACE_PERIOD_MILLIS = 3500
        private const val MAX_TRACK_METADATA_CACHE_SIZE = 50
        private const val PRECACHE_METADATA_SIZE = 10
        private const val PAUSED_SERVICE_SLEEP_DELAY_MS = 1000 * 60 * 5 /* 5 minutes */
        private const val DATA_PROVIDER_DISCONNECT_DELAY_MS = 5000
    }
}
