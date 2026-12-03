package io.casey.musikcube.remote.ui.home

import androidx.compose.foundation.layout.*
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import io.casey.musikcube.remote.R
import io.casey.musikcube.remote.ui.navigation.Destination
import io.casey.musikcube.remote.ui.navigation.Router

internal val homeCategories = listOf(
    Destination.Artists to R.string.nav_artists,
    Destination.Albums to R.string.nav_albums,
    Destination.Tracks to R.string.nav_tracks,
    Destination.Playlists to R.string.nav_playlists,
)

@Composable
internal fun Home(router: Router) {
    HomeContent(
        onOpenQueue = { router.open(Destination.Queue) },
    ) {
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(4.dp)) {
            for ((category, label) in homeCategories) {
                /* a clickable surface lets the browse buttons use a compact height,
                shape, and color while retaining material touch feedback. */
                Surface(
                    onClick = { router.open(category) },
                    modifier = Modifier.weight(1f),
                    shape = MaterialTheme.shapes.small,
                    color = MaterialTheme.colorScheme.secondaryContainer,
                ) {
                    Box(Modifier.heightIn(min = 32.dp), contentAlignment = androidx.compose.ui.Alignment.Center) {
                        Text(stringResource(label), style = MaterialTheme.typography.labelLarge)
                    }
                }
            }
        }
    }
}
