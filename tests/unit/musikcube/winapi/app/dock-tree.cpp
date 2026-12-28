#include "app/layout/dock-tree.h"
#undef NDEBUG
#include <cassert>

int main() {
    /* restore the short bottom strip and narrow side split that used to
    cut off the sliders and the translated reset button. */
    DockTree player;
    const SIZE minimumEq { 215, 125 };
    for (const auto* saved :
        { L"H1700(0,V2200(H3333(1,H5000(2,3)),V9000(4,5)))", L"H1700(0,V2200(H3333(1,H5000(2,3)),H8800(4,5)))" })
    {
        assert(player.Deserialize(saved));
        player.Arrange({ 0, 0, 686, 379 }, true, true, 198, minimumEq);
        auto eq = player.Bounds(DockItem::Equalizer);
        auto sidebar = player.Bounds(DockItem::Sources);
        assert(eq.right - eq.left >= minimumEq.cx && eq.bottom - eq.top >= minimumEq.cy);
        assert(sidebar.right - sidebar.left >= 198);
        assert(player.Serialize() == saved);
    }

    DockTree tree;
    tree.Arrange({ 0, 0, 1000, 700 }, true, true);
    assert(tree.Hit({ 50, 50 }) == DockItem::Sources);
    RECT source = tree.Bounds(DockItem::Sources);
    assert(
        tree.ResizeDirectionAt({ source.right + 1, (source.top + source.bottom) / 2 }) == wtl::ResizeAxis::Horizontal);
    assert(tree.Move(DockItem::Artists, DockItem::Sources, DockEdge::Bottom));
    assert(tree.Move(DockItem::Equalizer, DockItem::Albums, DockEdge::Left));
    tree.Arrange({ 0, 0, 1000, 700 }, true, true);
    RECT sources = tree.Bounds(DockItem::Sources);
    RECT artists = tree.Bounds(DockItem::Artists);
    RECT equalizer = tree.Bounds(DockItem::Equalizer);
    RECT albums = tree.Bounds(DockItem::Albums);
    assert(artists.top > sources.bottom);
    assert(equalizer.right < albums.left);
    assert(tree.Hit({ (equalizer.left + equalizer.right) / 2, (equalizer.top + equalizer.bottom) / 2 }) ==
        DockItem::Equalizer);
    auto saved = tree.Serialize();
    DockTree restored;
    assert(restored.Deserialize(saved));
    assert(restored.Serialize() == saved);
    assert(!restored.Deserialize(L"H5000(0,0)"));
    assert(restored.Serialize() == saved);
    assert(restored.Remove(DockItem::Equalizer));
    assert(!restored.Contains(DockItem::Equalizer));
    restored.Arrange({ 0, 0, 1000, 700 }, false, true);
    auto hidden = restored.Bounds(DockItem::Genres);
    assert(IsRectEmpty(&hidden));
    // A legacy transport split must not reappear after restarting. Keep
    // other panes and their ratios intact on either side of the strip.
    const auto libraryLayout = restored.Serialize();
    bool playbackTop = true;
    assert(restored.Restore(L"V8000(" + libraryLayout + L",6)", playbackTop));
    assert(!playbackTop && restored.Serialize() == libraryLayout);
    assert(restored.Restore(L"H3000(0,V2500(6,4))", playbackTop));
    assert(playbackTop && restored.Serialize() == L"H3000(0,4)");
    assert(!restored.Contains(DockItem::Playback));
    assert(restored.Restore(libraryLayout, playbackTop));
    assert(playbackTop && restored.Serialize() == libraryLayout);
    assert(restored.Remove(DockItem::Artists));
    assert(restored.Deserialize(restored.Serialize()));
    assert(!restored.Contains(DockItem::Artists));
    assert(restored.Move(DockItem::Artists, DockItem::Tracks, DockEdge::Top));

    DockTree sized;
    const RECT bounds { 0, 0, 1000, 700 };
    sized.Arrange(bounds, true, true);
    const RECT original = sized.Bounds(DockItem::Sources);
    const SIZE originalSize { original.right - original.left, original.bottom - original.top };
    assert(sized.Move(DockItem::Sources, DockItem::Tracks, DockEdge::Right, originalSize));
    sized.Arrange(bounds, true, true);
    const RECT moved = sized.Bounds(DockItem::Sources);
    assert(moved.right - moved.left == originalSize.cx);

    assert(sized.MoveToRoot(DockItem::Equalizer, DockEdge::Bottom, { 450, 120 }));
    sized.Arrange(bounds, true, true);
    const RECT docked = sized.Bounds(DockItem::Equalizer);
    assert(docked.bottom - docked.top == 120);
    assert(sized.Deserialize(sized.Serialize()));
    sized.Arrange(bounds, true, true);
    const RECT reloaded = sized.Bounds(DockItem::Equalizer);
    assert(EqualRect(&docked, &reloaded));

    DockTree categories;
    categories.Reset(false, { 0, 1, 2 });
    categories.Arrange(bounds, true, true);
    const RECT sidebar = categories.Bounds(DockItem::Sources);
    const RECT album = categories.Bounds(DockItem::Albums);
    assert(sidebar.right - sidebar.left >= 156);
    assert(album.bottom - album.top >= 50);
    assert(DockTree::EdgeAt(album, { album.left + 2, (album.top + album.bottom) / 2 }) == DockEdge::Left);
    assert(DockTree::EdgeAt(album, { (album.left + album.right) / 2, album.bottom - 2 }) == DockEdge::Bottom);
    assert(!DockTree::EdgeAt(album, { (album.left + album.right) / 2, (album.top + album.bottom) / 2 }));

    assert(categories.Move(DockItem::Artists, DockItem::Albums, DockEdge::Top, { 180, 120 }));
    categories.Arrange(bounds, true, true);
    const RECT stackedArtist = categories.Bounds(DockItem::Artists);
    const RECT stackedAlbum = categories.Bounds(DockItem::Albums);
    assert(stackedArtist.bottom - stackedArtist.top >= 48);
    assert(stackedAlbum.bottom - stackedAlbum.top >= 48);

    DockTree reordered;
    reordered.Arrange(bounds, true, true);
    auto width = [&](DockItem item) {
        const auto rect = reordered.Bounds(item);

        return rect.right - rect.left;
    };

    const auto genreWidth = width(DockItem::Genres);
    const auto artistWidth = width(DockItem::Artists);
    const auto albumWidth = width(DockItem::Albums);
    assert(reordered.Move(DockItem::Artists, DockItem::Genres, DockEdge::Left, { artistWidth, 120 }));
    reordered.Arrange(bounds, true, true);
    assert(reordered.Bounds(DockItem::Artists).right < reordered.Bounds(DockItem::Genres).left);
    assert(width(DockItem::Genres) == genreWidth);
    assert(width(DockItem::Artists) == artistWidth);
    assert(width(DockItem::Albums) == albumWidth);

    reordered.Arrange(bounds, false, true);
    const auto wideArtist = width(DockItem::Artists);
    const auto wideAlbum = width(DockItem::Albums);
    assert(reordered.Move(DockItem::Albums, DockItem::Artists, DockEdge::Left, { wideAlbum, 120 }));
    reordered.Arrange(bounds, false, true);
    assert(reordered.Bounds(DockItem::Albums).right < reordered.Bounds(DockItem::Artists).left);
    assert(width(DockItem::Artists) == wideArtist);
    assert(width(DockItem::Albums) == wideAlbum);

    assert(reordered.Move(DockItem::Equalizer, DockItem::Tracks, DockEdge::Bottom, { 320, 160 }));
    reordered.Arrange(bounds, false, true);
    const auto before = reordered.Bounds(DockItem::Equalizer);
    assert(reordered.Move(DockItem::Equalizer, DockItem::Tracks, DockEdge::Top));
    reordered.Arrange(bounds, false, true);
    const auto after = reordered.Bounds(DockItem::Equalizer);
    assert(after.bottom < reordered.Bounds(DockItem::Tracks).top);
    assert(after.bottom - after.top == before.bottom - before.top);
}
