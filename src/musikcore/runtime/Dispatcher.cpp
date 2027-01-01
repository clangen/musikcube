#include "DispatchQueue.h"
#include <musikcore/common/Contract.h>
#include <algorithm>
#include <future>
#include <utility>

namespace musik { namespace core { namespace runtime {
    namespace {
        constexpr size_t maxPendingRequests = 512;

        /* each dispatcher gets a disjoint range so a request from another
        context cannot match a pending or already delivered request here. */
        constexpr unsigned requestSequenceBits = 40;
        constexpr mc_request_id requestSequenceMask = (mc_request_id { 1 } << requestSequenceBits) - 1;

        template<typename F> mc_result invokeSafely(F&& task) noexcept {
            try {
                return task();
            }
            catch (...) {
                return MC_ERROR_INTERNAL;
            }
        }
    }

    /* One accepted read or write, tracked by the context until its completion
       runs. A worker takes queued work when it is free. An external operation
       starts immediately. Once ready, a late reply cannot replace the result. */
    struct Dispatcher::Request {
        enum State { queued, running, cancelling, ready };
        Request(std::shared_ptr<DispatchQueue> worker, bool write, Completion completion, std::stop_token owner)
        : worker(worker)
        , write(write)
        , completion(std::move(completion))
        , owner(owner)
        , state(worker ? queued : running) {}

        /* Queued work can be removed even if its library is already shutting down. */
        std::shared_ptr<DispatchQueue> worker;
        bool write;
        Work work;
        Completion completion;
        std::stop_token owner;
        State state;
        mc_request_id id = 0;
        mc_result result = MC_OK;
        std::stop_source stop;
    };

    Dispatcher::Dispatcher(std::string name)
    : name(std::move(name))
    , queue(std::make_shared<DispatchQueue>()) {
    }

    std::shared_ptr<IMessageQueue> Dispatcher::Queue() const {
        /* retained message handles keep the enclosing schedule alive. */
        return { this->queue, &this->queue->Messages() };
    }

    void Dispatcher::SetWakeup(std::function<void()> hook) {
        this->queue->SetWakeup(std::move(hook));
    }

    void Dispatcher::Wake() {
        this->queue->Wake();
    }

    DispatchOwner::DispatchOwner(Dispatcher& dispatcher, size_t commandLimit)
    : dispatcher(dispatcher)
    , commandLimit(commandLimit) {
    }

    DispatchOwner::~DispatchOwner() {
        this->Close();
    }

    void DispatchOwner::Open() {
        musik::contract::Assert(this->dispatcher.IsOwner(), "dispatch owner opened off the dispatcher thread");
        this->dispatcher.queue->SetOpen(*this, true);
    }

    bool DispatchOwner::RequestStop() {
        musik::contract::Assert(this->dispatcher.IsOwner(), "dispatch owner stopped off the dispatcher thread");
        this->dispatcher.queue->SetOpen(*this, false);
        return this->stop.request_stop();
    }

    void DispatchOwner::Close() {
        this->RequestStop();
        this->dispatcher.queue->DrainOwner(*this);
    }

    mc_result DispatchOwner::Call(Dispatcher::Task task) {
        return this->dispatcher.CallTask(std::move(task), {}, this);
    }

    mc_result DispatchOwner::Post(std::function<void()> task) {
        return this->dispatcher.queue->PostTask({
            .callback = std::move(task),
            .owner = this,
        });
    }

    mc_result DispatchOwner::PostCommand(std::function<void()> command) {
        return this->dispatcher.queue->PostTask({
            .callback = std::move(command),
            .owner = this,
            .kind = DispatchTask::Kind::Command,
        });
    }

    Dispatcher::~Dispatcher() {
        if (this->workerThread.joinable()) {
            const auto status = this->Shutdown();
            musik::contract::Assert(status == MC_OK, "dispatcher destroyed on its worker thread");
        }
    }

    bool Dispatcher::IsBound() const {
        std::lock_guard lock(this->mutex);
        return this->ownerThread != std::thread::id {};
    }

    bool Dispatcher::IsOwner() const {
        std::lock_guard lock(this->mutex);
        return this->ownerThread == std::this_thread::get_id();
    }

    mc_result Dispatcher::Bind() {
        std::lock_guard lock(this->mutex);
        if (this->ownerThread == std::thread::id {}) {
            this->ownerThread = std::this_thread::get_id();
        }
        return this->ownerThread == std::this_thread::get_id() ? MC_OK : MC_ERROR_WRONG_THREAD;
    }

