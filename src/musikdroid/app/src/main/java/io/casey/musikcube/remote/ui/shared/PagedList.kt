package io.casey.musikcube.remote.ui.shared

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.material3.Button
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateMapOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.LifecycleStartEffect
import io.casey.musikcube.remote.R
import io.reactivex.Observable
import kotlinx.coroutines.delay

internal const val PAGE_SIZE = 32

/* display a nonempty list whose total size is already known. the caller supplies
a page loader and draws each row, including its placeholder when the item is null. */
@Composable
internal fun <T> PagedList(
    count: Int,
    initialPosition: Int,
    identity: Any?,
    errorMessage: Int,
    firstPage: List<T>? = null,
    load: (offset: Int, length: Int) -> Observable<List<T>>,
    row: @Composable (index: Int, item: T?) -> Unit,
) {
    val lastIndex = count - 1
    val list = rememberLazyListState(
        initialFirstVisibleItemIndex = initialPosition.coerceIn(0, lastIndex),
    )

    /* scrolling within the same pages does not change which requests we need.
    before the first layout, only the starting index is available. */
    val visiblePages by remember(list, count) {
        derivedStateOf {
            val firstIndex = list.firstVisibleItemIndex.coerceIn(0, lastIndex)
            val lastVisibleIndex = list.layoutInfo.visibleItemsInfo.lastOrNull()?.index ?: firstIndex
            val firstPageIndex = firstIndex / PAGE_SIZE
            val lastPageIndex = lastVisibleIndex.coerceIn(firstIndex, lastIndex) / PAGE_SIZE

            firstPageIndex..lastPageIndex
        }
    }

    /* a new list identity or count starts a fresh cache. some queries return
    page zero with the total, so those rows can be drawn immediately. */
    val pages = remember(identity, count) {
        mutableStateMapOf<Int, Result<List<T>>>().apply {
            if (firstPage != null) {
                put(0, Result.success(firstPage))
            }
        }
    }

    /* load the initial viewport immediately. during a drag, each new range
    cancels the previous delay so we skip pages the thumb only passes through. */
    var requestedPages by remember(identity, count) {
        mutableStateOf(visiblePages)
    }

    LaunchedEffect(visiblePages, identity, count) {
        val range = visiblePages

        /* keep already loaded pages near the viewport for short scrolls back.
        pages in this margin are retained without starting extra requests. */
        val nearby = (range.first - 2)..(range.last + 2)
        pages.keys.filter { it !in nearby }.forEach(pages::remove)

        if (range != requestedPages) {
            delay(150)
            requestedPages = range
        }
    }

    var retryAttempt by remember { mutableIntStateOf(0) }

    for (page in visiblePages) {
        if (page !in requestedPages || pages[page]?.isSuccess == true) {
            continue
        }

        /* each visible page owns its subscription. scrolling it out of view or
        stopping the screen cancels the request. retry restarts failed pages. */
        key(page, identity, count) {
            LifecycleStartEffect(identity, retryAttempt) {
                val offset = page * PAGE_SIZE
                val length = minOf(PAGE_SIZE, count - offset)
                val request = Observable.defer { load(offset, length) }

                val subscription = request.take(1).subscribe(
                    { items ->
                        /* the total determines exactly how many indices belong
                        to this page, including a shorter final page. */
                        pages[page] = if (items.size == length) {
                            Result.success(items)
                        } else {
                            Result.failure(IllegalStateException("page size changed"))
                        }
                    },
                    { error ->
                        pages[page] = Result.failure(error)
                    },
                )

                onStopOrDispose {
                    subscription.dispose()
                }
            }
        }
    }

    Column {
        val hasVisibleError = visiblePages.any { pages[it]?.isFailure == true }
        if (hasVisibleError) {
            Row(
                Modifier.fillMaxWidth().padding(horizontal = 16.dp),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically,
            ) {
                Text(stringResource(errorMessage), modifier = Modifier.weight(1f))

                Button(onClick = { retryAttempt++ }) {
                    Text(stringResource(R.string.playback_retry))
                }
            }
        }

        /* give the lazy list the full count so it can jump to any index.
        reading the cache here redraws visible placeholders when their page arrives. */
        FastScrollableColumn(Modifier.fillMaxSize(), state = list) {
            items(count) { index ->
                val pageIndex = index / PAGE_SIZE
                val indexInPage = index % PAGE_SIZE
                val itemsInPage = pages[pageIndex]?.getOrNull()

                row(index, itemsInPage?.get(indexInPage))
            }
        }
    }
}
