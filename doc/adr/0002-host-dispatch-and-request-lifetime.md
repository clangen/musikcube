# ADR-0002: deliver async completions through host-controlled dispatch

Status: accepted

Date: 2026-11-20

## Context

Library work can block on databases or remote replies, while the application
must keep its UI and playback responsive. Different runtimes have different
event loops and callback-thread requirements. Invoking foreign callbacks from
arbitrary workers would force every binding to solve cross-thread delivery and
teardown independently.

Cancellation also cannot guarantee that work stops before a queued completion.
Without a terminal delivery contract, a binding cannot know when callback data
or a retained result may be released. Remote replies can arrive after a library
switch, cancellation, or context shutdown.

## Decision and rationale

Run slow work asynchronously, then deliver its completion on a host-selected
dispatcher. A nonblocking dispatch call lets a TUI, GUI, or runtime integrate
without surrendering its event loop. The wakeup hook only signals that loop;
it may run on producers and must not execute dispatch itself.

Hosts without their own event loop can wait for one dispatch pass or for the
delivery of a particular request. Both waits service the same queue, including
synchronous calls from workers. Blocking solely on a request would deadlock a
worker that needs the host to complete its work. The queue remembers explicit
signals even without a wakeup hook. Request IDs are consecutive within a context
and never reused. Between passes, an issued ID absent from the live set has
already completed. This allows repeated waits without storing past results.
The callback remains the only place that receives the operation outcome.

An accepted request gets exactly one terminal callback. Cancellation competes
with completion to select that outcome; it cannot retract one already selected.
A rejected submission gets no callback. Inputs are copied or retained before
admission returns, and callback data remains the caller's responsibility until
terminal delivery. This makes cleanup independent of whether success,
cancellation, failure, or shutdown wins the race.

Shutdown stops admission, settles accepted requests, joins workers, waits for
in-flight hooks, and drains completions before the host releases callback state.
Late replies cannot deliver twice or address a destroyed context. Callbacks run
without internal queue locks, and may submit or cancel work. They cannot shut
down or destroy the context currently delivering them.

An exception interrupting a dispatch pass leaves undelivered requests live
and rearms the host. A successful wait always means delivery finished.
An exception interrupting mandatory cleanup after shutdown has started is
fatal. Retrying an incomplete stop could unload code or release state still
in use. Report the violation and terminate before further release. Rejections
before shutdown begins remain recoverable.

Bind dispatch/shutdown to one thread. Reject owner-thread violations with
`MC_ERROR_WRONG_THREAD` and nested dispatch with `MC_ERROR_BUSY`, so callers can
distinguish a permanent calling error from temporary reentrancy.
Creation with services binds the creating thread. For a service-free context,
the host chooses the owner by binding explicitly or by calling dispatch, a wait, or
shutdown first. Registering an observer or configuring playback on a worker
must never make that worker the host's event-loop thread.
Service notifications and request completions share the host wakeup. Dispatch
collects ready requests before taking due messages. A write posts its change
before marking its request ready. The host therefore sees the change before the
write's completion callback. New completions can wake the next turn as soon as
collection begins. An observer can remove itself or replace another observer
during delivery.

Applications and plugins can also post their own callbacks. An asynchronous post
queues the callback even on the dispatcher thread. A synchronous post returns
the callback result and runs inline if the caller already owns the dispatcher.
Shutdown runs accepted posts before joining workers or unloading plugins, since a
worker may be waiting for its callback. The host must keep dispatching while
workers make blocking calls.

Every module receives `host->dispatch` for callbacks posted during initialization
or while the module is running. Every plugin factory receives `instance_dispatch`
in its services. Bind it with
`mc_plugin_dispatch_for_instance(services, instance)`. Each post carries the
bound instance and its own callback data to the same main queue. The host
drains module posts before unload. A remote can stop earlier, so plugins keep
posted callback data alive independently of the remote. Host operations on an
instance still settle during its teardown. Playback and indexer commands from a
remote use its instance dispatch table. Before joining workers, the dispatcher
runs pending instance callbacks and completes stopped service commands with
`MC_ERROR_CANCELLED`.

When stopping a playback remote, the owner may have to join a plugin thread
that is waiting for a synchronous service call. Release waiting callers before
joining and reject new synchronous worker calls during the join. A synchronous
call from a worker that would restart a remote returns `MC_ERROR_BUSY` since
the plugin may try to join that same worker. Post the restart asynchronously
when making this request from a worker thread.

The C app functions, plugin dispatch tables and native service controls use
the same C++ dispatcher. Its message queue also carries delayed runtime work.
A producer wakes the host as soon as immediate work arrives. A timer supplies
the wake for a delayed message when the host is asleep. Use monotonic
deadlines so changing the wall clock cannot move a relative delay.

Keep one ordered schedule per loop. Each loop owns a scheduler. Standalone
hosts schedule messages, while the engine schedules both messages and tasks.
Message routing and task admission use the scheduler's locked operations so
neither requires access to its private lists or mutex. The engine supplies
the mixed delivery rule so the standalone message queue has no dependency
on task types or execution. Each plugin dispatch instance has a `DispatchOwner`
that binds posts and commands to its dispatcher. Admission checks the owner
under the scheduling lock.

Only the loop owner can pump work. The engine exposes message posting and
target registration through `IMessageQueue`. Keeping dispatch and wait on
the owning dispatcher prevents a producer from running callbacks on another
thread or consuming a wake without collecting ready requests. Standalone
hosts pump their own concrete `MessageQueue`.

Worker cancellation uses the individual request's stop state. A service
stop token groups requests for settlement without registering raw addresses.
This separates cancellation from plugin teardown while retaining a single
ordering rule across messages and tasks.

Local queries, writes and network transfers run directly on the worker that owns
the operation. A socket reply can finish a reserved request on the connection
thread. Both paths leave the callback for the host. A queued write can be
cancelled. Once a local write starts, shutdown waits for its result. A lost
reply to a submitted remote write is reported as an unknown outcome.

## Alternatives considered

- Synchronous calls would block UI/event-loop threads and make remote operations
  especially difficult to integrate.
- Worker-thread callbacks would export core scheduling decisions into every
  language binding and make owner destruction harder to coordinate.
- Silent cancellation would leave callback owners unable to distinguish a
  completed teardown from a lost reply.
- Separate task and message queues would require a merge rule for due work
  and coordinated wakeups. One schedule also lets an earlier callback remove
  work selected for the same pass.
- A mandatory runtime-specific future or scheduler would privilege one host
  model. Optional adapters can be layered over the dispatch contract instead.

## Consequences

The host must service dispatch and retain its callback data until completion.
Wakeups must not lose pending work. Accepted requests must retain enough delivery
capacity to complete under pressure, including during cancellation and shutdown.

Owner-thread shutdown is a real constraint, including for C++ RAII destruction.
Raw request IDs plus explicit cancellation remain preferable to a request object
that appears to retain a context but actually cannot keep it alive. The current
single-context restriction is an implementation limit, not a reason to expose
shared singleton state as an implicit public contract.

The [LLD runtime design](../design/musikcore-c-abi-lld.md#runtime-component-design)
records the state machines and implementation work. `musikcore.abi.dispatch` and
`musikcore.abi.remote_query_transport` exercise the races and teardown contract.
