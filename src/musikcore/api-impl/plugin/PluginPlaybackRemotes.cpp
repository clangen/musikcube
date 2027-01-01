#include "PluginPlaybackRemotes.h"
#include <musikcore/api-impl/sdk/playback-handles.h>

#include "PluginRuntime.h"
#include <musikcore/common/Contract.h>
#include <musikcore/runtime/Dispatcher.h>
#include <musikcore/api-impl/sdk/context-internal.h>
#include <musikcore/audio/LocalPlaybackService.h>
#include <musikcore/library.hpp>
#include <musikcore/api-impl/plugin/PluginLibraryService.h>
#include <musikcore/plugin/indexer.h>
#include <musikcore/debug.h>
#include <musikcore/api-impl/common/error.h>
#include <musikcore/support/Common.h>
#include <algorithm>
#include <stdexcept>
#include <utility>

namespace musik { namespace core { namespace plugin {

    class PluginPlaybackRemotes::Remote {
    public:
        MUSIK_DELETE_COPY_AND_MOVE(Remote);

        Remote(mc_context& context, LibraryService::Shared local, audio::LocalPlaybackService& playback,
            ffi::PluginRegistry::Capability<mc_playback_remote_factory> factory, const std::string& name,
            const std::string& id)
        : factory(std::move(factory))
        , id(id)
        , settings(SettingsService(name))
        , directory(GetDataDirectory())
        , mainDispatcher(*context.mainDispatcher)
        , dispatch(this->mainDispatcher, this->factory.Calls(), MC_PLAYBACK_REMOTE_MAX_PENDING_COMMANDS)
        , service(playback)
        , context(context)
        , libraryService(context, std::move(local), this->factory)
        {
            this->services = this->factory.Services();
            this->services.settings = &this->settings;
            this->services.media = &Media();
            this->services.audio_scratch = &AudioScratch();
            this->services.instance_dispatch = &this->dispatch.Table();
            this->services.data_directory = this->directory.c_str();
            this->playbackService.context = this;
            this->playbackService.read_state = ReadState;
            this->playbackService.control_async = ControlAsync;
            this->playbackService.set_volume_async = SetVolumeAsync;
            this->playbackService.with_playback_async = WithPlaybackAsync;
            this->playbackService.get_equalizer_state = AudioControl<mc_equalizer_get_state>;
            this->playbackService.set_equalizer_enabled = AudioControl<mc_equalizer_set_enabled>;
            this->playbackService.set_equalizer_gains = AudioControl<mc_equalizer_set_gains>;
            this->playbackService.read_output_configuration = AudioControl<mc_output_read_configuration>;
            this->playbackService.read_output_driver_configuration = AudioControl<mc_output_read_driver_configuration>;
            this->playbackService.configure_output = AudioControl<mc_output_configure>;
            this->playbackService.reload_output = AudioControl<mc_output_reload>;
            this->indexerService.context = this;
            this->indexerService.schedule_async = ScheduleIndexerAsync;
            this->services.indexer = &this->indexerService;
            this->services.playback = &this->playbackService;
            this->services.library = &this->libraryService.Api();

            if (mc_playback::Open(context, playback, &this->playback) != MC_OK) {
                throw std::runtime_error("could not open playback for remote");
            }
            try {
                const auto status = this->factory.Invoke([&](const auto& api) -> mc_result {
                    mc_result created = MC_ERROR_INTERNAL;
                    try {
                        created = api.create(api.context, &this->services, &this->instance, nullptr);
                    }
                    catch (...) {
                        /* a throwing factory may have published an invalid instance. */
                        musik::contract::Assert(false, "playback remote creation threw");
                    }
                    musik::contract::Assert(created == MC_OK || !this->instance,
                        "failed playback remote factory returned an instance");
                    if (created != MC_OK) {
                        return created;
                    }
                    musik::contract::Assert(this->instance, "playback remote factory returned no instance");
                    const auto& methods = *api.instance_api;
                    constexpr auto libraryChangedSize =
                        offsetof(mc_playback_remote_vtable, library_changed) + sizeof(methods.library_changed);
                    if (methods.struct_size >= libraryChangedSize && methods.library_changed) {
                        const auto watch =
                            this->libraryService.WatchPlaylists(PlaylistChanged, this, &this->playlistListener);
                        if (watch != MC_OK) {
                            return watch;
                        }
                    }
                    this->dispatch.Open();
                    this->started = true;
                    try {
                        return api.instance_api->start(this->instance, nullptr);
                    }
                    catch (...) {
                        /* start may have launched workers that cannot be safely inspected. */
                        musik::contract::Assert(false, "playback remote start threw");
                        return MC_ERROR_INTERNAL;
                    }
                });
                if (status != MC_OK || mc_playback_register_listener(this->playback, Changed, this, nullptr, 0, &this->playbackListener) != MC_OK ||
                    mc_play_queue_register_listener(this->playback, QueueChanged, this, &this->queueListener) != MC_OK)
                {
                    throw std::runtime_error("could not start playback remote");
                }
            }
            catch (...) {
                this->Stop();
                throw;
            }
        }

