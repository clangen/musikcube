#ifndef MUSIKCORE_ABI_TEST_WITHOUT_PLAYBACK
#include <musikcore/audio/LocalPlaybackService.h>
#endif
#include <musikcore/audio/PlaybackDestination.h>
#include "playback-handles.h"
#include "play-queue.h"
#include "library-handles.h"
#include "request.h"

#include "../common/error.h"
#include <cmath>

using namespace musik::core::audio;

musik::core::StateVersion mc_playback::DestinationVersion() const {
    return selectionVersion ? selectionVersion->load() : musik::core::StateVersion{};
}

template<class Operation>
mc_result mc_playback::WithService(Operation&& operation, const TrackListData* input) const {
#ifdef MUSIKCORE_ABI_TEST_WITHOUT_PLAYBACK
    return MC_ERROR_UNSUPPORTED;
#else
    const auto version = DestinationVersion();
    return RunOnDispatcherSync([&]() -> mc_result {
        if (input) {
            const auto dispatcher = this->mainDispatcher.lock();
            for (const auto& library : input->Libraries()) {
                if (!library) {
                    return MC_ERROR_NOT_FOUND;
                }
                if (!musik::core::ffi::ContextRuntime::Accepts(*dispatcher, *library)) {
                    return MC_ERROR_INVALID_ARGUMENT;
                }
            }
        }
        if (DestinationVersion() != version) return MC_ERROR_STALE_SNAPSHOT;
        const auto selection = this->destination.lock();
        const auto target = selection ? selection->Service() : this->localService;
        return target ? operation(*target) : MC_ERROR_UNSUPPORTED;
    });
#endif
}

#ifndef MUSIKCORE_ABI_TEST_WITHOUT_PLAYBACK
#include <musikcore/audio/PlaybackGainSettings.h>
#include <musikcore/support/SettingKeys.h>

using namespace musik::core;

mc_result MC_CALL mc_playback_get_gain_settings(mc_playback_gain_settings* settings) {
    if (!settings) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return ffi::exception_barrier(nullptr, [&] {
        *settings = ReadGainSettings(*Settings::ForComponent(prefs::components::Playback));
        return MC_OK;
    });
}

mc_result MC_CALL mc_playback_set_preamp(double decibels) {
    if (!std::isfinite(decibels) || decibels < -20.0 || decibels > 20.0) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return ffi::exception_barrier(nullptr, [&] {
        const auto settings = Settings::ForComponent(prefs::components::Playback);
        settings->SetDouble(prefs::keys::PreampDecibels, decibels);
        settings->Save();
        return MC_OK;
    });
}

mc_result MC_CALL mc_playback_set_replay_gain(mc_replay_gain_mode mode) {
    if (mode != MC_REPLAY_GAIN_DISABLED && mode != MC_REPLAY_GAIN_TRACK && mode != MC_REPLAY_GAIN_ALBUM) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return ffi::exception_barrier(nullptr, [&] {
        const auto settings = Settings::ForComponent(prefs::components::Playback);
        settings->SetInt(prefs::keys::ReplayGainMode, static_cast<int>(mode));
        settings->Save();
        return MC_OK;
    });
}
#endif

mc_result MC_CALL mc_playback_get_status(const mc_playback* playback, mc_playback_status* status) {
    if (!playback || !status) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return musik::core::ffi::exception_barrier(nullptr, [&] {
        return playback->WithService([&](auto& target) -> mc_result {
            *status = target.GetStatus();
            return MC_OK;
        });
    });
}

mc_result MC_CALL mc_playback_get_current_track(const mc_playback* playback, mc_track_ref** out_track) {
    if (!playback || !out_track || *out_track) {
        return MC_ERROR_INVALID_ARGUMENT;
    }

    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        mc_track_ref track {};
        const auto status = playback->WithService([&](auto& target) -> mc_result {
            return target.CurrentTrack(track);
        });
        if (status == MC_OK) {
            *out_track = new mc_track_ref(std::move(track));
        }
        return status;
    });
}

mc_result MC_CALL mc_playback_get_current_track_metadata(const mc_playback* playback, mc_track_page** out_page) {
    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        if (!playback || !out_page || *out_page) {
            return MC_ERROR_INVALID_ARGUMENT;
        }

        auto page = std::unique_ptr<mc_track_page>(new mc_track_page);
        const auto status = playback->WithService([&](auto& target) -> mc_result {
            return target.CurrentMetadata(*page);
        });
        if (status == MC_OK) {
            page->total = page->rows.size();
            *out_page = page.release();
        }
        return status;
    });
}

