#pragma once
#include <cstddef>
#include <algorithm>
#include <array>
#include <bitset>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace docking {
    enum class DockEdge { Left, Right, Top, Bottom };
    enum class ResizeAxis { None, Horizontal, Vertical };

    // Pane IDs are persisted by ordinal. Keep existing values stable when adding panes.
    // The anchor must remain in the tree, even if every other pane is floating.
    template<class Pane, Pane Anchor, size_t PaneCount, class Rect, class Point, class Size, int Gap = 4>
    class DockTree {
    public:
        static constexpr int SplitterGap = Gap;
        static constexpr size_t MaxSplitters = PaneCount - 1;
        static_assert(static_cast<size_t>(Anchor) < PaneCount, "The anchor must be a valid pane ID");
        using HiddenPanes = std::bitset<PaneCount>;

        // A drag previews an independent tree. Keep the current geometry and
        // unresolved sizes, neither of which belongs in the saved layout.
        DockTree() = default;
        DockTree(const DockTree& other)
        : root(Clone(*other.root)) {}
        DockTree& operator=(const DockTree& other) {
            root = Clone(*other.root);
            return *this;
        }
        DockTree(DockTree&&) noexcept = default;
        DockTree& operator=(DockTree&&) noexcept = default;

        void Arrange(Rect bounds, const HiddenPanes& hidden = {}, Size minimumPane = {}) {
            ArrangeWithMinimums(bounds, hidden, [minimumPane](Pane) {
                return minimumPane;
            });
        }

        template<class Measure>
        void ArrangeWithMinimums(Rect bounds, const HiddenPanes& hidden, const Measure& minimumPane) {
            ArrangeNode(*root, bounds, hidden, minimumPane);
        }

        Rect Bounds(Pane item) const {
            auto* node = Find(root.get(), item);

            return node ? node->bounds : Rect {};
        }

        Rect RootBounds() const { return root ? root->bounds : Rect {}; }

        std::optional<Pane> Hit(Point point) const {
            for (int i = 0; i < static_cast<int>(PaneCount); ++i) {
                auto item = static_cast<Pane>(i);
                auto bounds = Bounds(item);

                if (Inside(bounds, point)) {
                    return item;
                }
            }

            return std::nullopt;
        }

        static std::optional<DockEdge> EdgeAt(Rect bounds, Point point) {
            if (!Inside(bounds, point)) {
                return std::nullopt;
            }

            const int horizontalZone = std::min<int>(MaxEdgeZone, (bounds.right - bounds.left) / 4);
            const int verticalZone = std::min<int>(MaxEdgeZone, (bounds.bottom - bounds.top) / 4);
            const int distances[] { point.x - bounds.left, bounds.right - 1 - point.x, point.y - bounds.top,
                bounds.bottom - 1 - point.y };
            std::optional<DockEdge> edge;
            int nearest = MaxEdgeZone;

            for (int i = 0; i < 4; ++i) {
                if (distances[i] < (i < 2 ? horizontalZone : verticalZone) && distances[i] < nearest) {
                    edge = static_cast<DockEdge>(i);
                    nearest = distances[i];
                }
            }

            return edge;
        }

        bool Move(Pane item, Pane target, DockEdge edge, Size originalSize = {}) {
            if (item == target || !Contains(target)) {
                return false;
            }

            if (ReorderSplit(*root, item, target, edge)) {
                return true;
            }

            auto leaf = Take(root, item);

            if (!leaf) {
                leaf = Leaf(item);
            }

            return Insert(root, target, edge, originalSize, leaf);
        }

        bool MoveToRoot(Pane item, DockEdge edge, Size originalSize = {}) {
            if (item == Anchor) {
                return false;
            }

            auto leaf = Take(root, item);

            if (!leaf) {
                leaf = Leaf(item);
            }

            root = SplitForDrop(edge, originalSize, RootDropShare, std::move(leaf), std::move(root));

            return true;
        }

        bool Contains(Pane item) const { return Find(root.get(), item) != nullptr; }

        bool Remove(Pane item) { return item != Anchor && !!Take(root, item); }

        bool ResizeAt(Point point, Point delta) {
            auto* split = SplitterAt(root.get(), point);

            if (!split) {
                return false;
            }

            const Rect& bounds = split->bounds;
            const int extent = split->horizontal ? bounds.right - bounds.left : bounds.bottom - bounds.top;

            /* returning to the starting point must preserve the saved ratio
            even when a minimum pane size moved the visible divider. */
            const int movement = split->horizontal ? delta.x : delta.y;
            if (extent <= 0 || movement == 0) {
                return false;
            }

            /* a minimum pane size can stop the divider before its stored ratio.
            start the next drag at the visible divider. */
            const int available = extent - SplitterGap;
            const Rect& first = split->first->bounds;
            const int actual = split->horizontal ? first.right - first.left : first.bottom - first.top;
            if (available > 0 && static_cast<long long>(available) * split->ratio / RatioScale != actual) {
                split->ratio = ExtentToRatio(actual, available);
            }

            const int adjustment = static_cast<int>(static_cast<long long>(movement) * RatioScale / extent);
            split->ratio = std::clamp(split->ratio + adjustment, MinimumRatio, MaximumRatio);
            return true;
        }

        ResizeAxis ResizeDirectionAt(Point point) const {
            const auto* split = SplitterAt(root.get(), point);

            if (!split) {
                return ResizeAxis::None;
            }

            return split->horizontal ? ResizeAxis::Horizontal : ResizeAxis::Vertical;
        }

        /* report only visible gaps. a host can reuse its splitter
        controls in this order after panes move or disappear. */
        template<class Visit> void ForEachSplitter(Visit visit) const { VisitSplitters(this->root.get(), visit); }

        std::wstring Serialize() const {
            std::wstring output;
            Write(*root, output);

            return output;
        }

        bool Deserialize(const std::wstring& text) {
            std::array<bool, PaneCount> seen {};
            size_t offset = 0;
            auto value = Read(text, offset, seen, 0);

            if (!value || offset != text.size() || !seen[static_cast<size_t>(Anchor)]) {
                return false;
            }

            root = std::move(value);

            return true;
        }

    protected:
        // Stored ratios are ten-thousandths of the space left after the splitter.
        static constexpr int RatioScale = 10000;
        static constexpr int EqualShare = RatioScale / 2;
        static constexpr int RootDropShare = 3 * RatioScale / 10;

        struct DropSize {
            int extent;
            bool first;
        };

        struct Node {
            Pane item = Anchor;
            bool split = false, horizontal = true;
            int ratio = EqualShare;
            std::optional<DropSize> dropSize;
            Rect bounds {};
            std::unique_ptr<Node> first, second;
        };

        static std::unique_ptr<Node> Leaf(Pane item) {
            auto node = std::make_unique<Node>();
            node->item = item;

            return node;
        }

        static std::unique_ptr<Node> Split(
            bool horizontal, int ratio, std::unique_ptr<Node> first, std::unique_ptr<Node> second) {
            auto node = std::make_unique<Node>();
            node->split = true;
            node->horizontal = horizontal;
            node->ratio = ratio;
            node->first = std::move(first);
            node->second = std::move(second);

            return node;
        }

        std::unique_ptr<Node> root = Leaf(Anchor);

    private:
        static std::unique_ptr<Node> Clone(const Node& node) {
            auto copy = node.split ? Split(node.horizontal, node.ratio, Clone(*node.first), Clone(*node.second))
                                   : Leaf(node.item);
            copy->bounds = node.bounds;
            copy->dropSize = node.dropSize;
            return copy;
        }

        static constexpr int MaxEdgeZone = 24;
        static constexpr int MinPaneWidth = 80;
        static constexpr int MinPaneHeight = 48;
        static constexpr int SplitterHitPadding = 2;
        static constexpr int MinimumRatio = RatioScale / 10;
        static constexpr int MaximumRatio = RatioScale - MinimumRatio;

        static bool Inside(const Rect& rect, Point point) {
            return point.x >= rect.left && point.x < rect.right && point.y >= rect.top && point.y < rect.bottom;
        }

        static bool Empty(const Rect& rect) { return rect.left >= rect.right || rect.top >= rect.bottom; }

        static int ExtentToRatio(int first, int available) {
            const auto roundedUp = (static_cast<long long>(RatioScale) * first + available - 1) / available;

            return static_cast<int>(std::clamp<long long>(roundedUp, MinimumRatio, MaximumRatio));
        }

        // Collapse an empty subtree without losing its split ratios.
        static bool Visible(const Node& node, const HiddenPanes& hidden) {
            if (node.split) {
                return Visible(*node.first, hidden) || Visible(*node.second, hidden);
            }

            return !hidden.test(static_cast<size_t>(node.item));
        }

        /* nested splits need room for every visible heading along the split axis. */
        template<class Measure>
        static int MinimumExtent(
            const Node& node, const HiddenPanes& hidden, bool horizontal, const Measure& minimumPane) {
            if (!node.split) {
                if (!Visible(node, hidden)) {
                    return 0;
                }
                const auto size = minimumPane(node.item);
                return horizontal ? size.cx : size.cy;
            }

            const int a = MinimumExtent(*node.first, hidden, horizontal, minimumPane);
            const int b = MinimumExtent(*node.second, hidden, horizontal, minimumPane);

            return a && b && node.horizontal == horizontal ? a + SplitterGap + b : std::max(a, b);
        }

        template<class Measure>
        static void ArrangeNode(Node& node, Rect bounds, const HiddenPanes& hidden, const Measure& minimumPane) {
            node.bounds = bounds;

            if (!node.split) {
                if (!Visible(node, hidden)) {
                    node.bounds = {};
                }

                return;
            }

            bool firstVisible = Visible(*node.first, hidden);
            bool secondVisible = Visible(*node.second, hidden);

            if (!firstVisible || !secondVisible) {
                ArrangeNode(*node.first, firstVisible ? bounds : Rect {}, hidden, minimumPane);
                ArrangeNode(*node.second, secondVisible ? bounds : Rect {}, hidden, minimumPane);
                return;
            }

            Rect first = bounds, second = bounds;
            const int gap = SplitterGap;
            int extent = node.horizontal ? bounds.right - bounds.left : bounds.bottom - bounds.top;
            int available = std::max(0, extent - gap);

            if (node.dropSize && available > 0) {
                // Resolve the size after removing the old pane, when the target's final bounds are known.
                const auto drop = *node.dropSize;
                const int minimum = std::min(available / 2, node.horizontal ? MinPaneWidth : MinPaneHeight);
                const int desired = std::min(drop.extent, available - minimum);
                const int firstExtent = drop.first ? desired : available - desired;
                node.ratio = ExtentToRatio(firstExtent, available);
                node.dropSize.reset();
            }

            int position = static_cast<int>(static_cast<long long>(available) * node.ratio / RatioScale);

            const int a = MinimumExtent(*node.first, hidden, node.horizontal, minimumPane);
            const int b = MinimumExtent(*node.second, hidden, node.horizontal, minimumPane);
            position = a + b > available ? available * a / (a + b) : std::clamp(position, a, available - b);

            if (node.horizontal) {
                first.right = first.left + position;
                second.left = std::min<int>(bounds.right, first.right + gap);
            }
            else {
                first.bottom = first.top + position;
                second.top = std::min<int>(bounds.bottom, first.bottom + gap);
            }

            ArrangeNode(*node.first, first, hidden, minimumPane);
            ArrangeNode(*node.second, second, hidden, minimumPane);
        }

        static Node* Find(Node* node, Pane item) {
            if (!node) {
                return nullptr;
            }

            if (!node->split) {
                return node->item == item ? node : nullptr;
            }

            if (auto* found = Find(node->first.get(), item)) {
                return found;
            }

            return Find(node->second.get(), item);
        }

        static const Node* Find(const Node* node, Pane item) { return Find(const_cast<Node*>(node), item); }

        static std::unique_ptr<Node> Take(std::unique_ptr<Node>& node, Pane item) {
            if (!node) {
                return {};
            }

            if (!node->split) {
                return node->item == item ? std::move(node) : nullptr;
            }

            auto result = Take(node->first, item);

            if (!result) {
                result = Take(node->second, item);
            }

            if (result && (!node->first || !node->second)) {
                node = node->first ? std::move(node->first) : std::move(node->second);
            }

            return result;
        }

        static std::unique_ptr<Node> SplitForDrop(DockEdge edge, Size originalSize, int defaultShare,
            std::unique_ptr<Node> leaf, std::unique_ptr<Node> target) {
            const bool horizontal = edge == DockEdge::Left || edge == DockEdge::Right;
            const bool before = edge == DockEdge::Left || edge == DockEdge::Top;
            const int extent = horizontal ? originalSize.cx : originalSize.cy;
            auto split = before ? Split(horizontal, defaultShare, std::move(leaf), std::move(target))
                                : Split(horizontal, RatioScale - defaultShare, std::move(target), std::move(leaf));
            if (extent > 0) {
                split->dropSize = DropSize { extent, before };
            }

            return split;
        }

        static bool Insert(
            std::unique_ptr<Node>& node, Pane target, DockEdge edge, Size originalSize, std::unique_ptr<Node>& leaf) {
            if (!node) {
                return false;
            }

            if (node->split) {
                return Insert(node->first, target, edge, originalSize, leaf) ||
                    Insert(node->second, target, edge, originalSize, leaf);
            }

            if (node->item != target) {
                return false;
            }

            node = SplitForDrop(edge, originalSize, EqualShare, std::move(leaf), std::move(node));

            return true;
        }

        // Reordering neighbors must keep their measured sizes. Removing a leaf
        // and inserting it again would reset the split ratio at the drop target.
        static bool ReorderSplit(Node& node, Pane item, Pane target, DockEdge edge) {
            if (!node.split || Empty(node.bounds)) {
                return false;
            }

            const bool horizontal = edge == DockEdge::Left || edge == DockEdge::Right;

            if (node.horizontal == horizontal) {
                // Flatten the splits along this axis. A perpendicular split travels as one unit.
                struct PaneSlot {
                    std::unique_ptr<Node>* slot;
                    int extent;
                };

                std::vector<PaneSlot> panes;
                auto collect = [&](auto&& self, std::unique_ptr<Node>& part) -> void {
                    if (Empty(part->bounds)) {
                        return;
                    }

                    if (part->split && part->horizontal == horizontal) {
                        self(self, part->first);
                        self(self, part->second);
                        return;
                    }

                    const auto& bounds = part->bounds;
                    panes.push_back({ &part, horizontal ? bounds.right - bounds.left : bounds.bottom - bounds.top });
                };

                collect(collect, node.first);
                collect(collect, node.second);
                auto find = [&](Pane wanted) {
                    return std::find_if(panes.begin(), panes.end(), [wanted](const PaneSlot& pane) {
                        return !(*pane.slot)->split && (*pane.slot)->item == wanted;
                    });
                };

                const auto from = find(item);
                const auto to = find(target);

                if (from != panes.end() && to != panes.end()) {
                    const auto insertion = to + (edge == DockEdge::Right || edge == DockEdge::Bottom);
                    auto moving = std::move(*from->slot);
                    const int extent = from->extent;
                    auto destination = from;

                    if (from < insertion) {
                        for (; destination + 1 < insertion; ++destination) {
                            *destination->slot = std::move(*(destination + 1)->slot);
                            destination->extent = (destination + 1)->extent;
                        }
                    }
                    else {
                        for (; destination > insertion; --destination) {
                            *destination->slot = std::move(*(destination - 1)->slot);
                            destination->extent = (destination - 1)->extent;
                        }
                    }

                    *destination->slot = std::move(moving);
                    destination->extent = extent;

                    auto next = panes.begin();
                    auto fit = [&](auto&& self, Node& part) -> int {
                        if (Empty(part.bounds)) {
                            return 0;
                        }

                        if (!part.split || part.horizontal != horizontal) {
                            return (next++)->extent;
                        }

                        const int first = self(self, *part.first);
                        const int second = self(self, *part.second);

                        if (first && second) {
                            part.ratio = ExtentToRatio(first, first + second);

                            return first + second + SplitterGap;
                        }

                        return first + second;
                    };

                    fit(fit, node);

                    return true;
                }
            }

            return ReorderSplit(*node.first, item, target, edge) || ReorderSplit(*node.second, item, target, edge);
        }

        /* the visible grip uses the exact gap. mouse hit testing can
        extend it a little into the two adjacent panes. */
        static Rect SplitterBounds(const Node& node, int padding) {
            const Rect& a = node.first->bounds;
            const Rect& b = node.second->bounds;
            if (Empty(a) || Empty(b)) {
                return {};
            }

            Rect gap = node.bounds;
            if (node.horizontal) {
                gap.left = a.right - padding;
                gap.right = b.left + padding;
            }
            else {
                gap.top = a.bottom - padding;
                gap.bottom = b.top + padding;
            }
            return gap;
        }

        template<class Visit> static void VisitSplitters(const Node* node, Visit& visit) {
            if (!node || !node->split) {
                return;
            }

            const auto gap = SplitterBounds(*node, 0);
            if (!Empty(gap)) {
                visit(gap, node->horizontal ? ResizeAxis::Horizontal : ResizeAxis::Vertical);
            }
            VisitSplitters(node->first.get(), visit);
            VisitSplitters(node->second.get(), visit);
        }

        /* use the innermost split at intersections so the cursor and
        the drag always refer to the same divider. */
        static Node* SplitterAt(Node* node, Point point) {
            if (!node || !node->split) {
                return nullptr;
            }

            if (auto* first = SplitterAt(node->first.get(), point)) {
                return first;
            }

            if (auto* second = SplitterAt(node->second.get(), point)) {
                return second;
            }

            return Inside(SplitterBounds(*node, SplitterHitPadding), point) ? node : nullptr;
        }

        static void Write(const Node& node, std::wstring& output) {
            if (!node.split) {
                output += std::to_wstring(static_cast<int>(node.item));
                return;
            }

            output += node.horizontal ? L"H" : L"V";
            output += std::to_wstring(node.ratio) + L"(";
            Write(*node.first, output);
            output += L",";
            Write(*node.second, output);
            output += L")";
        }

        // Parse into a temporary tree so a malformed saved layout leaves the current tree intact.
        static std::unique_ptr<Node> Read(
            const std::wstring& text, size_t& offset, std::array<bool, PaneCount>& seen, int depth) {
            if (offset >= text.size() || depth >= static_cast<int>(PaneCount)) {
                return {};
            }

            wchar_t token = text[offset++];

            if (token >= L'0' && token <= L'9') {
                size_t id = token - L'0';

                while (offset < text.size() && text[offset] >= L'0' && text[offset] <= L'9') {
                    if (id == 0 || id >= PaneCount) {
                        return {};
                    }

                    id = id * 10 + (text[offset++] - L'0');
                }

                if (id >= PaneCount || seen[id]) {
                    return {};
                }

                seen[id] = true;

                return Leaf(static_cast<Pane>(id));
            }

            if (token != L'H' && token != L'V') {
                return {};
            }

            int ratio = 0, digits = 0;

            while (offset < text.size() && text[offset] >= L'0' && text[offset] <= L'9' && digits < 5) {
                ratio = ratio * 10 + text[offset++] - L'0';
                ++digits;
            }

            if (!digits || ratio < MinimumRatio || ratio > MaximumRatio || offset >= text.size() ||
                text[offset++] != L'(')
            {
                return {};
            }

            auto first = Read(text, offset, seen, depth + 1);

            if (!first || offset >= text.size() || text[offset++] != L',') {
                return {};
            }

            auto second = Read(text, offset, seen, depth + 1);

            if (!second || offset >= text.size() || text[offset++] != L')') {
                return {};
            }

            return Split(token == L'H', ratio, std::move(first), std::move(second));
        }
    };
}
