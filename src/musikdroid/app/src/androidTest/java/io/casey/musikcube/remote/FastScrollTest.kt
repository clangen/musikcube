package io.casey.musikcube.remote

import androidx.compose.runtime.remember
import io.casey.musikcube.remote.ui.shared.PagedRows
import androidx.activity.compose.setContent
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.material3.Text
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.semantics.SemanticsActions
import androidx.compose.ui.test.*
import androidx.compose.ui.test.junit4.v2.createEmptyComposeRule
import androidx.compose.ui.unit.dp
import androidx.test.core.app.ActivityScenario
import io.casey.musikcube.remote.service.websocket.model.impl.remote.RemoteTrack
import io.casey.musikcube.remote.ui.shared.PagedList
import io.casey.musikcube.remote.ui.home.activity.MainActivity
import org.json.JSONObject
import org.junit.Assert.*
import org.junit.Rule
import org.junit.Test
import java.util.concurrent.CopyOnWriteArrayList

class FastScrollTest {
    @get:Rule val ui = createEmptyComposeRule()

    @Test fun scrollChangesCoalesceAndDraggingTheThumbLoadsTheFinalPage() {
        val offsets = CopyOnWriteArrayList<Int>()
        ActivityScenario.launch(MainActivity::class.java).use { scenario ->
            ui.mainClock.autoAdvance = false
            scenario.onActivity { activity ->
                activity.setContent {
                    Box(Modifier.fillMaxWidth().height(320.dp)) {
                        val first = List(32) { RemoteTrack(JSONObject().put("title", "Row $it")) }
                        PagedList(320, 0, Unit, R.string.library_request_failed, remember { PagedRows(first) }, load = { offset, length ->
                            offsets.add(offset)
                            List(length) { RemoteTrack(JSONObject().put("title", "Row ${offset + it}")) }
                        }) { _, track ->
                            Text(track?.title.orEmpty(), Modifier.fillMaxWidth().height(40.dp))
                        }
                    }
                }
            }
            ui.mainClock.advanceTimeBy(80)
            ui.onNodeWithText("Row 0").assertIsDisplayed()
            val list = ui.onNode(hasScrollToIndexAction())
            list.performScrollToIndex(65)
            ui.mainClock.advanceTimeBy(32)
            list.performScrollToIndex(97)
            ui.mainClock.advanceTimeBy(32)
            assertTrue(offsets.isEmpty())
            ui.mainClock.advanceTimeBy(200)
            ui.onNodeWithText("Row 97").assertIsDisplayed()
            assertEquals(listOf(96), offsets.toList())

            list.performScrollToIndex(119)
            ui.mainClock.advanceTimeBy(32)
            list.performTouchInput {
                down(bottomCenter - Offset(0f, 8f))
                moveBy(Offset(0f, -height * 0.75f))
            }
            ui.mainClock.advanceTimeBy(32)
            assertFalse(offsets.contains(128))
            list.performTouchInput {
                advanceEventTime(200)
                moveBy(Offset(0f, -1f))
                up()
            }
            ui.mainClock.advanceTimeBy(200)
            assertTrue(offsets.contains(128))

            val thumb = ui.onNodeWithContentDescription("Fast scroll")
            thumb.performTouchInput {
                down(center)
                moveBy(Offset(0f, 2000f))
                up()
            }
            ui.mainClock.advanceTimeBy(240)
            ui.onNodeWithText("Row 319").assertIsDisplayed()
            assertEquals(288, offsets.last())
            thumb.performSemanticsAction(SemanticsActions.SetProgress) { set -> set(0f) }
            ui.mainClock.advanceTimeBy(240)
            ui.onNodeWithText("Row 0").assertIsDisplayed()
        }
    }
}
