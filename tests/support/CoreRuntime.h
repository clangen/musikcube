#pragma once

#include <musikcore/api-impl/sdk/context-internal.h>
#include <musikcore/api-impl/sdk/playback-handles.h>
#include <musikcore/audio/LocalPlaybackService.h>
#include <musikcore/audio/Visualizer.h>
#include <musikcore/library/LocalLibraryService.h>
#include <musikcore/library.hpp>
#include <musikcore/playback.hpp>
#include <musikcore/api-impl/plugin/PluginRuntime.h>
#include <musikcore/runtime/Dispatcher.h>

/* Neither copyable nor movable. Owns production services in application order.
   Dependent playback/library objects must be declared after this fixture. */
class CoreRuntime final {
public:
    CoreRuntime()
    : engine(Options())
    , local(musik::core::library::LocalLibraryService::OpenConfigured(
        this->engine.Get()->mainDispatcher, musik::core::LibraryService::Scope::Shared, true))
    {}

    CoreRuntime(const CoreRuntime&) = delete;
    CoreRuntime(CoreRuntime&&) = delete;

    ~CoreRuntime() {
        this->local->Close();
    }

    CoreRuntime& operator=(const CoreRuntime&) = delete;
    CoreRuntime& operator=(CoreRuntime&&) = delete;

    musik::core::api::Context& Engine() { return this->engine; }
    const musik::core::library::LocalLibraryService::Shared& DefaultLocalService() const { return this->local; }
    std::shared_ptr<const musik::core::api::Library> OpenFixtureLibrary() const;

    /* Return the fixture-owned host queue; callers must not retain it beyond the fixture's lifetime. */
    musik::core::runtime::IMessageQueue& Queue() noexcept { return *this->engine.Get()->mainDispatcher->Queue(); }

    void Dispatch() {
        if (const auto status = this->engine.Dispatch(); status != MC_OK) {
            throw musik::core::api::Error(status);
        }
    }

    /* CTest bounds the process if the expected event never arrives. */
    template<class Predicate> bool Await(Predicate ready) {
        while (!ready()) {
            if (this->engine.WaitAndDispatch() != MC_OK) {
                return false;
            }
        }
        return true;
    }

private:
    static mc_context_options Options() {
        auto options = mc_context_options MC_CONTEXT_OPTIONS_DEFAULT;
        options.services = MC_SERVICE_PLUGINS;
        options.flags = MC_CONTEXT_ENABLE_LOGGING;
        return options;
    }

    musik::core::api::Context engine;
    /* tests share this writer across request dispatchers on the fixture's queue. */
    musik::core::library::LocalLibraryService::Shared local;
};

inline musik::core::api::Playback OpenFixturePlayback(const mc_context& context, musik::core::audio::LocalPlaybackService& service) {
    mc_playback* handle = nullptr;
    const auto result = mc_playback::Open(context, service, &handle);
    if (result != MC_OK) {
        throw musik::core::api::Error(result);
    }
    return musik::core::api::Playback(handle);
}