    mc_result Dispatcher::StartWorker() {
        std::lock_guard lock(this->mutex);
        if (this->stopping) {
            return MC_ERROR_BUSY;
        }
        if (this->workerThread.joinable()) {
            return MC_OK;
        }
        if (this->ownerThread != std::thread::id {}) {
            return MC_ERROR_BUSY;
        }
        this->workerThread = std::thread([this] {
            while (this->queue->WaitForReady(this->stopping)) {
                this->queue->Dispatch();
            }
            this->queue->DrainTasks();
        });
        this->ownerThread = this->workerThread.get_id();
        return MC_OK;
    }

    mc_result Dispatcher::Post(std::function<void()> task) {
        return this->queue->PostTask({
            .callback = std::move(task),
        });
    }

    void Dispatcher::Notify(std::function<void()> callback) {
        this->queue->PostTask({
            .callback = std::move(callback),
            .kind = DispatchTask::Kind::Notification,
        });
    }

    mc_result Dispatcher::CallTask(Task task, std::stop_token stop, const DispatchOwner* owner) {
        if (!task) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        if (stop.stop_requested()) {
            return MC_ERROR_CANCELLED;
        }
        std::unique_lock lock(this->mutex);
        if (this->stopping || this->ownerThread == std::thread::id {}) {
            return MC_ERROR_BUSY;
        }
        if (this->ownerThread == std::this_thread::get_id()) {
            if (!this->queue->TasksOpen(owner)) {
                return MC_ERROR_CANCELLED;
            }
            const bool nested = std::exchange(this->active, true);
            lock.unlock();
            const auto result = invokeSafely(task);
            lock.lock();
            this->active = nested;
            return result;
        }
        const auto joining = this->workerCalls.get_token();
        if (joining.stop_requested()) {
            return MC_ERROR_BUSY;
        }
        lock.unlock();

        /* A cross-thread Call waits on this result. Either cancellation or the
           owner claims the call first. If cancellation wins, the queued task
           must skip the caller's arguments. If the owner wins, the caller
           waits until the task has finished using them. */
        struct Pending {
            std::atomic_flag claimed {};
            std::promise<mc_result> result;
        };
        auto pending = std::make_shared<Pending>();
        auto result = pending->result.get_future();
        std::stop_callback cancel(stop, [pending] {
            if (!pending->claimed.test_and_set()) {
                pending->result.set_value(MC_ERROR_CANCELLED);
            }
        });
        std::stop_callback interrupt(joining, [pending] {
            if (!pending->claimed.test_and_set()) {
                pending->result.set_value(MC_ERROR_BUSY);
            }
        });
        auto run = [this, pending, task = std::move(task)] {
            if (pending->claimed.test_and_set()) {
                return;
            }
            const bool nested = std::exchange(this->handlingWorkerCall, true);
            const auto status = invokeSafely(task);
            this->handlingWorkerCall = nested;
            pending->result.set_value(status);
        };
        const auto status = this->queue->PostTask({
            .callback = std::move(run),
            .owner = owner,
        });
        return status == MC_OK ? result.get() : status;
    }

    mc_result Dispatcher::Join(Task join) {
        musik::contract::Assert(this->IsOwner(), "plugin join started off the dispatcher thread");

        /* A plugin worker may be waiting in an ordinary SDK call. Release it before
           joining and reject later calls until the owner can service them again. */
        std::stop_source paused(std::nostopstate);
        {
            std::lock_guard lock(this->mutex);
            paused = this->workerCalls;
        }
        std::stop_source next;
        const bool resume = paused.request_stop();
        this->queue->DrainStoppedOwners();
        const auto status = invokeSafely(join);
        if (resume) {
            std::lock_guard lock(this->mutex);
            this->workerCalls = std::move(next);
        }
        return status;
    }

    mc_result Dispatcher::Read(
        Dispatcher& worker, Work read, Completion completion, mc_request_id* id, std::stop_token owner)
    {
        auto request = std::make_shared<Request>(worker.queue, false, std::move(completion), owner);
        return this->Submit(worker, std::move(read), std::move(request), id);
    }

    mc_result Dispatcher::Write(
        Dispatcher& worker, Work write, Completion completion, mc_request_id* id, std::stop_token owner)
    {
        auto request = std::make_shared<Request>(worker.queue, true, std::move(completion), owner);
        return this->Submit(worker, std::move(write), std::move(request), id);
    }

