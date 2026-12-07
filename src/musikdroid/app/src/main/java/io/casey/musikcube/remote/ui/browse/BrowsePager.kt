package io.casey.musikcube.remote.ui.browse

import io.casey.musikcube.remote.ui.albums.AlbumsScreen
import io.casey.musikcube.remote.ui.albums.openAlbum
import io.casey.musikcube.remote.ui.artists.ArtistsScreen
import io.casey.musikcube.remote.ui.home.homeCategories
import io.casey.musikcube.remote.ui.navigation.Destination
import io.casey.musikcube.remote.ui.navigation.Router
import io.casey.musikcube.remote.ui.playlists.PlaylistsScreen
import io.casey.musikcube.remote.ui.tracks.OfflineTracksScreen
import io.casey.musikcube.remote.ui.tracks.TracksScreen

import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.pager.HorizontalPager
import androidx.compose.foundation.pager.rememberPagerState
import androidx.compose.material3.SecondaryScrollableTabRow
import androidx.compose.material3.Tab
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.produceState
import androidx.compose.runtime.key
import androidx.compose.runtime.snapshotFlow
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import androidx.lifecycle.viewmodel.compose.LocalViewModelStoreOwner
import androidx.lifecycle.ViewModel
import androidx.lifecycle.ViewModelStore
import androidx.lifecycle.ViewModelStoreOwner
import androidx.lifecycle.viewmodel.compose.viewModel
import io.casey.musikcube.remote.R
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.filterNotNull

private val browseCategories = homeCategories + (Destination.Offline to R.string.nav_offline)

/* the navigation entry owns each tab's queries while detail or another tab is visible. */
private class BrowseTabModel : ViewModel(), ViewModelStoreOwner {
    override val viewModelStore = ViewModelStore()
    private var filter = ""

    fun forFilter(value: String): ViewModelStoreOwner {
        if (filter != value) {
            viewModelStore.clear()
            filter = value
        }
        return this
    }

    override fun onCleared() = viewModelStore.clear()
}

@Composable
internal fun Browse(page: Destination.Browse, router: Router) {
    val selected = browseCategories.indexOfFirst { it.first == page }

    val pager = rememberPagerState(initialPage = selected) { browseCategories.size }

    fun select(index: Int) {
        router.open(browseCategories[index].first)
    }

    LaunchedEffect(page) {
        if (pager.settledPage != selected || pager.isScrollInProgress) {
            pager.animateScrollToPage(selected)
        }
        snapshotFlow { if (pager.isScrollInProgress) null else pager.settledPage }
            .filterNotNull().collect { settled ->
                if (settled != selected && router.entries.last().destination == page) {
                    select(settled)
                }
            }
    }

    val onAlbum = router::openAlbum
    val query = router.searchQuery

    val filter by produceState(query, query) {
        if (query != value) {
            delay(200)
            value = query
        }
    }

    Column {
        SecondaryScrollableTabRow(selectedTabIndex = selected, edgePadding = 12.dp) {
            browseCategories.forEachIndexed { index, (_, label) ->
                Tab(
                    selected = index == selected,
                    onClick = { select(index) },
                    text = { Text(stringResource(label)) },
                )
            }
        }
        HorizontalPager(
            state = pager,
            beyondViewportPageCount = 1,
            modifier = Modifier.fillMaxSize(),
        ) { index ->
            val category = browseCategories[index].first
            val tab = viewModel<BrowseTabModel>(key = category.uri) { BrowseTabModel() }
            key(category.uri, filter) {
                CompositionLocalProvider(LocalViewModelStoreOwner provides tab.forFilter(filter)) {
                    when (category) {
                        Destination.Albums -> AlbumsScreen(filter, onAlbum)
                        Destination.Tracks -> TracksScreen(filter)
                        Destination.Artists -> ArtistsScreen(filter) { endpointId, artist ->
                            router.openDetail(Destination.Artist(endpointId, artist.id), artist.value)
                        }
                        Destination.Playlists -> PlaylistsScreen(filter) { endpointId, playlist ->
                            router.openDetail(Destination.Playlist(endpointId, playlist.id), playlist.value)
                        }
                        Destination.Offline -> OfflineTracksScreen(filter)
                    }
                }
            }
        }
    }
}
