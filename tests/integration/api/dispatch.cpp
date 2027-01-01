#include <optional>
#include "context-internal.h"
#include "../../support/check.h"
#include "../../support/FatalScope.h"
#include "../../support/RequestLimits.h"
#include <musikcore/online.h>
#include <musikcore/context.hpp>

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <vector>

bool context_test_allocation_failures();
bool context_test_shutdown_retry();
bool context_test_notification_dispatch_without_allocations();

namespace {
    struct State {
        mc_context *context = nullptr;
        std::mutex mutex;
        std::condition_variable changed;
        unsigned wakeups = 0;
        std::thread::id wakeup_thread;
        bool hold_wakeup = false;
        bool wakeup_returned = false;
        bool work_started = false;
        bool release_work = false;
        unsigned completions = 0;
        std::thread::id completion_thread;
        mc_result result = MC_ERROR_INTERNAL;
        mc_result nested_dispatch = MC_OK;
        std::function<void()> after_completion;
    };
}

/* Count wakeups and optionally hold the producer inside its hook to exercise shutdown synchronization. */
extern "C" void MC_CALL dispatch_test_wakeup(void *data) {
    auto &state = *static_cast<State *>(data);
    std::unique_lock<std::mutex> lock(state.mutex);
    ++state.wakeups;
    state.wakeup_thread = std::this_thread::get_id();
    state.changed.notify_all();
    state.changed.wait(lock, [&] { return !state.hold_wakeup; });
    state.wakeup_returned = true;
}

/* Record terminal delivery and probe nested dispatch before invoking the case-specific callback action. */
extern "C" void MC_CALL dispatch_test_completion(mc_result result, void *data) {
    auto &state = *static_cast<State *>(data);
    ++state.completions;
    state.result = result;
    state.completion_thread = std::this_thread::get_id();
    state.nested_dispatch = mc_context_dispatch(state.context);
    if (state.after_completion) state.after_completion();
}

namespace {
    const auto deadline = std::chrono::seconds(5);

    using musik::core::runtime::Dispatcher;

    auto recordCompletion(State& state) {
        return [&state](mc_result result) { dispatch_test_completion(result, &state); };
    }

    mc_result readOnWorker(State& state, Dispatcher::Task work, mc_request_id& request) {
        auto read = [work = std::move(work)](std::stop_token) { return work(); };

        auto completion = recordCompletion(state);

        return state.context->mainDispatcher->Read(state.context->blockingIoDispatcher, read, completion, &request);
    }

    auto saveFinish(Dispatcher::Completion& finish) {
        return [&finish](Dispatcher::Completion done, std::stop_token) {
            finish = std::move(done);
            return MC_OK;
        };
    }

    mc_result externalRead(State& state, mc_request_id& request, Dispatcher::Completion& finish) {
        auto start = saveFinish(finish);

        auto completion = recordCompletion(state);

        return state.context->mainDispatcher->Read(start, completion, &request);
    }

    bool check_interrupted_dispatch(State& state) {
        using namespace musik::core::runtime;
        struct Target final : IMessageTarget {
            void ProcessMessage(IMessage&) override { throw std::runtime_error("interrupted dispatch"); }
        } target;

        mc_request_id request = 0;
        Dispatcher::Completion finish;
        if (!TEST_CHECK(externalRead(state, request, finish) == MC_OK)) {
            return false;
        }
        finish(MC_OK);
        auto& queue = *state.context->mainDispatcher->Queue();
        queue.Register(&target);
        queue.Post(Message::Create(&target, 1));
        const auto status = mc_context_dispatch(state.context);
        queue.Unregister(&target);

        return TEST_CHECK(status == MC_ERROR_INTERNAL && state.completions == 0) &&
            TEST_CHECK(mc_request_wait(state.context, request) == MC_OK) &&
            TEST_CHECK(state.completions == 1 && state.result == MC_OK) && TEST_CHECK(state.wakeups == 2) &&
            TEST_CHECK(mc_context_dispatch(state.context) == MC_OK && state.completions == 1);
    }

    /* a reload from an earlier callback must settle a plugin request already
    moved into the same dispatch batch, before the old plugin can be freed. */
    bool check_scoped_batch_cancellation(State& state) {
        std::stop_source owner;
        unsigned callbacks = 0;
        unsigned discarded = 0;
        bool settledBeforeReload = false;
        mc_request_id first = 0, second = 0;
        std::function<void(mc_result)> finishFirst, finishSecond;
        auto& mainDispatcher = *state.context->mainDispatcher;
        auto startFirst = saveFinish(finishFirst);

        auto completeFirst = [&](mc_result result) {
            if (result == MC_OK) ++callbacks;
            mainDispatcher.CancelOwned(owner);
            settledBeforeReload = callbacks == 2;
        };

        if (mainDispatcher.Read(startFirst, completeFirst, &first) != MC_OK) return false;

        std::optional<std::stop_callback<std::function<void()>>> stopped;
        auto startSecond = [&](Dispatcher::Completion finish, std::stop_token stop) {
            finishSecond = std::move(finish);
            stopped.emplace(stop, [&] { ++discarded; });
            return MC_OK;
        };

        auto completeSecond = [&](mc_result result) { if (result == MC_OK) ++callbacks; };

        if (mainDispatcher.Read(startSecond, completeSecond, &second, owner.get_token()) != MC_OK) {
            return false;
        }
        /* both replies are ready before dispatch takes its snapshot. */
        finishFirst(MC_OK);
        finishSecond(MC_OK);
        if (mc_context_dispatch(state.context) != MC_OK || callbacks != 2 || discarded != 1 || !settledBeforeReload) {
            return false;
        }
        /* a read racing with teardown must be rejected before the backend sees it. */
        bool started = false;
        auto late = [&](Dispatcher::Completion, std::stop_token) {
            started = true;
            return MC_OK;
        };
        if (!TEST_CHECK(mainDispatcher.Read(late, completeSecond, &second, owner.get_token()) == MC_ERROR_CANCELLED) ||
            !TEST_CHECK(!started && second == 0))
        {
            return false;
        }
        /* a late producer cannot invoke a callback a second time. */
        finishSecond(MC_OK);
        return mc_context_dispatch(state.context) == MC_OK && callbacks == 2;
    }

