# ADR-0002. Library identity in saved Android destinations

**Status** Accepted for the Compose client

**Android saves the library's database UUID with each item ID. After
reconnecting, it requests the item only if the server reports the same
UUID at login.**

For example, you open item 42 and close the app. Someone replaces the
database on the server. When you return, Android leaves the selection
unavailable. Item 42 in the new database could be something else.

## Why use the database UUID?

A server address can stay the same when the database changes. It can also
change when the database moves. The [database UUID](../0013-playback-session-identity.md)
lets Android reopen a saved screen even if you reach the original library
through a different address.

## What if Android cannot verify the library?

- **The server omits the UUID or sends an invalid one.** You can browse
  and open items until you disconnect. After reconnecting, choose the item
  again in Browse.
- **An older app identified the library by its address.** Android can restore the
  navigation history, but it cannot tell which database supplied the item.
  Choose the item again in Browse.

## What happens to pending requests?

Disconnecting cancels pending reads and disables actions from the old
connection. Even when the UUID matches, the screen loads fresh data before
you can act on it again.

See [the authentication protocol](../../design/musikcore-remote-playback-lld.md#observation-reads-and-the-wire-protocol).
