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

#include <musikcore/detail/scheduler.hpp>
#include <musikcore/message.hpp>
#include <set>
#include <stdexcept>

namespace musik { namespace core { namespace runtime { namespace detail {

    struct MessageDelivery {
        using Item = IMessagePtr;

        static IMessage* MessageOf(const Item& item) { return item.get(); }

        template<class Receive> static void Deliver(Item& item, Receive receive) { receive(item); }
    };

    template<class Delivery> class BasicMessageQueue : public IMessageQueue {
        using Item = typename Delivery::Item;

    public:
        ~BasicMessageQueue() override { this->Close(); }

        Scheduler<Item>& Schedule() { return this->schedule; }

        void Post(IMessagePtr message, int64_t delayMs = 0) override {
            this->Enqueue(std::move(message), delayMs, Mode::Targeted);
        }

        void Broadcast(IMessagePtr message, int64_t delayMs = 0) override {
            if (message->Target()) {
                throw std::invalid_argument("broadcasts cannot have a target");
            }
            this->Enqueue(std::move(message), delayMs, Mode::Broadcast);
        }

        int Remove(IMessageTarget* target, int type = -1) override {
            return static_cast<int>(this->schedule.Lock().RemoveIf(Matching(target, type)));
        }

        bool Contains(IMessageTarget* target, int type = -1) override {
            return this->schedule.Lock().Contains(Matching(target, type));
        }

        void Debounce(IMessagePtr message, int64_t delayMs = 0) override {
            this->Enqueue(std::move(message), delayMs, Mode::Debounced);
        }

        void Register(IMessageTarget* target) override {
            auto access = this->schedule.Lock();
            if (!access.Closed()) {
                this->targets.insert(target);
            }
        }

        void Unregister(IMessageTarget* target) override {
            auto access = this->schedule.Lock();
            /* prepare removal before changing registration. even an empty list
            can allocate on Windows. include callbacks already selected for delivery. */
            access.RemoveIf(Matching(target, -1));
            this->targets.erase(target);
        }

        void RegisterForBroadcasts(IMessageTargetPtr target) override {
            auto access = this->schedule.Lock();
            if (!access.Closed()) {
                this->receivers.insert(target);
            }
        }

        void UnregisterForBroadcasts(IMessageTarget* target) override {
            auto access = this->schedule.Lock();
            for (auto it = this->receivers.begin(); it != this->receivers.end(); ++it) {
                if (it->lock().get() == target) {
                    this->receivers.erase(it);
                    break;
                }
            }
        }

        void SetWakeup(std::function<void()> hook) { this->schedule.SetWakeup(std::move(hook)); }
        void Wake() { this->schedule.Wake(); }
        void WakeWaiters() { this->schedule.WakeWaiters(); }
        bool WaitForReady(const std::atomic<bool>& stop) { return this->schedule.WaitForReady(stop); }

        void WaitAndDispatch(int64_t timeoutMillis = -1) {
            this->schedule.WaitForItem(timeoutMillis);
            this->Dispatch();
        }

        void Dispatch() { this->Dispatch({}); }

        void Dispatch(const std::function<void()>& collectReady) {
            this->schedule.Dispatch(collectReady, [this](auto& item) {
                Delivery::Deliver(item, [this](const IMessagePtr& message) {
                    this->Deliver(message);
                });
            });
        }

        void Close() {
            this->schedule.Close();
            auto access = this->schedule.Lock();
            this->targets.clear();
            this->receivers.clear();
        }

    protected:
        std::optional<std::chrono::steady_clock::time_point> GetNextMessageTime() noexcept {
            return this->schedule.NextDeadline();
        }

    private:
        using Receivers = std::set<std::weak_ptr<IMessageTarget>, std::owner_less<std::weak_ptr<IMessageTarget>>>;
        enum class Mode { Targeted, Broadcast, Debounced };

        static auto Matching(IMessageTarget* target, int type) {
            return [target, type](const Item& item) {
                auto* message = Delivery::MessageOf(item);
                return message && message->Target() == target && (type == -1 || message->Type() == type);
            };
        }

        void Enqueue(IMessagePtr message, int64_t delayMs, Mode delivery) {
            auto* target = message->Target();
            Item item(std::move(message));
            auto access = this->schedule.Lock();
            if (access.Closed() || (delivery != Mode::Broadcast && !this->targets.count(target))) {
                return;
            }
            const auto delay = std::chrono::milliseconds(delayMs);
            if (delivery == Mode::Debounced) {
                const auto matches = Matching(target, Delivery::MessageOf(item)->Type());
                access.ReplaceIf(matches, std::move(item), delay);
            }
            else {
                access.Push(std::move(item), delay);
            }
        }

        void Deliver(const IMessagePtr& message) {
            if (auto* target = message->Target()) {
                target->ProcessMessage(*message);
                return;
            }
            Receivers copy;
            {
                auto access = this->schedule.Lock();
                for (auto it = this->receivers.begin(); it != this->receivers.end();) {
                    if (it->expired()) {
                        it = this->receivers.erase(it);
                    }
                    else {
                        ++it;
                    }
                }
                copy = this->receivers;
            }
            for (const auto& receiver : copy) {
                if (auto target = receiver.lock()) {
                    target->ProcessMessage(*message);
                }
            }
        }

        Scheduler<Item> schedule;
        Receivers receivers;
        std::set<IMessageTarget*> targets;
    };

} } } }

namespace musik { namespace core { namespace runtime {

    /* producers may post on any thread. the owner dispatches and unregisters
    targets before destroying them. */
    class MessageQueue : public detail::BasicMessageQueue<detail::MessageDelivery> {
    private:
        using BasicMessageQueue::Schedule;
    };

} } }
