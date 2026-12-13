/* Direct tests of the production message queue. No library, plugins, audio,
   or shared runtime is started, so queue failures have a small reproducible fixture. */

#include <musikcore/message-queue.hpp>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <new>
#include <functional>
#include <future>
#include <limits>
#include <mutex>
#include <thread>
#include <vector>

/* fail one allocation on the producer thread only. */
static thread_local std::size_t failAllocation = 0;

void* operator new(std::size_t count) {
    if (failAllocation && --failAllocation == 0) {
        throw std::bad_alloc();
    }
    if (void* memory = std::malloc(count ? count : 1)) {
        return memory;
    }
    throw std::bad_alloc();
}

void operator delete(void* memory) noexcept {
    std::free(memory);
}

void operator delete(void* memory, std::size_t) noexcept {
    std::free(memory);
}

namespace {
    using namespace musik::core::runtime;

    #define CHECK(expression) do { \
        if (!(expression)) { \
            std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expression); \
            return false; \
        } \
    } while (false)

    /* Observe delivered values and optionally reenter the queue from a handler.
       The test owns this target and keeps it alive until dispatch has stopped. */
    class Target final : public IMessageTarget {
        public:
            struct Seen {
                int type;
                int64_t first;
                int64_t second;
            };

            /* Record before invoking the action so callback-side queue edits
               cannot conceal which message initiated the change. */
            void ProcessMessage(IMessage& message) override {
                this->seen.push_back({message.Type(), message.UserData1(), message.UserData2()});
                if (this->action) {
                    this->action(message);
                }
            }

            std::vector<Seen> seen;
            std::function<void(IMessage&)> action;
    };

    /* inspect the next deadline without waiting for a delayed message. */
    class Queue final : public MessageQueue {
    public:
        using MessageQueue::GetNextMessageTime;
    };

    /* Run a cleanup action when the final message owner releases its payload.
       Use to detect leaks and reproduce destructors that reenter the queue. */
    class TrackedMessage final : public Message {
        public:
            TrackedMessage(IMessageTarget* target, int type, std::function<void()> cleanup)
            : Message(target, type, 0, 0)
            , cleanup(std::move(cleanup)) {
            }

            /* Real payload cleanup can unregister objects or post work; using
               that behavior here detects a queue mutex held across deletion. */
            ~TrackedMessage() override { this->cleanup(); }

        private:
            std::function<void()> cleanup;
    };

    bool checkInterruptedRemoval() {
        /* simulate a failure during removal even on platforms where an empty
        list needs no allocation. the caller must be able to retry. */
        struct Interrupted final : Message {
            explicit Interrupted(IMessageTarget* target)
            : Message(target, 1, 0, 0) {}

            IMessageTarget* Target() override {
                if (this->fail) {
                    throw std::bad_alloc();
                }
                return Message::Target();
            }

            bool fail = false;
        };

        Target target;
        Queue queue;
        queue.Register(&target);
        auto message = std::make_shared<Interrupted>(&target);
        queue.Post(message);
        message->fail = true;
        try {
            queue.Debounce(Message::Create(&target, 1, 43));
            return false;
        }
        catch (const std::bad_alloc&) {
            message->fail = false;
        }
        queue.Dispatch();
        CHECK(target.seen.size() == 1 && target.seen.front().first == 0);
        target.seen.clear();

        queue.Post(message);
        message->fail = true;
        try {
            queue.Unregister(&target);
            return false;
        }
        catch (const std::bad_alloc&) {
            message->fail = false;
        }
        queue.Post(Message::Create(&target, 2));
        CHECK(queue.Contains(&target, 1) && queue.Contains(&target, 2));
        queue.Unregister(&target);
        queue.Dispatch();
        CHECK(target.seen.empty());
        return true;
    }

    bool checkFailedReplacement() {
        /* cover the replacement node as well as timer startup. the number
        of allocations depends on the standard library. */
        for (int delay : { 0, 60000 }) {
            for (std::size_t index = 1;; ++index) {
                Target target;
                Queue queue;
                queue.Register(&target);
                if (delay) {
                    queue.SetWakeup([] {});
                }
                queue.Post(Message::Create(&target, 1, 42));
                auto replacement = Message::Create(&target, 1, 43);
                failAllocation = index;
                try {
                    queue.Debounce(std::move(replacement), delay);
                    failAllocation = 0;
                    CHECK(index > 1 && queue.Contains(&target, 1));
                    queue.Unregister(&target);
                    break;
                }
                catch (const std::bad_alloc&) {
                    CHECK(!failAllocation);
                }
                queue.Dispatch();
                CHECK(target.seen.size() == 1 && target.seen.front().first == 42);
                queue.Unregister(&target);
            }
        }
        return true;
    }

    /* Registration gates delivery, and equally ready messages retain posting
       order. Negative delays must act immediately rather than wrap into the future. */
    bool checkRegistrationAndOrder() {
        Target target;
        unsigned dropped = 0;
        Queue queue;
        queue.Post(std::make_shared<TrackedMessage>(&target, 9, [&] { ++dropped; }));
        CHECK(dropped == 1 && !queue.Contains(&target));

        queue.Register(&target);
        queue.Register(&target);
        queue.Post(Message::Create(&target, 1, 11, 12));
        queue.Post(Message::Create(&target, 2, 21, 22), -100);
        queue.Post(Message::Create(&target, 3, 31, 32));
        CHECK(target.seen.empty() && queue.Contains(&target, 2));

        queue.Dispatch();
        CHECK(target.seen.size() == 3);
        for (size_t i = 0; i < target.seen.size(); ++i) {
            CHECK(target.seen[i].type == static_cast<int>(i + 1));
            CHECK(target.seen[i].first == static_cast<int64_t>((i + 1) * 10 + 1));
            CHECK(target.seen[i].second == static_cast<int64_t>((i + 1) * 10 + 2));
        }
        CHECK(!queue.Contains(&target) && !queue.GetNextMessageTime());
        queue.Dispatch();
        CHECK(target.seen.size() == 3);
        return true;
    }

    /* Removing one type/target must release those payloads immediately without
       deleting another target's work or changing the surviving order. */
    bool checkFilteredRemoval() {
        Target first, second;
        unsigned released = 0;
        Queue queue;
        queue.Register(&first);
        queue.Register(&second);
        const auto cleanup = [&] { ++released; };
        queue.Post(std::make_shared<TrackedMessage>(&first, 1, cleanup));
        queue.Post(std::make_shared<TrackedMessage>(&first, 2, cleanup));
        queue.Post(std::make_shared<TrackedMessage>(&first, 1, cleanup));
        queue.Post(std::make_shared<TrackedMessage>(&second, 1, cleanup));

        CHECK(queue.Remove(&first, 1) == 2 && released == 2);
        CHECK(!queue.Contains(&first, 1) && queue.Contains(&first, 2));
        CHECK(queue.Contains(&second, 1));
        CHECK(queue.Remove(&first) == 1 && released == 3);
        CHECK(queue.Remove(&first) == 0);
        queue.Dispatch();
        CHECK(first.seen.empty() && second.seen.size() == 1 && released == 4);
        return true;
    }

    /* A callback can unregister a target whose message is already selected for
       this batch. Rechecking prevents stale delivery and must still free its payload. */
    bool checkUnregisterDuringDispatch() {
        Target first, second;
        unsigned released = 0;
        Queue queue;
        queue.Register(&first);
        queue.Register(&second);
        first.action = [&](IMessage&) { queue.Unregister(&second); };
        queue.Post(Message::Create(&first, 1));
        queue.Post(std::make_shared<TrackedMessage>(&second, 2, [&] { ++released; }));
        queue.Dispatch();
        CHECK(first.seen.size() == 1 && second.seen.empty() && released == 1);
        queue.Post(std::make_shared<TrackedMessage>(&second, 3, [&] { ++released; }));
        CHECK(released == 2 && !queue.Contains(&second));

        queue.Register(&second);
        first.action = [&](IMessage&) {
            queue.Unregister(&second);
            queue.Register(&second);
            queue.Post(Message::Create(&second, 6));
        };
        queue.Post(Message::Create(&first, 4));
        queue.Post(std::make_shared<TrackedMessage>(&second, 5, [&] {
            ++released;
        }));
        queue.Dispatch();
        CHECK(second.seen.empty() && released == 3);
        queue.Dispatch();
        CHECK(second.seen.size() == 1 && second.seen.front().type == 6);
        return true;
    }

    /* Payload destruction used to run under queueMutex. Calling queue methods
       from that destructor catches the actual deadlock, not just a leaked count. */
    bool checkReentrantRemoval() {
        Target first, second;
        bool cleaned = false;
        Queue queue;
        queue.Register(&first);
        queue.Register(&second);
        queue.Post(std::make_shared<TrackedMessage>(&first, 1, [&] {
            queue.Unregister(&first);
            queue.Post(Message::Create(&second, 2));
            cleaned = !queue.Contains(&first) && queue.Contains(&second, 2);
        }));

        CHECK(queue.Remove(&first) == 1 && cleaned);
        queue.Dispatch();
        CHECK(first.seen.empty() && second.seen.size() == 1);
        return true;
    }

    /* Callback-side posting/removal needs the mutex. New posts must wait for
       the next batch rather than recursively extending the batch being delivered. */
    bool checkReentrantHandler() {
        Target target;
        bool edited = false;
        Queue queue;
        queue.Register(&target);
        target.action = [&](IMessage& message) {
            if (message.Type() == 1) {
                queue.Post(Message::Create(&target, 2));
                edited = queue.Remove(&target, 2) == 1;
                queue.Post(Message::Create(&target, 3));
            }
        };
        queue.Post(Message::Create(&target, 1));
        queue.Dispatch();
        CHECK(edited && target.seen.size() == 1 && queue.Contains(&target, 3));
        queue.Dispatch();
        CHECK(target.seen.size() == 2 && target.seen.back().type == 3);
        return true;
    }

    /* Teardown must empty internal lists before releasing payloads, while the
       queue members remain usable for cleanup. Reentrant posts must be rejected. */
    bool checkDestructorCleanup() {
        Target target;
        unsigned released = 0;
        bool sawEmpty = false;
        {
            MessageQueue queue;
            queue.Register(&target);
            queue.Post(std::make_shared<TrackedMessage>(&target, 1, [&] {
                ++released;
                sawEmpty = !queue.Contains(&target);
                queue.Register(&target);
                queue.Post(std::make_shared<TrackedMessage>(&target, 2, [&] { ++released; }));
                queue.Broadcast(std::make_shared<TrackedMessage>(nullptr, 3, [&] { ++released; }));
                queue.Unregister(&target);
            }), 60000);
            queue.Post(std::make_shared<TrackedMessage>(&target, 4, [&] { ++released; }));
        }
        CHECK(released == 4 && sawEmpty && target.seen.empty());
        return true;
    }

    /* Pending delays are checked through queue state, not timing thresholds.
       Debounce must replace only matching target/type entries and update the head. */
    bool checkDelayAndDebounce() {
        using namespace std::chrono;
        Target target;
        Queue queue;
        queue.Register(&target);
        constexpr milliseconds delay = seconds(60);
        const auto before = steady_clock::now() + delay;
        queue.Post(Message::Create(&target, 1), delay.count());
        const auto after = steady_clock::now() + delay;
        const auto future = queue.GetNextMessageTime();
        CHECK(future && *future >= before && *future <= after);
        queue.Dispatch();
        CHECK(target.seen.empty() && queue.Contains(&target, 1));
        queue.Post(Message::Create(&target, 2));
        const auto immediate = queue.GetNextMessageTime();
        CHECK(immediate && *immediate < *future);
        queue.Dispatch();
        CHECK(target.seen.size() == 1 && target.seen[0].type == 2);
        CHECK(queue.GetNextMessageTime() == future);

        queue.Post(Message::Create(&target, 1), 60000);
        queue.Debounce(Message::Create(&target, 1, 99), 0);
        queue.Dispatch();
        CHECK(target.seen.size() == 2 && target.seen.back().first == 99);

        /* releasing the replaced payload can submit a newer value for the same key. */
        queue.Post(std::make_shared<TrackedMessage>(&target, 1, [&] {
            queue.Debounce(Message::Create(&target, 1, 101));
        }));
        queue.Debounce(Message::Create(&target, 1, 100));
        queue.Dispatch();
        CHECK(target.seen.size() == 3 && target.seen.back().first == 101);
        CHECK(!queue.Contains(&target) && !queue.GetNextMessageTime());
        return true;
    }

    /* Broadcasts use weak subscribers. Self-unsubscribe and direct posting from
       a receiver prove delivery is unlocked; expired receivers must be harmless. */
    bool checkBroadcasts() {
        const auto first = std::make_shared<Target>();
        const auto second = std::make_shared<Target>();
        auto expired = std::make_shared<Target>();
        Target direct;
        Queue queue;
        queue.Register(&direct);
        queue.RegisterForBroadcasts(first);
        queue.RegisterForBroadcasts(second);
        queue.RegisterForBroadcasts(expired);
        expired.reset();
        first->action = [&](IMessage&) {
            queue.UnregisterForBroadcasts(first.get());
            queue.Post(Message::Create(&direct, 3));
        };
        queue.Broadcast(Message::Create(nullptr, 1));
        queue.Broadcast(Message::Create(nullptr, 2));
        queue.Dispatch();
        CHECK(first->seen.size() == 1 && second->seen.size() == 2 && direct.seen.empty());
        queue.Dispatch();
        CHECK(direct.seen.size() == 1);
        queue.UnregisterForBroadcasts(second.get());
        queue.Broadcast(Message::Create(nullptr, 4));
        queue.Dispatch();
        CHECK(first->seen.size() == 1 && second->seen.size() == 2);
        return true;
    }

    /* Removing a queued entry releases its ownership, not another caller's
       shared reference. Destroying the payload too early would invalidate that caller. */
    bool checkSharedPayloadLifetime() {
        Target target;
        unsigned released = 0;
        Queue queue;
        queue.Register(&target);
        auto retained = std::make_shared<TrackedMessage>(&target, 1, [&] { ++released; });
        queue.Post(retained);
        CHECK(queue.Remove(&target) == 1 && released == 0);
        retained.reset();
        CHECK(released == 1);
        return true;
    }

    /* Let a producer post before or during the host wait. Either schedule must
       deliver once; the timeout bounds a lost notification without using sleeps. */
    bool checkWaitAndWakeup() {
        Target target;
        Queue queue;
        queue.Register(&target);
        std::mutex mutex;
        std::condition_variable ready;
        bool start = false;
        std::thread producer([&] {
            std::unique_lock<std::mutex> lock(mutex);
            ready.wait(lock, [&] { return start; });
            lock.unlock();
            queue.Post(Message::Create(&target, 1));
        });
        {
            std::lock_guard<std::mutex> lock(mutex);
            start = true;
            ready.notify_one();
        }
        queue.WaitAndDispatch(5000);
        producer.join();
        CHECK(target.seen.size() == 1 && !queue.Contains(&target));
        queue.WaitAndDispatch(0);
        CHECK(target.seen.size() == 1);
        return true;
    }

    bool checkWaitForReady() {
        using namespace std::chrono_literals;
        Target target;
        Queue queue;
        queue.Register(&target);
        queue.Post(Message::Create(&target, 1), 60000);
        std::atomic<bool> stop { false };

        std::promise<bool> ready;
        auto outcome = ready.get_future();
        std::thread waiter([&] {
            ready.set_value(queue.WaitForReady(stop));
        });
        queue.Post(Message::Create(&target, 2));
        if (outcome.wait_for(2s) != std::future_status::ready) {
            stop.store(true);
            queue.WakeWaiters();
        }
        waiter.join();
        CHECK(outcome.get() && target.seen.empty());

        queue.Dispatch();
        CHECK(target.seen.size() == 1 && target.seen.front().type == 2 && queue.Contains(&target, 1));

        bool interrupted = false;
        std::thread stoppingWaiter([&] {
            interrupted = !queue.WaitForReady(stop);
        });
        stop.store(true);
        queue.WakeWaiters();
        stoppingWaiter.join();
        CHECK(interrupted && queue.Contains(&target, 1));
        return true;
    }

    bool checkDeadlineOverflow() {
        Target target;
        Queue queue;
        queue.Register(&target);
        queue.Post(Message::Create(&target, 1), (std::numeric_limits<int64_t>::max)());
        queue.Dispatch();
        CHECK(target.seen.empty());
        CHECK(queue.GetNextMessageTime() == (std::chrono::steady_clock::time_point::max)());
        return true;
    }

    bool checkFailedHook() {
        /* fail each producer allocation until installation succeeds. the hook
        must never outlive a failed attempt to install it. */
        for (std::size_t index = 1;; ++index) {
            std::atomic<bool> invoked { false };
            Queue queue;
            queue.Broadcast(Message::Create(nullptr, 1), 60000);
            failAllocation = index;
            try {
                queue.SetWakeup([&] { invoked = true; });
                failAllocation = 0;
                queue.Wake();
                CHECK(invoked);
                return true;
            }
            catch (const std::bad_alloc&) {
                failAllocation = 0;
                queue.Wake();
                CHECK(!invoked);
            }
        }
    }

    bool checkWakeupCleanup() {
        Target target;
        unsigned released = 0;
        Queue queue;
        queue.Register(&target);
        auto install = [&] {
            auto capture = std::make_shared<TrackedMessage>(&target, 1, [&] {
                queue.Remove(&target);
                ++released;
            });
            queue.SetWakeup([capture] {});
        };
        install();
        queue.Post(Message::Create(&target, 1));
        install();
        CHECK(released == 1 && !queue.Contains(&target));
        queue.Close();
        CHECK(released == 2);
        return true;
    }

    bool checkHostWakeup() {
        using namespace std::chrono_literals;
        Target target;
        Queue queue;
        std::mutex mutex;
        std::condition_variable changed;
        unsigned wakes = 0;
        std::thread::id wakingThread;
        queue.Register(&target);
        queue.SetWakeup([&] {
            std::lock_guard lock(mutex);
            wakingThread = std::this_thread::get_id();
            ++wakes;
            changed.notify_all();
        });
        queue.Post(Message::Create(&target, 1), 60000);
        queue.Post(Message::Create(&target, 2));
        queue.Post(Message::Create(&target, 3));
        {
            std::lock_guard lock(mutex);
            CHECK(wakes == 1 && wakingThread == std::this_thread::get_id());
        }
        queue.Dispatch();
        CHECK(target.seen.size() == 2 && target.seen[0].type == 2 && target.seen[1].type == 3);

        /* Removing the earliest timer must leave the next deadline armed.
           The host sleeps until the hook runs, without periodic dispatch. */
        queue.Post(Message::Create(&target, 4), 200);
        queue.Post(Message::Create(&target, 5), 100);
        CHECK(queue.Remove(&target, 5) == 1);
        {
            std::unique_lock lock(mutex);
            CHECK(changed.wait_for(lock, 5s, [&] { return wakes == 2; }));
            CHECK(wakingThread != std::this_thread::get_id());
        }
        queue.Dispatch();
        CHECK(target.seen.size() == 3 && target.seen.back().type == 4);

        /* If another request finishes while the host collects completions, it
           must be able to wake the next dispatch. Its message is already due. */
        queue.Wake();
        queue.Dispatch([&] {
            queue.Wake();
            queue.Post(Message::Create(&target, 6));
        });
        {
            std::lock_guard lock(mutex);
            CHECK(wakes == 4);
        }
        CHECK(target.seen.size() == 4 && target.seen.back().type == 6);
        queue.SetWakeup({});
        return true;
    }

    /* Concurrent producers may change the head while the host drains batches.
       Track every ID to catch dropped or duplicate delivery, not just total count. */
    bool checkConcurrentPosting() {
        constexpr size_t producerCount = 4;
        constexpr size_t messagesPerProducer = 200;
        constexpr size_t total = producerCount * messagesPerProducer;
        Target target;
        Queue queue;
        queue.Register(&target);
        std::vector<std::thread> producers;
        for (size_t producer = 0; producer < producerCount; ++producer) {
            producers.emplace_back([&, producer] {
                for (size_t i = 0; i < messagesPerProducer; ++i) {
                    queue.Post(Message::Create(&target, 1, producer * messagesPerProducer + i));
                }
            });
        }

        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (target.seen.size() < total) {
            const auto remaining = deadline - std::chrono::steady_clock::now();
            if (remaining <= std::chrono::steady_clock::duration::zero()) {
                break;
            }
            queue.WaitAndDispatch(std::chrono::ceil<std::chrono::milliseconds>(remaining).count());
        }
        for (auto& producer : producers) {
            producer.join();
        }

        CHECK(target.seen.size() == total);
        std::vector<unsigned> occurrences(total);
        for (const auto& message : target.seen) {
            CHECK(message.first >= 0 && static_cast<size_t>(message.first) < total);
            ++occurrences[static_cast<size_t>(message.first)];
        }
        CHECK(std::all_of(occurrences.begin(), occurrences.end(), [](unsigned count) { return count == 1; }));
        queue.Dispatch();
        CHECK(target.seen.size() == total && !queue.GetNextMessageTime());
        return true;
    }
}

