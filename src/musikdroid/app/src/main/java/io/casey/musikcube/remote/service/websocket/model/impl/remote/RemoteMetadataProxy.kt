package io.casey.musikcube.remote.service.websocket.model.impl.remote

import kotlinx.coroutines.*
import kotlinx.coroutines.flow.*
import io.casey.musikcube.remote.service.websocket.Messages
import io.casey.musikcube.remote.service.websocket.SocketMessage
import io.casey.musikcube.remote.service.websocket.WebSocketService
import io.casey.musikcube.remote.service.websocket.model.*
import org.json.JSONArray
import org.json.JSONObject

class RemoteMetadataProxy(private val service: WebSocketService) : IMetadataProxy {
    private val connectionStatePublisher = MutableSharedFlow<Pair<IMetadataProxy.State, IMetadataProxy.State>>(
        replay = 1, extraBufferCapacity = Int.MAX_VALUE - 1,
    )
    private val playlistChanges = MutableSharedFlow<Long>(extraBufferCapacity = Int.MAX_VALUE)
    private val playQueueStatePublisher = MutableSharedFlow<Unit>(extraBufferCapacity = Int.MAX_VALUE)
    private val authFailurePublisher = MutableSharedFlow<Unit>(extraBufferCapacity = Int.MAX_VALUE)

    override val state: IMetadataProxy.State
        get() = mapState(service.state)

    override suspend fun getAlbumPage(offset: Int, limit: Int, filter: String, category: String, id: Long): MetadataPage<IAlbum> {
        val message = SocketMessage.Builder.request(Messages.Request.QueryAlbums)
            .addOption(Messages.Key.CATEGORY, category)
            .addOption(Messages.Key.CATEGORY_ID, id)
            .addOption(Messages.Key.FILTER, filter)
            .addOption(Messages.Key.OFFSET, offset)
            .addOption(Messages.Key.LIMIT, limit)
            .build()
        val response = service.request(message, client)
        return withContext(Dispatchers.Default) {
            require(response.getIntOption(Messages.Key.OFFSET, -1) == offset)
            MetadataPage(response.getIntOption(Messages.Key.TOTAL, -1), toAlbumList(response))
        }
    }

    override suspend fun getCategoryPage(type: String, offset: Int, limit: Int, filter: String): MetadataPage<ICategoryValue> {
        return categoryPage(type, offset, limit, filter).let { response ->
            val rows = requireNotNull(response.getJsonArrayOption(Messages.Key.DATA))
            MetadataPage<ICategoryValue>(response.getIntOption(Messages.Key.TOTAL), List(rows.length()) {
                RemoteCategoryValue(type, rows.getJSONObject(it))
            })
        }
    }

    override suspend fun getCategoryLabel(type: String, id: Long): List<String> {
        fun label(response: SocketMessage): List<String> {
            val row = response.getJsonArrayOption(Messages.Key.DATA)?.optJSONObject(0)
            return if (row != null && row.getLong(Messages.Key.ID) == id) listOf(row.getString(Messages.Key.VALUE)) else emptyList()
        }
        return categoryPage(type, 0, 1, anchor = id).let { first ->
            val index = first.getIntOption(Messages.Key.ANCHOR_INDEX, -1)
            when (index) {
                -1 -> emptyList()
                0 -> label(first)
                else -> categoryPage(type, index, 1).let(::label)
            }
        }
    }

    private suspend fun categoryPage(type: String, offset: Int, limit: Int, filter: String = "", anchor: Long? = null): SocketMessage {
        val request = SocketMessage.Builder.request(Messages.Request.QueryCategory)
            .addOption(Messages.Key.CATEGORY, type)
            .addOption(Messages.Key.FILTER, filter)
            .addOption(Messages.Key.OFFSET, offset)
            .addOption(Messages.Key.LIMIT, limit)
        if (anchor != null) {
            request.addOption(Messages.Key.ANCHOR_ID, anchor)
        }
        return service.request(request.build(), client).let { response ->
            require(response.getIntOption(Messages.Key.OFFSET, -1) == offset &&
                response.getIntOption(Messages.Key.TOTAL, -1) >= 0)
            response
        }
    }

