package io.casey.musikcube.remote.ui.tracks.adapter

import android.annotation.SuppressLint
import androidx.core.view.ViewCompat
import android.content.SharedPreferences
import android.text.TextUtils
import android.view.LayoutInflater
import android.view.MotionEvent
import android.view.View
import android.view.ViewGroup
import android.widget.TextView
import androidx.recyclerview.widget.ItemTouchHelper
import androidx.recyclerview.widget.RecyclerView
import io.casey.musikcube.remote.R
import io.casey.musikcube.remote.service.websocket.model.ITrack
import io.casey.musikcube.remote.ui.shared.extension.fallback
import io.casey.musikcube.remote.ui.shared.extension.titleEllipsizeMode
import io.casey.musikcube.remote.ui.tracks.model.EditPlaylistViewModel

class EditPlaylistAdapter(
        private val viewModel: EditPlaylistViewModel,
        private val touchHelper: ItemTouchHelper,
        prefs: SharedPreferences)
            : RecyclerView.Adapter<EditPlaylistAdapter.ViewHolder>()
{
    private val ellipsizeMode = titleEllipsizeMode(prefs)

    override fun getItemCount(): Int {
        return viewModel.count
    }

    override fun onCreateViewHolder(parent: ViewGroup, viewType: Int): ViewHolder {
        val inflater = LayoutInflater.from(parent.context)
        val view = inflater.inflate(R.layout.edit_playlist_track_row, parent, false)
        val holder = ViewHolder(view, ellipsizeMode)
        val drag = view.findViewById<View>(R.id.dragHandle)
        val swipe = view.findViewById<View>(R.id.swipeHandle)
        fun addAction(label: Int, action: (Int) -> Boolean) {
            ViewCompat.addAccessibilityAction(view, view.context.getString(label)) { _, _ ->
                val index = holder.bindingAdapterPosition
                index != RecyclerView.NO_POSITION && action(index)
            }
        }
        addAction(R.string.move_track_up) { move(it, it - 1) }
        addAction(R.string.move_track_down) { move(it, it + 1) }
        addAction(R.string.menu_remove_from_playlist) {
            remove(it)
            true
        }
        drag.setOnTouchListener(dragTouchHandler)
        swipe.setOnTouchListener(dragTouchHandler)
        drag.tag = holder
        swipe.tag = holder
        return holder
    }

    override fun onBindViewHolder(holder: ViewHolder, position: Int) {
        holder.bind(viewModel[position])
    }

    fun move(from: Int, to: Int): Boolean {
        if (from !in 0 until itemCount || to !in 0 until itemCount) {
            return false
        }
        viewModel.move(from, to)
        notifyItemMoved(from, to)
        return true
    }

    fun remove(index: Int) {
        if (index in 0 until itemCount) {
            viewModel.remove(index)
            notifyItemRemoved(index)
        }
    }

    private val dragTouchHandler = object: View.OnTouchListener {
        /* these handles start gestures; the row exposes equivalent accessibility actions. */
        @SuppressLint("ClickableViewAccessibility")
        override fun onTouch(view: View, event: MotionEvent?): Boolean {
            if (event?.actionMasked == MotionEvent.ACTION_DOWN) {
                if (view.id == R.id.dragHandle) {
                    touchHelper.startDrag(view.tag as RecyclerView.ViewHolder)
                }
                else if (view.id == R.id.swipeHandle) {
                    touchHelper.startSwipe(view.tag as RecyclerView.ViewHolder)
                    return true
                }
            }
            return false
        }
    }

    class ViewHolder internal constructor(view: View, ellipsizeMode: TextUtils.TruncateAt) : RecyclerView.ViewHolder(view) {
        private val title = itemView.findViewById<TextView>(R.id.title)
        private val subtitle = itemView.findViewById<TextView>(R.id.subtitle)

        init {
            title.ellipsize = ellipsizeMode
        }

        fun bind(track: ITrack) {
            title.text = fallback(track.title, "-")
            subtitle.text = fallback(track.albumArtist, "-")
        }
    }
}