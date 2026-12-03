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
internal fun QueueFlipTransition(visit: Visit, router: Router, homeAngle: MutableState<State<Float>?>) {
    val angle = LocalNavAnimatedContentScope.current.transition.animateFloat(
        transitionSpec = { tween(470, easing = FastOutSlowInEasing) }, label = "Home and queue card",
    ) { state -> if (state == EnterExitState.Visible) 180f else 0f }
    DisposableEffect(angle, homeAngle) {
        homeAngle.value = angle
        onDispose { if (homeAngle.value === angle) { homeAngle.value = null } }
    }
    Box(Modifier.fillMaxSize().graphicsLayer {
        rotationY = maxOf(angle.value, 90f) - 180f
        alpha = if (angle.value >= 90f) 1f else 0f
        cameraDistance = 28f * density
    }) { Page(visit, router) }
}
