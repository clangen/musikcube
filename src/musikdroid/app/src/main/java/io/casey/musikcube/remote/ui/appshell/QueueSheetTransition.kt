package io.casey.musikcube.remote.ui.appshell

import androidx.compose.animation.EnterExitState
import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.tween
import androidx.compose.foundation.layout.*
import androidx.compose.runtime.*
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.graphicsLayer
import androidx.navigation3.ui.LocalNavAnimatedContentScope
import io.casey.musikcube.remote.ui.navigation.Destination
import io.casey.musikcube.remote.ui.navigation.Router
import io.casey.musikcube.remote.ui.navigation.Visit

@Composable
internal fun QueueSheetTransition(visit: Visit, router: Router) {
    val transition = LocalNavAnimatedContentScope.current.transition
    val dismissing = router.entries.last().destination == Destination.Queue ||
        router.entries.none { it.id == visit.id }
    val offset = transition.animateFloat(
        transitionSpec = { tween(durationMillis = 280, easing = LinearEasing) },
        label = "Playback sheet dismissal",
    ) { state -> if (state == EnterExitState.PostExit && dismissing) 1f else 0f }
    Box(Modifier.fillMaxSize().graphicsLayer { translationY = size.height * offset.value }) {
        Page(visit, router)
    }
}
