# ADR-0003. Search results and paged metadata

**Status** Accepted · 2026-11-20

**A search result keeps its original library and ordered list of IDs.**
The app reads the latest details for a range of rows at a time. We call
this range a page and the details metadata.

For example, you search a server, switch to a local library and then scroll
through the server results. Both libraries contain an item numbered 42.
The app still asks the server for item 42.

## What changes after an edit?

| Change in the original library | What the existing result shows |
| --- | --- |
| Someone corrects a title | The new title the next time the app reads that page |
| Someone deletes an item | A row with missing details in the same position |
| A new item matches the search | The old list until you repeat the search |

A page owns the text it returns. Keep the page while using that text.
Already loaded pages remain readable offline. New reads follow the
[reconnection rules](0014-remote-library-reconnection.md).

## Why load details a page at a time?

Fetching every field for thousands of rows delays the first screen.
Asking for one field at a time makes scrolling expensive. One page covers a
range of rows. The result preserves duplicates and grouping.

A library view remembers a limited number of recently read details. That lets
the app show familiar rows immediately when a search replaces the list.
Those values can be stale. An explicit page read always fetches current data.
Pages the app keeps alive can use memory beyond the cache limit.

## Who runs the search?

The view identifies the library and its [source filters](0009-library-scope-query-lifetime.md).
Each operation builds a typed query, such as a request for the next 50 rows.
The local database or remote server runs it. The operation converts the reply
into the same result either way.

Giving apps SQL access would tie them to a particular database layout.
Adding a method to every kind of library for every new query was costly too.
Even moving a playlist entry used to require changes to the library interface,
a standalone implementation and an adapter.

See [query routing](../design/musikcore-c-abi-hld.md#library-routing-and-identity)
and [page ownership](../design/musikcore-c-abi-lld-foundation.md#library-result-and-playback-semantics).