        ~Remote() { this->Stop(); }

        std::string_view Id() const { return this->id; }

        void RequestStop() noexcept {
            if (!this->dispatch.RequestStop()) {
                return;
            }
            this->libraryService.CancelReads();

            mc_unregister_listener(&this->playbackListener);
            mc_unregister_listener(&this->queueListener);
            mc_unregister_listener(&this->playlistListener);
            mc_playback_destroy(&this->playback);
            if (this->started) {
                this->factory.InvokeCallback("playback remote stop threw", [&](const auto& api) {
                    api.instance_api->request_stop(this->instance);
                });
            }
        }

        void Stop() noexcept {
            this->RequestStop();
            if (this->instance) {
                try {
                    const auto status = this->factory.Invoke([&](const auto& api) {
                        if (this->started) {
                            const auto joined = this->mainDispatcher.Join([&] {
                                return api.instance_api->join(this->instance, nullptr);
                            });
                            musik::contract::Assert(joined == MC_OK, "playback remote failed to join");
                        }
                        api.instance_api->destroy(this->instance);
                        return MC_OK;
                    });
                    musik::contract::Assert(status == MC_OK, "playback remote cleanup failed");
                    this->instance = nullptr;
                }
                catch (...) {
                    musik::contract::Assert(false, "playback remote cleanup threw");
                }
            }
        }

    private:
        /* keep the application context inside the host. the service table
        selects which audio controls a playback remote can use. */
        template<auto Operation, class... Args>
        static mc_result MC_CALL AudioControl(void* context, Args... args) {
            if (!context) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            auto& self = *static_cast<Remote*>(context);
            return Operation(&self.context, args...);
        }

        static mc_result MC_CALL ReadState(void* context, mc_playback_remote_state_fn read, void* userData) {
            if (!context || !read) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            auto& self = *static_cast<Remote*>(context);
            return ffi::exception_barrier(nullptr, [&] {
                return self.mainDispatcher.Call([&]() -> mc_result {
                    mc_playback_state playbackState = MC_PLAYBACK_STATE_DEFAULT;
                    const auto status = mc_playback_get_state(self.playback, &playbackState);
                    if (status != MC_OK) {
                        return status;
                    }
                    mc_track_ref* identity = nullptr;
                    const auto trackStatus = mc_playback_get_current_track(self.playback, &identity);
                    const api::TrackRef track(identity);
                    if (trackStatus != MC_OK && trackStatus != MC_ERROR_NOT_FOUND) {
                        return trackStatus;
                    }
                    self.factory.InvokeCallback("playback remote state callback threw", [&](const auto&) {
                        read(userData, &playbackState, track.Get());
                    });
                    return MC_OK;
                }, self.dispatch.StopToken());
            });
        }

