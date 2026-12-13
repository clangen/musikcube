//////////////////////////////////////////////////////////////////////////////
//
// Copyright (c) 2004-2023 musikcube team
//
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are met:
//
//    * Redistributions of source code must retain the above copyright notice,
//      this list of conditions and the following disclaimer.
//
//    * Redistributions in binary form must reproduce the above copyright
//      notice, this list of conditions and the following disclaimer in the
//      documentation and/or other materials provided with the distribution.
//
//    * Neither the name of the author nor the names of other contributors may
//      be used to endorse or promote products derived from this software
//      without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
// AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
// IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
// ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE
// LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
// CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
// SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
// INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
// CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
// ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
// POSSIBILITY OF SUCH DAMAGE.
//
//////////////////////////////////////////////////////////////////////////////

#pragma once

#include <musikcore/abi.h>
#include <musikcore/message.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <list>
#include <mutex>
#include <optional>
#include <set>
#include <stdexcept>
#include <thread>

namespace musik { namespace core { namespace runtime {

    /* Producers may post on any thread. Only the owning thread dispatches, drains
       tasks, and unregisters targets it is about to destroy. */
    class MessageQueue : public IMessageQueue {
    public:
        MessageQueue() = default;
        ~MessageQueue() override { Close(); }

        void Post(IMessagePtr message, int64_t delayMs = 0) override {
            this->Enqueue(std::move(message), delayMs, Delivery::Targeted);
        }

        void Broadcast(IMessagePtr message, int64_t delayMs = 0) override {
            if (message->Target()) {
                throw std::invalid_argument("broadcasts cannot have a target");
            }
            this->Enqueue(std::move(message), delayMs, Delivery::Broadcast);
        }

        int Remove(IMessageTarget* target, int type = -1) override {
            Entries removed;
            std::lock_guard lock(mutex);
            DetachMessages(batch, removed, target, type);
            DetachMessages(pending, removed, target, type);
            changed.notify_all();
            return static_cast<int>(removed.size());
        }

        bool Contains(IMessageTarget* target, int type = -1) override {
            std::lock_guard lock(mutex);
            return std::any_of(pending.begin(), pending.end(), [&](const Entry& entry) {
                return entry.Matches(target, type);
            });
        }

        void Debounce(IMessagePtr message, int64_t delayMs = 0) override {
            this->Enqueue(std::move(message), delayMs, Delivery::Debounced);
        }

        void Register(IMessageTarget* target) override {
            std::lock_guard lock(mutex);
            if (!closed) {
                targets.insert(target);
            }
        }

        void Unregister(IMessageTarget* target) override {
            Entries removed;
            std::lock_guard lock(mutex);
            targets.erase(target);
            /* A callback can unregister another target already selected for this turn. */
            DetachMessages(batch, removed, target, -1);
            DetachMessages(pending, removed, target, -1);
            changed.notify_all();
        }

        void RegisterForBroadcasts(IMessageTargetPtr target) override {
            std::lock_guard lock(mutex);
            if (!closed) {
                receivers.insert(target);
            }
        }

        void UnregisterForBroadcasts(IMessageTarget* target) override {
            std::lock_guard lock(mutex);
            for (auto it = receivers.begin(); it != receivers.end(); ++it) {
                if (it->lock().get() == target) {
                    receivers.erase(it);
                    break;
                }
            }
        }

        /* Signal the event loop once until the next dispatch. Replacing or
           clearing the hook waits for any invocation already in progress. */
        void SetWakeup(std::function<void()> hook) {
            std::unique_lock lock(mutex);
            wakeup = {};
            changed.wait(lock, [&] {
                return !waking;
            });
            if (closed) {
                return;
            }
            if (hook) {
                wakeup = std::make_shared<std::function<void()>>(std::move(hook));
            }
            wakePending = false;
            if (wakeup && !pending.empty()) {
                const auto now = Clock::now();
                if (pending.back().time > now) {
                    StartTimer();
                }
                if (pending.front().time <= now) {
                    Wake(lock);
                }
            }
            changed.notify_all();
        }

        /* Signal the event loop without adding an entry to the queue. */
        void Wake() {
            std::unique_lock lock(mutex);
            /* requests and service events have no queue entry. remember their signal
            until dispatch even when the host has no external wakeup hook. */
            if (!wakeup && !closed) {
                wakePending = true;
                changed.notify_all();
                return;
            }
            Wake(lock);
        }

