package io.casey.musikcube.remote.ui.browse.adapter

import android.content.Context
import android.os.Bundle
import androidx.fragment.app.Fragment
import androidx.viewpager2.adapter.FragmentStateAdapter
import io.casey.musikcube.remote.R
import io.casey.musikcube.remote.service.playback.impl.remote.Metadata
import io.casey.musikcube.remote.ui.albums.fragment.AlbumBrowseFragment
import io.casey.musikcube.remote.ui.category.constant.NavigationType
import io.casey.musikcube.remote.ui.category.fragment.CategoryBrowseFragment
import io.casey.musikcube.remote.ui.shared.activity.IFilterable
import io.casey.musikcube.remote.ui.shared.activity.ITransportObserver
import io.casey.musikcube.remote.ui.shared.extension.pushTo
import io.casey.musikcube.remote.ui.shared.fragment.BaseFragment
import io.casey.musikcube.remote.ui.shared.mixin.PlaybackMixin
import io.casey.musikcube.remote.ui.tracks.fragment.TrackListFragment

class BrowseFragmentAdapter(private val context: Context,
                            private val playback: PlaybackMixin,
                            private val parent: Fragment,
                            private val containerId: Int = -1)
    : FragmentStateAdapter(parent)
{
    private val pages get() = parent.childFragmentManager.fragments.filter { it.view != null && positionOf(it) != null }

    var filter = ""
        set(value) {
            field = value
            pages.forEach { (it as? IFilterable)?.setFilter(value) }
        }

    fun onTransportChanged() = pages.forEach { (it as? ITransportObserver)?.onTransportChanged() }

    fun fragmentAt(position: Int): Fragment? = pages.find { positionOf(it) == position }

    fun positionOf(fragment: Fragment): Int? =
        fragment.arguments?.takeIf { it.containsKey(PAGE_INDEX) }?.getInt(PAGE_INDEX)

    fun indexOf(category: String?): Int =
        when (category) {
            Metadata.Category.ALBUM_ARTIST -> 0
            Metadata.Category.ALBUM -> 1
            Metadata.Category.TRACKS -> 2
            Metadata.Category.PLAYLISTS -> 3
            Metadata.Category.OFFLINE -> 4
            else -> 0
        }

    override fun createFragment(index: Int): Fragment {
        val fragment: BaseFragment = when (index) {
            0 -> CategoryBrowseFragment.create(
                CategoryBrowseFragment.arguments(context, Metadata.Category.ALBUM_ARTIST))
            1 -> AlbumBrowseFragment.create(context)
            2 -> TrackListFragment.create()
            3 -> CategoryBrowseFragment.create(
                CategoryBrowseFragment.arguments(Metadata.Category.PLAYLISTS, NavigationType.Tracks))
            else -> TrackListFragment.create(
                TrackListFragment.arguments(context, Metadata.Category.OFFLINE))
        }
        fragment.arguments = (fragment.arguments ?: Bundle()).apply { putInt(PAGE_INDEX, index) }
        return fragment.pushTo(this.containerId)
    }

    fun getPageTitle(position: Int): CharSequence =
        context.getString(when (position) {
            0 -> R.string.button_artists
            1 -> R.string.button_albums
            2 -> R.string.button_tracks
            3 -> R.string.button_playlists
            else -> R.string.button_offline
        })

    override fun getItemCount(): Int {
        return if (playback.streaming) 5 else 4 /* hide "offline" for remote playback */
    }

    private companion object {
        const val PAGE_INDEX = "browse.pageIndex"
    }
}
