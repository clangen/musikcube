# Using the shared WTL controls

Build the [motion demo](../demo/main.cpp) from the repository root with Visual Studio C++ and ATL installed. It runs without musikcore.

```powershell
cmake -S src/musikcube/winapi -B build/wtl-demo -A x64 -DMUSIKCUBE_WTL_SHARED_ONLY=ON -DMUSIKCUBE_WTL_DEMO=ON
cmake --build build/wtl-demo --config Release
.\build\wtl-demo\Release\wtl-demo.exe
```

## Set up a window

Link `wtl-shared` and enable Common Controls v6 and per-monitor DPI awareness in your manifest. [controls.manifest](controls.manifest) is an example. Initialize WTL, the common control classes you use, GDI+ and `wtl::Theme` on the UI thread. Keep the frame and any stateful decorators as members of your window class.

```cpp
wtl::Frame frame;
wtl::ListView rows;

/* in WM_CREATE, before creating children */
if (!frame.Attach(m_hWnd)) {
    return -1;
}

/* after creating a report list and inserting its columns */
rows.Attach(list);
rows.FillColumn(0);
wtl::Label::Attach(status);
frame.SetAcrylic(preferences.acrylic);

/* after sizing the window, before the message loop */
frame.Show(showCommand);
```

Use `WS_CLIPCHILDREN` for the host. A frame paints its own background. To extend it, pass a drawing callback to `Attach`, as the demo does for its tab strip. `Show` paints the frame and its child controls together. When Windows supports cloaking, it keeps the window hidden until that first paint finishes.

Acrylic is optional. `SetAcrylic` checks system support and user preferences. Call it again after a system appearance change. Read `AcrylicAvailable()` to enable the setting and `AcrylicActive()` to display its current state. For native controls that need a solid surface, call `Frame::Opaque(hwnd)` once. List views do this automatically.

## Choose a decorator

| Control | What the application supplies |
| --- | --- |
| `ListView` | Attach to an `LVS_REPORT` list. Use `FillColumn(i)` to stretch one column, or `FitColumns(width)` after layout to preserve proportions. Call `RedrawVisible(first, count)` when an async page arrives. |
| Single-column checklist | Use `ListView` with `LVS_EX_CHECKBOXES` and forward `NM_CUSTOMDRAW` to `ListView::DrawCheckList`. The selected row keeps its theme color while you edit fields outside the list. |
| `ListBox` | Attach to an owner-drawn list box. Draw complete rows in the parent's `WM_DRAWITEM` handler. |
| Sidebar | Create the list box with `LBS_OWNERDRAWFIXED` and `LBS_HASSTRINGS`. Call `AttachSidebar` and paint each row with `DrawSidebarItem`. Use `SidebarButtons` with the same `SidebarActions` for hit testing. The hover highlight and row buttons fade together while the selected row keeps its color. Acrylic also crossfades selection changes. Both effects respect the Windows animation setting. |
| `Label` | Attach to a text static and update it with `SetWindowText`. Supply a painter for an opaque custom heading. An `SS_OWNERDRAW` label keeps the parent's drawing handler. |
| `Slider` | Attach to a trackbar and forward `NM_CUSTOMDRAW` to `Slider::Draw`. |
| `IconButton` | Attach to an owner-drawn button, set its icon and forward `WM_DRAWITEM` to `IconButton::Draw`. |
| `TabStrip` | Attach to a fixed-width tab control. Provide selection and optional close, reorder and context menu callbacks. |

`IconButton`, horizontal sliders and sidebar rows use `ControlStyle::For(hwnd)` to choose the painter at draw time. They automatically switch between rounded acrylic controls and the solid style when a pane moves between windows or the backdrop changes.

Use `PaintPanel` with `FillPanel` and `DrawPanelText` for custom controls over the backdrop. Call `DrawPanelHighlight` after filling the panel to match the hover and selection colors. Use `PaintOpaque` for a solid surface. Handle `WM_PRINTCLIENT` with the same drawing code as `WM_PAINT` so live resize previews include your control.

### Virtual lists

For a report with `LVS_OWNERDATA`, derive from [ListViewModel](controls/list-view-model.h). Implement `Count()` and `Text(row, column)`. Forward the list's notifications with `return model.Notify(*notification, handled)` in its WTL `NOTIFY_ID_HANDLER`. Call `model.Refresh(list)` after creating the columns and when the data changes.

By default, `Refresh()` keeps the scroll position and redraws the rows. Use `RefreshMode::Append` when only the end of the list grew and the existing rows can stay on screen. If older rows were removed, use the default mode so the new indices match the displayed text. Use `RefreshMode::Reset` when Windows can adjust the scroll position. The [Activity Log](controls/activity-log.cpp) shows how to keep a reader's place as messages arrive.

