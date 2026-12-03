package io.casey.musikcube.remote.service.websocket.model.impl.remote

import io.casey.musikcube.remote.Application
import io.casey.musikcube.remote.injection.DaggerDataComponent
import io.casey.musikcube.remote.service.websocket.model.IMetadataProxy
import io.casey.musikcube.remote.service.websocket.model.ITrack
import io.casey.musikcube.remote.service.websocket.model.ITrackListQueryFactory
import org.json.JSONObject
import javax.inject.Inject

class IdListTrackListQueryFactory(private val idList: List<String>): ITrackListQueryFactory {
    @Inject
    lateinit var metadataProxy: IMetadataProxy

    init {
        DaggerDataComponent.builder()
            .appComponent(Application.appComponent)
            .build().inject(this)

        metadataProxy.attach()
    }

    override suspend fun page(offset: Int, limit: Int): List<ITrack> {
        val start = offset.coerceIn(0, idList.size)
        val length = limit.coerceIn(0, idList.size - start)
        val ids = idList.subList(start, start + length)
        val tracks = metadataProxy.getTracks(ids.toSet())
        val missing = RemoteTrack(JSONObject())
        return ids.map { tracks[it] ?: missing }
    }

    override suspend fun count(): Int = idList.size

    override fun offline(): Boolean = false

    fun destroy() {
        metadataProxy.destroy()
    }
}