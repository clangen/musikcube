package io.casey.musikcube.remote

import android.view.View
import android.view.ViewTreeObserver
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import androidx.test.core.app.ActivityScenario
import androidx.test.platform.app.InstrumentationRegistry
import androidx.viewpager2.widget.ViewPager2
import com.google.android.material.tabs.TabLayout
import io.casey.musikcube.remote.ui.browse.fragment.BrowsePageFragment
import io.casey.musikcube.remote.ui.browse.activity.BrowseActivity
import org.junit.Assert.assertEquals
import io.casey.musikcube.remote.service.playback.impl.remote.Metadata
import io.casey.musikcube.remote.ui.navigation.Navigate
import io.casey.musikcube.remote.ui.shared.fragment.BaseFragment
import androidx.recyclerview.widget.RecyclerView
import androidx.appcompat.widget.Toolbar
import org.junit.Assert.assertSame
import org.junit.Assert.assertTrue
import org.junit.Test

class BrowsePagerTest {
    @Test
    fun detailSlidesOverTheBrowseToolbarInBothDirections() = verifySlide(false)

    @Test
    fun queueSlidesVerticallyInBothDirections() = verifySlide(true)

    private fun verifySlide(vertical: Boolean) {
        val instrumentation = InstrumentationRegistry.getInstrumentation()
        val intent = BrowseActivity.getStartIntent(instrumentation.targetContext)
        ActivityScenario.launch<BrowseActivity>(intent).use { scenario ->
            lateinit var toolbar: Toolbar
            lateinit var detail: View
            for (opening in listOf(true, false)) {
                val moving = CountDownLatch(1)
                val settled = CountDownLatch(1)
                lateinit var listener: ViewTreeObserver.OnDrawListener
                scenario.onActivity { activity ->
                    val manager = activity.supportFragmentManager
                    if (opening) {
                        val browse = manager.findFragmentById(R.id.content_container)!!
                        toolbar = browse.requireView().findViewById(R.id.toolbar)
                        val page = browse.childFragmentManager.fragments.single { it.isResumed } as BaseFragment
                        if (vertical) {
                            Navigate.toPlayQueue(0, activity, page)
                        } else {
                            Navigate.toAlbums(Metadata.Category.ALBUM_ARTIST, 1L, "Artist", activity, page)
                        }
                        manager.executePendingTransactions()
                        detail = manager.findFragmentById(R.id.content_container)!!.requireView()
                    } else {
                        manager.popBackStackImmediate()
                    }
                    listener = ViewTreeObserver.OnDrawListener {
                        val distance = kotlin.math.abs(if (vertical) detail.translationY else detail.translationX)
                        val size = if (vertical) detail.height else detail.width
                        if (opening && moving.count == 0L && distance == 0f) {
                            settled.countDown()
                        }
                        if (distance > 0f && distance < size && toolbar.isShown && detail.alpha == 1f) {
                            moving.countDown()
                        }
                    }
                    activity.window.decorView.viewTreeObserver.addOnDrawListener(listener)
                }
                try {
                    assertTrue("expected an opaque moving detail over the browse toolbar (opening=$opening)",
                        moving.await(3, TimeUnit.SECONDS))
                    if (opening) {
                        assertTrue("opening slide must finish", settled.await(3, TimeUnit.SECONDS))
                    }
                } finally {
                    scenario.onActivity { it.window.decorView.viewTreeObserver.removeOnDrawListener(listener) }
                }
            }
        }
    }

    @Test
    fun browseAndDetailPaintTheirOwnSurfaces() {
        val instrumentation = InstrumentationRegistry.getInstrumentation()
        ActivityScenario.launch<BrowseActivity>(BrowseActivity.getStartIntent(instrumentation.targetContext)).use { scenario ->
            scenario.onActivity { activity ->
                val manager = activity.supportFragmentManager
                val browse = manager.findFragmentById(R.id.content_container)!!
                val page = browse.childFragmentManager.fragments.single { it.isResumed } as BaseFragment
                val browseView = browse.requireView()
                val toolbar = browseView.findViewById<Toolbar>(R.id.toolbar)
                val list = page.requireView().findViewById<RecyclerView>(R.id.recycler_view)
                val adapter = list.adapter
                Navigate.toAlbums(Metadata.Category.ALBUM_ARTIST, 1L, "Artist", activity, page)
                manager.executePendingTransactions()
                assertTrue("detail must cover the outgoing page", manager.findFragmentById(R.id.content_container)!!.requireView().isOpaque)
                assertSame("keep the covered screen attached", browseView, browse.view)
                assertSame(list, page.requireView().findViewById<RecyclerView>(R.id.recycler_view))
                assertTrue("hide the covered screen", browse.isHidden)
                manager.popBackStackImmediate()
                assertSame(toolbar, browse.requireView().findViewById<Toolbar>(R.id.toolbar))
                assertSame(adapter, page.requireView().findViewById<RecyclerView>(R.id.recycler_view).adapter)
                assertTrue(browse.isVisible)
                assertTrue("browse must cover the outgoing detail", browse.requireView().isOpaque)
            }
        }
    }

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
    fun preloadNeighborsAndKeepPreviouslyLoadedTabs() {
        val instrumentation = InstrumentationRegistry.getInstrumentation()
        val intent = BrowseActivity.getStartIntent(instrumentation.targetContext)
        ActivityScenario.launch<BrowseActivity>(intent).use { scenario ->
            fun loaded(activity: BrowseActivity): Set<Int> {
                val browse = activity.supportFragmentManager.findFragmentById(R.id.content_container)!!
                return browse.childFragmentManager.fragments.filterIsInstance<BrowsePageFragment>()
                    .filter { it.isLoadingEnabled }.map { it.requireArguments().getInt("browse.pageIndex") }.toSet()
            }
            lateinit var artists: View
            fun list(activity: BrowseActivity): View? {
                val browse = activity.supportFragmentManager.findFragmentById(R.id.content_container)!!
                return browse.childFragmentManager.fragments
                    .find { it.arguments?.getInt("browse.pageIndex") == 0 }?.view
            }
            scenario.onActivity { activity ->
                assertEquals(setOf(0, 1), loaded(activity))
                artists = list(activity)!!
                val pager = activity.findViewById<ViewPager2>(R.id.view_pager)
                pager.setCurrentItem(pager.adapter!!.itemCount - 1, false)
            }
            instrumentation.waitForIdleSync()
            scenario.onActivity { activity ->
                val last = activity.findViewById<ViewPager2>(R.id.view_pager).adapter!!.itemCount - 1
                assertEquals(setOf(0, 1, last - 1, last), loaded(activity))
                assertSame(artists, list(activity))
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
