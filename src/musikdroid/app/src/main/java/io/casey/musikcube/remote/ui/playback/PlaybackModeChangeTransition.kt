package io.casey.musikcube.remote.ui.playback

import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.EnterExitState
import androidx.compose.animation.EnterTransition
import androidx.compose.animation.ExitTransition
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.tween
import androidx.compose.animation.togetherWith
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.width
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.LocalLayoutDirection
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.LayoutDirection
import androidx.compose.ui.unit.dp
import io.casey.musikcube.remote.service.playback.PlaybackState
import io.casey.musikcube.remote.ui.shared.Artwork
import io.casey.musikcube.remote.ui.shared.rememberAlbumArtwork
import io.casey.musikcube.remote.ui.shared.util.Size

private data class OutputCover(val remote: Boolean, val url: String?)

@Composable
internal fun PlaybackModeChangeTransition(remote: Boolean, snapshot: PlaybackSnapshot, side: Dp) {
    val cover = OutputCover(remote, if (snapshot.state != PlaybackState.Stopped) snapshot.artUrl(Size.Mega) else null)
    val direction = if (LocalLayoutDirection.current == LayoutDirection.Ltr) 1 else -1
    val window = LocalConfiguration.current
    val pixels = with(LocalDensity.current) { minOf(window.screenWidthDp, window.screenHeightDp).dp.roundToPx().coerceAtLeast(1) }
    AnimatedContent(
        targetState = cover,
        contentKey = { it.remote },
        transitionSpec = { (EnterTransition.None togetherWith ExitTransition.None).using(null) },
        label = "Shuffle output covers",
    ) { face ->
        /* keep the outgoing cover's Glide request alive until its layer leaves composition. */
        val image = rememberAlbumArtwork(face.url, pixels)
        val travel = transition.animateFloat(
            transitionSpec = { tween(440) }, label = "Cover travel",
        ) { state ->
            if (state == EnterExitState.Visible) 0f else 1f
        }
        Artwork(image ?: LocalPlaybackArtwork.current.takeIf { face == cover }, side, Modifier.graphicsLayer {
            val t = travel.value
            val edge = if (face.remote) direction else -direction
            translationX = edge * size.width * 0.40f * t
            translationY = size.height * 0.035f * t
            rotationZ = edge * 11f * t
            scaleX = 1f - 0.10f * t
            scaleY = scaleX
            alpha = 1f - t
        })
    }
}