    /* Wait with a deadline until the requested number of producer hooks has entered. */
    bool wait_for_wakeups(State &state, unsigned count) {
        std::unique_lock<std::mutex> lock(state.mutex);
        return state.changed.wait_for(lock, deadline, [&] { return state.wakeups >= count; });
    }

    /* Hold a worker at a known gate so cancellation can win before a terminal result is selected. */
    mc_result block_work(State &state) {
        std::unique_lock<std::mutex> lock(state.mutex);
        state.work_started = true;
        state.changed.notify_all();
        state.changed.wait(lock, [&] { return state.release_work; });
        return MC_OK;
    }

    /* Wait for the worker's gate-entry signal instead of guessing its scheduling with a sleep. */
    bool wait_for_work(State &state) {
        std::unique_lock<std::mutex> lock(state.mutex);
        return state.changed.wait_for(lock, deadline, [&] { return state.work_started; });
    }

    /* Verify dispatcher binding, deferred callback delivery, cancellation, and rejection after shutdown. */
    bool check_dispatch(State &state) {

        const auto dispatchThread = std::this_thread::get_id();

        /* Bind dispatch to this thread and verify another thread is rejected. */
        if (mc_context_dispatch(state.context) != MC_OK) return false;

        mc_result wrong_thread = MC_OK;
        std::thread other([&] { wrong_thread = mc_context_dispatch(state.context); });
        other.join();

        if (wrong_thread != MC_ERROR_WRONG_THREAD) return false;

        /* Let the worker finish first and verify its wakeup leaves delivery to dispatch. */
        mc_request_id first = 0;
        if (readOnWorker(state, [] { return MC_OK; }, first) != MC_OK || !first) return false;

        {
            std::unique_lock<std::mutex> lock(state.mutex);
            if (!state.changed.wait_for(lock, std::chrono::seconds(5), [&] { return state.wakeups != 0; }) ||
                state.wakeup_thread == dispatchThread) return false;
        }

        if (state.completions || mc_request_cancel(state.context, first) != MC_ERROR_NOT_FOUND ||
            mc_context_dispatch(state.context) != MC_OK || state.completions != 1 ||
            state.result != MC_OK || state.completion_thread != dispatchThread ||
            state.nested_dispatch != MC_ERROR_BUSY) return false;

        /* Hold the worker at a known point so cancellation wins. */
        mc_request_id second = 0;
        if (readOnWorker(state, [&] { return block_work(state); }, second) != MC_OK ||
            !second || first == second || !wait_for_work(state)) return false;

        if (mc_request_cancel(state.context, second) != MC_OK || state.completions != 1) return false;

        {
            std::lock_guard<std::mutex> lock(state.mutex);
            state.release_work = true;
            state.changed.notify_all();
        }
        /* Drain the cancelled completion during shutdown and verify admission stays closed. */
        if (mc_context_shutdown(state.context) != MC_OK || state.completions != 2 ||
            state.result != MC_ERROR_CANCELLED || state.completion_thread != dispatchThread ||
            state.nested_dispatch != MC_ERROR_BUSY) return false;

        mc_request_id rejected = second;
        return readOnWorker(state, [] { return MC_OK; }, rejected) == MC_ERROR_BUSY && !rejected &&
            mc_context_dispatch(state.context) == MC_OK && state.completions == 2;
    }

    /* Make work ready during callback delivery to catch a lost rearm that would leave a sleeping host
       with an undelivered completion. */
    bool check_dispatch_rearm(State &state) {

        mc_request_id first = 0;
        mc_request_id second = 0;
        bool second_ready = false;

        /* Make the next completion ready while the first callback is still running. */
        state.after_completion = [&] {
            if (state.completions != 1) return;
            second_ready = readOnWorker(state, [] { return MC_OK; }, second) == MC_OK &&
                wait_for_wakeups(state, 2);
        };

        const bool first_batch = readOnWorker(state, [] { return MC_OK; }, first) == MC_OK &&
            wait_for_wakeups(state, 1) &&
            mc_context_dispatch(state.context) == MC_OK && second_ready && state.completions == 1;
        state.after_completion = nullptr;

        return first_batch && first != second &&
            mc_context_dispatch(state.context) == MC_OK && state.completions == 2;
    }