    mc_result Dispatcher::Submit(
        Dispatcher& worker, Work work, std::shared_ptr<Request> request, mc_request_id* id)
    {
        if (!work) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        /* `Finish()` wakes the accepting dispatcher so the host delivers the result. */
        /* work can retain its own library worker. release it on the accepting
        dispatcher after the worker returns, including on cancellation. */
        request->work = std::move(work);
        auto run = [dispatcher = shared_from_this(), request] {
            {
                std::lock_guard lock(dispatcher->mutex);
                if (request->state != Request::queued) {
                    return;
                }
                request->state = Request::running;
            }
            auto result = invokeSafely([&] {
                return request->work(request->stop.get_token());
            });
            dispatcher->Finish(request, result);
        };

        if (auto status = this->AssignRequestId(request, id); status != MC_OK) {
            return status;
        }
        auto status = invokeSafely([&]() -> mc_result {
            if (auto started = worker.StartWorker(); started != MC_OK) {
                return started;
            }
            /* Cancellation and insertion must agree on whether there is work to
               remove. A worker waiting on this queue only receives a condition signal. */
            std::lock_guard lock(this->mutex);
            if (request->state != Request::queued) {
                return MC_ERROR_CANCELLED;
            }
            return worker.queue->PostTask({
                .callback = std::move(run),
                .job = request->stop.get_token(),
                /* the originating dispatcher already reserved a request slot. */
                .kind = DispatchTask::Kind::Request,
            });
        });
        if (status != MC_OK) {
            this->Finish(request, status);
        }
        return MC_OK;
    }

    mc_result Dispatcher::Read(Start start, Completion completion, mc_request_id* id, std::stop_token owner) {
        auto request = std::make_shared<Request>(nullptr, false, std::move(completion), owner);
        return this->Invoke(std::move(start), std::move(request), id);
    }

    mc_result Dispatcher::Write(Start start, Completion completion, mc_request_id* id, std::stop_token owner) {
        auto request = std::make_shared<Request>(nullptr, true, std::move(completion), owner);
        return this->Invoke(std::move(start), std::move(request), id);
    }

    mc_result Dispatcher::AssignRequestId(const std::shared_ptr<Request>& request, mc_request_id* id) {
        if (!id) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        *id = 0;
        if (!request->completion) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        std::lock_guard lock(this->mutex);
        if (this->stopping) {
            return MC_ERROR_BUSY;
        }
        if (request->owner.stop_requested()) {
            return MC_ERROR_CANCELLED;
        }
        if (this->requests.size() >= maxPendingRequests || (this->lastId & requestSequenceMask) == requestSequenceMask) {
            return MC_ERROR_QUEUE_FULL;
        }
        if (!this->lastId) {
            static std::atomic<mc_request_id> nextOwner { 1 };
            const auto owner = nextOwner.fetch_add(1, std::memory_order_relaxed);
            if (owner > (UINT64_MAX >> requestSequenceBits)) {
                return MC_ERROR_QUEUE_FULL;
            }
            this->lastId = owner << requestSequenceBits;
        }
        this->requests.push_back(request);
        request->id = *id = ++this->lastId;
        return MC_OK;
    }

    mc_result Dispatcher::Invoke(Start start, std::shared_ptr<Request> request, mc_request_id* id) {
        if (!start) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        Completion finish = [weak = weak_from_this(), request = std::weak_ptr(request)](mc_result status) {
            if (auto dispatcher = weak.lock()) {
                if (auto pending = request.lock()) {
                    dispatcher->Finish(pending, status);
                }
            }
        };
        if (auto status = this->AssignRequestId(request, id); status != MC_OK) {
            return status;
        }
        const auto status = invokeSafely([&] {
            return start(std::move(finish), request->stop.get_token());
        });
        if (status != MC_OK) {
            this->Finish(request, status);
        }
        return MC_OK;
    }

    void Dispatcher::Finish(const std::shared_ptr<Request>& request, mc_result result) {
        {
            std::lock_guard lock(this->mutex);
            if (request->state == Request::ready) {
                return;
            }
            request->result = request->state == Request::cancelling ? MC_ERROR_CANCELLED : result;
            request->state = Request::ready;
            this->changed.notify_all();
        }
        this->queue->Wake();
    }

    mc_result Dispatcher::Cancel(mc_request_id id) {
        std::shared_ptr<Request> request;
        Work discarded;
        {
            std::lock_guard lock(this->mutex);
            auto it = std::find_if(this->requests.begin(), this->requests.end(), [id](const auto& r) {
                return r->id == id;
            });
            if (it == this->requests.end() || (*it)->state == Request::ready || (*it)->state == Request::cancelling) {
                return MC_ERROR_NOT_FOUND;
            }
            request = *it;
            if (request->write && request->state == Request::running) {
                return MC_ERROR_IN_FLIGHT;
            }
            /* queued work can release its inputs as soon as cancellation
            wins. run destructors after dropping the dispatcher lock. */
            if (request->state == Request::queued) {
                discarded.swap(request->work);
            }
            request->result = MC_ERROR_CANCELLED;
            request->state = request->worker && request->state == Request::running
                ? Request::cancelling
                : Request::ready;
        }
        if (request->worker) {
            request->worker->RemoveJob(request->stop);
        }
        request->stop.request_stop();
        this->queue->Wake();
        return MC_OK;
    }

