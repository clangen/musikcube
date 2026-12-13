#pragma once

#include <musikcore/context.h>
#include <musikcore/message-queue.hpp>
#include <condition_variable>
#include <functional>
#include <list>
#include <memory>
#include <stop_token>
#include <string>
#include <thread>

namespace musik::core::runtime {
    /** Runs queued work on one thread. The context uses its host's event-loop
     * thread: the host calls Dispatch() when woken. A service that needs a
     * background thread uses a separate Dispatcher and calls StartWorker().
     *
     * Call Read or Write on the dispatcher that should run the completion.
     * Pass the worker that should run the work as the first argument. For example,
     * `mainDispatcher.Write(catalogDispatcher, save, completion, &id)` runs
     * save on the catalog thread and completion on the main dispatcher's thread.
     * A plugin thread can make that same call and the completion still runs
     * on the main dispatcher's thread.
     */
    class Dispatcher final : public std::enable_shared_from_this<Dispatcher> {
    public:
        using Task = std::function<mc_result()>;
        using Work = std::function<mc_result(std::stop_token)>;
        using Completion = std::function<void(mc_result)>;
        using Start = std::function<mc_result(Completion, std::stop_token)>;

        explicit Dispatcher(std::string name);
        ~Dispatcher();

        /** Identifies the dispatcher in a debugger or log message, even before its thread starts. */
        const std::string& Name() const noexcept { return name; }
        const std::shared_ptr<MessageQueue>& Queue() const { return this->queue; }

        bool IsStopping() const { return stopping; }
        bool IsBound() const;
        bool IsOwner() const;

        /** Choose the current thread as the host. Repeating this on the same
         * thread succeeds. Calling from another thread leaves ownership alone. */
        mc_result Bind();

        /** Start a dedicated thread to drain this queue. Shutdown() joins it. */
        mc_result StartWorker();

        /* The owner cannot join a worker which is waiting for this callback to return. */
        bool IsHandlingWorkerCall() const { return handlingWorkerCall; }
        /** Use on the host thread when stopping a plugin may join its threads.
         * Complete stopped commands and release workers waiting to call the host before invoking join. */
        mc_result Join(Task join);

        /** Queue a task and return. Pass an ownerId to group work that must drain together
         * during teardown. The dispatcher only compares the address. */
        mc_result Post(std::function<void()> task, const void* ownerId = nullptr);

        /** Run on the dispatcher's thread and return the result. The calling thread
         * blocks until it has finished. An unbound dispatcher returns MC_ERROR_BUSY. */
        template<class F> mc_result Call(F&& task, std::stop_token stop = {}, const void* ownerId = nullptr) noexcept {
            try { return CallTask(std::forward<F>(task), stop, ownerId); }
            catch (...) { return MC_ERROR_INTERNAL; }
        }

        /** Queue read on worker and run completion on this dispatcher's thread.
         * A caller can cancel a running read and discard its result. */
        mc_result Read(Dispatcher& worker, Work read, Completion completion, mc_request_id* id, const void* ownerId = nullptr);

        /** Queue write on worker and run completion on this dispatcher's thread.
         * Once the write starts, Cancel() returns
         * MC_ERROR_IN_FLIGHT so the caller can learn the outcome of the write. */
        mc_result Write(Dispatcher& worker, Work write, Completion completion, mc_request_id* id, const void* ownerId = nullptr);

        /** Call start on the submitting thread. For example, start can send a
         * socket request whose reply handler calls finish. This dispatcher's
         * thread runs completion even if finish was called on the socket thread. */
        mc_result Read(Start start, Completion completion, mc_request_id* id, const void* ownerId = nullptr);

        /** Call start on the submitting thread and run completion on this
         * dispatcher's thread. Cancellation follows the worker-based write rules. */
        mc_result Write(Start start, Completion completion, mc_request_id* id, const void* ownerId = nullptr);
        mc_result Cancel(mc_request_id id);
        void CancelOwned(const void* ownerId);

        mc_result Dispatch(const std::function<void()>& notify = {});
        mc_result WaitAndDispatch(const std::function<void()>& notify, mc_request_id until = 0);
        mc_result Shutdown(const std::function<void()>& stopServices = {});

    private:
        struct Request;
        using Requests = std::list<std::shared_ptr<Request>>;

        mc_result CallTask(Task task, std::stop_token stop, const void* ownerId);
        mc_result Submit(Dispatcher& worker, Work work, std::shared_ptr<Request> request, mc_request_id* id);
        mc_result Invoke(Start start, std::shared_ptr<Request> request, mc_request_id* id);
        mc_result AssignRequestId(const std::shared_ptr<Request>& request, mc_request_id* id);
        void Finish(const std::shared_ptr<Request>& request, mc_result result);
        void Complete(Requests& ready);
        void StopRequests(const void* ownerId, Requests& stopped);

        const std::string name;
        const std::shared_ptr<MessageQueue> queue = std::make_shared<MessageQueue>();
        mutable std::mutex mutex;
        std::condition_variable changed;
        std::thread::id ownerThread;
        std::thread workerThread;
        std::atomic<bool> stopping{false};
        bool active = false;
        bool handlingWorkerCall = false; /* Only read or written by the owner. */
        std::stop_source workerCalls;
        mc_request_id nextId = 1;
        Requests requests;
        Requests batch;
        /* Shutdown must be able to cancel every request even under allocation failure. */
        Requests shutdownRequests;
    };
}
