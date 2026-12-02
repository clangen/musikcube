package io.casey.musikcube.remote

import androidx.test.core.app.ActivityScenario
import androidx.test.platform.app.InstrumentationRegistry
import androidx.viewpager2.widget.ViewPager2
import com.google.android.material.tabs.TabLayout
import io.casey.musikcube.remote.ui.browse.activity.BrowseActivity
import org.junit.Assert.assertEquals
import org.junit.Test

class BrowsePagerTest {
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