mc_result MC_CALL mc_playback_get_state(const mc_playback* playback, mc_playback_state* state) {
    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        if (!playback || !state) {
            return MC_ERROR_INVALID_ARGUMENT;
        }

        mc_playback_state result = MC_PLAYBACK_STATE_DEFAULT;
        const auto status = playback->WithService([&](auto& target) -> mc_result {
            return target.GetState(result);
        });
        if (status == MC_OK) {
            *state = result;
        }
        return status;
    });
}

bool mc_playback::ValidCommand(mc_playback_command command) {
    return command >= MC_PLAYBACK_TOGGLE_PAUSE && command <= MC_PLAYBACK_RESUME;
}

bool mc_playback::ValidVolume(double volume) {
    return std::isfinite(volume) && volume >= 0 && volume <= 1;
}

mc_result MC_CALL mc_playback_control(mc_playback* playback, mc_playback_command command) {
    if (!playback) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    if (!mc_playback::ValidCommand(command)) {
        return MC_ERROR_UNSUPPORTED;
    }
    return musik::core::ffi::exception_barrier(nullptr, [&] {
        return playback->WithService([&](auto& target) { return target.Control(command); });
    });
}

mc_result MC_CALL mc_playback_seek(mc_playback* playback, double seconds) {
    if (!playback || !std::isfinite(seconds) || seconds < 0) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return musik::core::ffi::exception_barrier(nullptr, [&] {
        return playback->WithService([&](auto& target) { return target.SetPosition(seconds); });
    });
}

mc_result MC_CALL mc_playback_set_volume(mc_playback* playback, double volume) {
    if (!playback || !mc_playback::ValidVolume(volume)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return musik::core::ffi::exception_barrier(nullptr, [&] {
        return playback->WithService([&](auto& target) { return target.SetVolume(volume); });
    });
}

mc_result MC_CALL mc_playback_get_queue(const mc_playback* playback, mc_play_queue** out_queue) {
    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        if (!out_queue || *out_queue) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        if (!playback) {
            return MC_ERROR_INVALID_ARGUMENT;
        }

        std::unique_ptr<mc_play_queue> queue(new mc_play_queue());
        const auto status = playback->WithService([&](auto& target) -> mc_result {
            const auto result = target.GetQueueSnapshot(*queue);
            queue->destinationVersion = playback->DestinationVersion();
            return result;
        });
        if (status == MC_OK) {
            *out_queue = queue.release();
        }
        return status;
    });
}

void MC_CALL mc_play_queue_destroy(mc_play_queue** queue) {
    if (!queue) {
        return;
    }
    delete *queue;
    *queue = nullptr;
}

size_t MC_CALL mc_play_queue_get_count(const mc_play_queue* queue) {
    return queue && queue->tracks ? queue->tracks->Size() : 0;
}

const int64_t* MC_CALL mc_play_queue_get_ids(const mc_play_queue* queue, size_t* out_count) {
    const auto* tracks = queue && queue->tracks && !queue->tracks->IsMixedLibrary() ? queue->tracks.get() : nullptr;
    if (out_count) {
        *out_count = tracks ? tracks->ids.size() : 0;
    }
    return tracks && !tracks->ids.empty() ? tracks->ids.data() : nullptr;
}

uint64_t MC_CALL mc_play_queue_get_revision(const mc_play_queue* queue) {
    return queue ? queue->queueVersion.Value() : 0;
}

bool MC_CALL mc_play_queue_same_entries(const mc_play_queue* queue, const mc_play_queue* previous) {
    return queue && previous && queue->queueVersion == previous->queueVersion &&
        queue->destinationVersion == previous->destinationVersion && queue->connectionVersion == previous->connectionVersion &&
        static_cast<bool>(queue->tracks) == static_cast<bool>(previous->tracks) &&
        !queue->lifetime.owner_before(previous->lifetime) && !previous->lifetime.owner_before(queue->lifetime);
}

mc_result MC_CALL mc_play_queue_get_tracks(const mc_play_queue* queue, mc_track_list** result) {
    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        if (!queue || !result || *result) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        if (!queue->tracks || (queue->tracks->Libraries().empty() && !queue->tracks->readDisplayPage)) {
            return MC_ERROR_NOT_FOUND;
        }
        *result = new mc_track_list { queue->tracks };
        return MC_OK;
    });
}

size_t MC_CALL mc_play_queue_get_current_index(const mc_play_queue* queue) {
    return queue ? queue->currentIndex : SIZE_MAX;
}

bool MC_CALL mc_play_queue_is_shuffled(const mc_play_queue* queue) {
    return queue && queue->shuffled;
}

size_t MC_CALL mc_play_queue_get_retained_index(const mc_play_queue* queue) {
    return queue ? queue->retainedIndex : SIZE_MAX;
}