    /* Retain terminal slots until dispatch so finished workers cannot bypass the admission bound or
       generate redundant host wakeups. */
    bool check_queue_capacity(State &state) {

        mc_request_id first = 0;
        if (readOnWorker(state, [&] { return block_work(state); }, first) != MC_OK || !wait_for_work(state)) return false;

        /* Fill the queue without dispatching so each accepted request retains its slot. */
        unsigned accepted = 1;
        mc_request_id second = 0;
        for (; accepted <= expectedRequestCapacity; ++accepted) {
            mc_request_id id = first;
            const auto result = readOnWorker(state, [] { return MC_OK; }, id);
            if (result == MC_ERROR_QUEUE_FULL && !id) break;
            if (result != MC_OK || !id) return false;
            if (accepted == 1) second = id;
        }
        if (accepted != expectedRequestCapacity || !second) {
            std::fprintf(stderr, "expected %u requests, accepted %u\n", expectedRequestCapacity, accepted);
            {
                std::lock_guard lock(state.mutex);
                state.release_work = true;
                state.changed.notify_all();
            }
            return false;
        }

        /* a worker rejection also consumes a request ID. check actual results. */
        unsigned completed = 0;
        state.after_completion = [&] {
            if (state.result == MC_OK) {
                ++completed;
            }
        };

        /* Two terminal results should post one wakeup until dispatch rearms it. */
        if (mc_request_cancel(state.context, first) != MC_OK ||
            mc_request_cancel(state.context, second) != MC_OK) return false;
        {
            std::lock_guard<std::mutex> lock(state.mutex);
            if (state.wakeups != 1) return false;
            state.release_work = true;
            state.changed.notify_all();
        }

        while (state.completions < accepted) {
            if (mc_context_wait_and_dispatch(state.context) != MC_OK) {
                return false;
            }
        }
        state.after_completion = nullptr;
        if (completed != expectedRequestCapacity - 2) {
            std::fprintf(stderr, "expected %u successful requests, got %u\n", expectedRequestCapacity - 2, completed);
            return false;
        }
        return mc_context_shutdown(state.context) == MC_OK &&
            state.completions == accepted &&
            mc_context_dispatch(state.context) == MC_OK && state.completions == accepted;
    }

    /* Verify shutdown waits for an in-flight wakeup hook before returning and drains cancellation once. */
    bool check_shutdown_wakeup(State &state) {

        state.hold_wakeup = true;
        mc_request_id request = 0;
        if (readOnWorker(state, [&] { return block_work(state); }, request) != MC_OK || !wait_for_work(state)) return false;

        /* Cancellation runs the hook on a thread that shutdown cannot join as its worker. */
        mc_result cancelled = MC_ERROR_INTERNAL;
        std::thread canceller([&] { cancelled = mc_request_cancel(state.context, request); });
        const bool hook_entered = wait_for_wakeups(state, 1);
        {
            std::lock_guard<std::mutex> lock(state.mutex);
            state.release_work = true;
            state.changed.notify_all();
        }

        /* shutdown cancels pending external work before it joins workers and
        delivers completions. use that handoff to release the held wakeup. */
        mc_request_id pending = 0;
        std::function<void(mc_result)> finish;
        std::optional<std::stop_callback<std::function<void()>>> stopped;
        auto start = [&](Dispatcher::Completion done, std::stop_token stop) {
            finish = std::move(done);
            stopped.emplace(stop, [&] {
                std::lock_guard lock(state.mutex);
                state.hold_wakeup = false;
                state.changed.notify_all();
            });
            return MC_OK;
        };

        auto completion = [](mc_result) {};

        const auto reserved = state.context->mainDispatcher->Read(start, completion, &pending);
        if (reserved != MC_OK) {
            std::lock_guard lock(state.mutex);
            state.hold_wakeup = false;
            state.changed.notify_all();
        }
        bool deliveredAfterWakeup = false;
        state.after_completion = [&] {
            std::lock_guard lock(state.mutex);
            deliveredAfterWakeup = state.wakeup_returned;
        };
        const auto result = mc_context_shutdown(state.context);
        canceller.join();

        return hook_entered && cancelled == MC_OK && result == MC_OK &&
            reserved == MC_OK && deliveredAfterWakeup &&
            state.completions == 1 && state.result == MC_ERROR_CANCELLED;
    }
}

/* Give each dispatch case a fresh context and release held gates before cleanup, including on failure. */
static bool run_check(const char *name, bool (*check)(State &)) {
    State state;
    mc_context_options options = MC_CONTEXT_OPTIONS_DEFAULT;
    options.services = MC_SERVICE_NONE;
    options.wakeup = dispatch_test_wakeup;
    options.wakeup_user_data = &state;
    if (mc_context_create(&options, &state.context, nullptr) != MC_OK) return false;
    const bool passed = check(state);
    {
        std::lock_guard<std::mutex> lock(state.mutex);
        state.release_work = true;
        state.hold_wakeup = false;
        state.changed.notify_all();
    }
    mc_context_destroy(&state.context);
    if (!passed || state.context) {
        std::fprintf(stderr, "async dispatch contract failed: %s\n", name);
        return false;
    }
    return true;
}

/* Verify late external replies cannot redeliver cancelled work or access a destroyed context. */
static bool check_external_reply(State &state) {
    mc_request_id request = 0;
    std::function<void(mc_result)> finish;
    if (externalRead(state, request, finish) != MC_OK) return false;
    if (mc_request_cancel(state.context, request) != MC_OK ||
        mc_context_dispatch(state.context) != MC_OK) return false;

    finish(MC_OK);
    if (mc_context_dispatch(state.context) != MC_OK || state.completions != 1 ||
        state.result != MC_ERROR_CANCELLED) return false;

    if (externalRead(state, request, finish) != MC_OK) return false;
    mc_context_destroy(&state.context);
    finish(MC_OK);
    return state.completions == 2 && state.result == MC_ERROR_CANCELLED;
}

/* Verify a callback cannot shut down or destroy its own active context, preserving its handle for retry. */
static bool check_callback_lifecycle(State &state) {
    mc_request_id request = 0;
    std::function<void(mc_result)> finish;
    if (externalRead(state, request, finish) != MC_OK) return false;

    bool preserved = false;
    bool rejected = false;
    state.after_completion = [&] {
        const auto original = state.context;
        rejected = mc_context_shutdown(original) == MC_ERROR_BUSY;
        rejected = rejected && mc_context_destroy(&state.context) == MC_ERROR_BUSY;
        preserved = state.context == original;
    };
    finish(MC_OK);
    if (mc_context_dispatch(state.context) != MC_OK || !preserved || !rejected || state.completions != 1) return false;
    state.after_completion = nullptr;
    return mc_context_shutdown(state.context) == MC_OK && state.completions == 1;
}