    override suspend fun getTrackCount(filter: String): Int {
        val message = SocketMessage.Builder
            .request(Messages.Request.QueryTracks)
            .addOption(Messages.Key.FILTER, filter)
            .addOption(Messages.Key.COUNT_ONLY, true)
            .build()

        return toCount(service.request(message, client))
    }

    override suspend fun getTracks(limit: Int, offset: Int, filter: String): List<ITrack> {
        val builder = SocketMessage.Builder
            .request(Messages.Request.QueryTracks)
            .addOption(Messages.Key.FILTER, filter)

        if (limit > 0 && offset >= 0) {
            builder.addOption(Messages.Key.LIMIT, limit)
            builder.addOption(Messages.Key.OFFSET, offset)
        }

        val socketMessage = service.request(builder.build(), client)
        return withContext(Dispatchers.Default) {
            toTrackList(socketMessage)
        }
    }

    override suspend fun getTracks(externalIds: Set<String>): Map<String, ITrack> {
        val jsonIds = JSONArray()
        externalIds.forEach { jsonIds.put(it) }

        val message = SocketMessage.Builder
            .request(Messages.Request.QueryTracksByExternalIds)
            .addOption(Messages.Key.EXTERNAL_IDS, jsonIds)
            .build()

        val socketMessage = service.request(message, client)
        return withContext(Dispatchers.Default) {
            val tracks = HashMap<String, ITrack>()
            val json = socketMessage.getJsonObjectOption(Messages.Key.DATA, JSONObject())!!
            json.keys().forEach { tracks[it] = RemoteTrack(json.getJSONObject(it)) }
            tracks
        }
    }

    override suspend fun listCategories(): List<String> {
        val message = SocketMessage.Builder
            .request(Messages.Request.ListCategories)
            .build()

        val socketMessage = service.request(message, client)
        return withContext(Dispatchers.Default) {
            toStringList(socketMessage)
        }
    }

    override suspend fun getTracks(filter: String): List<ITrack> =
        getTracks(-1, -1, filter)

    override suspend fun getTrackCountByCategory(category: String, id: Long, filter: String): Int {
        val message = SocketMessage.Builder
            .request(Messages.Request.QueryTracksByCategory)
            .addOption(Messages.Key.FILTER, filter)
            .addOption(Messages.Key.CATEGORY, category)
            .addOption(Messages.Key.ID, id)
            .addOption(Messages.Key.COUNT_ONLY, true)
            .build()

        return toCount(service.request(message, client))
    }

    override suspend fun getTrackIdsByCategory(category: String, id: Long, filter: String): List<String> {
        val message = SocketMessage.Builder
            .request(Messages.Request.QueryTracksByCategory)
            .addOption(Messages.Key.FILTER, filter)
            .addOption(Messages.Key.CATEGORY, category)
            .addOption(Messages.Key.ID, id)
            .addOption(Messages.Key.COUNT_ONLY, false)
            .addOption(Messages.Key.IDS_ONLY, true)
            .build()

        return toStringList(service.request(message, client))
    }

    override suspend fun getTracksByCategory(category: String, id: Long, filter: String): List<ITrack> =
        getTracksByCategory(category, id, -1, -1, filter)

    override suspend fun getTracksByCategory(category: String, id: Long, limit: Int, offset: Int, filter: String): List<ITrack> {
        val builder = SocketMessage.Builder
            .request(Messages.Request.QueryTracksByCategory)
            .addOption(Messages.Key.FILTER, filter)
            .addOption(Messages.Key.CATEGORY, category)
            .addOption(Messages.Key.ID, id)

        if (limit > 0 && offset >= 0) {
            builder.addOption(Messages.Key.LIMIT, limit)
            builder.addOption(Messages.Key.OFFSET, offset)
        }

        val socketMessage = service.request(builder.build(), client)
        return withContext(Dispatchers.Default) {
            toTrackList(socketMessage)
        }
    }

    override suspend fun getPlayQueueTracksCount(type: PlayQueueType): Int {
        val message = SocketMessage.Builder
            .request(Messages.Request.QueryPlayQueueTracks)
            .addOption(Messages.Key.COUNT_ONLY, true)
            .addOption(Messages.Key.TYPE, type.rawValue)
            .build()

        return toCount(service.request(message, client))
    }