template<class Operation>
static mc_result useTrackList(mc_playback* playback, const mc_track_list* result, Operation operation) {
    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        if (!playback || !result) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        if (result->data->Libraries().empty()) {
            return MC_ERROR_NOT_FOUND;
        }
        return playback->WithService([&](auto& target) {
            return operation(target, *result->data);
        }, result->data.get());
    });
}

mc_result MC_CALL mc_playback_replace_queue(mc_playback* playback, const mc_track_list* result) {
    return useTrackList(playback, result, [](auto& target, const auto& tracks) {
        return target.ReplaceQueue(tracks);
    });
}

mc_result MC_CALL mc_playback_hot_swap_queue(mc_playback* playback, const mc_track_list* result, size_t index) {
    return useTrackList(playback, result, [&](auto& target, const auto& tracks) {
        return index < tracks.ids.size() ? target.HotSwapQueue(tracks, index) : MC_ERROR_NOT_FOUND;
    });
}

mc_result MC_CALL mc_playback_insert_result(
    mc_playback* playback, const mc_track_list* result, mc_playback_track_action action)
{
    if (action != MC_PLAYBACK_TRACK_PREPEND && action != MC_PLAYBACK_TRACK_APPEND && action != MC_PLAYBACK_TRACK_PLAY_NEXT) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return useTrackList(playback, result, [&](auto& target, const auto& tracks) {
        return target.Insert(tracks, action);
    });
}

void MC_CALL mc_playback_destroy(mc_playback** playback) {
    if (!playback) {
        return;
    }
    delete *playback;
    *playback = nullptr;
}

mc_result MC_CALL mc_playback_register_listener(mc_playback* playback, mc_playback_changed_fn callback,
    void* user_data, const mc_playback_event_type* events, size_t event_count, mc_subscription** out) {
    if (!playback || !callback || !out || *out || (event_count && !events)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }

    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        std::vector<mc_playback_event_type> filter;
        for (size_t i = 0; i < event_count; ++i) {
            const auto event = events[i];
            if (event < MC_PLAYBACK_CHANGED_TRACK || event > MC_PLAYBACK_CHANGED_TARGET) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            filter.push_back(event);
        }
        return playback->Subscribe(callback, user_data, std::move(filter), out);
    });
}

mc_result MC_CALL mc_playback_play_result(mc_playback* playback, const mc_track_list* result, size_t index) {
    return useTrackList(playback, result, [&](auto& target, const auto& tracks) -> mc_result {
        return index < tracks.ids.size() ? target.Play(tracks, index) : MC_ERROR_NOT_FOUND;
    });
}

mc_result MC_CALL mc_playback_use_track(
    mc_playback* playback, const mc_track_ref* track, mc_playback_track_action action) {
    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        if (!playback || !track) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        if (action < MC_PLAYBACK_TRACK_PLAY_NOW || action > MC_PLAYBACK_TRACK_PREPEND) {
            return MC_ERROR_UNSUPPORTED;
        }
        const TrackListData tracks({ track->id }, track->library);
        return playback->WithService([&](auto& target) -> mc_result {
            return action == MC_PLAYBACK_TRACK_PLAY_NOW ? target.Play(tracks, 0) : target.Insert(tracks, action);
        }, &tracks);
    });
}

template<class Edit>
static mc_result withQueueEntry(mc_playback* playback, const mc_play_queue* queue, Edit edit) {
    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        if (!playback || !queue) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        return playback->WithService([&](auto& target) -> mc_result {
            if (queue->destinationVersion != playback->DestinationVersion()) {
                return MC_ERROR_STALE_SNAPSHOT;
            }
            return edit(target, *queue);
        });
    });
}

mc_result MC_CALL mc_playback_play_queue_entry(mc_playback* playback, const mc_play_queue* queue, size_t index) {
    return withQueueEntry(playback, queue, [&](auto& target, const auto& snapshot) {
        return target.PlayQueueEntry(snapshot, index);
    });
}

mc_result MC_CALL mc_playback_queue_move(mc_playback* playback, const mc_play_queue* queue, size_t from, size_t to) {
    return withQueueEntry(playback, queue, [&](auto& target, const auto& snapshot) {
        return target.MoveQueueEntry(snapshot, from, to);
    });
}

mc_result MC_CALL mc_playback_queue_remove(mc_playback* playback, const mc_play_queue* queue, size_t index) {
    return withQueueEntry(playback, queue, [&](auto& target, const auto& snapshot) {
        return target.RemoveQueueEntry(snapshot, index);
    });
}

mc_result MC_CALL mc_playback_queue_clear(mc_playback* playback) {
    if (!playback) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return musik::core::ffi::exception_barrier(nullptr, [&] {
        return playback->WithService([](auto& target) { return target.ClearQueue(); });
    });
}