/* The first callback cancels the second request. Its late reply must be ignored. */
static bool check_callback_cancellation(State &state) {

    mc_request_id first = 0;
    mc_request_id second = 0;
    std::function<void(mc_result)> finishFirst;
    std::function<void(mc_result)> finishSecond;
    if (externalRead(state, first, finishFirst) != MC_OK ||
        externalRead(state, second, finishSecond) != MC_OK) return false;
    mc_result cancelled = MC_ERROR_INTERNAL;
    state.after_completion = [&] { cancelled = mc_request_cancel(state.context, second); };
    finishFirst(MC_OK);
    if (mc_context_dispatch(state.context) != MC_OK || state.completions != 1 || cancelled != MC_OK) return false;
    state.after_completion = nullptr;
    finishSecond(MC_OK);
    return mc_context_dispatch(state.context) == MC_OK && state.completions == 2 &&
        state.result == MC_ERROR_CANCELLED && mc_context_dispatch(state.context) == MC_OK && state.completions == 2;
}

/* Start cancellation and completion together to expose double delivery; repeat late replies after either
   winner to check terminal state stays final. */
static bool check_terminal_races(State &state) {
    for (unsigned iteration = 0; iteration < 64; ++iteration) {
        mc_request_id request = 0;
        std::function<void(mc_result)> finish;
        if (externalRead(state, request, finish) != MC_OK) return false;
        std::mutex gate;
        std::condition_variable changed;
        unsigned waiting = 0;
        bool release = false;
        /* Release both threads from one gate; a sleep could consistently give
           one side a head start and conceal the competing terminal selection. */
        const auto start = [&] {
            std::unique_lock<std::mutex> lock(gate);
            ++waiting;
            changed.notify_all();
            changed.wait(lock, [&] { return release; });
        };
        mc_result cancelled = MC_ERROR_INTERNAL;
        std::thread producer([&] { start(); finish(MC_OK); finish(MC_ERROR_IO); });
        std::thread canceller([&] { start(); cancelled = mc_request_cancel(state.context, request); });
        {
            std::unique_lock<std::mutex> lock(gate);
            changed.wait(lock, [&] { return waiting == 2; });
            release = true;
            changed.notify_all();
        }
        producer.join();
        canceller.join();
        /* Either result is valid, but Cancel's return value must agree with
           the selected terminal result and only one callback may consume it. */
        if (mc_context_dispatch(state.context) != MC_OK || state.completions != iteration + 1 ||
            (cancelled == MC_OK ? state.result != MC_ERROR_CANCELLED :
                cancelled != MC_ERROR_NOT_FOUND || state.result != MC_OK)) return false;
        /* Duplicate/late producer reports cannot resurrect a delivered slot. */
        finish(MC_OK);
        if (mc_context_dispatch(state.context) != MC_OK || state.completions != iteration + 1) return false;
    }
    return true;
}

static bool check_shutdown_cancellable_worker(State& state) {

    std::atomic_bool exited{false};
    mc_request_id request = 0;
    auto read = [&](std::stop_token stop) {
        std::stop_callback wake(stop, [&] {
            std::lock_guard guard(state.mutex);
            state.changed.notify_all();
        });
        std::unique_lock lock(state.mutex);
        state.work_started = true;
        state.changed.notify_all();
        exited = state.changed.wait_for(lock, deadline, [&] { return stop.stop_requested(); });
        return MC_OK;
    };

    auto completion = recordCompletion(state);

    if (state.context->mainDispatcher->Read(state.context->blockingIoDispatcher, read, completion, &request) != MC_OK) return false;
    const bool started = wait_for_work(state);
    const auto shutdown = mc_context_shutdown(state.context);
    return started && shutdown == MC_OK && exited.load() && state.completions == 1 && state.result == MC_ERROR_CANCELLED;
}

/* cancellation wakes a worker through its hook before shutdown joins it. */
static bool check_stop_hook(State& state, bool shutdown) {
    using namespace musik::core::ffi;
    bool stopped = false;
    bool observed = false;
    mc_request_id request = 0;
    auto read = [&](std::stop_token stop) {
        std::stop_callback wake(stop, [&] {
            std::lock_guard guard(state.mutex);
            stopped = true;
            state.changed.notify_all();
        });
        std::unique_lock lock(state.mutex);
        state.work_started = true;
        state.changed.notify_all();
        observed = state.changed.wait_for(lock, deadline, [&] { return stopped; });
        return MC_OK;
    };

    auto completion = recordCompletion(state);

    if (state.context->mainDispatcher->Read(state.context->blockingIoDispatcher, read, completion, &request) != MC_OK) return false;
    if (!wait_for_work(state)) {
        std::lock_guard guard(state.mutex);
        stopped = true;
        state.changed.notify_all();
        return false;
    }
    const auto result = shutdown ? mc_context_shutdown(state.context) : mc_request_cancel(state.context, request);
    if (!shutdown && result == MC_OK) {
        mc_context_shutdown(state.context);
    }
    return result == MC_OK && observed && state.completions == 1 && state.result == MC_ERROR_CANCELLED;
}

static bool check_cancel_stop_hook(State& state) { return check_stop_hook(state, false); }
static bool check_shutdown_stop_hook(State& state) { return check_stop_hook(state, true); }