    override suspend fun getPlayQueueTracks(type: PlayQueueType): List<ITrack> =
        getPlayQueueTracks(-1, -1, type)

    override suspend fun getPlayQueueTracks(limit: Int, offset: Int, type: PlayQueueType, queueVersion: Long?): List<ITrack> {
        val builder = SocketMessage.Builder
            .request(Messages.Request.QueryPlayQueueTracks)
            .addOption(Messages.Key.TYPE, type.rawValue)

        queueVersion?.let { builder.addOption(Messages.Key.QUEUE_VERSION, it) }

        if (limit > 0 && offset >= 0) {
            builder.addOption(Messages.Key.LIMIT, limit)
            builder.addOption(Messages.Key.OFFSET, offset)
        }

        val socketMessage = service.request(builder.build(), client)
        return withContext(Dispatchers.Default) {
            toTrackList(socketMessage, queueVersion)
        }
    }

    override suspend fun getPlayQueueTrackIds(type: PlayQueueType): List<String> =
        getPlayQueueTrackIds(-1, -1, type)

    override suspend fun snapshotPlayQueue(): Boolean {
        val message = SocketMessage.Builder
            .request(Messages.Request.SnapshotPlayQueue)
            .build()

        return isSuccessful(service.request(message, client))
    }

    override fun invalidatePlayQueueSnapshot() {
        val message = SocketMessage.Builder
            .request(Messages.Request.InvalidatePlayQueueSnapshot)
            .build()

        @Suppress("CheckResult")
        service.send(message)
    }

    override suspend fun getPlayQueueTrackIds(limit: Int, offset: Int, type: PlayQueueType): List<String> {
        val builder = SocketMessage.Builder
            .request(Messages.Request.QueryPlayQueueTracks)
            .addOption(Messages.Key.IDS_ONLY, true)
            .addOption(Messages.Key.TYPE, type.rawValue)

        if (limit > 0 && offset >= 0) {
            builder.addOption(Messages.Key.LIMIT, limit)
            builder.addOption(Messages.Key.OFFSET, offset)
        }

        val socketMessage = service.request(builder.build(), client)
        return withContext(Dispatchers.Default) {
            toStringList(socketMessage)
        }
    }

    override suspend fun createPlaylist(playlistName: String, categoryType: String, categoryId: Long, filter: String): Long {
        if (playlistName.isBlank()) {
            return 0
        }

        val message = SocketMessage.Builder
            .request(Messages.Request.SavePlaylist)
            .addOption(Messages.Key.PLAYLIST_NAME, playlistName)
            .addOption(Messages.Key.SUBQUERY, createTrackListSubquery(categoryType, categoryId, filter))
            .build()

        return extractPlaylistId(service.request(message, client))
    }

    override suspend fun createPlaylist(playlistName: String, tracks: List<ITrack>): Long {
        if (playlistName.isBlank()) {
            return 0
        }

        val externalIds = JSONArray()
        tracks.forEach {
            if (it.externalId.isNotEmpty()) {
                externalIds.put(it.externalId)
            }
        }

        val message = SocketMessage.Builder
            .request(Messages.Request.SavePlaylist)
            .addOption(Messages.Key.PLAYLIST_NAME, playlistName)
            .addOption(Messages.Key.EXTERNAL_IDS, externalIds)
            .build()

        return extractPlaylistId(service.request(message, client))
    }

    override suspend fun createPlaylistWithExternalIds(playlistName: String, externalIds: List<String>): Long {
        if (playlistName.isBlank()) {
            return -1L
        }

        val jsonArray = JSONArray()
        externalIds.forEach { jsonArray.put(it) }

        val message = SocketMessage.Builder
            .request(Messages.Request.SavePlaylist)
            .addOption(Messages.Key.PLAYLIST_NAME, playlistName)
            .addOption(Messages.Key.EXTERNAL_IDS, jsonArray)
            .build()

        return extractPlaylistId(service.request(message, client))
    }

