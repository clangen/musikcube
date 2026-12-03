package io.casey.musikcube.remote.ui.playback

import androidx.compose.foundation.clickable
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp

@Composable
internal fun ArtworkLayout(
    onArtworkClick: () -> Unit,
    artworkLabel: String,
    artwork: @Composable (Dp) -> Unit,
    header: @Composable () -> Unit,
    caption: @Composable () -> Unit,
    details: @Composable () -> Unit,
) {
    BoxWithConstraints(Modifier.fillMaxSize().padding(vertical = 4.dp)) {
        val cover: @Composable (Modifier) -> Unit = { modifier ->
            Column(modifier.clickable(role = Role.Button, onClick = onArtworkClick)
                .semantics { contentDescription = artworkLabel }
                .padding(horizontal = 8.dp), horizontalAlignment = Alignment.CenterHorizontally,
                verticalArrangement = Arrangement.Center) {
                header()
                BoxWithConstraints(Modifier.weight(1f, fill = false)) {
                    val side = minOf(maxWidth, maxHeight)
                    artwork(side)
                }
                Spacer(Modifier.height(8.dp))
                caption()
            }
        }
        if (maxWidth > maxHeight * 1.6f) {
            Row(Modifier.fillMaxSize(), horizontalArrangement = Arrangement.spacedBy(8.dp),
                verticalAlignment = Alignment.CenterVertically) {
                cover(Modifier.weight(1f).fillMaxSize())
                Column(Modifier.weight(1f).padding(end = 8.dp).verticalScroll(rememberScrollState()),
                    horizontalAlignment = Alignment.CenterHorizontally,
                    verticalArrangement = Arrangement.spacedBy(2.dp)) { details() }
            }
        } else {
            Column(Modifier.fillMaxSize(), horizontalAlignment = Alignment.CenterHorizontally,
                verticalArrangement = Arrangement.spacedBy(2.dp)) {
                cover(Modifier.fillMaxWidth().weight(1f))
                Box(Modifier.padding(horizontal = 8.dp)) { details() }
            }
        }
    }
}