    void Dispatcher::Complete(Requests& ready) {
        while (!ready.empty()) {
            auto request = std::move(ready.front());
            ready.pop_front();
            auto work = std::move(request->work);
            auto completion = std::move(request->completion);
            invokeSafely([&] {
                completion(request->result);
                return MC_OK;
            });
        }
    }

    void Dispatcher::StopRequests(std::stop_token owner, Requests& stopped) {
        {
            std::unique_lock lock(this->mutex);
            for (auto it = this->requests.begin(); it != this->requests.end();) {
                auto current = it++;
                auto& r = **current;
                if (owner.stop_possible() && r.owner != owner) {
                    continue;
                }
                stopped.splice(stopped.end(), this->requests, current);
                if (r.state == Request::ready || r.state == Request::cancelling) {
                    continue;
                }
                if (r.worker && r.state == Request::running) {
                    if (!r.write) {
                        r.state = Request::cancelling;
                    }
                    continue;
                }
                r.result = r.write && r.state == Request::running ? MC_ERROR_OUTCOME_UNKNOWN : MC_ERROR_CANCELLED;
                r.state = Request::ready;
            }
            for (auto it = this->batch.begin(); it != this->batch.end();) {
                auto current = it++;
                if (!owner.stop_possible() || (*current)->owner == owner) {
                    stopped.splice(stopped.end(), this->batch, current);
                }
            }
        }
        for (const auto& r : stopped) {
            /* A local write can finish after shutdown starts. Interrupt other jobs
               before waiting for writes, since they may share a worker. */
            if (r->worker) {
                r->worker->RemoveJob(r->stop);
            }
            if (!r->worker || !r->write) {
                r->stop.request_stop();
            }
        }
        {
            std::unique_lock lock(this->mutex);
            this->changed.wait(lock, [&] {
                return std::none_of(stopped.begin(), stopped.end(), [](const auto& r) {
                    return r->state == Request::running || r->state == Request::cancelling;
                });
            });
        }
        if (!owner.stop_possible()) {
            this->queue->SetWakeup({});
        }
        this->Complete(stopped);
    }

    void Dispatcher::CancelOwned(std::stop_source& owner) {
        musik::contract::Assert(this->IsOwner(), "owned requests cancelled off the dispatcher thread");
        if (!owner.stop_possible()) {
            return;
        }
        owner.request_stop();
        Requests stopped;
        this->StopRequests(owner.get_token(), stopped);
    }

    mc_result Dispatcher::Dispatch(const std::function<void()>& notify) {
        if (auto status = this->Bind(); status != MC_OK) {
            return status;
        }
        {
            std::lock_guard lock(this->mutex);
            if (this->active) {
                return MC_ERROR_BUSY;
            }
            this->active = true;
        }
        const auto status = invokeSafely([&] {
            auto collectReady = [&] {
                std::lock_guard lock(this->mutex);
                for (auto it = this->requests.begin(); it != this->requests.end();) {
                    auto current = it++;
                    if ((*current)->state == Request::ready) {
                        this->batch.splice(this->batch.end(), this->requests, current);
                    }
                }
            };
            this->queue->Dispatch(collectReady);
            if (notify) {
                notify();
            }
            this->Complete(this->batch);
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
            if (until > this->lastId || until <= (this->lastId & ~requestSequenceMask)) {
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
            std::lock_guard lock(this->mutex);
            if (this->workerThread.joinable()) {
                if (this->workerThread.get_id() == std::this_thread::get_id()) {
                    return MC_ERROR_BUSY;
                }
                this->queue->CloseTasks();
                this->stopping = true;
                worker = std::move(this->workerThread);
            }
        }
        if (worker.joinable()) {
            try {
                this->queue->WakeWaiters();
                worker.join();
                this->queue->Close();
            }
            catch (...) {
                musik::contract::Assert(false, "dispatcher worker shutdown interrupted");
            }
            return MC_OK;
        }
        if (const auto status = this->Bind(); status != MC_OK) {
            return status;
        }
        {
            std::lock_guard lock(this->mutex);
            if (this->active) {
                return MC_ERROR_BUSY;
            }
            if (this->stopping) {
                return MC_OK;
            }
            this->active = true;
            this->stopping = true;
        }
        try {
            this->queue->CloseTasks();
            this->queue->DrainTasks();
            this->StopRequests({}, this->shutdownRequests);
            if (stopServices) {
                stopServices();
            }
            this->queue->Close();
        }
        catch (...) {
            /* a retry would skip the unfinished stop and free resources a service may still use. */
            musik::contract::Assert(false, "dispatcher service shutdown interrupted");
        }
        std::lock_guard lock(this->mutex);
        this->active = false;
        return MC_OK;
    }
} } }