    override suspend fun overwritePlaylistWithExternalIds(playlistId: Long, externalIds: List<String>): Long {
        if (playlistId < 0L) {
            return -1L
        }

        val jsonArray = JSONArray()
        externalIds.forEach { jsonArray.put(it) }

        val message = SocketMessage.Builder
            .request(Messages.Request.SavePlaylist)
            .addOption(Messages.Key.PLAYLIST_ID, playlistId)
            .addOption(Messages.Key.EXTERNAL_IDS, jsonArray)
            .build()

        return extractPlaylistId(service.request(message, client))
    }

    override suspend fun appendToPlaylist(playlistId: Long, categoryType: String, categoryId: Long, filter: String, offset: Long): Boolean {
        val message = SocketMessage.Builder
            .request(Messages.Request.AppendToPlaylist)
            .addOption(Messages.Key.PLAYLIST_ID, playlistId)
            .addOption(Messages.Key.OFFSET, offset)
            .addOption(Messages.Key.SUBQUERY, createTrackListSubquery(categoryType, categoryId, filter))
            .build()

        return isSuccessful(service.request(message, client))
    }

    override suspend fun appendToPlaylist(playlistId: Long, tracks: List<ITrack>, offset: Long): Boolean {
        val externalIds = JSONArray()
        tracks.forEach {
            if (it.externalId.isNotEmpty()) {
                externalIds.put(it.externalId)
            }
        }

        val message = SocketMessage.Builder
            .request(Messages.Request.AppendToPlaylist)
            .addOption(Messages.Key.PLAYLIST_ID, playlistId)
            .addOption(Messages.Key.EXTERNAL_IDS, externalIds)
            .addOption(Messages.Key.OFFSET, offset)
            .build()

        return isSuccessful(service.request(message, client))
    }

    override suspend fun appendToPlaylist(playlistId: Long, categoryValue: ICategoryValue): Boolean =
        appendToPlaylist(playlistId, categoryValue.type, categoryValue.id)

    override suspend fun appendToPlaylistWithExternalIds(playlistId: Long, externalIds: List<String>, offset: Long): Boolean {
        val jsonArray = JSONArray()
        externalIds.forEach { jsonArray.put(it) }

        val message = SocketMessage.Builder
            .request(Messages.Request.AppendToPlaylist)
            .addOption(Messages.Key.PLAYLIST_ID, playlistId)
            .addOption(Messages.Key.EXTERNAL_IDS, jsonArray)
            .addOption(Messages.Key.OFFSET, offset)
            .build()

        return isSuccessful(service.request(message, client))
    }

    override suspend fun removeTracksFromPlaylist(playlistId: Long, externalIds: List<String>, sortOrders: List<Int>): Int {
        val jsonIds = JSONArray()
        externalIds.forEach { jsonIds.put(it) }

        val jsonOrders = JSONArray()
        sortOrders.forEach { jsonOrders.put(it) }

        val message = SocketMessage.Builder
            .request(Messages.Request.RemoveTracksFromPlaylist)
            .addOption(Messages.Key.PLAYLIST_ID, playlistId)
            .addOption(Messages.Key.EXTERNAL_IDS, jsonIds)
            .addOption(Messages.Key.SORT_ORDERS, jsonOrders)
            .build()

        return toCount(service.request(message, client))
    }

    override suspend fun renamePlaylist(playlistId: Long, newName: String): Boolean {
        if (newName.isBlank()) {
            return false
        }

        val message = SocketMessage.Builder
            .request(Messages.Request.RenamePlaylist)
            .addOption(Messages.Key.PLAYLIST_ID, playlistId)
            .addOption(Messages.Key.PLAYLIST_NAME, newName)
            .build()

        return isSuccessful(service.request(message, client))
    }

    override suspend fun deletePlaylist(playlistId: Long): Boolean {
        val message = SocketMessage.Builder
            .request(Messages.Request.DeletePlaylist)
            .addOption(Messages.Key.PLAYLIST_ID, playlistId)
            .build()

        return isSuccessful(service.request(message, client))
    }

    override suspend fun listOutputDrivers(): IOutputs {
        val message = SocketMessage.Builder
            .request(Messages.Request.ListOutputDrivers)
            .build()

        return toOutputs(service.request(message, client))
    }

