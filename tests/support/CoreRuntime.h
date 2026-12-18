#pragma once

#include <musikcore/debug.h>
#include <musikcore/api-impl/sdk/playback-handles.h>
#include <musikcore/audio/LocalPlaybackService.h>
#include <musikcore/audio/Visualizer.h>
#include <musikcore/library/LibraryServices.h>
#include <musikcore/library.hpp>
#include <musikcore/playback.hpp>
#include <musikcore/api-impl/plugin/PluginRuntime.h>
#include <musikcore/runtime/Dispatcher.h>

/* Neither copyable nor movable. Owns production services in application order.
   Dependent playback/library objects must be declared after this fixture. */
class CoreRuntime final {
public:
    /* Start debug, plugin, and library services in application order, rolling back partial initialization. */
    explicit CoreRuntime(bool connectRemote = true) {
        musik::debug::Start();
        try {
            this->mainDispatcher->Bind();
            musik::core::plugin::Initialize({}, this->mainDispatcher);
            musik::core::library::Initialize(this->mainDispatcher->Queue(),
                musik::core::LibraryService::Scope::Shared, true, connectRemote);
        }
        catch (...) {
            this->Stop();
            throw;
        }
    }
    /* Stop library workers before unloading plugins and shutting down debugging. */
    ~CoreRuntime() {
        this->Stop();
    }
    CoreRuntime(const CoreRuntime&) = delete;
    CoreRuntime& operator=(const CoreRuntime&) = delete;
    CoreRuntime(CoreRuntime&&) = delete;
    CoreRuntime& operator=(CoreRuntime&&) = delete;
    /* Return the fixture-owned host queue; callers must not retain it beyond the fixture's lifetime. */
    musik::core::runtime::IMessageQueue& Queue() noexcept { return *this->mainDispatcher->Queue(); }

    void Dispatch() {
        if (const auto status = this->mainDispatcher->Dispatch(); status != MC_OK) {
            throw musik::core::api::Error(status);
        }
    }

    /* CTest bounds the process if the expected event never arrives. */
    template<class Predicate> bool Await(Predicate ready) {
        while (!ready()) {
            if (this->mainDispatcher->WaitAndDispatch({}) != MC_OK) {
                return false;
            }
        }
        return true;
    }

private:
    void Stop() {
        const auto status = this->mainDispatcher->Shutdown([] {
            musik::core::audio::vis::Shutdown();
            musik::core::library::Shutdown();
            musik::core::plugin::Shutdown();
            musik::debug::Shutdown();
        });
        musik::contract::Assert(status == MC_OK, "test runtime could not shut down");
    }

    std::shared_ptr<musik::core::runtime::Dispatcher> mainDispatcher =
        std::make_shared<musik::core::runtime::Dispatcher>("test-host");
};

std::shared_ptr<const musik::core::api::Library> OpenFixtureLibrary(
    musik::core::LibraryService::Type kind = musik::core::LibraryService::Type::Local);

inline musik::core::api::Playback OpenFixturePlayback(const mc_context& context, musik::core::audio::LocalPlaybackService& service) {
    mc_playback* handle = nullptr;
    const auto result = mc_playback::Open(context, service, &handle);
    if (result != MC_OK) {
        throw musik::core::api::Error(result);
    }
    return musik::core::api::Playback(handle);
}