        /* An optional owner ID lets DrainOwner or RemoveTasks find this task.
           PostTask accepts IDs without prior registration. */
        mc_result PostTask(std::function<void()> task, const void* ownerId = nullptr) {
            return EnqueueTask(std::move(task), ownerId, false);
        }

        mc_result PostScopedTask(std::function<void()> task, const void* ownerId) {
            return EnqueueTask(std::move(task), ownerId, true);
        }

        /* accept commands while their dispatcher is registered. */
        mc_result PostCommand(const void* ownerId, std::function<void()> command, size_t limit) {
            Entry entry;
            entry.task = std::move(command);
            entry.ownerId = ownerId;
            entry.kind = Entry::Command;
            std::unique_lock lock(mutex);
            if (closed || tasksClosed || !taskOwners.count(ownerId)) {
                return MC_ERROR_CANCELLED;
            }
            const auto belongsToOwner = [ownerId](const Entry& queued) {
                return queued.kind == Entry::Command && queued.ownerId == ownerId;
            };
            const auto count = std::count_if(pending.begin(), pending.end(), belongsToOwner) +
                std::count_if(batch.begin(), batch.end(), belongsToOwner);
            if (static_cast<size_t>(count) >= limit) {
                return MC_ERROR_QUEUE_FULL;
            }
            Insert(lock, std::move(entry));
            return MC_OK;
        }

        /* Register an owner ID so PostScopedTask and PostCommand can accept work
           for it. Registering the same ID again has no additional effect. */
        void RegisterOwner(const void* ownerId) {
            std::lock_guard lock(mutex);
            if (ownerId) taskOwners.insert(ownerId);
        }

        /* Reject new scoped tasks and commands for this ID. Already queued work
           stays queued. */
        void UnregisterOwner(const void* ownerId) {
            std::lock_guard lock(mutex);
            taskOwners.erase(ownerId);
        }

        /* Stop accepting tasks and commands for all owners. */
        void CloseTasks() {
            std::lock_guard lock(mutex);
            tasksClosed = true;
        }

        bool TasksOpen(const void* ownerId) {
            std::lock_guard lock(mutex);
            return !tasksClosed && !closed && (!ownerId || taskOwners.count(ownerId));
        }

        /* Run this owner's queued tasks and commands. */
        void DrainOwner(const void* ownerId) {
            if (ownerId) {
                DrainMatchingTasks([ownerId](const Entry& entry) {
                    return entry.ownerId == ownerId;
                });
            }
        }

        /* Run queued tasks for all owners. Commands remain queued. */
        void DrainTasks() {
            DrainMatchingTasks([](const Entry& entry) { return entry.kind != Entry::Command; });
        }

        /* before joining workers, finish work for owners that have stopped posting.
           commands see the stop request and report cancellation to their callers. */
        void DrainStoppedOwners() {
            DrainMatchingTasks([this](const Entry& entry) {
                return entry.kind != Entry::Task && !taskOwners.count(entry.ownerId);
            });
        }

        void RemoveTasks(const void* ownerId) {
            const auto matches = [ownerId](const Entry& entry) {
                return ownerId ? entry.ownerId == ownerId : entry.kind != Entry::Command;
            };
            while (TakeTask(matches)) {
                /* Release the task outside the queue lock. */
            }
        }

        void WaitAndDispatch(int64_t timeoutMillis = -1) override {
            {
                std::unique_lock lock(mutex);
                const auto forever = (Clock::time_point::max)();
                const auto timeout = timeoutMillis < 0 ? forever
                                                       : Clock::now() + std::chrono::milliseconds(timeoutMillis);
                while (!closed) {
                    const auto deadline = pending.empty() ? timeout : (std::min)(timeout, pending.front().time);
                    if (deadline <= Clock::now()) {
                        break;
                    }
                    if (deadline == forever) {
                        changed.wait(lock);
                    }
                    else {
                        changed.wait_until(lock, deadline);
                    }
                }
            }
            Dispatch();
        }