        template<class Action>
        static mc_result PostControl(void* context, Action action, mc_playback_remote_completion_fn completion, void* data) {
            if (!context || !completion) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            auto& self = *static_cast<Remote*>(context);
            auto control = [&self, action, completion, data](bool stopped) {
                completion(data, stopped ? MC_ERROR_CANCELLED : action(self.playback));
            };
            return ffi::exception_barrier(nullptr, [&] { return self.dispatch.PostCommand(control); });
        }

        static mc_result MC_CALL ControlAsync(
            void* context, mc_playback_command command, mc_playback_remote_completion_fn completion, void* data)
        {
            if (!mc_playback::ValidCommand(command)) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            return PostControl(context, [command](mc_playback* playback) {
                return mc_playback_control(playback, command);
            }, completion, data);
        }

        static mc_result MC_CALL SetVolumeAsync(
            void* context, double volume, mc_playback_remote_completion_fn completion, void* data)
        {
            if (!mc_playback::ValidVolume(volume)) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            return PostControl(context, [volume](mc_playback* playback) {
                return mc_playback_set_volume(playback, volume);
            }, completion, data);
        }

        static mc_result MC_CALL WithPlaybackAsync(void* context, mc_playback_remote_access_fn completion, void* userData) {
            if (!context || !completion) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            auto& self = *static_cast<Remote*>(context);
            auto open = [&self, completion, userData](bool stopped) {
                mc_playback* handle = nullptr;
                const auto status = stopped
                    ? MC_ERROR_CANCELLED
                    : mc_playback::Open(self.context, self.service, &handle, self.dispatch.StopToken());
                completion(userData, status, handle);
            };
            return ffi::exception_barrier(nullptr, [&] { return self.dispatch.PostCommand(open); });
        }

        static mc_result MC_CALL ScheduleIndexerAsync(void* context, mc_indexer_scan scan,
            mc_plugin_indexer_completion_fn completion, void* userData)
        {
            if (!context || !completion || (scan != MC_INDEXER_SCAN_ALL && scan != MC_INDEXER_REBUILD)) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            auto& self = *static_cast<Remote*>(context);
            auto schedule = [&self, scan, completion, userData](bool stopped) {
                const mc_library library { self.context.defaultLocalLibrary };
                const auto status = stopped
                    ? MC_ERROR_CANCELLED
                    : mc_library_indexer_schedule(&self.context, &library, scan, nullptr, nullptr, nullptr);
                completion(userData, status);
            };
            return ffi::exception_barrier(nullptr, [&] { return self.dispatch.PostCommand(schedule); });
        }

        static void MC_CALL Changed(void* context, const mc_playback_event* change) {
            auto& self = *static_cast<Remote*>(context);
            mc_plugin_playback_event event = MC_PLUGIN_PLAYBACK_EVENT_DEFAULT;
            event.event = change->type;
            if (mc_playback_get_state(self.playback, &event.playback) != MC_OK) {
                return;
            }
            api::TrackRef track;
            if (change->type == MC_PLAYBACK_CHANGED_TRACK) {
                mc_track_ref* identity = nullptr;
                if (mc_playback_get_current_track(self.playback, &identity) == MC_OK) {
                    track = api::TrackRef(identity);
                    event.payload.track = track.Get();
                }
            }
            self.factory.InvokeCallback("playback remote notification threw", [&](const auto& api) {
                api.instance_api->changed(self.instance, &event);
            });
        }

        static void MC_CALL PlaylistChanged(void* context, const mc_playlist_event* change) {
            auto& self = *static_cast<Remote*>(context);
            const mc_plugin_library_event event {
                .struct_size = sizeof(mc_plugin_library_event),
                .type = MC_PLUGIN_LIBRARY_PLAYLIST_CHANGED,
                .payload = {
                    .playlist = change,
                },
            };
            self.factory.InvokeCallback("playback remote library notification threw", [&](const auto& api) {
                api.instance_api->library_changed(self.instance, &event);
            });
        }

