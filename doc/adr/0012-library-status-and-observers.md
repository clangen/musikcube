# ADR-0012. Library identity, capabilities and notifications

**Status** Accepted

**A view reports what its library supports separately from whether it is
connected.** An app can subscribe to one library or follow whichever
library the user selects.

For example, a background tab is editing a playlist on a server. Switching
to another tab should leave the editor subscribed to the original server.
If the connection drops, editing is temporarily unavailable even though
the server still supports it.

## When can two views share IDs?

Different filters can hide an item without changing its ID. Two handles
for one view can share IDs, as can views that share a local writer or the
same remote session and database. Independent readers that delay opening
the file have separate identities.

Comparing handle addresses would reject two handles for the same view.
Comparing filenames would force those readers to open files early and
would tell us nothing about remote connections.

## Which changes reach a listener?

- **A pinned listener** keeps watching one library. It can keep a writer
  alive after a tab closes, so release it when the tab is done.
- **A listener following selection** switches libraries with the user.
  It suits a panel that always displays the selected library.

Both use the registering [context's dispatcher](0002-dispatch-cancellation-and-shutdown.md).
Choose the listeners when a local edit commits or a remote event arrives.
Waiting until dispatch could send an old edit to a newly registered listener.
Unregistering skips pending deliveries.

## Why publish changes from the writer?

Polling each view wastes work while idle. Broadcasting only network writes
would miss edits made in the server's own UI. The server watches its local
writer and broadcasts each committed change to authenticated clients.
The client's write reply never generates a second notification.

A slow dispatcher can accumulate notifications. Changes made offline can
be missed entirely. Reread the list after [reconnecting](0014-remote-library-reconnection.md).
A replacement database invalidates old subscriptions.

See [listener delivery](../design/musikcore-c-abi-design.md#notifications)
and [registration examples](../musikcore-sdk-migration.md#applications).
