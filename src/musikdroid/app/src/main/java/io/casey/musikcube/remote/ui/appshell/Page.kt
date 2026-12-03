package io.casey.musikcube.remote.ui.appshell

import androidx.compose.foundation.layout.*
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.res.stringResource
import io.casey.musikcube.remote.R
import io.casey.musikcube.remote.service.playback.impl.remote.Metadata
import io.casey.musikcube.remote.ui.albums.AlbumTitle
import io.casey.musikcube.remote.ui.browse.CategoryTitle
import io.casey.musikcube.remote.ui.browse.BrowseToolbar
import io.casey.musikcube.remote.ui.playback.PlaybackModeSelector
import io.casey.musikcube.remote.ui.settings.SettingsSaveAction
import io.casey.musikcube.remote.ui.albums.AlbumTracksScreen
import io.casey.musikcube.remote.ui.albums.openAlbum
import io.casey.musikcube.remote.ui.artists.ArtistAlbumsScreen
import io.casey.musikcube.remote.ui.browse.Browse
import io.casey.musikcube.remote.ui.home.Home
import io.casey.musikcube.remote.ui.navigation.Destination
import io.casey.musikcube.remote.ui.navigation.Router
import io.casey.musikcube.remote.ui.navigation.Visit
import io.casey.musikcube.remote.ui.playback.QueueScreen
import io.casey.musikcube.remote.ui.playlists.PlaylistTracksScreen
import io.casey.musikcube.remote.ui.settings.DiagnosticsScreen
import io.casey.musikcube.remote.ui.settings.EqualizerScreen
import io.casey.musikcube.remote.ui.settings.RemoteSettingsScreen
import io.casey.musikcube.remote.ui.settings.SettingsScreen

@Composable
internal fun Page(visit: Visit, router: Router) {
    val page = visit.destination
    val settingsAction: @Composable () -> Unit = {
        IconButton(onClick = { router.open(Destination.Settings) }) {
            Icon(painterResource(R.drawable.ic_menu), stringResource(R.string.settings_title))
        }
    }

    when (page) {
        is Destination.Home -> PageLayout(home = true, toolbar = {
            PageToolbar({ ToolbarTitle(R.string.app_name) }, actions = {
                PlaybackModeSelector()
                settingsAction()
            })
        }) {
            Home(router)
        }

        is Destination.Browse -> PageLayout(toolbar = {
            BrowseToolbar(visit.filter, router::setBrowseFilter, router::back, settingsAction)
        }) {
            Browse(page, router)
        }

        is Destination.Artist -> PageLayout(toolbar = {
            PageToolbar(title = {
                CategoryTitle(page.endpointId, Metadata.Category.ARTIST, page.artistId,
                    visit.title, visit.subtitle, R.string.unknown_artist)
            }, onBack = router::back, actions = settingsAction)
        }) {
            ArtistAlbumsScreen(page.endpointId, page.artistId, router::openAlbum)
        }

        is Destination.Playlist -> PageLayout(toolbar = {
            PageToolbar(title = {
                CategoryTitle(page.endpointId, Metadata.Category.PLAYLISTS, page.playlistId,
                    visit.title, visit.subtitle, R.string.library_playlist_untitled)
            }, onBack = router::back, actions = settingsAction)
        }) {
            PlaylistTracksScreen(page.endpointId, page.playlistId)
        }

        is Destination.Album -> PageLayout(toolbar = {
            PageToolbar(title = {
                AlbumTitle(page.endpointId, page.albumId, visit.title, visit.subtitle)
            }, onBack = router::back, actions = settingsAction)
        }) {
            AlbumTracksScreen(page.endpointId, page.albumId)
        }

        is Destination.Queue -> PageLayout(toolbar = {
            PageToolbar({ ToolbarTitle(R.string.nav_queue) }, router::back, settingsAction)
        }) {
            QueueScreen()
        }

        is Destination.Settings -> PageLayout(toolbar = {
            PageToolbar({ ToolbarTitle(R.string.settings_title) }, router::back) {
                SettingsSaveAction(router::back)
            }
        }) {
            SettingsScreen(router::open)
        }

        is Destination.Diagnostics -> PageLayout(toolbar = {
            PageToolbar({ ToolbarTitle(R.string.diagnostics_title) }, router::back)
        }) {
            DiagnosticsScreen()
        }

        is Destination.RemoteSettings -> PageLayout(toolbar = {
            PageToolbar({ ToolbarTitle(R.string.remote_settings_title) }, router::back)
        }) {
            RemoteSettingsScreen {
                router.open(Destination.Equalizer)
            }
        }

        is Destination.Equalizer -> PageLayout(toolbar = {
            PageToolbar({ ToolbarTitle(R.string.remote_settings_eq_title) }, router::back)
        }) {
            EqualizerScreen()
        }

        is Destination.Search -> error("search resolves to the browse filter")
    }
}

@Composable
private fun PageLayout(home: Boolean = false, toolbar: @Composable () -> Unit, content: @Composable () -> Unit) {
    val insets = LocalTransportInsets.current
    val reserved = PaddingValues(bottom = if (home) insets.first else insets.second)
    Scaffold(modifier = Modifier.consumeWindowInsets(reserved), topBar = toolbar) { padding ->
        Box(Modifier.fillMaxSize().padding(padding).consumeWindowInsets(padding).padding(reserved)) {
            content()
        }
    }
}
