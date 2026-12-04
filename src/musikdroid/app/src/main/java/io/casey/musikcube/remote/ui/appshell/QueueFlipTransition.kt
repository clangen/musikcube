package io.casey.musikcube.remote.ui.appshell

import androidx.compose.animation.EnterExitState
import androidx.compose.animation.core.FastOutSlowInEasing
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.tween
import androidx.compose.foundation.layout.*
import androidx.compose.runtime.*
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.graphicsLayer
import androidx.navigation3.ui.LocalNavAnimatedContentScope
import io.casey.musikcube.remote.ui.navigation.Router
import io.casey.musikcube.remote.ui.navigation.Visit

@Composable
internal fun QueueFlipTransition(homeAngle: MutableState<State<Float>?>) {
    /* only the empty overlay entry enters or leaves when crossing between home
    and the queue. settings can cover the queue without moving either face. */
    val angle = LocalNavAnimatedContentScope.current.transition.animateFloat(
        transitionSpec = { tween(470, easing = FastOutSlowInEasing) }, label = "Home and queue card",
    ) { state -> if (state == EnterExitState.Visible) 0f else 180f }
    DisposableEffect(angle, homeAngle) {
        homeAngle.value = angle
        onDispose { if (homeAngle.value === angle) { homeAngle.value = null } }
    }
}

@Composable
internal fun QueueCardFace(visit: Visit, router: Router, homeAngle: State<State<Float>?>) {
    Box(Modifier.fillMaxSize().graphicsLayer {
        val angle = homeAngle.value?.value ?: 180f
        rotationY = maxOf(angle, 90f) - 180f
        alpha = if (angle >= 90f) 1f else 0f
        cameraDistance = 28f * density
    }) { Page(visit, router) }
}
