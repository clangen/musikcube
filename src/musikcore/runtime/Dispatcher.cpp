#include "Dispatcher.h"
#include <algorithm>
#include <future>
#include <utility>

namespace musik::core::runtime {
    namespace {
        template<typename F> mc_result invokeSafely(F&& task) noexcept {
            try { return task(); }
            catch (...) { return MC_ERROR_INTERNAL; }
        }
    }

    /* One accepted read or write, tracked by the context until its completion
       runs. A worker takes queued work when it is free. An external operation
       starts immediately. Once ready, a late reply cannot replace the result. */
    struct Dispatcher::Request {
        enum State { queued, running, ready };
        Request(std::shared_ptr<MessageQueue> worker, bool write, Completion completion, const void* ownerId)
            : worker(worker), write(write), completion(std::move(completion)), ownerId(ownerId),
              state(worker ? queued : running) {}

        /* Queued work can be removed even if its catalog is already shutting down. */
        std::shared_ptr<MessageQueue> worker;
        bool write;
        Completion completion;
        const void* ownerId;
        State state;
        mc_request_id id = 0;
        mc_result result = MC_OK;
        std::stop_source stop;
    };

    Dispatcher::Dispatcher(std::string name) : name(std::move(name)) {}

    Dispatcher::~Dispatcher() {
        if (workerThread.joinable()) Shutdown();
    }

    bool Dispatcher::IsBound() const {
        std::lock_guard lock(mutex);
        return ownerThread != std::thread::id{};
    }

    bool Dispatcher::IsOwner() const {
        std::lock_guard lock(mutex);
        return ownerThread == std::this_thread::get_id();
    }

    mc_result Dispatcher::Bind() {
        std::lock_guard lock(mutex);
        if (ownerThread == std::thread::id{}) ownerThread = std::this_thread::get_id();
        return ownerThread == std::this_thread::get_id() ? MC_OK : MC_ERROR_WRONG_THREAD;
    }

    mc_result Dispatcher::StartWorker() {
        std::lock_guard lock(mutex);
        if (stopping) return MC_ERROR_BUSY;
        if (workerThread.joinable()) return MC_OK;
        if (ownerThread != std::thread::id{}) return MC_ERROR_BUSY;
        workerThread = std::thread([this] {
            while (queue->WaitForReady(stopping)) queue->Dispatch();
            queue->DrainTasks();
        });
        ownerThread = workerThread.get_id();
        return MC_OK;
    }

    mc_result Dispatcher::Post(std::function<void()> task, const void* ownerId) {
        if (!task) return MC_ERROR_INVALID_ARGUMENT;
        return ownerId ? queue->PostScopedTask(std::move(task), ownerId) : queue->PostTask(std::move(task));
    }

    mc_result Dispatcher::CallTask(Task task, std::stop_token stop, const void* ownerId) {
        if (!task) return MC_ERROR_INVALID_ARGUMENT;
        if (stop.stop_requested()) return MC_ERROR_CANCELLED;
        std::unique_lock lock(mutex);
        if (stopping || ownerThread == std::thread::id{}) return MC_ERROR_BUSY;
        if (ownerThread == std::this_thread::get_id()) {
            if (!queue->TasksOpen(ownerId)) return MC_ERROR_CANCELLED;
            const bool nested = std::exchange(active, true);
            lock.unlock();
            const auto result = invokeSafely(task);
            lock.lock();
            active = nested;
            return result;
        }
        const auto joining = workerCalls.get_token();
        if (joining.stop_requested()) return MC_ERROR_BUSY;
        lock.unlock();

        /* A cross-thread Call waits on this result. Either cancellation or the
           owner claims the call first. If cancellation wins, the queued task
           must skip the caller's arguments. If the owner wins, the caller
           waits until the task has finished using them. */
        struct Pending {
            std::atomic_flag claimed{};
            std::promise<mc_result> result;
        };
        auto pending = std::make_shared<Pending>();
        auto result = pending->result.get_future();
        std::stop_callback cancel(stop, [pending] {
            if (!pending->claimed.test_and_set()) pending->result.set_value(MC_ERROR_CANCELLED);
        });
        std::stop_callback interrupt(joining, [pending] {
            if (!pending->claimed.test_and_set()) pending->result.set_value(MC_ERROR_BUSY);
        });
        auto run = [this, pending, task = std::move(task)] {
            if (pending->claimed.test_and_set()) return;
            const bool nested = std::exchange(handlingWorkerCall, true);
            const auto status = invokeSafely(task);
            handlingWorkerCall = nested;
            pending->result.set_value(status);
        };
        auto status = Post(std::move(run), ownerId);
        return status == MC_OK ? result.get() : status;
    }

    mc_result Dispatcher::Join(Task join) {
        /* A plugin worker may be waiting in an ordinary SDK call. Release it before
           joining and reject later calls until the owner can service them again. */
        std::stop_source paused(std::nostopstate);
        {
            std::lock_guard lock(mutex);
            paused = workerCalls;
        }
        std::stop_source next;
        const bool resume = paused.request_stop();
        queue->DrainStoppedOwners();
        const auto status = invokeSafely(join);
        if (resume) {
            std::lock_guard lock(mutex);
            workerCalls = std::move(next);
        }
        return status;
    }

