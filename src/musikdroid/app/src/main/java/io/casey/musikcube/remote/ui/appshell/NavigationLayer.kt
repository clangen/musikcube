package io.casey.musikcube.remote.ui.appshell

import androidx.compose.animation.EnterTransition
import androidx.compose.animation.ExitTransition
import androidx.compose.animation.togetherWith
import androidx.compose.foundation.layout.*
import androidx.compose.runtime.*
import androidx.compose.ui.Modifier
import androidx.lifecycle.viewmodel.navigation3.rememberViewModelStoreNavEntryDecorator
import androidx.navigation3.runtime.NavEntry
import androidx.navigation3.runtime.NavMetadataKey
import androidx.navigation3.runtime.get
import androidx.navigation3.runtime.metadata
import androidx.navigation3.runtime.rememberSaveableStateHolderNavEntryDecorator
import androidx.navigation3.ui.NavDisplay
import io.casey.musikcube.remote.ui.navigation.Destination
import io.casey.musikcube.remote.ui.navigation.Router
import io.casey.musikcube.remote.ui.navigation.Visit
import io.casey.musikcube.remote.ui.settings.LocalTitleOverflow

/* display one slice of the router's history. for example, opening settings from
the queue puts both entries in the upper display, so Back reveals the queue
while the lower display continues to hold the page that opened it. */
@Composable
internal fun NavigationLayer(
    entries: List<Visit>,
    router: Router,
    push: PageMotion,
    lift: PageMotion,
    titleOverflow: androidx.compose.ui.text.style.TextOverflow,
    modifier: Modifier = Modifier,
    empty: Visit? = null,
    homeFlip: MutableState<State<Float>?>? = null,
) {
    NavDisplay(
        backStack = entries,
        onBack = router::back,
        modifier = modifier.fillMaxSize(),
        entryDecorators = listOf(
            rememberSaveableStateHolderNavEntryDecorator(),
            rememberViewModelStoreNavEntryDecorator(),
        ),
        transitionSpec = {
            val motion = targetState.metadata[MotionKey] ?: push
            motion.enter togetherWith motion.exit
        },
        popTransitionSpec = {
            val motion = initialState.metadata[MotionKey] ?: push
            motion.popEnter togetherWith motion.popExit
        },
        predictivePopTransitionSpec = {
            val motion = initialState.metadata[MotionKey] ?: push
            motion.popEnter togetherWith motion.popExit
        },
    ) { visit ->
        val page = visit.destination
        val metadata = if (page == Destination.Queue) {
            metadata { put(MotionKey, if (homeFlip == null) lift else NoPageMotion) }
        } else {
            emptyMap()
        }
        NavEntry(visit, contentKey = visit.id, metadata = metadata) {
            if (visit == empty) {
                if (homeFlip != null) { QueueFlipTransition(homeFlip) }
                return@NavEntry
            }
            CompositionLocalProvider(LocalTitleOverflow provides titleOverflow) {
                if (page == Destination.Queue) {
                    if (homeFlip != null) {
                        QueueCardFace(visit, router, homeFlip)
                    } else {
                        QueueSheetTransition(visit, router)
                    }
                } else {
                    Page(visit, router)
                }
            }
        }
    }
}

private val NoPageMotion = PageMotion(
    EnterTransition.None, ExitTransition.None, EnterTransition.None, ExitTransition.None,
)

private object MotionKey : NavMetadataKey<PageMotion>
