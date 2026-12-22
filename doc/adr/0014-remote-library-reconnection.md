# ADR-0014. Remote library identity across reconnects

**Status** Accepted

**A remote session can keep its library when it reconnects to the same
database. It never resends interrupted requests.**

For example, you save an edit just before the connection drops. The server
may have saved it even though the reply never arrived. You can keep your
open tab, but check what the server saved before trying the edit again.

## How does the session recognize its library?

After a successful login the server supplies the database's
[permanent identifier, or UUID](0013-playback-session-identity.md).

| What happens | What the app can keep |
| --- | --- |
| The connection drops or login fails | Existing views and the local queue remain visible. Audio can stop. |
| The same session signs in to the same database | Views, filters, IDs, track references, results and the local queue remain usable. |
| The same session signs in to a different database | The old library handles, results and queue become invalid. Open a new handle, even if the original database returns later. |

Separate sessions stay independent even when they report the same UUID.
In the [mixed-library prototype](../design/mixed-library-play-queue.md#when-a-source-goes-offline),
these rules apply to the affected rows. Playback skips offline sources.
A retained result keeps its original rows. Read the details again to see
edits or repeat the search to see new matches.

## What gets retried?

After a connection request, the session retries network failures until it
connects or the caller stops it. A bad password or an incompatible server
requires explicit action. Each outstanding WebSocket request ends when its
connection drops.

Retrying in each tab would create competing connection attempts. Tying
results to a socket would force every tab to rebuild after a brief outage.
Trusting the address alone could send an edit to a replacement database.

See [retry timing and connection events](../design/musikcore-c-abi-design.md#library-queries-and-metadata-snapshots).