/* CTest supplies one case name so failures and deadlocks are isolated and each
   behavior can be rerun directly without starting the production app. */
int main(int argc, char** argv) {
    const std::pair<const char*, bool (*)()> cases[] = {
        {"interrupted_removal", checkInterruptedRemoval},
        {"failed_replacement", checkFailedReplacement},
        {"registration_order", checkRegistrationAndOrder},
        {"filtered_removal", checkFilteredRemoval},
        {"unregister_during_dispatch", checkUnregisterDuringDispatch},
        {"reentrant_removal", checkReentrantRemoval},
        {"reentrant_handler", checkReentrantHandler},
        {"destructor_cleanup", checkDestructorCleanup},
        {"delay_debounce", checkDelayAndDebounce},
        {"broadcasts", checkBroadcasts},
        {"shared_payload_lifetime", checkSharedPayloadLifetime},
        {"wait_wakeup", checkWaitAndWakeup},
        {"wait_ready", checkWaitForReady},
        {"host_wakeup", checkHostWakeup},
        {"deadline_overflow", checkDeadlineOverflow},
        {"failed_hook", checkFailedHook},
        {"wakeup_cleanup", checkWakeupCleanup},
        {"concurrent_posting", checkConcurrentPosting},
    };
    if (argc == 2) {
        for (const auto& entry : cases) {
            if (std::strcmp(argv[1], entry.first) == 0) {
                return entry.second() ? 0 : 1;
            }
        }
    }
    std::fputs("Expected a MessageQueue test case name\n", stderr);
    return 1;
}