Keep the callbacks fast. Use `Prefetch(first, last)` to request missing pages asynchronously. The range includes both endpoints. When a page arrives, call `ListView::RedrawVisible` on the UI thread.

To draw a preview in the third column, pass `{ 2 }` to the model's base constructor and override `DrawCell()`. Windows paints the native selection first. See `PresetModel` in the [demo](../demo/main.cpp).

To replace a whole row, override `DrawRow()` and return true. Use `row.bounds` for the background across the full list width and `row.Cell(column)` to locate a column after scrolling or reordering. Override `DrawGutter()` to paint the space outside the rows, including when the list is empty.

### Notification area

Keep a [TrayIcon](controls/tray-icon.h) on the window's UI thread. Call `tray.Show(hwnd, icon, tooltip, restoreId, popup)` and hide the window only if it succeeds. Keep the icon and optional popup menu alive until `tray.Remove()` or window destruction. Call `tray.Notify(title, message)` to request a silent Windows notification. Clicking the icon or notification sends the restore command via `WM_COMMAND`. Keep the icon installed while notifications are enabled. If Explorer restarts, the icon registers again or posts the restore command if registration fails.

## Resize, dock and animate

Create one `ChildLayout` per parent on each layout pass. Queue sibling positions with `Place()` and call `Apply()` once. By default, moving a control preserves its visibility. Pass `Visibility::Visible` to show it, `Visibility::Invisible` to hide it at the assigned size, or `Visibility::Gone` to hide it and set both dimensions to zero.

If a view omits a pane entirely, call `layout.Hide(hwnd)` for each of its controls. Windows keeps their last position and size. This lets a list reuse its column widths when you switch back to that view.

The frame handles live window resizing. For a custom splitter, call `Frame::BeginResize(hwnd)` on drag start and `Frame::EndResize(hwnd)` on release or capture loss. Defer expensive column fitting until `layout.Resizing()` is false.

For windows with many controls, call `frame.CacheWindowResize(relayout, { heading, slider })` after creating the children. Keep calling `layout.Apply()` on each size change. The listed controls move and repaint during the drag. The preview reuses the other controls' pixels until the frame calls `relayout` on release or cancellation.

When one command changes both the contents and positions of native controls, create a `Frame::ScopedUpdate` before changing the first control and keep it alive through `layout.Apply()`. For example, switching views can add a list column while hiding the panes above it. The acrylic preview keeps the previous view visible until the new layout is ready. Keep the scope within the command handler so it ends before any asynchronous work returns.

### Rows and columns

[LinearLayout](layout/linear-layout.h) measures nested groups and queues their controls in a single `ChildLayout` batch. All controls share the same parent. Use device pixels for sizes, gaps and padding.

```cpp
using Box = wtl::LinearLayout;

auto toolbar = Box::Row(scale(8), {
    Box::Text(replay).Padding(scale(12), scale(6)),
    Box::Control(slider).Flex(),
    Box::Control(percent).Width(scale(48)),
});
auto page = Box::Column(scale(10), {
    Box::Text(hint, Box::TextFlow::Wrap),
    Box::Row(scale(8), {
        Box::Control(preview).Flex(2),
        Box::Control(inspector).Flex(),
    }).Flex(),
    toolbar,
});

wtl::ChildLayout layout(m_hWnd);
page.Arrange(layout, bounds);
layout.Apply();
```

The toolbar gets its height from the Replay caption plus padding on each side. The hint wraps at the available width. The middle row gets the remaining height and divides its width in two shares for the preview and one for the inspector.

- `Arrange()` measures the current captions and fonts every time. Run it again after a resize, DPI change or caption change. If you need the preferred size before placing controls, call `Measure(availableWidth)`. It leaves windows and output rectangles untouched.
- `Width(96)` requests a fixed width. `Width(96, 240)` sets a minimum and maximum. `Height()` works the same way. Flexible children share space above their minimums. If one reaches its maximum, the others share the rest. In a tight space, preferred sizes shrink first, then minimums shrink proportionally.
- `Align(Box::Alignment::End)` lines up a control with the bottom of a row or the right edge of a column. The default is to stretch across that axis, subject to the size limits.
- `Box::Region(rect)` reserves space for a splitter or another layout. `Arrange()` fills the rectangle before `Apply()`. Keep the referenced rectangles and window handles valid for the lifetime of the layout.
- Use `Box::Control(hwnd, wtl::Visibility::Visible)` to show a control explicitly. `Invisible` reserves its space while hiding it. `Gone` hides it and removes it from sizing and gap calculations. Use `SetVisibility()` to apply the same rules to an entire row or column. Omit visibility to preserve the window's existing state.

