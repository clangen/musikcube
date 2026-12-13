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

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

namespace musik { namespace core { namespace runtime { namespace detail {

    /* each event loop uses one scheduler to decide when work is due. the loop
    supplies the code that delivers each item on its own thread.

    producers on any thread use `Lock()` to check or change the queue before
    calling `Push()`. for example, `MessageQueue` can remove an older message
    and schedule its replacement without another producer posting in between.

    the loop can wait for work or install a wakeup hook with `SetWakeup()`.
    `Dispatch()` takes a batch of due items in deadline order, then delivers
    them one at a time without holding the lock. a callback can remove a later
    item from that batch. anything it posts waits for the next dispatch.

    `MessageQueue` schedules messages alone. the engine's `DispatchQueue`
    schedules messages and tasks together so they keep their relative order. */
    template<class T> class Scheduler final {
        using Clock = std::chrono::steady_clock;

        struct Entry {
            Entry(Clock::time_point time, T&& item)
            : time(time)
            , item(std::move(item)) {}

            Clock::time_point time;
            T item;
        };

        using Entries = std::list<Entry>;

    public:
        /* hold the lock across a policy decision and the change it authorizes.
        removed items can reenter the loop on destruction, so release them last. */
        class Access final {
        public:
            explicit Access(Scheduler& owner)
            : owner(owner)
            , lock(owner.mutex) {}

            Access(const Access&) = delete;
            Access& operator=(const Access&) = delete;

            bool Closed() const { return this->owner.closed; }

            template<class Matches> size_t CountPending(const Matches& matches) const {
                return Count(this->owner.pending, matches);
            }

            template<class Matches> size_t CountOutstanding(const Matches& matches) const {
                return this->CountPending(matches) + Count(this->owner.batch, matches);
            }

            template<class Matches> bool Contains(const Matches& matches) const {
                const auto& entries = this->owner.pending;
                return std::any_of(entries.begin(), entries.end(), [&](const auto& entry) {
                    return matches(entry.item);
                });
            }

            template<class Matches> size_t RemoveIf(const Matches& matches) {
                auto& retired = this->Retired();
                const auto before = retired.size();
                for (auto* entries : { &this->owner.batch, &this->owner.pending }) {
                    for (auto it = entries->begin(); it != entries->end();) {
                        auto current = it++;
                        if (matches(current->item)) {
                            retired.splice(retired.end(), *entries, current);
                        }
                    }
                }
                this->owner.changed.notify_all();
                return retired.size() - before;
            }

            /* insertion may invoke a wakeup hook unlocked. finish the caller's
            policy changes before pushing. */
            void Push(T&& item, std::chrono::milliseconds delay = {}) {
                if (!this->Closed()) {
                    const auto time = this->owner.PrepareDeadline(delay);
                    auto added = this->owner.pending.emplace(this->owner.Position(time), time, std::move(item));
                    this->owner.Signal(this->lock, added);
                }
            }

            template<class Matches> void ReplaceIf(const Matches& matches, T&& item, std::chrono::milliseconds delay) {
                if (this->Closed()) {
                    return;
                }
                /* allocate the replacement before removing anything. keep it
                off the live queue until matching succeeds, then splice it in
                without allocating. removed entries append behind it. */
                const auto time = this->owner.PrepareDeadline(delay);
                auto& staged = this->Retired();
                staged.emplace_front(time, std::move(item));
                this->RemoveIf(matches);
                auto added = staged.begin();
                this->owner.pending.splice(this->owner.Position(time), staged, added);
                this->owner.Signal(this->lock, added);
            }

        private:
            Entries& Retired() {
                if (!this->removed) {
                    this->removed.emplace();
                }
                return *this->removed;
            }

            template<class Matches> static size_t Count(const Entries& items, const Matches& matches) {
                return static_cast<size_t>(std::count_if(items.begin(), items.end(), [&](const auto& entry) {
                    return matches(entry.item);
                }));
            }

            Scheduler& owner;
            std::optional<Entries> removed;
            std::unique_lock<std::mutex> lock;
        };

        ~Scheduler() { this->Close(); }

        Access Lock() { return Access(*this); }

        template<class Matches> std::optional<T> TakeIf(const Matches& matches) {
            std::lock_guard lock(this->mutex);
            for (auto* source : { &this->batch, &this->pending }) {
                for (auto it = source->begin(); it != source->end(); ++it) {
                    if (matches(it->item)) {
                        auto result = std::move(it->item);
                        source->erase(it);
                        this->changed.notify_all();
                        return result;
                    }
                }
            }
            return std::nullopt;
        }

        std::optional<Clock::time_point> NextDeadline() {
            std::lock_guard lock(this->mutex);
            if (this->pending.empty()) {
                return std::nullopt;
            }
            return this->pending.front().time;
        }

        /* signal once per dispatch. the hook must not call `SetWakeup()` or
        `Close()` because both wait for active invocations to return. */
        void SetWakeup(std::function<void()> hook) {
            /* hook captures can reenter the queue on destruction. keep the old
            hook alive until the lock is released, even during replacement. */
            auto replacement = hook ? std::make_shared<std::function<void()>>(std::move(hook)) : nullptr;
            decltype(this->wakeup) retired;
            std::unique_lock lock(this->mutex);
            retired.swap(this->wakeup);
            this->changed.wait(lock, [&] {
                return !this->waking;
            });
            if (this->closed) {
                return;
            }
            /* if timer creation throws, the caller may destroy the object
            captured by the new hook. publish it only after startup succeeds. */
            if (replacement && !this->pending.empty() && this->pending.back().time > Clock::now()) {
                this->StartTimer();
            }
            this->wakeup.swap(replacement);
            this->wakePending = false;
            if (this->wakeup && !this->pending.empty() && this->pending.front().time <= Clock::now()) {
                this->Wake(lock);
            }
            this->changed.notify_all();
        }

        /* Signal the event loop without adding an entry to the queue. */
        void Wake() {
            std::unique_lock lock(this->mutex);
            /* requests and service events have no queue entry. remember their signal
            until dispatch even when the host has no external wakeup hook. */
            if (!this->wakeup && !this->closed) {
                this->wakePending = true;
                this->changed.notify_all();
                return;
            }
            this->Wake(lock);
        }

        bool WaitForReady(const std::atomic<bool>& stop) { return this->Wait(&stop, -1); }

        void WaitForItem(int64_t timeoutMillis) { this->Wait(nullptr, timeoutMillis); }

        void WakeWaiters() {
            std::lock_guard lock(this->mutex);
            this->changed.notify_all();
        }

        template<class Deliver> void Dispatch(const std::function<void()>& collectReady, Deliver deliver) {
            {
                std::unique_lock lock(this->mutex);
                this->wakePending = false;
                if (collectReady) {
                    /* Rearm the wake hook before collecting ready work. Take due
                       entries afterward so this turn includes entries posted during collection. */
                    lock.unlock();
                    collectReady();
                    lock.lock();
                }
                const auto now = Clock::now();
                auto end = this->pending.begin();
                while (end != this->pending.end() && end->time <= now) {
                    ++end;
                }
                this->batch.splice(this->batch.end(), this->pending, this->pending.begin(), end);
                this->changed.notify_all();
            }
            for (;;) {
                std::unique_lock lock(this->mutex);
                if (this->batch.empty()) {
                    return;
                }
                auto item = std::move(this->batch.front().item);
                this->batch.pop_front();
                lock.unlock();
                deliver(item);
            }
        }

        void Close() {
            decltype(this->wakeup) retired;
            {
                std::unique_lock lock(this->mutex);
                if (this->closed) {
                    return;
                }
                this->closed = true;
                retired.swap(this->wakeup);
                this->discarded.splice(this->discarded.end(), this->batch);
                this->discarded.splice(this->discarded.end(), this->pending);
                this->changed.notify_all();
                this->changed.wait(lock, [&] {
                    return !this->waking;
                });
            }
            if (this->timer.joinable()) {
                this->timer.join();
            }
            /* Destroy payloads unlocked. Their destructors can reenter the queue. */
            this->discarded.clear();
        }

    private:
        static Clock::time_point Deadline(std::chrono::milliseconds delay) {
            const auto now = Clock::now();
            if (delay.count() <= 0) {
                return now;
            }
            /* compare in milliseconds before converting to finer clock ticks. */
            const auto latest = (Clock::time_point::max) ();
            const auto remaining = latest - (std::max) (now, Clock::time_point {});
            if (delay > std::chrono::duration_cast<std::chrono::milliseconds>(remaining)) {
                return latest;
            }
            return now + delay;
        }

        /* the host also waits for explicit wakes, such as a completed request.
        a standalone loop waits for an item or its own deadline. */
        bool Wait(const std::atomic<bool>* stop, int64_t timeoutMillis) {
            std::unique_lock lock(this->mutex);
            const auto forever = (Clock::time_point::max) ();
            const auto timeout = timeoutMillis < 0 ? forever : Deadline(std::chrono::milliseconds(timeoutMillis));
            while (!this->closed && !(stop && stop->load())) {
                const auto deadline =
                    this->pending.empty() ? timeout : (std::min) (timeout, this->pending.front().time);
                if ((stop && this->wakePending) || deadline <= Clock::now()) {
                    return true;
                }
                if (deadline == forever) {
                    this->changed.wait(lock);
                }
                else {
                    this->changed.wait_until(lock, deadline);
                }
            }
            return false;
        }

        Clock::time_point PrepareDeadline(std::chrono::milliseconds delay) {
            if (this->wakeup && delay.count() > 0) {
                this->StartTimer();
            }
            return Deadline(delay);
        }

        typename Entries::iterator Position(Clock::time_point time) {
            /* most posts append immediately. search backwards past delayed work. */
            auto it = this->pending.end();
            while (it != this->pending.begin() && std::prev(it)->time > time) {
                --it;
            }
            return it;
        }

        void Signal(std::unique_lock<std::mutex>& lock, typename Entries::iterator added) {
            if (added == this->pending.begin()) {
                this->changed.notify_all();
            }
            if (added->time <= Clock::now()) {
                this->Wake(lock);
            }
        }

        void Wake(std::unique_lock<std::mutex>& lock) {
            if (this->closed || !this->wakeup || this->wakePending) {
                return;
            }
            auto hook = this->wakeup;
            this->wakePending = true;
            ++this->waking;
            lock.unlock();
            try {
                (*hook)();
            }
            catch (...) { /* Keep wake hook exceptions on this side of the queue API. */
            }
            lock.lock();
            --this->waking;
            this->changed.notify_all();
        }

        void StartTimer() {
            if (!this->timer.joinable()) {
                this->timer = std::thread([this] {
                    this->WaitForDeadline();
                });
            }
        }

        void WaitForDeadline() {
            std::unique_lock lock(this->mutex);
            while (!this->closed) {
                if (this->pending.empty() || !this->wakeup || this->wakePending ||
                    this->pending.front().time == (Clock::time_point::max) ())
                {
                    this->changed.wait(lock);
                }
                else if (this->pending.front().time > Clock::now()) {
                    const auto deadline = this->pending.front().time;
                    this->changed.wait_until(lock, deadline);
                }
                else {
                    this->Wake(lock);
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
        bool closed = false;
        std::shared_ptr<std::function<void()>> wakeup;
        std::thread timer;
        size_t waking = 0;
        bool wakePending = false;
    };

} } } }