        bool WaitForReady(const std::atomic<bool>& stop) {
            std::unique_lock lock(mutex);
            while (!closed && !stop.load()) {
                if (wakePending) {
                    return true;
                }
                if (pending.empty()) {
                    changed.wait(lock);
                }
                else if (pending.front().time <= Clock::now()) {
                    return true;
                }
                else {
                    const auto deadline = pending.front().time;
                    changed.wait_until(lock, deadline);
                }
            }
            return false;
        }

        void WakeWaiters() {
            std::lock_guard lock(mutex);
            changed.notify_all();
        }

        void Dispatch() override { Dispatch({}); }

        void Dispatch(const std::function<void()>& collectReady) {
            {
                std::unique_lock lock(mutex);
                wakePending = false;
                if (collectReady) {
                    /* Rearm the wake hook before collecting ready work. Take due
                       entries afterward so this turn includes entries posted during collection. */
                    lock.unlock();
                    collectReady();
                    lock.lock();
                }
                const auto now = Clock::now();
                auto end = pending.begin();
                while (end != pending.end() && end->time <= now) ++end;
                batch.splice(batch.end(), pending, pending.begin(), end);
                changed.notify_all();
            }
            while (true) {
                Entry entry;
                {
                    std::lock_guard lock(mutex);
                    if (batch.empty()) {
                        return;
                    }
                    entry = std::move(batch.front());
                    batch.pop_front();
                }
                if (entry.task) {
                    RunTask(entry.task);
                }
                else {
                    DispatchMessage(*entry.message);
                }
            }
        }

        void Close() {
            {
                std::unique_lock lock(mutex);
                if (closed) return;
                closed = true;
                discarded.splice(discarded.end(), batch);
                discarded.splice(discarded.end(), pending);
                targets.clear();
                receivers.clear();
                changed.notify_all();
                changed.wait(lock, [&] {
                    return !waking;
                });
            }
            if (timer.joinable()) {
                timer.join();
            }
            /* Destroy payloads unlocked. Their destructors can reenter the queue. */
            discarded.clear();
        }

    protected:
        int64_t GetNextMessageTime() noexcept {
            std::lock_guard lock(mutex);
            if (pending.empty()) {
                return -1;
            }
            return std::chrono::duration_cast<std::chrono::milliseconds>(pending.front().time.time_since_epoch()).count();
        }

    private:
        using Clock = std::chrono::system_clock;
        enum class Delivery { Targeted, Broadcast, Debounced };

        struct Entry {
            Clock::time_point time;
            IMessagePtr message;
            std::function<void()> task;
            const void* ownerId = nullptr;
            enum { Task, ScopedTask, Command } kind = Task;

            bool Matches(IMessageTarget* target, int type) const {
                return message && message->Target() == target && (type == -1 || message->Type() == type);
            }
        };

        using Entries = std::list<Entry>;
        using Receivers = std::set<std::weak_ptr<IMessageTarget>, std::owner_less<std::weak_ptr<IMessageTarget>>>;

        static void RunTask(const std::function<void()>& task) noexcept {
            try {
                task();
            }
            catch (...) {
                /* Continue dispatching the remaining entries if a task throws. */
            }
        }

        static void DetachMessages(Entries& source, Entries& removed, IMessageTarget* target, int type) {
            for (auto it = source.begin(); it != source.end();) {
                auto entry = it++;
                if (entry->Matches(target, type)) {
                    removed.splice(removed.end(), source, entry);
                }
            }
        }

        template<class Matches> void DrainMatchingTasks(const Matches& matches) {
            /* Take one entry at a time so a callback can drain another owner
               whose work is already in the current batch. */
            while (auto task = TakeTask(matches)) {
                RunTask(task);
            }
        }

        template<class Matches> std::function<void()> TakeTask(const Matches& matches) {
            std::lock_guard lock(mutex);
            for (auto* source : { &batch, &pending }) {
                auto it = std::find_if(source->begin(), source->end(), [&](const Entry& entry) {
                    return entry.task && matches(entry);
                });
                if (it != source->end()) {
                    auto task = std::move(it->task);
                    source->erase(it);
                    changed.notify_all();
                    return task;
                }
            }
            return {};
        }

