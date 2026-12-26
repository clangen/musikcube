#pragma once
#include <windows.h>
#include "../../../shared/dock-tree.h"

namespace wtl {
    using docking::DockEdge;
    using docking::ResizeAxis;

    template<class Pane, Pane Anchor, size_t PaneCount, int Gap = 4>
    using DockTree = docking::DockTree<Pane, Anchor, PaneCount, RECT, POINT, SIZE, Gap>;
}