    override suspend fun setDefaultOutputDriver(driverName: String, deviceId: String): Boolean {
        val message = SocketMessage.Builder
            .request(Messages.Request.SetDefaultOutputDriver)
            .addOption(Messages.Key.DRIVER_NAME, driverName)
            .addOption(Messages.Key.DEVICE_ID, deviceId)
            .build()

        return isSuccessful(service.request(message, client))
    }

    override suspend fun getGainSettings(): IGainSettings {
        val message = SocketMessage.Builder
            .request(Messages.Request.GetGainSettings)
            .build()

        return service.request(message, client)
            .let { socketMessage ->
                RemoteGainSettings(socketMessage.getJsonObject())
            }
    }

    override suspend fun updateGainSettings(replayGainMode: ReplayGainMode, preampGain: Float): Boolean {
        val message = SocketMessage.Builder
            .request(Messages.Request.SetGainSettings)
            .addOption(Messages.Key.REPLAYGAIN_MODE, replayGainMode.rawValue)
            .addOption(Messages.Key.PREAMP_GAIN, preampGain)
            .build()

        return isSuccessful(service.request(message, client))
    }

    override suspend fun getEqualizerSettings(): IEqualizerSettings {
        val message = SocketMessage.Builder
            .request(Messages.Request.GetEqualizerSettings)
            .build()

        return service.request(message, client)
            .let { socketMessage ->
                RemoteEqualizerSettings(socketMessage.getJsonObject())
            }
    }

    override suspend fun updateEqualizerSettings(enabled: Boolean, freqs: Array<Double>): Boolean {
        val message = SocketMessage.Builder
            .request(Messages.Request.SetEqualizerSettings)
            .addOption(Messages.Key.ENABLED, enabled)
            .addOption(Messages.Key.BANDS, JSONArray().apply {
                freqs.forEach { this.put(it) }
            })
            .build()

        return isSuccessful(service.request(message, client))
    }

    override suspend fun reindexMetadata(): Boolean {
        return runIndexer(Messages.Value.REINDEX)
    }

    override suspend fun rebuildMetadata(): Boolean {
        return runIndexer(Messages.Value.REBUILD)
    }

    override suspend fun getTransportType(): TransportType {
        val message = SocketMessage.Builder
            .request(Messages.Request.GetTransportType)
            .build()

        return service.request(message, client)
            .let { socketMessage ->
                TransportType.find(
                    socketMessage.getStringOption(Messages.Key.TYPE,
                    TransportType.Gapless.rawValue))
            }
    }

    override suspend fun setTransportType(type: TransportType): Boolean {
        val message = SocketMessage.Builder
            .request(Messages.Request.SetTransportType)
            .addOption(Messages.Key.TYPE, type.rawValue)
            .build()

        return isSuccessful(service.request(message, client))
    }

    override fun observeState(): SharedFlow<Pair<IMetadataProxy.State, IMetadataProxy.State>> =
        connectionStatePublisher.asSharedFlow()

    override fun observePlaylistChanges(): SharedFlow<Long> = playlistChanges.asSharedFlow()

    override fun observePlayQueue(): SharedFlow<Unit> =
        playQueueStatePublisher.asSharedFlow()

    override fun observeAuthFailure(): SharedFlow<Unit> =
        authFailurePublisher.asSharedFlow()

    override fun attach() {
        service.addClient(client)
    }

    override fun detach() {
        service.cancelMessages(client)
        service.removeClient(client)
    }

    override fun destroy() {
        detach()
    }

    private suspend fun runIndexer(type: String): Boolean {
        val message = SocketMessage.Builder
            .request(Messages.Request.RunIndexer)
            .addOption(Messages.Key.TYPE, type)
            .build()

        return isSuccessful(service.request(message, client))
    }

