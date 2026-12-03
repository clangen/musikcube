package io.casey.musikcube.remote.ui.appshell

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.*
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Modifier
import androidx.compose.ui.layout.LookaheadScope
import androidx.compose.ui.layout.SubcomposeLayout
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp

internal val LocalTransportInsets = compositionLocalOf { 0.dp to 0.dp }

/* dock the transport at the bottom of the app shell. each page reserves the
height of its home or compact bar so its content stays visible during navigation. */
@Composable
internal fun TransportLayout(home: Boolean, transport: @Composable () -> Unit, pages: @Composable () -> Unit) {
    /* both pages are visible during navigation. each keeps the space measured for its transport. */
    val heights = remember { mutableMapOf<Boolean, Dp>() }
    LookaheadScope {
        SubcomposeLayout(Modifier.fillMaxSize().background(MaterialTheme.colorScheme.background)) { constraints ->
            val bar = subcompose("transport", transport).single().measure(constraints.copy(minHeight = 0))
            val height = bar.height.toDp()
            if (isLookingAhead) { heights[home] = height }
            val insets = (heights[true] ?: height) to (heights[false] ?: height)
            val content = subcompose("pages") {
                CompositionLocalProvider(LocalTransportInsets provides insets, content = pages)
            }.single().measure(constraints)
            layout(content.width, content.height) {
                content.placeRelative(0, 0)
                bar.placeRelative(0, content.height - bar.height)
            }
        }
    }
}