    mc_result Dispatcher::Read(Dispatcher& worker, Work read, Completion completion, mc_request_id* id, const void* ownerId) {
        auto request = std::make_shared<Request>(worker.queue, false, std::move(completion), ownerId);
        return Submit(worker, std::move(read), std::move(request), id);
    }

    mc_result Dispatcher::Write(Dispatcher& worker, Work write, Completion completion, mc_request_id* id, const void* ownerId) {
        auto request = std::make_shared<Request>(worker.queue, true, std::move(completion), ownerId);
        return Submit(worker, std::move(write), std::move(request), id);
    }

    mc_result Dispatcher::Submit(Dispatcher& worker, Work work, std::shared_ptr<Request> request, mc_request_id* id) {
        if (!work) return MC_ERROR_INVALID_ARGUMENT;
        /* The worker runs this task. Finish records the result on the dispatcher
           that accepted the request and wakes its host to run the completion. */
        auto run = [dispatcher = shared_from_this(), request, work = std::move(work)] {
            {
                std::lock_guard lock(dispatcher->mutex);
                if (request->state != Request::queued) return;
                request->state = Request::running;
            }
            auto result = invokeSafely([&] { return work(request->stop.get_token()); });
            dispatcher->Finish(request, result);
        };

        if (auto status = AssignRequestId(request, id); status != MC_OK) return status;
        auto status = invokeSafely([&]() -> mc_result {
            if (auto started = worker.StartWorker(); started != MC_OK) return started;
            /* Cancellation and insertion must agree on whether there is work to
               remove. A worker waiting on this queue only receives a condition signal. */
            std::lock_guard lock(mutex);
            if (request->state != Request::queued) return MC_ERROR_CANCELLED;
            return worker.Queue()->PostTask(std::move(run), request.get());
        });
        if (status != MC_OK) Finish(request, status);
        return MC_OK;
    }

    mc_result Dispatcher::Read(Start start, Completion completion, mc_request_id* id, const void* ownerId) {
        auto request = std::make_shared<Request>(nullptr, false, std::move(completion), ownerId);
        return Invoke(std::move(start), std::move(request), id);
    }

    mc_result Dispatcher::Write(Start start, Completion completion, mc_request_id* id, const void* ownerId) {
        auto request = std::make_shared<Request>(nullptr, true, std::move(completion), ownerId);
        return Invoke(std::move(start), std::move(request), id);
    }

    mc_result Dispatcher::AssignRequestId(const std::shared_ptr<Request>& request, mc_request_id* id) {
        if (!id) return MC_ERROR_INVALID_ARGUMENT;
        *id = 0;
        if (!request->completion) return MC_ERROR_INVALID_ARGUMENT;
        std::lock_guard lock(mutex);
        if (stopping) return MC_ERROR_BUSY;
        if (request->ownerId && !queue->TasksOpen(request->ownerId)) return MC_ERROR_CANCELLED;
        if (requests.size() >= 64 || nextId == 0) return MC_ERROR_QUEUE_FULL;
        requests.push_back(request);
        request->id = *id = nextId++;
        return MC_OK;
    }

    mc_result Dispatcher::Invoke(Start start, std::shared_ptr<Request> request, mc_request_id* id) {
        if (!start) return MC_ERROR_INVALID_ARGUMENT;
        Completion finish = [weak = weak_from_this(), request = std::weak_ptr(request)](mc_result status) {
            if (auto dispatcher = weak.lock()) {
                if (auto pending = request.lock()) dispatcher->Finish(pending, status);
            }
        };
        if (auto status = AssignRequestId(request, id); status != MC_OK) return status;
        const auto status = invokeSafely([&] { return start(std::move(finish), request->stop.get_token()); });
        if (status != MC_OK) Finish(request, status);
        return MC_OK;
    }

    void Dispatcher::Finish(const std::shared_ptr<Request>& request, mc_result result) {
        {
            std::lock_guard lock(mutex);
            if (request->state == Request::ready) return;
            request->state = Request::ready;
            request->result = result;
            changed.notify_all();
        }
        queue->Wake();
    }

    mc_result Dispatcher::Cancel(mc_request_id id) {
        std::shared_ptr<Request> request;
        {
            std::lock_guard lock(mutex);
            auto it = std::find_if(requests.begin(), requests.end(), [id](const auto& r) { return r->id == id; });
            if (it == requests.end() || (*it)->state == Request::ready) return MC_ERROR_NOT_FOUND;
            request = *it;
            if (request->write && request->state == Request::running) return MC_ERROR_IN_FLIGHT;
            request->result = MC_ERROR_CANCELLED;
            request->state = Request::ready;
        }
        if (request->worker) request->worker->RemoveTasks(request.get());
        request->stop.request_stop();
        queue->Wake();
        return MC_OK;
    }

