package io.casey.musikcube.remote.service.websocket.model.impl.remote

import io.casey.musikcube.remote.service.playback.impl.remote.Metadata
import io.casey.musikcube.remote.service.websocket.model.IEnvironment
import org.json.JSONObject
import java.util.UUID

/* match musikcore's IsLibraryUuid. old address hashes are version 3. */
private val libraryUuid = Regex("[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}")

class RemoteEnvironment(val json: JSONObject = JSONObject()): IEnvironment {
    /* without a valid database id, selections belong only to this login. */
    override val libraryId: String = (json.opt(Metadata.Environment.LIBRARY_UUID) as? String)
        ?.takeIf { libraryUuid.matches(it) } ?: "session-${UUID.randomUUID()}"

    override val apiVersion: Int
        get() = json.opt(Metadata.Environment.API_VERSION) as? Int ?: -1
    override val sdkVersion: Int
        get() = json.optInt(Metadata.Environment.SDK_VERSION, -1)
    override val serverVersion: String
        get() = json.optString(Metadata.Environment.APP_VERSION, "0.0.0")
}