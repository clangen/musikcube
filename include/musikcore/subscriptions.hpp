#pragma once

#include <musikcore/subscriptions.h>
#include <algorithm>
#include <condition_variable>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace musik { namespace core { namespace api {

    /** @addtogroup cpp_events
     * @{
     */

    /** Owns a typed list of callbacks. Neither copyable nor movable. Delivery
       runs in registration order on the publisher thread. Concurrent publishes
       may overlap. An exception from a callback propagates and ends that
       delivery. Keep the source alive through all Publish and Subscribe calls. */
    template<class... Args>
    class Subscriptions {
        using Callback = std::function<void(Args...)>;

        struct Slot {
            Slot(Callback callback, std::thread::id thread) : callback(std::move(callback)), deliveryThread(thread) {}

            const Callback callback;
            const std::thread::id deliveryThread;
            std::mutex mutex;
            std::condition_variable idle;
            unsigned running {};
            bool connected { true };
        };

        /* wake a disconnect waiting for the last admitted callback to return. */
        struct Invocation {
            explicit Invocation(Slot& slot) : slot(slot) {}

            ~Invocation() {
                std::lock_guard<std::mutex> lock(this->slot.mutex);
                if (--this->slot.running == 0) {
                    this->slot.idle.notify_all();
                }
            }

            Slot& slot;
        };

        using SlotList = std::vector<std::weak_ptr<Slot>>;

    public:
        /** Move-only owner. Reset waits for callbacks already selected for delivery, so call it
           outside locks those callbacks need. For subscriptions with a fixed delivery
           thread, only that thread skips the wait. Other subscriptions skip the wait
           inside any subscription callback to avoid deadlocks.
           Synchronize access to the same Connection separately. */
        class Connection {
        public:
            Connection() = default;
            Connection(Connection&& other) noexcept = default;
            Connection(const Connection& other) = delete;

            ~Connection() { this->Reset(); }

            Connection& operator=(Connection&& other) noexcept {
                if (this != &other) {
                    this->Reset();
                    this->slot = std::move(other.slot);
                }
                return *this;
            }
            Connection& operator=(const Connection& other) = delete;

            /**
             * Disconnect this callback. Outside a subscription callback, wait until all its
             * calls finish.
             * @thread_any
             */
            void Reset() {
                auto slot = std::move(this->slot);
                if (!slot) {
                    return;
                }

                std::unique_lock<std::mutex> lock(slot->mutex);
                slot->connected = false;
                /* a dispatcher runs callbacks on one thread. only that thread can
                   be removing its own listener. an unrelated callback on a worker
                   must wait before the caller can release its callback data. */
                const bool skipWait = slot->deliveryThread == std::thread::id{}
                    ? mc_subscription_delivery_active() != 0
                    : slot->deliveryThread == std::this_thread::get_id();
                if (slot->running == 0 || skipWait) {
                    return;
                }
                slot->idle.wait(lock, [&] { return slot->running == 0; });
            }

        private:
            friend class Subscriptions;
            explicit Connection(std::shared_ptr<Slot> slot) : slot(std::move(slot)) {}

            std::shared_ptr<Slot> slot;
        };

        Subscriptions() = default;
        Subscriptions(const Subscriptions& other) = delete;
        Subscriptions(Subscriptions&& other) = delete;

        Subscriptions& operator=(const Subscriptions& other) = delete;
        Subscriptions& operator=(Subscriptions&& other) = delete;

        /**
         * Register a callback. Keep the returned connection alive to keep receiving events.
         * If all notifications run on one thread, supply its ID. Disconnecting
         * from another thread then waits even inside an unrelated callback.
         * @thread_any
         */
        [[nodiscard]] Connection Subscribe(Callback callback, std::thread::id deliveryThread = {}) {
            if (!callback) {
                return {};
            }

            auto slot = std::make_shared<Slot>(std::move(callback), deliveryThread);
            std::lock_guard<std::mutex> lock(this->mutex);

            /* Subscription changes are infrequent. Share a snapshot so
               delivery needs neither a list copy nor a registry lock during calls. */
            auto next = this->slots
                ? std::make_shared<SlotList>(*this->slots)
                : std::make_shared<SlotList>();
            next->erase(std::remove_if(next->begin(), next->end(),
                [](const std::weak_ptr<Slot>& weak) { return weak.expired(); }), next->end());
            next->push_back(slot);
            this->slots = std::move(next);
            return Connection(std::move(slot));
        }

        /**
         * Call each connected subscriber on this thread in registration order. An exception ends
         * this delivery and propagates to the caller.
         * @thread_any
         */
        void Publish(Args... args) {
            std::shared_ptr<const SlotList> snapshot;
            {
                std::lock_guard<std::mutex> lock(this->mutex);
                snapshot = this->slots;
            }
            Deliver(snapshot, args...);
        }

        /** The listeners present when an event was queued. Disconnected listeners are skipped. */
        class Delivery {
        public:
            Delivery() = default;

            /** Deliver the event to the listeners still connected. */
            void operator()(Args... args) const { Deliver(this->slots, args...); }

            /** Check whether any listeners were captured. */
            explicit operator bool() const { return bool(this->slots); }

            /** Events can be combined when their listener lists match. */
            bool operator==(const Delivery& other) const { return this->slots == other.slots; }

        private:
            friend class Subscriptions;
            std::shared_ptr<const SlotList> slots;
        };

        /** Remember the current listeners for an event that will be delivered later. @thread_any */
        Delivery Capture() {
            std::lock_guard<std::mutex> lock(this->mutex);
            Delivery delivery;
            if (this->slots && std::any_of(this->slots->begin(), this->slots->end(),
                [](const auto& slot) { return !slot.expired(); })) {
                delivery.slots = this->slots;
            }
            return delivery;
        }

    private:
        static void Deliver(const std::shared_ptr<const SlotList>& snapshot, Args... args) {
            if (!snapshot) {
                return;
            }

            for (const auto& weak : *snapshot) {
                if (auto slot = weak.lock()) {
                    {
                        std::lock_guard<std::mutex> lock(slot->mutex);
                        if (!slot->connected) {
                            continue;
                        }
                        ++slot->running;
                    }

                    Invocation invocation(*slot);
                    /* propagate exceptions to the C++ publisher after returning through C. */
                    std::exception_ptr error;
                    auto deliver = [&]() noexcept {
                        try {
                            slot->callback(args...);
                        }
                        catch (...) {
                            error = std::current_exception();
                        }
                    };
                    mc_subscription_deliver([](void* data) {
                        (*static_cast<decltype(deliver)*>(data))();
                    }, &deliver);
                    if (error) {
                        std::rethrow_exception(error);
                    }
                }
            }
        }

        std::mutex mutex;
        std::shared_ptr<const SlotList> slots;
    };

    /** @} */

} } }
