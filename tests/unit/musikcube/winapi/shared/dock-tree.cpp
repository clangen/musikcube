#include "layout/dock-tree.h"
#undef NDEBUG
#include <cassert>

namespace {
    // The anchor does not need to be the first pane. A two-digit ID checks
    // that serialization has no dependency on the player's pane count.
    enum class Pane { Inspector, Document, Console = 10, Count };
    using Tree = wtl::DockTree<Pane, Pane::Document, static_cast<size_t>(Pane::Count)>;
    constexpr RECT client { 0, 0, 800, 600 };

    void CheckSplitters() {
        Tree tree;
        assert(tree.Move(Pane::Inspector, Pane::Document, wtl::DockEdge::Left));
        tree.Arrange(client);

        const int width = tree.Bounds(Pane::Inspector).right;
        const POINT gap { width + 1, 300 };
        assert(tree.ResizeDirectionAt(gap) == wtl::ResizeAxis::Horizontal);
        assert(tree.ResizeAt(gap, { 60, 0 }));

        tree.Arrange(client);
        assert(tree.Bounds(Pane::Inspector).right > width);

        // Hiding a pane removes its hit target without discarding its size.
        const RECT resized = tree.Bounds(Pane::Inspector);
        Tree::HiddenPanes hidden;
        hidden.set(static_cast<size_t>(Pane::Inspector));
        tree.Arrange(client, hidden);
        assert(tree.ResizeDirectionAt({ resized.right + 1, 300 }) == wtl::ResizeAxis::None);
        assert(!tree.ResizeAt({ resized.right + 1, 300 }, { 20, 0 }));

        tree.Arrange(client);
        assert(tree.Bounds(Pane::Inspector).right == resized.right);
    }

    void CheckPersistence() {
        Tree tree;
        assert(tree.MoveToRoot(Pane::Console, wtl::DockEdge::Bottom));
        assert(!tree.Remove(Pane::Document));
        const auto saved = tree.Serialize();

        Tree restored;
        assert(restored.Deserialize(saved));
        assert(restored.Contains(Pane::Console));

        // Invalid settings must leave the last usable layout intact.
        for (const auto* invalid : { L"0", L"01", L"11", L"H5000(1,1)", L"V9999(1,0)", L"1junk" }) {
            assert(!restored.Deserialize(invalid));
            assert(restored.Serialize() == saved);
        }
    }
}

int main() {
    CheckSplitters();
    CheckPersistence();
}
