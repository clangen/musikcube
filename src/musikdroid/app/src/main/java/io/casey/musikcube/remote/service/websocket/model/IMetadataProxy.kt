package io.casey.musikcube.remote.service.websocket.model


import kotlinx.coroutines.flow.SharedFlow

data class MetadataPage<T>(val total: Int, val items: List<T>)

interface IMetadataProxy {
    enum class State { Disconnected, Connecting, Connected }

    fun attach()
    fun detach()
    fun destroy()

    fun observeState(): SharedFlow<Pair<State, State>>
    fun observePlaylistChanges(): SharedFlow<Long>
    fun observePlayQueue(): SharedFlow<Unit>
    fun observeAuthFailure(): SharedFlow<Unit>

    suspend fun getAlbumPage(offset: Int, limit: Int, filter: String = "", category: String = "", id: Long = 0): MetadataPage<IAlbum>
    suspend fun getCategoryPage(type: String, offset: Int, limit: Int, filter: String = ""): MetadataPage<ICategoryValue>

    suspend fun getTrackCount(filter: String = ""): Int
    suspend fun getTracks(filter: String = ""): List<ITrack>
    suspend fun getTracks(limit: Int, offset: Int, filter: String = ""): List<ITrack>
    suspend fun getTracks(externalIds: Set<String>): Map<String, ITrack>

    suspend fun listCategories(): List<String>

    suspend fun getTrackCountByCategory(category: String, id: Long, filter: String = ""): Int
    suspend fun getTrackIdsByCategory(category: String, id: Long, filter: String = ""): List<String>
    suspend fun getTracksByCategory(category: String, id: Long, filter: String = ""): List<ITrack>
    suspend fun getTracksByCategory(category: String, id: Long, limit: Int, offset: Int, filter: String = ""): List<ITrack>

    suspend fun getPlayQueueTracksCount(type: PlayQueueType = PlayQueueType.Live): Int
    suspend fun getPlayQueueTracks(type: PlayQueueType = PlayQueueType.Live): List<ITrack>
    suspend fun getPlayQueueTracks(limit: Int, offset: Int, type: PlayQueueType = PlayQueueType.Live, queueVersion: Long? = null): List<ITrack>
    suspend fun getPlayQueueTrackIds(limit: Int, offset: Int, type: PlayQueueType = PlayQueueType.Live): List<String>
    suspend fun getPlayQueueTrackIds(type: PlayQueueType = PlayQueueType.Live): List<String>
    suspend fun snapshotPlayQueue(): Boolean
    fun invalidatePlayQueueSnapshot()

    suspend fun getCategoryLabel(type: String, id: Long): List<String>

    suspend fun createPlaylist(playlistName: String, categoryType: String = "", categoryId: Long = -1, filter: String = ""): Long
    suspend fun createPlaylist(playlistName: String, tracks: List<ITrack> = ArrayList()): Long
    suspend fun createPlaylistWithExternalIds(playlistName: String, externalIds: List<String> = ArrayList()): Long
    suspend fun overwritePlaylistWithExternalIds(playlistId: Long, externalIds: List<String> = ArrayList()): Long
    suspend fun appendToPlaylist(playlistId: Long, categoryType: String = "", categoryId: Long = -1, filter: String = "", offset: Long = -1): Boolean
    suspend fun appendToPlaylist(playlistId: Long, tracks: List<ITrack> = ArrayList(), offset: Long = -1): Boolean
    suspend fun appendToPlaylist(playlistId: Long, categoryValue: ICategoryValue): Boolean
    suspend fun appendToPlaylistWithExternalIds(playlistId: Long, externalIds: List<String> = ArrayList(), offset: Long = -1): Boolean
    suspend fun renamePlaylist(playlistId: Long, newName: String): Boolean
    suspend fun deletePlaylist(playlistId: Long): Boolean
    suspend fun removeTracksFromPlaylist(playlistId: Long, externalIds: List<String>, sortOrders: List<Int>): Int

    suspend fun listOutputDrivers(): IOutputs
    suspend fun setDefaultOutputDriver(driverName: String, deviceId: String = ""): Boolean

    suspend fun getGainSettings(): IGainSettings
    suspend fun updateGainSettings(replayGainMode: ReplayGainMode, preampGain: Float): Boolean

    suspend fun getEqualizerSettings(): IEqualizerSettings
    suspend fun updateEqualizerSettings(enabled: Boolean, freqs: Array<Double>): Boolean

    suspend fun reindexMetadata(): Boolean
    suspend fun rebuildMetadata(): Boolean

    suspend fun getTransportType(): TransportType
    suspend fun setTransportType(type: TransportType): Boolean

    val state: State
}
