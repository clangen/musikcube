package io.casey.musikcube.remote.ui.appshell

import androidx.compose.animation.EnterTransition
import androidx.compose.animation.ExitTransition

internal data class PageMotion(
    val enter: EnterTransition,
    val exit: ExitTransition,
    val popEnter: EnterTransition,
    val popExit: ExitTransition,
)
