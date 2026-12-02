package io.casey.musikcube.remote

import androidx.test.core.app.ActivityScenario
import androidx.test.platform.app.InstrumentationRegistry
import androidx.viewpager2.widget.ViewPager2
import com.google.android.material.tabs.TabLayout
import io.casey.musikcube.remote.ui.browse.activity.BrowseActivity
import org.junit.Assert.assertEquals
import io.casey.musikcube.remote.service.playback.impl.remote.Metadata
import org.junit.Test

class BrowsePagerTest {
    @Test
    fun homeShortcutsOpenTheirPageWithoutASwipe() {
        val instrumentation = InstrumentationRegistry.getInstrumentation()
        val categories = listOf(Metadata.Category.ALBUM, Metadata.Category.TRACKS, Metadata.Category.PLAYLISTS)
        categories.forEachIndexed { index, category ->
            val intent = BrowseActivity.getStartIntent(instrumentation.targetContext, category)
            ActivityScenario.launch<BrowseActivity>(intent).use { scenario ->
                instrumentation.waitForIdleSync()
                scenario.onActivity { activity ->
                    assertEquals(category, index + 1, activity.findViewById<ViewPager2>(R.id.view_pager).currentItem)
                    val browse = activity.supportFragmentManager.findFragmentById(R.id.content_container)!!
                    val visible = browse.childFragmentManager.fragments.single { it.isResumed }
                    assertEquals(category, index + 1, visible.arguments?.getInt("browse.pageIndex"))
                    assertEquals(category, index + 1, activity.findViewById<TabLayout>(R.id.tab_layout).selectedTabPosition)
                }
            }
        }
    }

    @Test
    fun browseTabsFollowTheSelectedPage() {
        val instrumentation = InstrumentationRegistry.getInstrumentation()
        val intent = BrowseActivity.getStartIntent(instrumentation.targetContext)
        ActivityScenario.launch<BrowseActivity>(intent).use { scenario ->
            scenario.onActivity { activity ->
                val tabs = activity.findViewById<TabLayout>(R.id.tab_layout)
                assertEquals(activity.getString(R.string.button_albums), tabs.getTabAt(1)?.text)
                activity.findViewById<ViewPager2>(R.id.view_pager).setCurrentItem(1, false)
            }
            instrumentation.waitForIdleSync()
            scenario.onActivity { activity ->
                assertEquals(1, activity.findViewById<TabLayout>(R.id.tab_layout).selectedTabPosition)
            }
        }
    }
}
