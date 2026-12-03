package io.casey.musikcube.remote.service.websocket.model


interface ITrackListQueryFactory {
    suspend fun count(): Int?
    suspend fun page(offset: Int, limit: Int): List<ITrack>?
    fun offline(): Boolean
}