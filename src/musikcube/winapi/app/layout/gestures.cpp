#include "app/main-window.h"

namespace {
    HCURSOR CopyCursor() {
        // OLE's copy cursor has the arrow and plus badge used by native drops.
        // Windows doesn't expose it as an IDC_* cursor.
        static const auto cursor = [] {
            if (auto ole = GetModuleHandleW(L"ole32.dll")) {
                if (auto copy = LoadCursorW(ole, MAKEINTRESOURCEW(3))) {
                    return copy;
                }
            }
            return LoadCursor(nullptr, IDC_ARROW);
        }();
        return cursor;
    }
}

LRESULT MainWindow::OnMove(UINT, WPARAM, LPARAM l, BOOL&) {
    if (dragRow >= 0) {
        auto target = FindDropTarget({ GET_X_LPARAM(l), GET_Y_LPARAM(l) });
        ShowDropTarget(target);
        SetCursor(
            target.sidebarRow >= 0 ? CopyCursor() : LoadCursor(nullptr, target.trackRow >= 0 ? IDC_ARROW : IDC_NO));
    }

    return 0;
}

LRESULT MainWindow::OnLostCapture(UINT, WPARAM, LPARAM, BOOL&) {
    if (dragRow >= 0) {
        SetCursor(LoadCursor(nullptr, IDC_ARROW));
    }
    ShowDropTarget({});
    dragRow = -1;
    dragSelection = {};
    draggedPlaylist = 0;
    draggedPlaylistRows.clear();
    categoryTrackDrag = false;

    return 0;
}

bool MainWindow::CancelDrag() {
    if (dock.drag.Cancel()) {
        return true;
    }
    if (dragRow < 0) {
        return false;
    }

    ReleaseCapture();

    return true;
}

LRESULT MainWindow::OnRelease(UINT, WPARAM, LPARAM l, BOOL&) {
    const int from = dragRow;
    const auto playlist = draggedPlaylist;
    auto target = FindDropTarget({ GET_X_LPARAM(l), GET_Y_LPARAM(l) });
    auto selection = std::move(dragSelection);
    auto movedRows = std::move(draggedPlaylistRows);
    bool wasCategoryDrag = categoryTrackDrag;

    if (GetCapture() == m_hWnd) {
        ReleaseCapture();
    }

    try {
        if (target.trackRow >= 0) {
            int insert = target.trackRow + int(target.after);

            if (navigation.selectedPlaylist) {
                size_t gap = trackList.SourceRow(target.trackRow) + int(target.after);
                MovePlaylistRows(movedRows, gap);
            }
            else {
                MoveRow(from, insert - int(insert > from));
            }
        }
        else if (target.sidebarRow == Navigation::NowPlayingRow) {
            if (playlist) {
                QueuePlaylist(playlist);
            }
            else if (wasCategoryDrag) {
                QueryCategoryTracks([this](api::TrackList tracks) {
                    if (tracks.Size() && CanQueueSelection()) {
                        Report(session.playback->InsertResult(tracks, MC_PLAYBACK_TRACK_APPEND));
                    }
                });
            }
            else {
                QueueSelection(selection, MC_PLAYBACK_TRACK_APPEND);
            }
        }
        else if (target.sidebarRow >= 0) {
            int index = navigation.PlaylistIndex(target.sidebarRow);

            if (index >= 0) {
                if (wasCategoryDrag) {
                    AppendCategoryTracks(navigation.playlists[index]);
                }
                else {
                    AppendSelection(selection, navigation.playlists[index]);
                }
            }
        }
    }
    catch (const api::Error& error) {
        Report(error.Result());
    }

    return 0;
}
