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
import androidx.lifecycle.compose.LocalLifecycleOwner
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.repeatOnLifecycle
import kotlinx.coroutines.CancellationException
import io.casey.musikcube.remote.R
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
    load: suspend (offset: Int, length: Int) -> List<T>,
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

        /* each visible page owns its request. scrolling it out of view or
        stopping the screen cancels the request. retry restarts failed pages. */
        key(page, identity, count) {
            val owner = LocalLifecycleOwner.current
            LaunchedEffect(owner, identity, retryAttempt) {
                owner.repeatOnLifecycle(Lifecycle.State.STARTED) {
                    val offset = page * PAGE_SIZE
                    val length = minOf(PAGE_SIZE, count - offset)
                    pages[page] = try {
                        val items = load(offset, length)
                        check(items.size == length) { "page size changed" }
                        Result.success(items)
                    } catch (cancelled: CancellationException) {
                        throw cancelled
                    } catch (error: Exception) {
                        Result.failure(error)
                    }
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
