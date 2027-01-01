#include "app/library/data-refresh.h"
#include "app/library/queue-selection.h"
#undef NDEBUG
#include <cassert>

namespace {
    void CheckQueueSelection() {
        INITCOMMONCONTROLSEX controls { sizeof(controls), ICC_LISTVIEW_CLASSES };
        assert(InitCommonControlsEx(&controls));
        HWND parent = CreateWindowW(L"STATIC", nullptr, WS_POPUP, 0, 0, 100, 100, nullptr, nullptr, nullptr, nullptr);
        assert(parent);
        HWND list = CreateWindowW(WC_LISTVIEWW, nullptr, WS_CHILD | LVS_REPORT | LVS_OWNERDATA, 0, 0, 100, 100, parent,
            nullptr, nullptr, nullptr);
        assert(list);
        ListView_SetItemCount(list, 4);

        /* positions 0 and 2 represent two occurrences of the same track.
        select just the second one, with keyboard focus elsewhere. */
        struct Order {
            size_t positions[4];
            size_t SourceRow(int row) const { return this->positions[row]; }
        };
        const Order before { 1, 0, 2, 3 };
        const Order after { 0, 2, 3, 1 };
        ListView_SetItemState(list, 2, LVIS_SELECTED, LVIS_SELECTED);
        ListView_SetItemState(list, 0, LVIS_FOCUSED, LVIS_FOCUSED);
        ListView_SetSelectionMark(list, 3);
        RemapQueueSelection(list, before, after);
        assert(ListView_GetSelectedCount(list) == 1);
        assert(ListView_GetNextItem(list, -1, LVNI_SELECTED) == 1);
        assert(ListView_GetNextItem(list, -1, LVNI_FOCUSED) == 3);
        assert(ListView_GetSelectionMark(list) == 2);

        ListView_SetItemState(list, -1, 0, LVIS_SELECTED);
        RemapQueueSelection(list, after, before);
        assert(ListView_GetSelectedCount(list) == 0);
        assert(ListView_GetNextItem(list, -1, LVNI_FOCUSED) == 0);
        assert(ListView_GetSelectionMark(list) == 3);
        assert(DestroyWindow(parent));
    }
}

int main() {
    CheckQueueSelection();
    using Rows = DataRefresh::Rows;
    using Scan = DataRefresh::Scan;
    using View = DataRefresh::View;

    DataRefresh changes;
    View playlist;
    playlist.playlist = 7;
    changes.playlists = true;
    assert(changes.Resolve(playlist).playlists);
    assert(changes.Resolve(playlist).rows == Rows::None);
    changes.PlaylistChanged(8, 7);
    assert(changes.Resolve(playlist).rows == Rows::None);
    changes.PlaylistChanged(7, 7);
    changes.PlaylistChanged(8, 7);
    assert(changes.Resolve(playlist).rows == Rows::Reload);
    playlist.playlist = 9;
    assert(changes.Resolve(playlist).rows == Rows::None);

    changes = {};
    changes.ScanChanged(Scan::Progress, true);
    View library;
    library.allTracks = true;
    library.selectedTracks = true;
    const auto selected = changes.Resolve(library);
    assert(selected.categories && selected.rows == Rows::None);
    library.selectedTracks = false;
    assert(changes.Resolve(library).rows == Rows::ScanProgress);
    assert(!changes.Resolve(playlist).categories);
    assert(changes.Resolve(playlist).rows == Rows::None);

    View queue;
    queue.queue = true;
    changes.ScanChanged(Scan::Finished, true);
    changes.ScanChanged(Scan::Progress, true);
    changes.queue = true;
    assert(changes.Resolve(playlist).rows == Rows::Reload);
    assert(changes.Resolve(queue).queue == QueueRefresh::Scan);

    changes = {};
    changes.ScanChanged(Scan::Finished, false);
    assert(changes.Resolve(queue).queue == QueueRefresh::Scan);
    assert(changes.Resolve(library).rows == Rows::None);
    assert(!changes.Resolve(library).categories);
    queue.serverQueue = true;
    assert(changes.Resolve(queue).queue == QueueRefresh::None);
    changes.queue = true;
    assert(changes.Resolve(queue).queue == QueueRefresh::Update);

    changes = {};
    changes.RatingChanged(false, false);
    assert(changes.Resolve(library).rows == Rows::None);
    changes.RatingChanged(true, false);
    assert(changes.Resolve({}).rows == Rows::Metadata);
    library.ratingAffectsResult = true;
    assert(changes.Resolve(library).rows == Rows::Reload);
    changes.queue = true;
    assert(changes.Resolve(queue).queue == QueueRefresh::Rating);

    /* the ack arrived after switching tabs with a sorted queue visible. */
    changes = {};
    queue.serverQueue = false;
    changes.RatingChanged(false, true);
    assert(changes.Resolve(queue).queue == QueueRefresh::Rating);
    changes.queue = true;
    assert(changes.Resolve(queue).queue == QueueRefresh::Rating);
    assert(changes.Resolve(queue).rows == Rows::None);
    changes.ScanChanged(Scan::Finished, true);
    assert(changes.Resolve(queue).queue == QueueRefresh::Scan);
    assert(changes.Resolve(library).rows == Rows::Refilter);
}
