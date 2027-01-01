# Porting the indexing indicator to macOS AppKit

Show indexing on the tab of the library doing the work. Someone browsing
Local should be able to see that Archive is scanning, check its count without
switching tabs, and keep reading Local's track summary in the status line.
The underline means a scan is running. Its length and position carry no
estimate of completion.

## Appearance

Use the same treatment on selected and background tabs, including a lone
Local tab. Leave the icon, title, close button, selection outline and hit
areas in place. When the bar docks at the bottom of the window, keep the
underline below the label.

- Draw a 2 pt high rail inset 11 pt from each side of the tab, with a 2 pt
  gap above the tab's bottom edge. Round both ends.
- Use the theme accent at 16% opacity for the rail. Overlay a rounded
  segment in the full accent color. Keep both inside the rail.
- With **Reduce Motion** enabled, show a stationary segment centered on
  the rail, covering 38% of its width. Keep the tooltip live.

## One-way sweep

The segment travels left to right. It stretches as it accelerates through
the middle and contracts near the ends. As the head leaves the right edge,
it immediately enters on the left while the tail is still leaving on the
right. The two pieces read as one continuous stroke. There is no pause,
reversal or blank frame.

| Point in the sweep | What the user sees |
| --- | --- |
| Entering | `██████────────────────────────` |
| Crossing the middle | `──────────██████████──────────` |
| Leaving | `────────────────────────██████` |
| Wrapping | `███────────────────────────███` |

For parity with WinAPI and egui, give both ends the same easing, halfway
between linear motion and smoothstep. The head leads the tail by 28% of a
cycle. This keeps the stroke moving even at the edges.

Allow 1.1 seconds plus 4 milliseconds per point of **rail** width for one
pass, bounded to 1.35–1.85 seconds. AppKit's 88 pt single tab takes about
1.36 seconds and its 130 pt tabs take about 1.53 seconds.

Start the first sweep at a random point in the cycle. Place each additional
sweep near the middle of the largest gap between running sweeps, including
the gap across the wrap. Vary the position between 40% and 60% of that gap.
Keep each library's offset stable as counts change, tabs move, and other
scans finish. Two scan stages can run back to back. If a library finishes
and starts again before the next frame, continue the same sweep. Give it
a fresh position only after its underline has disappeared.

## Scan behavior

AppKit already receives per-library events in
[LibraryTabs.mm](../../src/musikcube/appkit/LibraryTabs.mm).
Move the indexing text out of the status line and into the tab tooltip in
[LibraryBar.mm](../../src/musikcube/appkit/LibraryBar.mm).

- Show activity from scan start, even at zero tracks. Hovering the tab
  shows the library name and latest processed count, for example
  **Indexing Archive** on the first line and **Tracks processed: 1,248**
  on the second. Preserve the close button's own tooltip.
- Track each local library independently, including background tabs and
  tabs outside the visible strip. Keep remote connection hints intact.
  Only visible scanning tabs need animation.
- On completion, cancellation or failure, remove that library's entire
  underline and restore its usual tooltip. Keep the existing refresh of the
  selected library and report scan failures by library name. A closed tab
  must leave no animation or stale count behind.

## Show new tracks during a scan

When the active library shows **All Tracks**, refresh the tracks and category
lists on each progress notification. The indexer sends it after committing a
batch, normally at 300 files or after 250 ms. The batch size is configurable.
Use the notification itself so smaller batches also appear promptly.

Keep the current rows and scroll position visible while the next result
loads. Combine notifications that arrive together and let a pending read
finish. A large import should grow in place without flickering or repeatedly
restarting the same query.

When a track is selected, including one selected automatically for playback,
hold the track list in place and keep updating **Genres**, **Artists** and
**Albums**. Respect selections made while a read is pending. Once the
selection clears, resume updating tracks on the next batch.

Pause both kinds of intermediate refresh when the user narrows the view by
source, category or search, or switches to a playlist or queue. Background
scans update their own tabs only. Keep the usual final refresh for the active
library on success, cancellation or failure, since earlier batches may have
committed.

## Adding a library from the tab bar

Give the **+** button the tooltip and accessibility label **Add library**.
Open a menu anchored to the button, below a top bar or above a bottom bar.
Offer these choices in order.

- **New local library…** opens **Local Libraries** with a new local library.
- **New remote library…** opens **Remote Libraries** with a new connection.

Treat each choice as pressing **New** once in the corresponding editor.
Select the unsaved row and focus its name so the user can type immediately.
Use the usual defaults and create only one draft even on the first visit.
Keep validation and saving on **Apply**. Dismissing the menu or cancelling
the editor leaves the active tab and saved libraries unchanged.

Keep File, Settings, keyboard shortcuts and tab editing available for
managing existing libraries. In [Player.mm](../../src/musikcube/appkit/Player.mm),
give the **+** menu its own creation actions so those other entry points
keep their current behavior.

## Checks on macOS

1. Start a scan with just Local open. Check light and dark appearances,
   both docking positions and **Reduce Motion** toggled during the scan.
2. Scan Local and Archive together. Select a remote tab, reorder the local
   tabs and scroll one out of view and back. Both indicators should follow
   their libraries. Hover each tab and verify its count without selecting it.
3. Cancel one scan while the other continues. Check completion and failure
   separately. Verify that the last indicator disappears, the normal summary
   remains available and a failed scan identifies the correct library.
4. Import several batches with distinct genres, artists and albums. Select
   a track mid-scan and check that all three category lists keep growing
   while the selected track stays put. Filter by artist and verify the view
   holds steady. Return to **All Tracks** and check that updates resume.
5. Try both **+** choices with an existing library selected and with no
   remote libraries configured. Check that typing edits the new name,
   **Cancel** discards the draft and **Apply** saves one new library.