static bool check_mutation_cancellation(State& state) {
    using namespace musik::core::ffi;
    mc_request_id request = 0;
    auto write = [&](std::stop_token) { return block_work(state); };

    auto completion = recordCompletion(state);

    auto& mainDispatcher = *state.context->mainDispatcher;
    if (mainDispatcher.Write(state.context->blockingIoDispatcher, write, completion, &request) != MC_OK) return false;

    const bool running = wait_for_work(state);
    const auto cancellation = mc_request_cancel(state.context, request);
    {
        std::lock_guard<std::mutex> lock(state.mutex);
        state.release_work = true;
        state.changed.notify_all();
    }
    if (!running || cancellation != MC_ERROR_IN_FLIGHT || !wait_for_wakeups(state, 1) ||
        mc_context_dispatch(state.context) != MC_OK || state.result != MC_OK || state.completions != 1)
    {
        return false;
    }

    std::function<void(mc_result)> finish;
    auto start = saveFinish(finish);

    if (mainDispatcher.Write(start, completion, &request) != MC_OK || mc_request_cancel(state.context, request) != MC_ERROR_IN_FLIGHT)
    {
        return false;
    }

    const auto shutdown = mc_context_shutdown(state.context);
    finish(MC_OK);
    return shutdown == MC_OK && state.result == MC_ERROR_OUTCOME_UNKNOWN && state.completions == 2;
}

static bool check_online_rejection(State& state) {
    mc_request_id request = 42;
    auto text = [](mc_result, mc_string_view, void*) {};
    auto link = [](mc_result, mc_string_view, mc_string_view, void*) {};
    if (mc_lyrics_find_async(state.context, "", "", text, nullptr, &request) != MC_ERROR_INVALID_ARGUMENT || request) {
        return false;
    }
    request = 42;
    if (mc_lastfm_complete_link_async(state.context, "", text, nullptr, &request) != MC_ERROR_INVALID_ARGUMENT || request) {
        return false;
    }
    request = 42;
    return mc_lastfm_request_link_async(nullptr, link, nullptr, &request) == MC_ERROR_INVALID_ARGUMENT && !request;
}

static void publishPlaylist(mc_context& context, mc_playlist_event_type type, int64_t id) {
    musik::core::ffi::publish_playlist_event(context, nullptr, type, id, context.playlists.subscribers->Capture());
}

static bool check_playlist_dispatch(State& state) {
    if (mc_context_bind_dispatcher(state.context) != MC_OK) return false;
    using namespace musik::core::ffi;
    using Event = std::pair<mc_playlist_event_type, int64_t>;
    std::vector<Event> events;
    auto& context = *state.context;
    mc_subscription* subscription = nullptr;
    if (mc_playlist_register_listener(&context, nullptr, [](void* data, const mc_playlist_event* notification) {
        static_cast<std::vector<Event>*>(data)->emplace_back(notification->type, notification->payload.playlist_id);
    }, &events, &subscription) != MC_OK)
    {
        return false;
    }

    const auto select = [&](mc_library_kind kind) {
        LibraryStatus status;
        status.kind = kind;
        return publish_library_selection(context, {}, std::move(status), true) == MC_OK;
    };

    constexpr int64_t playlist = 7;
    const bool remote = select(MC_LIBRARY_REMOTE);
    publishPlaylist(context, MC_PLAYLIST_CREATED, playlist);
    const bool remoteSuppressed = mc_context_dispatch(&context) == MC_OK && events.empty();

    const bool local = select(MC_LIBRARY_LOCAL);
    publishPlaylist(context, MC_PLAYLIST_RENAMED, playlist);
    publishPlaylist(context, MC_PLAYLIST_CONTENTS_CHANGED, playlist);
    const bool ordered = events.empty() && mc_context_dispatch(&context) == MC_OK &&
        events == std::vector<Event> {
            { MC_PLAYLIST_RENAMED, playlist }, { MC_PLAYLIST_CONTENTS_CHANGED, playlist }
        };

    publishPlaylist(context, MC_PLAYLIST_DELETED, playlist);
    const bool switched = select(MC_LIBRARY_REMOTE);
    const bool staleSuppressed = mc_context_dispatch(&context) == MC_OK && events.size() == 2;

    mc_unregister_listener(&subscription);
    return
        remote && remoteSuppressed && local && ordered && switched && staleSuppressed;
}

static bool check_playlist_completion_order(State& state) {
    if (mc_context_bind_dispatcher(state.context) != MC_OK) return false;
    using namespace musik::core::ffi;
    using namespace musik::core::runtime;
    LibraryStatus local;
    local.kind = MC_LIBRARY_LOCAL;
    if (publish_library_selection(*state.context, {}, std::move(local), true) != MC_OK) return false;

    bool changed = false;
    auto observed = [](void* data, const mc_playlist_event*) { *static_cast<bool*>(data) = true; };
    mc_subscription* subscription = nullptr;
    if (mc_playlist_register_listener(state.context, nullptr, observed, &changed, &subscription) != MC_OK) return false;

    struct PlaylistMessage : IMessageTarget {
        explicit PlaylistMessage(mc_context& context) : context(context) {}
        void ProcessMessage(IMessage&) override { publishPlaylist(this->context, MC_PLAYLIST_CONTENTS_CHANGED, 3); }
        mc_context& context;
    } publisher(*state.context);
    auto& mainDispatcher = *state.context->mainDispatcher;
    mainDispatcher.Queue()->Register(&publisher);
    mainDispatcher.Queue()->Post(Message::Create(&publisher, 0));

    Dispatcher::Completion finish;
    auto start = saveFinish(finish);

    bool completedAfterChange = false;
    auto completion = [&](mc_result result) { completedAfterChange = result == MC_OK && changed; };

    mc_request_id id = 0;
    if (mainDispatcher.Write(start, completion, &id) != MC_OK) return false;
    finish(MC_OK);
    const auto status = mc_context_dispatch(state.context);
    mainDispatcher.Queue()->Unregister(&publisher);
    mc_unregister_listener(&subscription);
    return status == MC_OK && completedAfterChange;
}