    private val client: WebSocketService.Client = object : WebSocketService.Client {
        override fun onStateChanged(newState: WebSocketService.State, oldState: WebSocketService.State) {
            connectionStatePublisher.tryEmit(Pair(mapState(newState), mapState(oldState)))
        }

        override fun onMessageReceived(message: SocketMessage) {
            if (message.type == SocketMessage.Type.Broadcast) {
                if (Messages.Broadcast.PlayQueueChanged.matches(message.name)) {
                    playQueueStatePublisher.tryEmit(Unit)
                } else if (Messages.Broadcast.LibraryChanged.matches(message.name) &&
                    message.getStringOption(Messages.Key.TYPE) == "playlist"
                ) {
                    val change = message.getOption<Any>(Messages.Key.CHANGE)
                    val id = message.getOption<Any>(Messages.Key.PLAYLIST_ID)
                    if (change is Int && change in PLAYLIST_CHANGES && (id is Long || id is Int)) {
                        (id as Number).toLong().takeIf { it > 0 }?.let { playlistChanges.tryEmit(it) }
                    }
                }
            }
        }

        override fun onInvalidPassword() {
            authFailurePublisher.tryEmit(Unit)
        }
    }

    private fun mapState(state: WebSocketService.State): IMetadataProxy.State =
        when (state) {
            WebSocketService.State.Disconnected -> IMetadataProxy.State.Disconnected
            WebSocketService.State.Connecting -> IMetadataProxy.State.Connecting
            WebSocketService.State.Connected -> IMetadataProxy.State.Connected
        }

    companion object {
        /* mc_playlist_event_type from MC_PLAYLIST_CONTENTS_CHANGED through MC_PLAYLIST_DELETED. */
        private val PLAYLIST_CHANGES = 0..3

        private fun createTrackListSubquery(categoryType: String, categoryId: Long, filter: String): JSONObject {
            val type = if (categoryType.isNotEmpty() && categoryId > 0)
                Messages.Request.QueryTracksByCategory else Messages.Request.QueryTracks

            val suboptions = JSONObject()

            if (type == Messages.Request.QueryTracksByCategory) {
                suboptions.put(Messages.Key.CATEGORY, categoryType)
                suboptions.put(Messages.Key.ID, categoryId)
            }

            if (filter.isNotBlank()) {
                suboptions.put(Messages.Key.FILTER, filter)
            }

            return JSONObject()
                .put(Messages.Key.TYPE, type.toString())
                .put(Messages.Key.OPTIONS, suboptions)
        }

        private fun toOutputs(socketMessage: SocketMessage): IOutputs {
            val outputList = ArrayList<IOutput>()
            val allOutputs = socketMessage.getJsonArrayOption(Messages.Key.ALL, JSONArray())!!
            val selectedOutput = socketMessage.getJsonObjectOption(Messages.Key.SELECTED, JSONObject())!!

            for (i in 0 until allOutputs.length()) {
                outputList.add(RemoteOutput(allOutputs.getJSONObject(i)))
            }

            return RemoteOutputs(
                selectedOutput.optString(Messages.Key.DRIVER_NAME, ""),
                selectedOutput.optString(Messages.Key.DEVICE_ID, ""),
                outputList)
        }

        private fun toTrackList(socketMessage: SocketMessage, queueVersion: Long? = null): List<ITrack> {
            val tracks = ArrayList<ITrack>()
            val json = socketMessage.getJsonArrayOption(Messages.Key.DATA, JSONArray())!!
            for (i in 0 until json.length()) {
                tracks.add(RemoteTrack(json.getJSONObject(i), queueVersion))
            }
            return tracks
        }

        private fun toAlbumList(socketMessage: SocketMessage): List<IAlbum> {
            val albums = ArrayList<IAlbum>()
            val json = socketMessage.getJsonArrayOption(Messages.Key.DATA, JSONArray())!!
            for (i in 0 until json.length()) {
                albums.add(RemoteAlbum(json.getJSONObject(i)))
            }
            return albums
        }

        private fun toStringList(socketMessage: SocketMessage): List<String> {
            val strings = ArrayList<String>()
            val json = socketMessage.getJsonArrayOption(Messages.Key.DATA, JSONArray())!!
            for (i in 0 until json.length()) {
                strings.add(json.getString(i))
            }
            return strings
        }

        private fun toCount(message: SocketMessage): Int {
            return message.getIntOption(Messages.Key.COUNT, 0)
        }

        private fun isSuccessful(message: SocketMessage): Boolean {
            return message.getBooleanOption(Messages.Key.SUCCESS, false)
        }

        private fun extractPlaylistId(message: SocketMessage): Long {
            return message.getLongOption(Messages.Key.PLAYLIST_ID, 0)
        }
    }
}