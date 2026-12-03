package io.casey.musikcube.remote.ui.navigation

import androidx.navigation3.runtime.NavBackStack
import androidx.navigation3.runtime.NavKey
import java.net.URLDecoder
import java.net.URLEncoder
import java.util.UUID
import kotlinx.serialization.KSerializer
import kotlinx.serialization.Serializable
import kotlinx.serialization.descriptors.PrimitiveKind
import kotlinx.serialization.descriptors.PrimitiveSerialDescriptor
import kotlinx.serialization.encoding.Decoder
import kotlinx.serialization.encoding.Encoder

private const val root = "musikcube://app"

@Serializable(with = DestinationSerializer::class)
internal sealed class Destination(val uri: String) {
    data object Home : Destination("$root/home")
    data object Settings : Destination("$root/settings")
    data object Diagnostics : Destination("$root/settings/diagnostics")
    data object Equalizer : Destination("$root/settings/server/equalizer")
    data object RemoteSettings : Destination("$root/settings/server")

    sealed class Browse(path: String) : Destination("$root/browse/$path")
    data object Albums : Browse("albums")
    data object Tracks : Browse("tracks")
    data object Artists : Browse("artists")
    data object Playlists : Browse("playlists")
    data object Offline : Browse("offline")
    data class Search(val query: String = "") : Destination(
        if (query.isEmpty()) "$root/browse/search" else "$root/browse/search?q=" + URLEncoder.encode(query, "UTF-8"),
    )

    sealed class Detail(endpointId: String, category: String, id: Long) :
        Destination("$root/libraries/$endpointId/$category/$id") {
        init {
            require(endpointId.matches(endpointIdentifier) && id > 0)
        }
    }
    data class Album(val endpointId: String, val albumId: Long) : Detail(endpointId, "albums", albumId)
    data class Artist(val endpointId: String, val artistId: Long) : Detail(endpointId, "artists", artistId)
    data class Playlist(val endpointId: String, val playlistId: Long) : Detail(endpointId, "playlists", playlistId)

    data object Queue : Destination("$root/playback/queue")

    companion object {
        private val endpointIdentifier = Regex("[A-Za-z0-9_-]+")
        private val detailPath = Regex("$root/libraries/([A-Za-z0-9_-]+)/(albums|artists|playlists)/([1-9][0-9]*)")

        fun resolve(uri: String): Destination? {
            return when (uri) {
                Home.uri -> Home
                Albums.uri -> Albums
                Artists.uri -> Artists
                Tracks.uri -> Tracks
                Offline.uri -> Offline
                Playlists.uri -> Playlists
                Diagnostics.uri -> Diagnostics
                Equalizer.uri -> Equalizer
                RemoteSettings.uri -> RemoteSettings
                Settings.uri -> Settings
                "$root/playback/now-playing" -> Queue
                Queue.uri -> Queue
                "$root/browse/search" -> Search()
                else -> {
                    val prefix = "$root/browse/search?q="
                    if (uri.startsWith(prefix)) {
                        val query = try {
                            URLDecoder.decode(uri.substring(prefix.length), "UTF-8")
                        } catch (_: IllegalArgumentException) {
                            return null
                        }
                        return Search(query).takeIf { it.uri == uri }
                    }
                    val match = detailPath.matchEntire(uri) ?: return null
                    val (endpointId, category, value) = match.destructured
                    val id = value.toLongOrNull() ?: return null
                    when (category) {
                        "albums" -> Album(endpointId, id)
                        "artists" -> Artist(endpointId, id)
                        "playlists" -> Playlist(endpointId, id)
                        else -> null
                    }
                }
            }
        }
    }
}

internal object DestinationSerializer : KSerializer<Destination> {
    override val descriptor = PrimitiveSerialDescriptor("DestinationUri", PrimitiveKind.STRING)
    override fun serialize(encoder: Encoder, value: Destination) = encoder.encodeString(value.uri)
    override fun deserialize(decoder: Decoder): Destination =
        requireNotNull(Destination.resolve(decoder.decodeString()))
}

/* one entry in navigation history. the destination says what to show. the id
keys the saved UI state for this entry. switching browse tabs or editing the
filter keeps the id so Back still returns directly to home. */
@Serializable
internal data class Visit(
    val destination: Destination,
    val id: String = UUID.randomUUID().toString(),
    val title: String = "",
    val subtitle: String = "",
    val filter: String? = null,
) : NavKey

@Serializable
internal class Router(
    private val history: NavBackStack<Visit> = NavBackStack(Visit(Destination.Home)),
) {
    val searchQuery: String get() = history.getOrNull(1)?.filter.orEmpty()

    fun setBrowseFilter(filter: String?) {
        val browse = history.last()
        if (browse.destination is Destination.Browse && browse.filter != filter) {
            history[history.lastIndex] = browse.copy(filter = filter)
        }
    }

    val entries: List<Visit> get() = history

    fun back() {
        if (history.last().filter != null) {
            setBrowseFilter(null)
            return
        }
        if (history.size > 1) {
            history.removeAt(history.lastIndex)
        }
    }

    fun openUri(uri: String): Boolean {
        val destination = Destination.resolve(uri) ?: return false
        open(destination)
        return true
    }

    fun open(destination: Destination) = open(Visit(destination))

    fun openDetail(destination: Destination.Detail, title: String, subtitle: String = "") =
        open(Visit(destination, title = title, subtitle = subtitle))

    private fun open(visit: Visit) {
        val destination = visit.destination
        if (destination is Destination.Search) {
            val category = history.getOrNull(1)?.destination as? Destination.Browse ?: Destination.Albums
            open(category)
            setBrowseFilter(destination.query)
            return
        }
        if (history.last().destination == destination) {
            return
        }
        when (destination) {
            Destination.Home -> history.subList(1, history.size).clear()
            is Destination.Browse -> {
                val browse = history.getOrNull(1)
                if (browse?.destination is Destination.Browse) {
                    history.subList(2, history.size).clear()
                    history[1] = browse.copy(destination = destination)
                    return
                }
                history.subList(1, history.size).clear()
            }
            is Destination.Detail -> {
                if (history.last().destination == Destination.Queue) {
                    history.removeAt(history.lastIndex)
                }
            }
            Destination.Queue, Destination.Settings, Destination.Diagnostics, Destination.Equalizer, Destination.RemoteSettings -> Unit
            is Destination.Search -> error("search resolves to the browse filter")
        }
        if (history.last().destination != destination) {
            history.add(visit)
        }
    }
}