/* disconnecting a listener from its own callback must leave the other listener active. */
static bool check_independent_subscriptions(State& state) {
    if (mc_context_bind_dispatcher(state.context) != MC_OK) {
        return false;
    }

    struct Listener {
        mc_subscription* subscription = nullptr;
        int calls = 0;
    } first, second, late;

    auto disconnect = [](void* data, const mc_library_event*) {
        auto& listener = *static_cast<Listener*>(data);
        ++listener.calls;
        mc_unregister_listener(&listener.subscription);
    };
    auto count = [](void* data, const mc_library_event*) { ++static_cast<Listener*>(data)->calls; };

    const bool registered =
        mc_library_register_listener(state.context, disconnect, &first, &first.subscription) == MC_OK &&
        mc_library_register_listener(state.context, count, &second, &second.subscription) == MC_OK &&
        mc_library_register_listener(state.context, count, &second, &second.subscription) == MC_ERROR_INVALID_ARGUMENT;

    if (musik::core::ffi::publish_library_selection(*state.context, {}, {}, true) != MC_OK) {
        return false;
    }
    const auto initial = mc_context_dispatch(state.context);
    if (musik::core::ffi::publish_library_selection(*state.context, {}, {}, true) != MC_OK) {
        return false;
    }
    const auto again = mc_context_dispatch(state.context);

    if (musik::core::ffi::publish_library_selection(*state.context, {}, {}, true) != MC_OK) {
        return false;
    }
    mc_unregister_listener(&first.subscription);
    mc_unregister_listener(&second.subscription);
    /* registering before dispatch must not pick up a change queued for the old listeners. */
    const auto added = mc_library_register_listener(state.context, count, &late, &late.subscription);
    const auto removed = mc_context_dispatch(state.context);
    mc_unregister_listener(&late.subscription);
    return added == MC_OK && late.calls == 0 && registered && initial == MC_OK && again == MC_OK && removed == MC_OK &&
        first.calls == 1 && second.calls == 2;
}

static bool check_playlist_callback_replacement(State& state) {
    if (mc_context_bind_dispatcher(state.context) != MC_OK) return false;
    using namespace musik::core::ffi;
    LibraryStatus local;
    local.kind = MC_LIBRARY_LOCAL;
    if (publish_library_selection(*state.context, {}, std::move(local), true) != MC_OK) {
        return false;
    }

    struct Listener {
        mc_context* context;
        mc_subscription* subscription = nullptr;
        std::vector<int64_t> original;
        std::vector<int64_t> replacement;
    } listener {
        .context = state.context,
        .original = {},
        .replacement = {},
    };
    auto replace = [](void* data, const mc_playlist_event* notification) {
        auto& listener = *static_cast<Listener*>(data);
        listener.original.push_back(notification->payload.playlist_id);
        mc_unregister_listener(&listener.subscription);
        mc_playlist_register_listener(listener.context, nullptr, [](void* data, const mc_playlist_event* notification) {
            static_cast<Listener*>(data)->replacement.push_back(notification->payload.playlist_id);
        }, data, &listener.subscription);
    };
    if (mc_playlist_register_listener(state.context, nullptr, replace, &listener, &listener.subscription) != MC_OK) {
        return false;
    }
    publishPlaylist(*state.context, MC_PLAYLIST_CREATED, 1);
    publishPlaylist(*state.context, MC_PLAYLIST_CREATED, 2);
    const auto first = mc_context_dispatch(state.context);
    publishPlaylist(*state.context, MC_PLAYLIST_CREATED, 3);
    const auto second = mc_context_dispatch(state.context);
    mc_unregister_listener(&listener.subscription);
    return
        first == MC_OK && second == MC_OK && listener.original == std::vector<int64_t> { 1 } &&
        listener.replacement == std::vector<int64_t> { 3 };
}

static bool check_posts(State& state) {
    const auto owner = std::this_thread::get_id();
    auto read = [](void* data) -> mc_result {
        auto& state = *static_cast<State*>(data);
        ++state.completions;
        state.completion_thread = std::this_thread::get_id();
        return MC_ERROR_NOT_FOUND;
    };
    bool workerRejected = false;
    std::thread workerBeforeBind([&] {
        mc_subscription* subscription = nullptr;
        workerRejected = mc_playlist_register_listener(state.context, nullptr, [](void*, const mc_playlist_event*) {}, nullptr, &subscription) == MC_ERROR_BUSY &&
            mc_context_configure_playback_destination(state.context, MC_PLAYBACK_DESTINATION_LOCAL, nullptr) == MC_ERROR_BUSY;
    });
    workerBeforeBind.join();
    if (!workerRejected) return false;

    if (mc_context_post_sync(state.context, read, &state) != MC_ERROR_BUSY ||
        mc_context_post_async(state.context, nullptr, nullptr) != MC_ERROR_INVALID_ARGUMENT ||
        mc_context_post_sync(nullptr, read, nullptr) != MC_ERROR_INVALID_ARGUMENT ||
        mc_context_bind_dispatcher(nullptr) != MC_ERROR_INVALID_ARGUMENT ||
        mc_context_bind_dispatcher(state.context) != MC_OK)
    {
        return false;
    }
    mc_result fromWorker;
    std::thread worker([&] {
        if (mc_context_bind_dispatcher(state.context) == MC_ERROR_WRONG_THREAD) {
            fromWorker = mc_context_post_sync(state.context, read, &state);
        }
    });
    wait_for_wakeups(state, 1);
    const auto result = mc_context_dispatch(state.context);
    worker.join();
    if (result != MC_OK || fromWorker != MC_ERROR_NOT_FOUND || state.completions != 1 ||
        state.completion_thread != owner)
    {
        return false;
    }
    auto shutdown = [](void* data) { return mc_context_shutdown(static_cast<State*>(data)->context); };
    if (mc_context_post_sync(state.context, shutdown, &state) != MC_ERROR_BUSY ||
        mc_context_post_async(state.context, read, &state) != MC_OK || state.completions != 1 ||
        mc_context_dispatch(state.context) != MC_OK || state.completions != 2)
    {
        return false;
    }
    std::thread waitingAtShutdown([&] { fromWorker = mc_context_post_sync(state.context, read, &state); });
    wait_for_wakeups(state, 3);
    const auto stopped = mc_context_shutdown(state.context);
    waitingAtShutdown.join();
    return stopped == MC_OK && fromWorker == MC_ERROR_NOT_FOUND && state.completions == 3 &&
        state.completion_thread == owner && mc_context_post_async(state.context, read, &state) == MC_ERROR_BUSY;
}

