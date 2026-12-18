#pragma once

#include <musikcore/context.h>
#include <musikcore/message.hpp>
#include <atomic>
#include <mutex>
#include <condition_variable>
#include <functional>
#include <list>
#include <memory>
#include <stop_token>
#include <string>
#include <thread>

namespace musik { namespace core { namespace runtime {
    class DispatchQueue;
    class DispatchOwner;

    /** Runs queued work on one thread. The context uses its host's event-loop
     * thread: the host calls Dispatch() when woken. A service that needs a
     * background thread uses a separate Dispatcher and calls StartWorker().
     *
     * Call Read or Write on the dispatcher that should run the completion.
     * Pass the worker that should run the work as the first argument. For example,
     * `mainDispatcher.Write(libraryDispatcher, save, completion, &id)` runs
     * save on the library thread and completion on the main dispatcher's thread.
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
        const std::string& Name() const noexcept { return this->name; }
        std::shared_ptr<IMessageQueue> Queue() const;
        void SetWakeup(std::function<void()> hook);
        void Wake();

        bool IsStopping() const { return this->stopping; }
        bool IsBound() const;
        bool IsOwner() const;

        /** Choose the current thread as the host. Repeating this on the same
         * thread succeeds. Calling from another thread leaves ownership alone. */
        mc_result Bind();

        /** Start a dedicated thread to drain this queue. Shutdown() joins it. */
        mc_result StartWorker();

        /* The owner cannot join a worker which is waiting for this callback to return. */
        bool IsHandlingWorkerCall() const { return this->handlingWorkerCall; }
        /** Use on the host thread when stopping a plugin may join its threads.
         * Complete stopped commands and release workers waiting to call the host before invoking join. */
        mc_result Join(Task join);

        mc_result Post(std::function<void()> task);

        /* notifications report changes that already happened. unlike ordinary
        posts, they cannot be rejected for the caller to retry. */
        void Notify(std::function<void()> callback);

        /** Run on the dispatcher's thread and return the result. The calling thread
         * blocks until it has finished. An unbound dispatcher returns MC_ERROR_BUSY. */
        template<class F> mc_result Call(F&& task, std::stop_token stop = {}) noexcept {
            try {
                return this->CallTask(std::forward<F>(task), stop, nullptr);
            }
            catch (...) {
                return MC_ERROR_INTERNAL;
            }
        }

        /** Queue read on worker and run completion on this dispatcher's thread.
         * A caller can cancel a running read and discard its result. */
        mc_result Read(
            Dispatcher& worker, Work read, Completion completion, mc_request_id* id, std::stop_token owner = {});

        /** Queue write on worker and run completion on this dispatcher's thread.
         * Once the write starts, Cancel() returns
         * MC_ERROR_IN_FLIGHT so the caller can learn the outcome of the write. */
        mc_result Write(
            Dispatcher& worker, Work write, Completion completion, mc_request_id* id, std::stop_token owner = {});

        /** Call start on the submitting thread. For example, start can send a
         * socket request whose reply handler calls finish. This dispatcher's
         * thread runs completion even if finish was called on the socket thread. */
        mc_result Read(Start start, Completion completion, mc_request_id* id, std::stop_token owner = {});

        /** Call start on the submitting thread and run completion on this
         * dispatcher's thread. Cancellation follows the worker-based write rules. */
        mc_result Write(Start start, Completion completion, mc_request_id* id, std::stop_token owner = {});
        mc_result Cancel(mc_request_id id);
        /* call on the host thread to signal the owner and settle its accepted
        requests. a stopped token prevents late submissions from reaching the backend. */
        void CancelOwned(std::stop_source& owner);

        mc_result Dispatch(const std::function<void()>& notify = {});
        mc_result WaitAndDispatch(const std::function<void()>& notify, mc_request_id until = 0);
        mc_result Shutdown(const std::function<void()>& stopServices = {});

    private:
        friend class DispatchOwner;
        struct Request;
        using Requests = std::list<std::shared_ptr<Request>>;

        mc_result CallTask(Task task, std::stop_token stop, const DispatchOwner* owner);
        mc_result Submit(Dispatcher& worker, Work work, std::shared_ptr<Request> request, mc_request_id* id);
        mc_result Invoke(Start start, std::shared_ptr<Request> request, mc_request_id* id);
        mc_result AssignRequestId(const std::shared_ptr<Request>& request, mc_request_id* id);
        void Finish(const std::shared_ptr<Request>& request, mc_result result);
        void Complete(Requests& ready);
        void StopRequests(std::stop_token owner, Requests& stopped);

        const std::string name;
        const std::shared_ptr<DispatchQueue> queue;
        mutable std::mutex mutex;
        std::condition_variable changed;
        std::thread::id ownerThread;
        std::thread workerThread;
        std::atomic<bool> stopping { false };
        bool active = false;
        bool handlingWorkerCall = false; /* Only read or written by the owner. */
        std::stop_source workerCalls;
        mc_request_id lastId = 0;
        Requests requests;
        Requests batch;
        /* Shutdown must be able to cancel every request even under allocation failure. */
        Requests shutdownRequests;
    };

    /* one plugin lifetime on one dispatcher. only the owner opens, stops and
    drains it. producers may submit work from any thread. */
    class DispatchOwner final {
    public:
        DispatchOwner(Dispatcher& dispatcher, size_t commandLimit);
        DispatchOwner(const DispatchOwner&) = delete;
        ~DispatchOwner();

        DispatchOwner& operator=(const DispatchOwner&) = delete;

        void Open();
        bool RequestStop();
        void Close();
        std::stop_token StopToken() const { return this->stop.get_token(); }
        mc_result Post(std::function<void()> task);
        mc_result Call(Dispatcher::Task task);
        mc_result PostCommand(std::function<void()> command);

    private:
        friend class DispatchQueue;

        Dispatcher& dispatcher;
        const size_t commandLimit;
        std::stop_source stop;
        bool open = false;
    };

} } }