### Splitters

Keep a [Splitter](controls/splitter.h) per divider as a window member. Use `Splitter::Fixed(Splitter::Direction::Columns, 180)` for a sidebar that starts at 180 logical pixels. Use `Splitter::Proportional(Splitter::Direction::Rows, 0.4)` to give the upper pane 40% of the space remaining after both minimum heights.

Call `Create(parent, name, arrange)` once. The callback runs when the user drags the divider or presses an arrow key. In that callback and on window resize, subtract the grip thickness from the available space and call `Position(available, minimumBefore, minimumAfter)` in device pixels. Use the result for the leading pane and place `Window()` between the panes. If your message loop handles Escape, call `CancelDrag()` before processing other shortcuts.

Open **Layout...** to see a [three-pane layout](../demo/panes.h) with the default grip handles. The [Player example](../demo/player-example.h) uses `SetStyle(wtl::Splitter::Style::Plain)` to blend the dividers into the frame. Both `Splitter` and `DockSplitters` support this style. Tab to a divider to highlight it and resize with the arrow keys.

### Docking

Keep one `wtl::Docking` per frame. On a left click, choose what the user grabbed and call `Begin` with the pointer in frame client pixels. The toolkit captures the mouse, draws the drop targets and commits the highlighted layout on release. If a child has keyboard focus, forward Escape to `Cancel()` from the message loop.

- **Bars** use `Docking::Bar`. A `DockBar` takes an available rectangle and a height in pixels. Use `Bounds(top)` to place the bar and `Remaining(top)` to lay out the next bar or the content. Pass the same rectangle and edge to the tab strip's `Arrange` method, which takes a `bottom` flag.
- **Panes** use `Docking::Pane`. Choose a permanent anchor for the `DockTree`, such as the demo's animation table. Supply a callback to arrange a copy of the tree in logical units. On drop the second callback receives that exact tree. Keep the live tree alive throughout the drag.
- **Dividers** use `SplitterCursor` on `WM_SETCURSOR` and `BeginResize` on button down. Provide the same layout function you use on window resize. The toolkit manages the frame preview and calls your optional save callback on release.
- **Keyboard-accessible dividers** use [DockSplitters](layout/dock-splitters.h). Construct `DockSplitters<Tree>` with the tree and docking controller, then call `Create(parent, name, arrange, commit)` once. The optional commit callback saves the layout on release or after an arrow key adjustment. Use the tree's default 4-pixel gap for plain dividers or pass 10 logical pixels as its fourth template argument for visible grips. After `tree.Arrange()`, call `splitters.Arrange(batch, zoomPercent)` to place the dividers. Use `splitters.Hide(batch)` for a temporary empty view.
- **Floating windows** are optional. Pass a callback to `Begin` to handle drops outside the frame. Use `FloatingPane::Create` to move the controls into their own window. Forward move and move-end messages to `TrackFloating` and `FinishFloating`. Call `Detach` before returning the controls to the dock.

See [the demo's drag handlers](../demo/main.cpp) for a complete example. Use `DockGuide` directly only if you need to supply your own drag loop.

In the [Player example](../demo/player-example.h), the transport reserves one edge. The outer column uses `Box::Region` to give the remaining space between the toolbar and summary to the dock tree. The tree divides that rectangle into panes. Inside each pane, a column puts the heading above its list. All three steps use one `ChildLayout` batch. A drag preview arranges a copy of the tree without moving any controls.

### Animation

`Animation::Start(hwnd, durationMs, easing, callback)` supplies progress from zero to one. Update only the affected controls in the callback. Calling `Start` again replaces the transition. With animations disabled the callback receives the final value immediately. Destroying the window or calling `Stop()` cancels pending ticks. The tab strip uses `BitmapSlide` to reuse one drawing across frames. The player uses `BitmapFade` to blend successive images.

To expand or collapse a sidebar, call `BeginSidebarRows(list, oldFirst, oldCount, newFirst, newCount)` before changing the list box. Each pair gives the first child index and child count in its own layout. Use a count of zero for a closed branch. Set the final rows and selection, enable redraw, then call `AnimateSidebarRows(list)`. For example, switching branches can remove two children at index 4 in the old list and reveal three at index 7 in the new list. Pass `BeginSidebarRows(list, 4, 2, 7, 3)` to animate both changes together.