/* Cancelling a queued read releases the caller's input even when an unrelated
   I/O operation is still blocked. The host can reuse its request slots. */
static bool check_cancelled_queue(State& state) {
    auto& mainDispatcher = *state.context->mainDispatcher;
    auto& io = state.context->blockingIoDispatcher;
    mc_request_id request = 0;
    auto blocked = [&](std::stop_token) { return block_work(state); };

    auto completion = recordCompletion(state);

    if (mainDispatcher.Read(io, blocked, completion, &request) != MC_OK || !wait_for_work(state)) return false;

    unsigned cancelled = 0;
    for (unsigned i = 0; i < 128; ++i) {
        auto input = std::make_shared<int>(1);
        std::weak_ptr<int> queuedInput = input;
        auto read = [input = std::move(input)](std::stop_token) { return *input == 1 ? MC_OK : MC_ERROR_INTERNAL; };

        auto countCancellation = [&](mc_result status) { if (status == MC_ERROR_CANCELLED) ++cancelled; };

        const auto submitted = mainDispatcher.Read(io, std::move(read), countCancellation, &request);
        const auto stopped = mainDispatcher.Cancel(request);
        const auto retained = queuedInput.use_count();
        const auto dispatched = mc_context_dispatch(state.context);
        if (submitted != MC_OK || stopped != MC_OK || retained || dispatched != MC_OK || cancelled != i + 1) {
            std::fprintf(stderr, "Queued read %u: submit=%d cancel=%d retained=%ld dispatch=%d completions=%u\n",
                i, submitted, stopped, retained, dispatched, cancelled);
            return false;
        }
    }

    /* A write on another worker must finish while I/O is still blocked. */
    auto write = [](std::stop_token) { return MC_OK; };

    unsigned wakeups;
    {
        std::lock_guard guard(state.mutex);
        wakeups = state.wakeups;
    }
    Dispatcher library("library");
    if (mainDispatcher.Write(library, write, completion, &request) != MC_OK ||
        !wait_for_wakeups(state, wakeups + 1) || mc_context_dispatch(state.context) != MC_OK) return false;
    {
        std::lock_guard guard(state.mutex);
        state.release_work = true;
        state.changed.notify_all();
    }
    return state.completions == 1 && state.result == MC_OK;
}

static bool check_blocking_dispatch() {
    mc_context_options options = MC_CONTEXT_OPTIONS_DEFAULT;
    options.services = MC_SERVICE_NONE;
    State state;
    musik::core::api::Context context(options);
    state.context = context.Get();
    mc_request_id request = 0;
    Dispatcher::Completion finish;
    if (!TEST_CHECK(mc_context_wait_and_dispatch(nullptr) == MC_ERROR_INVALID_ARGUMENT) ||
        !TEST_CHECK(mc_request_wait(nullptr, 1) == MC_ERROR_INVALID_ARGUMENT) ||
        !TEST_CHECK(context.Wait(0) == MC_ERROR_INVALID_ARGUMENT) ||
        !TEST_CHECK(context.Wait(1) == MC_ERROR_NOT_FOUND) ||
        !TEST_CHECK(context.PostSync([] {}) == MC_ERROR_BUSY) ||
        !TEST_CHECK(externalRead(state, request, finish) == MC_OK))
    {
        return false;
    }

    /* two tabs can both be waiting on their first operation. a foreign id
    must never cancel or deliver the other tab's callback. */
    {
        State sibling;
        musik::core::api::Context tab(options);
        sibling.context = tab.Get();
        mc_request_id other = 0;
        Dispatcher::Completion complete;
        if (!TEST_CHECK(externalRead(sibling, other, complete) == MC_OK) ||
            !TEST_CHECK(context.Cancel(other) == MC_ERROR_NOT_FOUND))
        {
            return false;
        }
        complete(MC_OK);
        if (!TEST_CHECK(tab.Wait(request) == MC_ERROR_NOT_FOUND && !sibling.completions) ||
            !TEST_CHECK(tab.Wait(other) == MC_OK && sibling.completions == 1) ||
            !TEST_CHECK(context.Wait(other) == MC_ERROR_NOT_FOUND))
        {
            return false;
        }
    }

    /* a completion can arrive before the first wait, without a wakeup hook or queued message. */
    bool nestedRejected = false;
    state.after_completion = [&] {
        nestedRejected = context.WaitAndDispatch() == MC_ERROR_BUSY && context.Wait(request) == MC_ERROR_BUSY;
    };
    finish(MC_ERROR_IO);
    if (!TEST_CHECK(context.WaitAndDispatch() == MC_OK) || !TEST_CHECK(nestedRejected) ||
        !TEST_CHECK(state.completions == 1 && state.result == MC_ERROR_IO))
    {
        return false;
    }

    mc_result wrongThread = MC_OK;
    mc_result wrongRequestThread = MC_OK;
    std::thread other([&] {
        wrongThread = context.WaitAndDispatch();
        wrongRequestThread = context.Wait(request);
    });
    other.join();
    if (!TEST_CHECK(wrongThread == MC_ERROR_WRONG_THREAD && wrongRequestThread == MC_ERROR_WRONG_THREAD)) {
        return false;
    }

    /* waiting for an already delivered request must leave unrelated work queued. */
    bool posted = false;
    if (!TEST_CHECK(context.PostAsync([&] { posted = true; }) == MC_OK) ||
        !TEST_CHECK(context.Wait(request) == MC_OK && !posted) ||
        !TEST_CHECK(context.WaitAndDispatch() == MC_OK && posted))
    {
        return false;
    }

    /* the worker cannot finish until the waiting thread services its synchronous call. */
    state.after_completion = {};
    bool ranOnOwner = false;
    const auto owner = std::this_thread::get_id();
    auto work = [&] {
        return context.PostSync([&] {
            ranOnOwner = std::this_thread::get_id() == owner;
        });
    };
    if (!TEST_CHECK(readOnWorker(state, work, request) == MC_OK) ||
        !TEST_CHECK(context.Wait(request) == MC_OK && ranOnOwner) ||
        !TEST_CHECK(state.completions == 2 && state.result == MC_OK && state.completion_thread == owner))
    {
        return false;
    }

    return TEST_CHECK(externalRead(state, request, finish) == MC_OK) &&
        TEST_CHECK(mc_request_cancel(state.context, request) == MC_OK) && TEST_CHECK(context.Wait(request) == MC_OK) &&
        TEST_CHECK(state.completions == 3 && state.result == MC_ERROR_CANCELLED) &&
        TEST_CHECK(context.Shutdown() == MC_OK) && TEST_CHECK(context.WaitAndDispatch() == MC_ERROR_BUSY) &&
        TEST_CHECK(context.Wait(request) == MC_ERROR_BUSY);
}

