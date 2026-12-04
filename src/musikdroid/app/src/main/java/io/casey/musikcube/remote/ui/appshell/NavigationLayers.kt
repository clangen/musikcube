package io.casey.musikcube.remote.ui.appshell

import androidx.compose.animation.EnterTransition
import androidx.compose.animation.ExitTransition
import androidx.compose.animation.core.LinearOutSlowInEasing
import androidx.compose.animation.core.tween
import androidx.compose.animation.slideInHorizontally
import androidx.compose.animation.slideInVertically
import androidx.compose.animation.slideOutHorizontally
import androidx.compose.foundation.layout.*
import androidx.compose.runtime.*
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalLayoutDirection
import androidx.compose.ui.semantics.clearAndSetSemantics
import androidx.compose.ui.unit.LayoutDirection
import io.casey.musikcube.remote.ui.navigation.Destination
import io.casey.musikcube.remote.ui.navigation.Router
import io.casey.musikcube.remote.ui.navigation.Visit
import io.casey.musikcube.remote.ui.playback.TransportBar
import io.casey.musikcube.remote.ui.settings.LocalTitleOverflow
import io.casey.musikcube.remote.ui.settings.rememberTitleOverflow

/* the app has two navigation layers. the lower layer shows home and the pages
opened from it, including browse, details, and settings. the upper layer shows
the queue and any pages opened from the queue. closing the queue reveals the
page that opened it. the transport sits above both navigation layers. */
@Composable
internal fun NavigationLayers(router: Router) {
    val titleOverflow = rememberTitleOverflow()
    val direction = if (LocalLayoutDirection.current == LayoutDirection.Ltr) 1 else -1
    val push = remember(direction) {
        PageMotion(
            enter = slideInHorizontally(tween(280)) { direction * it },
            exit = slideOutHorizontally(tween(280)) { -direction * it / 4 },
            popEnter = slideInHorizontally(tween(280)) { -direction * it / 4 },
            popExit = slideOutHorizontally(tween(280)) { direction * it },
        )
    }
    val lift = remember {
        PageMotion(
            enter = slideInVertically(tween(340, easing = LinearOutSlowInEasing)) { it },
            exit = ExitTransition.None,
            popEnter = EnterTransition.None,
            popExit = ExitTransition.None,
        )
    }
    val activePage = router.entries.last().destination
    TransportLayout(activePage == Destination.Home, transport = {
        CompositionLocalProvider(LocalTitleOverflow provides titleOverflow) {
            TransportBar(activePage, onOpen = { router.open(Destination.Queue) })
        }
    }) {
        val entries = router.entries.toList()
        val playerIndex = entries.indexOfFirst { it.destination == Destination.Queue }
        val base = if (playerIndex < 0) entries else entries.take(playerIndex)
        val flipAngle = remember { mutableStateOf<State<Float>?>(null) }
        val homeOrigin = base.last().destination == Destination.Home

        /* this entry draws nothing. the upper layer can push the queue onto it
        and pop back to it, so opening and dismissing both get a transition. */
        val overlayRoot = remember { Visit(Destination.Home, id = "empty-playback-layer") }
        val overlay = if (playerIndex < 0) listOf(overlayRoot) else listOf(overlayRoot) + entries.drop(playerIndex)

        Box(Modifier.fillMaxSize()) {
            /* this is the lower layer. the lower layer keeps the originating page visible
            as the queue opens or closes. home flips with the queue. other pages stay still beneath it. */
            val baseModifier = if (playerIndex < 0) Modifier else Modifier.clearAndSetSemantics {}
            val restingAngle = if (playerIndex >= 0) 180f else 0f
            NavigationLayer(base, router, push, lift, titleOverflow, modifier = baseModifier.graphicsLayer {
                val angle = if (homeOrigin) flipAngle.value?.value ?: restingAngle else 0f
                rotationY = minOf(angle, 90f)
                alpha = if (angle < 90f) 1f else 0f
                cameraDistance = 28f * density
            })
            if (playerIndex >= 0) {
                /* keep touches on the sheet from reaching the retained page below. */
                Spacer(Modifier.matchParentSize().pointerInput(Unit) {})
            }

            /* this is the upper layer. the upper layer shows the queue and its pages.
            opening settings here lets Back reveal the queue before the page below. */
            NavigationLayer(overlay, router, push, lift, titleOverflow, empty = overlayRoot,
                homeFlip = if (homeOrigin) flipAngle else null)
        }
    }
}