    void Dispatcher::Complete(Requests& ready) {
        while (!ready.empty()) {
            auto request = std::move(ready.front());
            ready.pop_front();
            auto completion = std::move(request->completion);
            invokeSafely([&] { completion(request->result); return MC_OK; });
        }
    }

    void Dispatcher::StopRequests(const void* ownerId, Requests& stopped) {
        {
            std::unique_lock lock(mutex);
            for (auto it = requests.begin(); it != requests.end();) {
                auto current = it++;
                auto& r = **current;
                if (ownerId && r.ownerId != ownerId) continue;
                stopped.splice(stopped.end(), requests, current);
                if (r.state == Request::ready || (r.write && r.worker && r.state == Request::running)) continue;
                r.result = r.write && r.state == Request::running ? MC_ERROR_OUTCOME_UNKNOWN : MC_ERROR_CANCELLED;
                r.state = Request::ready;
            }
            for (auto it = batch.begin(); it != batch.end();) {
                auto current = it++;
                if (!ownerId || (*current)->ownerId == ownerId) stopped.splice(stopped.end(), batch, current);
            }
        }
        for (const auto& r : stopped) {
            /* A local write can finish after shutdown starts. Interrupt other jobs
               before waiting for writes, since they may share a worker. */
            if (r->worker) r->worker->RemoveTasks(r.get());
            if (!r->worker || !r->write) r->stop.request_stop();
        }
        {
            std::unique_lock lock(mutex);
            changed.wait(lock, [&] {
                return std::none_of(stopped.begin(), stopped.end(), [](const auto& r) {
                    return r->state == Request::running;
                });
            });
        }
        if (!ownerId) queue->SetWakeup({});
        Complete(stopped);
    }

    void Dispatcher::CancelOwned(const void* ownerId) {
        if (ownerId) {
            Requests stopped;
            StopRequests(ownerId, stopped);
        }
    }

    mc_result Dispatcher::Dispatch(const std::function<void()>& notify) {
        if (auto status = Bind(); status != MC_OK) return status;
        {
            std::lock_guard lock(mutex);
            if (active) return MC_ERROR_BUSY;
            active = true;
        }
        const auto status = invokeSafely([&] {
            auto collectReady = [&] {
                std::lock_guard lock(mutex);
                for (auto it = requests.begin(); it != requests.end();) {
                    auto current = it++;
                    if ((*current)->state == Request::ready) batch.splice(batch.end(), requests, current);
                }
            };
            queue->Dispatch(collectReady);
            if (notify) notify();
            Complete(batch);
            return MC_OK;
        });
        if (status != MC_OK) {
            /* a handler interrupted this pass. keep undelivered requests visible to
            `WaitAndDispatch()` and wake the host for the rest of both batches. */
            {
                std::lock_guard lock(this->mutex);
                this->requests.splice(this->requests.begin(), this->batch);
            }
            this->queue->Wake();
        }
        std::lock_guard lock(this->mutex);
        this->active = false;
        return status;
    }

    mc_result Dispatcher::WaitAndDispatch(const std::function<void()>& notify, mc_request_id until) {
        if (until) {
            /* a rejected request ID must not bind a service-free context to this thread. */
            std::lock_guard lock(this->mutex);
            if (this->nextId && until >= this->nextId) {
                return MC_ERROR_NOT_FOUND;
            }
        }
        if (const auto status = this->Bind(); status != MC_OK) {
            return status;
        }

        for (;;) {
            {
                std::lock_guard lock(this->mutex);
                if (this->active || this->stopping) {
                    return MC_ERROR_BUSY;
                }
                /* IDs are consecutive and never reused. between dispatch passes an
                issued ID missing from the live list has already been delivered. */
                const auto matches = [until](const auto& request) {
                    return request->id == until;
                };
                if (until && std::none_of(this->requests.begin(), this->requests.end(), matches)) {
                    return MC_OK;
                }
            }

            if (!this->queue->WaitForReady(this->stopping)) {
                return MC_ERROR_BUSY;
            }
            const auto status = this->Dispatch(notify);
            if (!until || status != MC_OK) {
                return status;
            }
        }
    }

    mc_result Dispatcher::Shutdown(const std::function<void()>& stopServices) {
        std::thread worker;
        {
            std::lock_guard lock(mutex);
            if (workerThread.joinable()) {
                if (workerThread.get_id() == std::this_thread::get_id()) return MC_ERROR_BUSY;
                queue->CloseTasks();
                stopping = true;
                worker = std::move(workerThread);
            }
        }
        if (worker.joinable()) {
            queue->WakeWaiters();
            worker.join();
            queue->Close();
            return MC_OK;
        }
        if (auto status = Bind(); status != MC_OK) return status;
        {
            std::lock_guard lock(mutex);
            if (active) return MC_ERROR_BUSY;
            if (stopping) return MC_OK;
            active = true;
            stopping = true;
        }
        queue->CloseTasks();
        queue->DrainTasks();
        StopRequests(nullptr, shutdownRequests);
        auto status = invokeSafely([&] { if (stopServices) stopServices(); return MC_OK; });
        queue->Close();
        std::lock_guard lock(mutex);
        active = false;
        return status;
    }
}