        static void MC_CALL QueueChanged(void* context, const mc_play_queue_event*) {
            auto& self = *static_cast<Remote*>(context);
            self.factory.InvokeCallback("playback remote queue notification threw", [&](const auto& api) {
                api.instance_api->queue_changed(self.instance);
            });
        }

        ffi::PluginRegistry::Capability<mc_playback_remote_factory> factory;
        std::string id;
        mc_plugin_settings_service settings;
        std::string directory;
        runtime::Dispatcher& mainDispatcher;
        ffi::PluginDispatch dispatch;
        audio::LocalPlaybackService& service;
        mc_context& context;
        plugin::PluginLibraryService libraryService;
        mc_plugin_services services = MC_PLUGIN_SERVICES_DEFAULT;
        mc_plugin_playback_service playbackService = MC_PLUGIN_PLAYBACK_SERVICE_DEFAULT;
        mc_plugin_indexer_service indexerService = MC_PLUGIN_INDEXER_SERVICE_DEFAULT;
        mc_playback* playback = nullptr;
        mc_subscription* playbackListener = nullptr;
        mc_subscription* queueListener = nullptr;
        mc_subscription* playlistListener = nullptr;
        void* instance = nullptr;
        bool started = false;
    };

    PluginPlaybackRemotes::PluginPlaybackRemotes(mc_context& context, LibraryService::Shared local,
        audio::LocalPlaybackService& playback)
    : context(context)
    , local(std::move(local))
    , playback(playback)
    {
        const auto plugins = ListPlugins();
        this->remotes.reserve(plugins.size());
        try {
            for (const auto& info : plugins) {
                if (!info.enabled) {
                    continue;
                }
                auto factory = FindPlaybackRemoteFactory(info.id);
                if (!factory) {
                    continue;
                }
                try {
                    this->remotes.push_back(
                        std::make_unique<Remote>(context, this->local, playback, std::move(factory), info.name,
                            info.id));
                }
                catch (const std::runtime_error& error) {
                    musik::debug::error("PluginPlaybackRemotes", "could not start " + info.name + ": " + error.what());
                }
            }
        }
        catch (...) {
            /* earlier remotes may depend on one another during shutdown. */
            this->Stop();
            throw;
        }
    }

    PluginPlaybackRemotes::~PluginPlaybackRemotes() { this->Stop(); }

    mc_result PluginPlaybackRemotes::Reload(std::string_view pluginId) {
        const auto plugins = ListPlugins();
        const auto info = std::find_if(plugins.begin(), plugins.end(), [&](const auto& candidate) {
            return candidate.enabled && candidate.id == pluginId;
        });
        if (info == plugins.end()) {
            return MC_ERROR_UNSUPPORTED;
        }
        auto factory = FindPlaybackRemoteFactory(pluginId);
        if (!factory) {
            return MC_ERROR_UNSUPPORTED;
        }
        if (factory.Calls().IsActive() || this->context.mainDispatcher->IsHandlingWorkerCall()) {
            return MC_ERROR_BUSY;
        }
        const auto existing = std::find_if(this->remotes.begin(), this->remotes.end(), [&](const auto& remote) {
            return remote->Id() == pluginId;
        });
        if (existing != this->remotes.end()) {
            /* workers can wait for accepted owner commands, so settle those
            before destroying the old server and starting its replacement. */
            auto old = std::move(*existing);
            this->remotes.erase(existing);
            old->Stop();
        }
        try {
            this->remotes.push_back(std::make_unique<Remote>(this->context, this->local,
                this->playback, std::move(factory), info->name, info->id));
            return MC_OK;
        }
        catch (const std::runtime_error& error) {
            musik::debug::error("PluginPlaybackRemotes", "could not restart " + info->name + ": " + error.what());
            return MC_ERROR_PLUGIN;
        }
    }

    void PluginPlaybackRemotes::Stop() {
        /* all workers must stop accepting work before any worker is joined. */
        for (const auto& remote : this->remotes) {
            remote->RequestStop();
        }
        this->remotes.clear();
    }

} } }