static bool check_cpp_posts() {
    mc_context_options options = MC_CONTEXT_OPTIONS_DEFAULT;
    options.services = MC_SERVICE_NONE;
    musik::core::api::Context context(options);
    int value = 0;
    return context.PostAsync([&value, owned = std::make_unique<int>(1)] { value = *owned; }) == MC_OK &&
        value == 0 && context.Dispatch() == MC_OK && value == 1 &&
        context.PostSync([&value] { ++value; }) == MC_OK && value == 2 &&
        context.PostSync([] { return MC_ERROR_NOT_FOUND; }) == MC_ERROR_NOT_FOUND;
}

static int check_interrupted_shutdown() {
    FatalScope scope;
    struct Notification final : musik::core::ffi::ContextNotification {
        void Notify() override {}
        void Deactivate() override { throw std::runtime_error("notification still active"); }
        void Deliver() override {}
    };

    mc_context_options options = MC_CONTEXT_OPTIONS_DEFAULT;
    options.services = MC_SERVICE_NONE;
    mc_context* context = nullptr;
    if (mc_context_create(&options, &context, nullptr) != MC_OK) {
        return 1;
    }
    auto notification = std::make_shared<Notification>();
    context->notifications.push_back(notification);

    /* the first destroy must abort before a retry can release the unfinished context. */
    const auto first = mc_context_destroy(&context);
    const auto retry = mc_context_destroy(&context);
    std::fprintf(stderr, "interrupted shutdown returned %d, retry returned %d, released=%d\n",
        first, retry, context == nullptr);
    return 1;
}

/* Run each lifecycle case independently so context/thread state cannot leak between scenarios. */
int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--interrupted-shutdown") {
        return check_interrupted_shutdown();
    }
    return check_blocking_dispatch() && check_cpp_posts() && run_check("context posts", check_posts) &&
        context_test_allocation_failures() &&
        context_test_shutdown_retry() &&
        context_test_notification_dispatch_without_allocations() &&
        run_check("completion and cancellation", check_dispatch) &&
        run_check("repeated queued cancellation and independent workers", check_cancelled_queue) &&
        run_check("dispatch rearm", check_dispatch_rearm) &&
        run_check("wait after interrupted dispatch", check_interrupted_dispatch) &&
        run_check("queue capacity and wakeup coalescing", check_queue_capacity) &&
        run_check("shutdown with a wakeup in flight", check_shutdown_wakeup) &&
        run_check("shutdown and destroy during callback", check_callback_lifecycle) &&
        run_check("cancel peer request during callback", check_callback_cancellation) &&
        run_check("cancel scoped request in dispatch batch", check_scoped_batch_cancellation) &&
        run_check("completion and cancellation terminal selection races", check_terminal_races) &&
        run_check("external reply after cancellation and destruction", check_external_reply) &&
        run_check("shutdown cancels and joins active work", check_shutdown_cancellable_worker) &&
        run_check("cancel signals active worker", check_cancel_stop_hook) &&
        run_check("shutdown signals active worker", check_shutdown_stop_hook) &&
        run_check("mutation cancellation", check_mutation_cancellation) &&
        run_check("online request rejection", check_online_rejection) &&
        run_check("playlist change before write completion", check_playlist_completion_order) &&
        run_check("independent subscriptions", check_independent_subscriptions) &&
        run_check("playlist callback replacement during delivery", check_playlist_callback_replacement) &&
        run_check("playlist order and selection changes", check_playlist_dispatch) ? 0 : 1;
}
