# ADR-0002. Dispatch, cancellation and shutdown

**Status** Accepted · 2026-11-20

**Every asynchronous request that musikcore accepts gets exactly one callback.**
Cancelling the request can change the result, but it can't suppress the callback.

For example, you search for some content, then cancel the search. If the
results are already on their way, your app still receives them. Keep the
data your callback needs alive until it returns.

## Which result will you get?

| What happened | What your app receives |
| --- | --- |
| musikcore rejected the request immediately | An error from the call and no callback |
| You cancelled before musikcore chose a result | One callback reporting cancellation |
| musikcore had already chosen the result | One callback with that result, even if you cancelled before it ran |

Before accepting a request, musikcore copies or retains the inputs and reserves
room to deliver the callback. Each [context](0004-runtime-ownership-and-resource-lifetimes.md)
issues IDs from its own range so a request in one context cannot accidentally
cancel a request in another.

## Which thread runs the callback?

Each context delivers request completions on one dispatcher thread. A
desktop app can use its UI thread. While a worker searches the database,
the UI keeps responding to input. When the result is ready, musikcore
wakes the app. The app calls **dispatch** to run the completion callback.

A completion callback runs without the queue lock. It can submit or cancel
work. It cannot start another dispatch or shut down its own context.

Other callbacks have their own threading rules. A wakeup hook can run on
a worker and should only signal the app. A [source filter change](0009-library-scope-query-lifetime.md)
calls subscribers directly on the thread that changed the filters.

## Why use one queue?

Calling back directly from a worker would make every app arrange its own
handoff to the UI. Separate queues for messages and tasks would leave the
app to decide which to run first.

One ordered queue also matters when the app waits for a particular request.
The worker may need the app to run another callback before it can finish.
The wait keeps dispatching so neither side waits forever.

## What happens at shutdown?

The dispatcher stops accepting new work. It lets workers waiting for
callbacks proceed before waiting for those workers to finish. Reversing
that order could leave each side waiting for the other.

Shutdown waits for wakeup hooks to return and delivers all outstanding
completions. Only then can the app release their data and the engine
[unload plugin code](0006-c-provider-bootstrap-and-unload-lifetime.md).

An interrupted dispatch can resume. If mandatory shutdown fails, musikcore
stops the process before freeing anything a worker might still use.

See the [dispatch API](../design/musikcore-c-abi-design.md#async-requests-and-dispatch)
and [scheduling details](../design/musikcore-c-abi-lld-foundation.md#dispatch-and-notifications).
