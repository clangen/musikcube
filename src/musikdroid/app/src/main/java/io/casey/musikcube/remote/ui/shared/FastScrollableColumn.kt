package io.casey.musikcube.remote.ui.shared

import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.foundation.background
import androidx.compose.foundation.gestures.Orientation
import androidx.compose.foundation.gestures.draggable
import androidx.compose.foundation.gestures.rememberDraggableState
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyListScope
import androidx.compose.foundation.lazy.LazyListState
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material3.MaterialTheme
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.focus.onFocusChanged
import androidx.compose.foundation.focusable
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.semantics.*
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.dp
import io.casey.musikcube.remote.R
import kotlinx.coroutines.delay
import kotlin.math.roundToInt

@Composable
internal fun FastScrollableColumn(
    modifier: Modifier = Modifier,
    state: LazyListState = rememberLazyListState(),
    content: LazyListScope.() -> Unit,
) {
    Box(modifier) {
        LazyColumn(Modifier.fillMaxSize(), state = state, content = content)
        val longList by remember(state) {
            derivedStateOf {
                val info = state.layoutInfo
                info.visibleItemsInfo.isNotEmpty() && info.totalItemsCount > 2 * info.visibleItemsInfo.size
            }
        }
        if (longList) {
            FastScrollThumb(state, Modifier.align(Alignment.CenterEnd).fillMaxHeight())
        }
    }
}

@Composable
private fun FastScrollThumb(state: LazyListState, modifier: Modifier) {
    BoxWithConstraints(modifier.width(48.dp)) {
        val height = maxHeight.coerceAtMost(48.dp)
        val travel = with(LocalDensity.current) { (maxHeight - height).toPx() }
        if (travel <= 0f) { return@BoxWithConstraints }
        fun lastStart() = (state.layoutInfo.totalItemsCount - state.layoutInfo.visibleItemsInfo.size + 1)
            .coerceAtLeast(1)
        fun position() = when {
            !state.canScrollForward -> 1f
            else -> {
                val size = state.layoutInfo.visibleItemsInfo.firstOrNull()?.size?.coerceAtLeast(1) ?: 1
                val first = state.firstVisibleItemIndex + state.firstVisibleItemScrollOffset.toFloat() / size
                (first / lastStart()).coerceIn(0f, 1f)
            }
        }
        fun jump(value: Float) {
            val index = if (value >= 1f) state.layoutInfo.totalItemsCount - 1 else (value * lastStart()).roundToInt()
            state.requestScrollToItem(index.coerceAtLeast(0))
        }

        var dragged by remember { mutableStateOf(false) }
        var focused by remember { mutableStateOf(false) }
        var visible by remember { mutableStateOf(true) }
        var finger by remember { mutableFloatStateOf(0f) }
        val drag = rememberDraggableState { delta ->
            finger = (finger + delta / travel).coerceIn(0f, 1f)
            jump(finger)
        }
        val scrolling = state.isScrollInProgress
        LaunchedEffect(scrolling, dragged, focused) {
            visible = true
            if (!scrolling && !dragged && !focused) {
                delay(1500)
                visible = false
            }
        }
        val opacity by animateFloatAsState(if (visible) 1f else 0f)
        val label = stringResource(R.string.library_fast_scroll)
        Box(
            Modifier.offset { IntOffset(0, ((if (dragged) finger else position()) * travel).roundToInt()) }
                .fillMaxWidth().height(height)
                .semantics {
                    contentDescription = label
                    progressBarRangeInfo = ProgressBarRangeInfo(position(), 0f..1f)
                    setProgress { jump(it.coerceIn(0f, 1f)); true }
                }
                .onFocusChanged { focused = it.isFocused }.focusable()
                .draggable(drag, Orientation.Vertical, enabled = visible, startDragImmediately = true,
                    onDragStarted = { finger = position(); dragged = true },
                    onDragStopped = { dragged = false }),
            contentAlignment = Alignment.CenterEnd,
        ) {
            Spacer(Modifier.padding(end = 2.dp).width(if (dragged) 8.dp else 5.dp)
                .fillMaxHeight().alpha(opacity).background(
                    if (dragged) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.outline,
                    CircleShape,
                ))
        }
    }
}
