#pragma once

#include "Dispatcher.h"
#include <musikcore/message-queue.hpp>
#include <variant>

namespace musik { namespace core { namespace runtime {

    /* worker callbacks retain their request. a plugin drains its callbacks
    before destroying the owner they borrow. */
    struct DispatchTask {
        enum class Kind { Post, Request, Command, Notification };

        std::function<void()> callback;
        const DispatchOwner* owner = nullptr;
        std::stop_token job;
        Kind kind = Kind::Post;

        void Run() noexcept {
            try {
                this->callback();
            }
            catch (...) {
                /* a failed post must not prevent later callbacks from running. */
            }
        }
    };

    /* admission and selective drains share the scheduler's lock so a stop
    cannot pass a successful admission before its callback is visible. */
    class DispatchQueue final {
        struct MixedDelivery {
            using Item = std::variant<IMessagePtr, DispatchTask>;

            static IMessage* MessageOf(const Item& item) {
                const auto* message = std::get_if<IMessagePtr>(&item);
                return message ? message->get() : nullptr;
            }

            template<class Receive> static void Deliver(Item& item, Receive receive) {
                if (auto* message = std::get_if<IMessagePtr>(&item)) {
                    receive(*message);
                }
                else {
                    std::get<DispatchTask>(item).Run();
                }
            }
        };

        using Item = MixedDelivery::Item;

    public:
        IMessageQueue& Messages() { return this->messages; }

        void SetWakeup(std::function<void()> hook) { this->messages.SetWakeup(std::move(hook)); }
        void Wake() { this->messages.Wake(); }
        void WakeWaiters() { this->messages.WakeWaiters(); }
        bool WaitForReady(const std::atomic<bool>& stop) { return this->messages.WaitForReady(stop); }
        void Dispatch(const std::function<void()>& collectReady = {}) { this->messages.Dispatch(collectReady); }
        void Close() { this->messages.Close(); }

        mc_result PostTask(DispatchTask task) {
            if (!task.callback || (task.kind == DispatchTask::Kind::Command && !task.owner)) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            Item item(std::move(task));
            const auto& post = std::get<DispatchTask>(item);
            auto access = this->messages.Schedule().Lock();
            if (this->tasksClosed || access.Closed()) {
                return post.kind == DispatchTask::Kind::Command ? MC_ERROR_CANCELLED : MC_ERROR_BUSY;
            }
            if (post.owner && !post.owner->open) {
                return MC_ERROR_CANCELLED;
            }

            /* commands count until they start. ordinary posts regain capacity
            as soon as the host takes a batch. */
            if (post.kind == DispatchTask::Kind::Command) {
                const auto matches = [&](const Item& queued) {
                    auto* other = std::get_if<DispatchTask>(&queued);
                    return other && other->kind == DispatchTask::Kind::Command && other->owner == post.owner;
                };
                if (access.CountOutstanding(matches) >= post.owner->commandLimit) {
                    return MC_ERROR_QUEUE_FULL;
                }
            }
            else if (post.kind == DispatchTask::Kind::Post) {
                constexpr auto postLimit = 64;
                const auto ordinary = [](const Item& queued) {
                    auto* other = std::get_if<DispatchTask>(&queued);
                    return other && other->kind == DispatchTask::Kind::Post;
                };
                if (access.CountPending(ordinary) >= postLimit) {
                    return MC_ERROR_QUEUE_FULL;
                }
            }
            access.Push(std::move(item));
            return MC_OK;
        }

        void SetOpen(DispatchOwner& owner, bool open) {
            auto access = this->messages.Schedule().Lock();
            owner.open = open && !owner.stop.stop_requested();
        }

        bool TasksOpen(const DispatchOwner* owner) {
            auto access = this->messages.Schedule().Lock();
            return !this->tasksClosed && !access.Closed() && (!owner || owner->open);
        }

        void CloseTasks() {
            auto access = this->messages.Schedule().Lock();
            this->tasksClosed = true;
        }

        void DrainOwner(const DispatchOwner& owner) {
            this->Drain([&](const DispatchTask& task) {
                return task.owner == &owner;
            });
        }

        void DrainTasks() {
            this->Drain([](const DispatchTask& task) {
                return task.kind != DispatchTask::Kind::Command;
            });
        }

        void DrainStoppedOwners() {
            this->Drain([](const DispatchTask& task) {
                return task.owner && !task.owner->open;
            });
        }

        void RemoveJob(const std::stop_source& job) {
            /* each request posts at most one job. release its captures unlocked. */
            this->Take([token = job.get_token()](const DispatchTask& task) {
                return task.job == token;
            });
        }

    private:
        template<class Matches> void Drain(const Matches& matches) {
            /* a callback can drain another owner in the current batch. */
            while (auto task = this->Take(matches)) {
                task->Run();
            }
        }

        template<class Matches> std::optional<DispatchTask> Take(const Matches& matches) {
            auto item = this->messages.Schedule().TakeIf([&](const Item& queued) {
                auto* task = std::get_if<DispatchTask>(&queued);
                return task && matches(*task);
            });
            if (!item) {
                return std::nullopt;
            }
            return std::get<DispatchTask>(std::move(*item));
        }

        bool tasksClosed = false;
        detail::BasicMessageQueue<MixedDelivery> messages;
    };

} } }