        void Enqueue(IMessagePtr message, int64_t delayMs, Delivery delivery) {
            std::optional<Entries> removed;
            Entry entry;
            entry.message = std::move(message);
            std::unique_lock lock(this->mutex);
            auto* target = entry.message->Target();
            if (this->closed || (delivery != Delivery::Broadcast && !this->targets.count(target))) {
                return;
            }
            if (this->wakeup && delayMs > 0) {
                this->StartTimer();
            }
            if (delivery == Delivery::Debounced) {
                /* publish the replacement before releasing old payloads. their
                destructors can debounce the same message again. */
                const auto type = entry.message->Type();
                removed.emplace();
                DetachMessages(this->batch, *removed, target, type);
                DetachMessages(this->pending, *removed, target, type);
            }
            this->Insert(lock, std::move(entry), delayMs);
        }

        mc_result EnqueueTask(std::function<void()> task, const void* ownerId, bool scoped) {
            Entry entry;
            entry.task = std::move(task);
            entry.ownerId = ownerId;
            entry.kind = scoped ? Entry::ScopedTask : Entry::Task;
            std::unique_lock lock(mutex);
            if (closed || tasksClosed) {
                return MC_ERROR_BUSY;
            }
            if (scoped && !taskOwners.count(ownerId)) {
                return MC_ERROR_CANCELLED;
            }
            const auto posted = std::count_if(pending.begin(), pending.end(), [](const Entry& entry) {
                return entry.task && entry.kind != Entry::Command;
            });
            if (posted >= 64) {
                return MC_ERROR_QUEUE_FULL;
            }
            Insert(lock, std::move(entry));
            return MC_OK;
        }

        void Insert(std::unique_lock<std::mutex>& lock, Entry&& entry, int64_t delayMs = 0) {
            entry.time = Clock::now() + std::chrono::milliseconds(std::max<int64_t>(0, delayMs));
            /* Most posts are immediate. Search backwards so appending a burst
               of ready work costs one comparison per entry. */
            auto it = pending.end();
            while (it != pending.begin() && std::prev(it)->time > entry.time) {
                --it;
            }
            const auto added = pending.insert(it, std::move(entry));
            if (added == pending.begin()) {
                changed.notify_all();
            }
            if (added->time <= Clock::now()) {
                Wake(lock);
            }
        }

        void Wake(std::unique_lock<std::mutex>& lock) {
            if (closed || !wakeup || wakePending) {
                return;
            }
            auto hook = wakeup;
            wakePending = true;
            ++waking;
            lock.unlock();
            try {
                (*hook)();
            }
            catch (...) { /* Keep wake hook exceptions on this side of the queue API. */
            }
            lock.lock();
            --waking;
            changed.notify_all();
        }

        void StartTimer() {
            if (!timer.joinable()) {
                timer = std::thread([this] {
                    WaitForDeadline();
                });
            }
        }

        void WaitForDeadline() {
            std::unique_lock lock(mutex);
            while (!closed) {
                if (pending.empty() || !wakeup || wakePending) {
                    changed.wait(lock);
                }
                else if (pending.front().time > Clock::now()) {
                    const auto deadline = pending.front().time;
                    changed.wait_until(lock, deadline);
                }
                else {
                    Wake(lock);
                }
            }
        }

        void DispatchMessage(IMessage& message) {
            if (auto* target = message.Target()) {
                target->ProcessMessage(message);
                return;
            }
            Receivers copy;
            {
                std::lock_guard lock(mutex);
                for (auto it = receivers.begin(); it != receivers.end();) {
                    if (it->expired()) {
                        it = receivers.erase(it);
                    }
                    else {
                        ++it;
                    }
                }
                copy = receivers;
            }
            for (const auto& receiver : copy) {
                if (auto target = receiver.lock()) {
                    target->ProcessMessage(message);
                }
            }
        }

        std::mutex mutex;
        std::condition_variable changed;
        Entries pending;
        Entries batch;
        /* Close can run while unwinding a failed allocation. MSVC allocates
           a sentinel even for an empty list, so prepare this list up front. */
        Entries discarded;
        Receivers receivers;
        std::set<IMessageTarget*> targets;
        std::set<const void*> taskOwners;
        bool closed = false;
        bool tasksClosed = false;
        std::shared_ptr<std::function<void()>> wakeup;
        std::thread timer;
        size_t waking = 0;
        bool wakePending = false;
    };

} } }
