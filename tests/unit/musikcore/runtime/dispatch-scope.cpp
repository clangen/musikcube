#include "../../../support/check.h"
#include "../../../support/FatalScope.h"
#include <future>
#include <thread>
#include <musikcore/runtime/Dispatcher.h>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace {
    using namespace musik::core::runtime;

    /* only the dispatcher can pump the engine, including through a retained handle. */
    template<class T> concept CanDispatch = requires(T& dispatcher) { dispatcher.Queue()->Dispatch(); };
    template<class T> concept CanWait = requires(T& dispatcher) { dispatcher.Queue()->WaitAndDispatch(); };
    static_assert(!CanDispatch<Dispatcher>);
    static_assert(!CanWait<Dispatcher>);

    bool stoppedRequests() {
        auto dispatcher = std::make_shared<Dispatcher>("stopped requests");
        if (!TEST_CHECK(dispatcher->Bind() == MC_OK)) {
            return false;
        }
        std::stop_source owner;
        std::stop_source empty(std::nostopstate);
        mc_request_id request = 0;
        unsigned cancelled = 0;
        auto start = [](Dispatcher::Completion, std::stop_token) {
            return MC_OK;
        };
        auto complete = [&](mc_result result) {
            if (result == MC_ERROR_CANCELLED) {
                ++cancelled;
            }
        };
        if (!TEST_CHECK(dispatcher->Read(start, complete, &request, owner.get_token()) == MC_OK)) {
            return false;
        }
        dispatcher->CancelOwned(empty);
        if (!TEST_CHECK(cancelled == 0)) {
            return false;
        }
        owner.request_stop();
        dispatcher->CancelOwned(owner);
        dispatcher->CancelOwned(owner);
        return TEST_CHECK(cancelled == 1);
    }

    bool cancelDuringStart() {
        auto dispatcher = std::make_shared<Dispatcher>("cancel during start");
        if (!TEST_CHECK(dispatcher->Bind() == MC_OK)) {
            return false;
        }

        std::stop_source owner;
        std::promise<void> entered;
        std::promise<void> release;
        Dispatcher::Completion late;
        bool observedStop = false;
        auto start = [&](Dispatcher::Completion finish, std::stop_token stop) {
            late = std::move(finish);
            entered.set_value();
            release.get_future().wait();
            observedStop = stop.stop_requested();
            late(MC_OK);
            return MC_OK;
        };

        unsigned calls = 0;
        mc_result result = MC_OK;
        auto complete = [&](mc_result status) {
            ++calls;
            result = status;
        };
        mc_request_id id = 0;
        auto submitted = std::async(std::launch::async, [&] {
            return dispatcher->Read(start, complete, &id, owner.get_token());
        });

        /* settle the accepted read while the producer is still inside its
        start callback. neither a racing reply nor a later one can redeliver. */
        entered.get_future().wait();
        dispatcher->CancelOwned(owner);
        const bool settled = calls == 1 && result == MC_ERROR_CANCELLED;
        release.set_value();
        const auto status = submitted.get();
        if (!TEST_CHECK(status == MC_OK && id != 0 && observedStop && settled) ||
            !TEST_CHECK(dispatcher->Dispatch() == MC_OK && dispatcher->Shutdown() == MC_OK))
        {
            return false;
        }
        dispatcher.reset();
        late(MC_OK);
        return TEST_CHECK(calls == 1);
    }

    bool retainedMessages() {
        std::shared_ptr<IMessageQueue> messages;
        {
            Dispatcher dispatcher("retained messages");
            messages = dispatcher.Queue();
            if (!TEST_CHECK(dispatcher.Shutdown() == MC_OK)) {
                return false;
            }
        }

        /* a retained handle can outlive the dispatcher, but shutdown is permanent. */
        auto message = Message::Create(nullptr, 1);
        messages->Broadcast(message);
        return TEST_CHECK(!messages->Contains(nullptr, 1)) && TEST_CHECK(message.use_count() == 1);
    }

    bool mixedDelivery() {
        struct Target final : IMessageTarget {
            void ProcessMessage(IMessage& message) override {
                this->seen.push_back(message.Type());
            }

            std::vector<int> seen;
        } target;

        Dispatcher dispatcher("shared schedule");
        if (!TEST_CHECK(dispatcher.Bind() == MC_OK)) {
            return false;
        }
        const auto messages = dispatcher.Queue();
        messages->Register(&target);
        DispatchOwner plugin(dispatcher, 1);
        plugin.Open();

        messages->Post(Message::Create(&target, 1));
        plugin.PostCommand([&] {
            target.seen.push_back(2);
            messages->Remove(&target, 3);
            messages->Post(Message::Create(&target, 6));
        });
        messages->Post(Message::Create(&target, 3));
        dispatcher.Post([&] {
            target.seen.push_back(4);
        });
        messages->Post(Message::Create(&target, 5));

        /* the command can remove a selected message. its new post waits for the next turn. */
        const bool passed = TEST_CHECK(dispatcher.Dispatch() == MC_OK) &&
            TEST_CHECK(target.seen == std::vector<int>({ 1, 2, 4, 5 })) &&
            TEST_CHECK(dispatcher.Dispatch() == MC_OK) &&
            TEST_CHECK(target.seen == std::vector<int>({ 1, 2, 4, 5, 6 }));
        messages->Unregister(&target);
        return passed;
    }

    bool scopedPosts() {
        Dispatcher dispatcher("scoped posts");
        std::vector<int> seen;
        DispatchOwner first(dispatcher, 0);
        DispatchOwner second(dispatcher, 0);
        auto forbidden = [&] {
            seen.push_back(-1);
            return MC_OK;
        };
        if (!TEST_CHECK(dispatcher.Bind() == MC_OK) || !TEST_CHECK(first.Post(forbidden) == MC_ERROR_CANCELLED) ||
            !TEST_CHECK(first.Call(forbidden) == MC_ERROR_CANCELLED))
        {
            return false;
        }
        first.Open();
        second.Open();
        dispatcher.Post([&] {
            second.Close();
            seen.push_back(1);
        });
        first.Post([&] {
            seen.push_back(2);
        });
        second.Post([&] {
            seen.push_back(3);
        });
        if (!TEST_CHECK(dispatcher.Dispatch() == MC_OK) || !TEST_CHECK(seen == std::vector<int>({ 3, 1, 2 })) ||
            !TEST_CHECK(second.Post(forbidden) == MC_ERROR_CANCELLED) ||
            !TEST_CHECK(second.Call(forbidden) == MC_ERROR_CANCELLED))
        {
            return false;
        }

        /* both dispatch and a scoped drain must continue past a failed post. */
        auto throwing = [] {
            throw std::runtime_error("test task failed");
        };
        dispatcher.Post(throwing);
        dispatcher.Post([&] {
            seen.push_back(4);
        });
        first.Post(throwing);
        first.Post([&] {
            seen.push_back(5);
        });
        first.Close();
        return TEST_CHECK(dispatcher.Dispatch() == MC_OK) && TEST_CHECK(seen == std::vector<int>({ 3, 1, 2, 5, 4 }));
    }

    bool stoppedCommands() {
        Dispatcher dispatcher("stopped commands");
        if (!TEST_CHECK(dispatcher.Bind() == MC_OK)) {
            return false;
        }
        std::vector<int> seen;
        DispatchOwner first(dispatcher, 1);
        DispatchOwner second(dispatcher, 1);
        first.Open();
        second.Open();
        mc_result full = MC_OK;
        /* selected commands still count toward capacity. the stopped owner's
        command must observe cancellation before the join runs. */
        dispatcher.Post([&] {
            full = first.PostCommand([&] {
                seen.push_back(-1);
            });
            first.RequestStop();
            dispatcher.Join([&] {
                seen.push_back(2);
                return MC_OK;
            });
        });
        second.PostCommand([&] {
            seen.push_back(3);
        });
        first.PostCommand([&] {
            seen.push_back(first.StopToken().stop_requested() ? 1 : -1);
        });
        return TEST_CHECK(dispatcher.Dispatch() == MC_OK) && TEST_CHECK(full == MC_ERROR_QUEUE_FULL) &&
            TEST_CHECK(seen == std::vector<int>({ 1, 2, 3 })) && TEST_CHECK(first.PostCommand([] {
            }) == MC_ERROR_CANCELLED);
    }
}

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]).starts_with("--wrong-thread")) {
        FatalScope guard;
        const std::string_view mode(argv[1]);
        Dispatcher dispatcher("wrong thread");
        if (dispatcher.Bind() != MC_OK) {
            return 1;
        }
        auto forbidden = [] {
            std::fputs("wrong-thread callback ran\n", stderr);
            return MC_OK;
        };
        /* a stop callback detects cancellation before the first request is drained. */
        std::stop_source requests;
        std::stop_callback stopped(requests.get_token(), forbidden);
        DispatchOwner owner(dispatcher, 0);
        owner.Open();
        if (mode != "--wrong-thread-cancel") {
            owner.Post(forbidden);
        }
        if (mode == "--wrong-thread-join") {
            owner.RequestStop();
        }
        std::thread worker([&] {
            if (mode == "--wrong-thread-join") {
                dispatcher.Join(forbidden);
            }
            else if (mode == "--wrong-thread-cancel") {
                dispatcher.CancelOwned(requests);
            }
            else {
                owner.Close();
            }
        });
        worker.join();
        return 1;
    }
    if (argc == 2 && std::string_view(argv[1]) == "stopped_requests") {
        return stoppedRequests() ? 0 : 1;
    }
    if (argc == 2 && std::string_view(argv[1]) == "cancel_during_start") {
        return cancelDuringStart() ? 0 : 1;
    }
    if (argc == 2 && std::string_view(argv[1]) == "retained_messages") {
        return retainedMessages() ? 0 : 1;
    }
    if (argc == 2 && std::string_view(argv[1]) == "mixed_delivery") {
        return mixedDelivery() ? 0 : 1;
    }
    if (argc == 2 && std::string_view(argv[1]) == "scoped_posts") {
        return scopedPosts() ? 0 : 1;
    }
    if (argc == 2 && std::string_view(argv[1]) == "stopped_commands") {
        return stoppedCommands() ? 0 : 1;
    }
    return 1;
}
