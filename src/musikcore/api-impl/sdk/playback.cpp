#include "playback-handles.h"
#include "library-handles.h"
#include "../common/error.h"

#include <musikcore/audio/PlaybackTypes.h>
#include <cmath>
#include <span>

#ifdef MUSIKCORE_ABI_TEST_WITHOUT_PLAYBACK
/* the standalone ABI fixture validates the C entry points without an audio engine. */
template<class Operation> mc_result mc_playback::WithService(Operation&& operation) const {
    return MC_ERROR_UNSUPPORTED;
}
#else
#include <musikcore/audio/PlaybackGainSettings.h>
#include <musikcore/audio/PlaybackService.h>
#include <musikcore/support/SettingKeys.h>

using namespace musik::core;
using namespace musik::core::audio;
using namespace musik::core::library;

template<class Operation> mc_result mc_playback::WithService(Operation&& operation) const {
    const auto status = CheckSession();
    return status == MC_OK ? operation(this->service) : status;
}

static mc_result controlPlayback(PlaybackService& service, mc_playback_command command, double value) {
    switch (command) {
        case MC_PLAYBACK_TOGGLE_PAUSE:
            return service.PauseOrResume();
        case MC_PLAYBACK_STOP:
            service.Stop();
            break;
        case MC_PLAYBACK_NEXT:
            service.Next();
            break;
        case MC_PLAYBACK_PREVIOUS:
            service.Previous();
            break;
        case MC_PLAYBACK_SEEK_BACK:
            service.SetPosition(service.GetPosition() - 10.0);
            break;
        case MC_PLAYBACK_SEEK_FORWARD:
            service.SetPosition(service.GetPosition() + 10.0);
            break;
        case MC_PLAYBACK_SEEK_BACK_PROPORTIONAL:
            service.SetPosition(service.GetPosition() - 0.05f * service.GetDuration());
            break;
        case MC_PLAYBACK_SEEK_FORWARD_PROPORTIONAL:
            service.SetPosition(service.GetPosition() + 0.05f * service.GetDuration());
            break;
        case MC_PLAYBACK_VOLUME_UP: {
            const auto volume = service.GetVolume();
            service.SetVolume(volume + (std::round(volume * 100.0) >= 10.0 ? 0.05 : 0.01));
            break;
        }
        case MC_PLAYBACK_VOLUME_DOWN: {
            const auto volume = service.GetVolume();
            service.SetVolume(volume - (std::round(volume * 100.0) > 10.0 ? 0.05 : 0.01));
            break;
        }
        case MC_PLAYBACK_TOGGLE_MUTE:
            service.ToggleMute();
            break;
        case MC_PLAYBACK_TOGGLE_REPEAT:
            service.ToggleRepeatMode();
            break;
        case MC_PLAYBACK_TOGGLE_SHUFFLE:
            service.Queue().ToggleShuffle();
            break;
        case MC_PLAYBACK_SET_POSITION:
            service.SetPosition(value);
            break;
        case MC_PLAYBACK_SET_VOLUME:
            service.SetVolume(value);
            break;
        case MC_PLAYBACK_RELOAD_OUTPUT:
            service.ReloadOutput();
            break;
        case MC_PLAYBACK_PAUSE:
            return service.Pause();
        case MC_PLAYBACK_RESUME:
            return service.Resume();
        default:
            return MC_ERROR_UNSUPPORTED;
    }
    return MC_OK;
}

static mc_result readSnapshot(PlaybackService& service, mc_playback_snapshot& snapshot) {
    const auto stream = service.GetTransport().GetStreamState();
    switch (service.GetPlaybackState()) {
        case PlaybackState::Stopped:
            snapshot.state = MC_PLAYBACK_STOPPED;
            break;
        case PlaybackState::Paused:
            snapshot.state = MC_PLAYBACK_PAUSED;
            break;
        case PlaybackState::Prepared:
            snapshot.state = MC_PLAYBACK_PREPARED;
            break;
        case PlaybackState::Playing:
            snapshot.state = MC_PLAYBACK_PLAYING;
            break;
    }
    snapshot.position = service.GetPosition();
    snapshot.duration = service.GetDuration();
    snapshot.volume = service.GetVolume();
    snapshot.muted = service.IsMuted();
    snapshot.shuffled = service.Queue().IsShuffled();
    if (const auto track = service.GetPlaying()) {
        snapshot.has_replay_gain = track->ReplayGain().has_value();
    }
    switch (service.GetRepeatMode()) {
        case RepeatMode::None:
            snapshot.repeat = MC_PLAYBACK_REPEAT_OFF;
            break;
        case RepeatMode::Track:
            snapshot.repeat = MC_PLAYBACK_REPEAT_TRACK;
            break;
        case RepeatMode::List:
            snapshot.repeat = MC_PLAYBACK_REPEAT_LIST;
            break;
    }
    switch (stream) {
        case StreamState::Stopped:
            snapshot.stream = MC_PLAYBACK_STREAM_STOPPED;
            break;
        case StreamState::Buffering:
            snapshot.stream = MC_PLAYBACK_STREAM_BUFFERING;
            break;
        case StreamState::Buffered:
            snapshot.stream = MC_PLAYBACK_STREAM_BUFFERED;
            break;
        case StreamState::Playing:
            snapshot.stream = MC_PLAYBACK_STREAM_PLAYING;
            break;
        case StreamState::AlmostDone:
            snapshot.stream = MC_PLAYBACK_STREAM_ALMOST_DONE;
            break;
        case StreamState::Finished:
            snapshot.stream = MC_PLAYBACK_STREAM_FINISHED;
            break;
        case StreamState::Destroyed:
            snapshot.stream = MC_PLAYBACK_STREAM_DESTROYED;
            break;
        case StreamState::OpenFailed:
            snapshot.stream = MC_PLAYBACK_STREAM_OPEN_FAILED;
            break;
    }
    return MC_OK;
}

static mc_result readCurrentTrack(PlaybackService& service, mc_track_ref& track) {
    auto playing = service.GetActiveTrack(&track.library);
    if (!playing) {
        return MC_ERROR_NOT_FOUND;
    }
    track.id = playing->Id();
    return MC_OK;
}

static mc_result readCurrentMetadata(PlaybackService& service, mc_track_page& page) {
    auto playing = service.GetActiveTrack();
    if (!playing) {
        return MC_ERROR_NOT_FOUND;
    }

    /* Project the track playback loaded before publishing the change event. */
    page.names = { MC_TRACK_FIELD_TITLE, MC_TRACK_FIELD_ARTIST, MC_TRACK_FIELD_ALBUM, MC_TRACK_FIELD_DURATION,
        MC_TRACK_FIELD_GENRE, MC_TRACK_FIELD_EXTERNAL_ID, MC_TRACK_FIELD_TRACK, MC_TRACK_FIELD_DISC,
        MC_TRACK_FIELD_ALBUM_ID, MC_TRACK_FIELD_ALBUM_ARTIST, MC_TRACK_FIELD_ALBUM_ARTIST_ID,
        MC_TRACK_FIELD_VISUAL_ARTIST_ID, MC_TRACK_FIELD_VISUAL_GENRE_ID, MC_TRACK_FIELD_THUMBNAIL_ID };
    query::ProjectedTrackPage::Row row { playing->Id(), {} };
    row.replayGain = playing->ReplayGain();
    row.fields.reserve(page.names.size());
    for (const auto& field : page.names) {
        const auto value = playing->Value(field);
        if (!value.data()) {
            row.fields.emplace_back();
        }
        else {
            row.fields.push_back({ std::string(value) });
        }
    }
    page.rows.push_back(std::move(row));
    return MC_OK;
}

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

mc_result MC_CALL mc_playback_get_current_track(const mc_playback* playback, mc_track_ref** out_track) {
    if (!playback || !out_track || *out_track) {
        return MC_ERROR_INVALID_ARGUMENT;
    }

    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        mc_track_ref track {};
        const auto status = playback->WithService([&](auto& service) {
            return readCurrentTrack(service, track);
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
        const auto status = playback->WithService([&](auto& service) {
            return readCurrentMetadata(service, *page);
        });
        if (status == MC_OK) {
            page->total = page->rows.size();
            *out_page = page.release();
        }
        return status;
    });
}

mc_result MC_CALL mc_playback_get_snapshot(const mc_playback* playback, mc_playback_snapshot* snapshot) {
    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        if (!playback || !snapshot || snapshot->struct_size < sizeof(*snapshot)) {
            return MC_ERROR_INVALID_ARGUMENT;
        }

        mc_playback_snapshot result = MC_PLAYBACK_SNAPSHOT_DEFAULT;
        const auto status = playback->WithService([&](auto& service) {
            return readSnapshot(service, result);
        });
        if (status == MC_OK) {
            result.struct_size = snapshot->struct_size;
            *snapshot = result;
        }
        return status;
    });
}

mc_result MC_CALL mc_playback_control(mc_playback* playback, mc_playback_command command, double value) {
    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        if (!playback) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        if (command < MC_PLAYBACK_TOGGLE_PAUSE || command > MC_PLAYBACK_RESUME) {
            return MC_ERROR_UNSUPPORTED;
        }
        if ((command == MC_PLAYBACK_SET_POSITION || command == MC_PLAYBACK_SET_VOLUME) &&
            (!std::isfinite(value) || value < 0 || (command == MC_PLAYBACK_SET_VOLUME && value > 1)))
        {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        return playback->WithService([&](auto& service) {
            return controlPlayback(service, command, value);
        });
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
        const auto status = playback->WithService([&](auto& service) {
            return service.Queue().Snapshot(*queue, service.GetPlaybackState() == musik::core::audio::PlaybackState::Stopped ? std::nullopt : service.GetPlaying());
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

const int64_t* MC_CALL mc_play_queue_get_ids(const mc_play_queue* queue, size_t* out_count) {
    const auto* tracks = queue ? queue->tracks.get() : nullptr;
    if (out_count) {
        *out_count = tracks ? tracks->ids.size() : 0;
    }
    return tracks && !tracks->ids.empty() ? tracks->ids.data() : nullptr;
}

bool MC_CALL mc_play_queue_same_rows(const mc_play_queue* queue, const mc_play_queue* previous) {
    return queue && previous && queue->revision == previous->revision &&
        static_cast<bool>(queue->tracks) == static_cast<bool>(previous->tracks) &&
        !queue->lifetime.owner_before(previous->lifetime) && !previous->lifetime.owner_before(queue->lifetime);
}

mc_result MC_CALL mc_play_queue_get_tracks(const mc_play_queue* queue, mc_track_result** result) {
    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        if (!queue || !result || *result) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        if (!queue->tracks || !queue->tracks->library) {
            return MC_ERROR_NOT_FOUND;
        }
        *result = new mc_track_result { queue->tracks };
        return MC_OK;
    });
}

size_t MC_CALL mc_play_queue_get_current_row(const mc_play_queue* queue) {
    return queue ? queue->currentRow : SIZE_MAX;
}

bool MC_CALL mc_play_queue_is_shuffled(const mc_play_queue* queue) {
    return queue && queue->shuffled;
}

size_t MC_CALL mc_play_queue_get_retained_row(const mc_play_queue* queue) {
    return queue ? queue->retainedRow : SIZE_MAX;
}

mc_result MC_CALL mc_playback_replace_queue(mc_playback* playback, const mc_track_result* result) {
    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        if (!playback || !result) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        return playback->WithService([&](auto& service) {
            return service.Queue().Replace(*result->data, service.GetPlaying());
        });
    });
}

mc_result MC_CALL mc_playback_hot_swap_queue(mc_playback* playback, const mc_track_result* result, size_t row) {
    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        if (!playback || !result) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        return playback->WithService([&](auto& service) {
            return service.Queue().HotSwap(*result->data, row, service.GetPlaying());
        });
    });
}

mc_result MC_CALL mc_playback_insert_result(
    mc_playback* playback, const mc_track_result* result, mc_playback_track_action action) {
    if (!playback || !result ||
        (action != MC_PLAYBACK_TRACK_PREPEND && action != MC_PLAYBACK_TRACK_APPEND &&
            action != MC_PLAYBACK_TRACK_PLAY_NEXT))
    {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        return playback->WithService([&](auto& service) {
            return service.Queue().Insert(result->data->library, result->data->ids, action);
        });
    });
}

mc_result MC_CALL mc_playback_set_queue_changed_callback(
    mc_playback* playback, mc_play_queue_changed_fn callback, void* user_data) {
    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        if (!playback) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        return playback->SetQueueChangedCallback(callback, user_data);
    });
}

void MC_CALL mc_playback_destroy(mc_playback** playback) {
    if (!playback) {
        return;
    }
    delete *playback;
    *playback = nullptr;
}

mc_result MC_CALL mc_playback_set_changed_callback(mc_playback* playback, mc_playback_changed_fn callback,
    void* user_data, const mc_playback_event* events, size_t event_count) {
    if (!playback || (event_count && !events)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }

    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        std::vector<mc_playback_event> filter;
        for (size_t i = 0; i < event_count; ++i) {
            const auto event = events[i];
            if (event < MC_PLAYBACK_CHANGED_TRACK || event > MC_PLAYBACK_CHANGED_MODE) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            filter.push_back(event);
        }
        return playback->SetChangedCallback(callback, user_data, std::move(filter));
    });
}

mc_result MC_CALL mc_playback_play_result(mc_playback* playback, const mc_track_result* result, size_t row) {
    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        if (!playback || !result) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        const auto& data = *result->data;
        if (row >= data.ids.size()) {
            return MC_ERROR_NOT_FOUND;
        }
        return playback->WithService([&](auto& service) {
            return service.PlayOrderedIds(data.library, data.ids, row);
        });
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
        return playback->WithService([&](auto& service) {
            std::span<const int64_t> ids(&track->id, 1);
            if (action == MC_PLAYBACK_TRACK_PLAY_NOW) {
                return service.PlayOrderedIds(track->library, ids, 0);
            }
            return service.Queue().Insert(track->library, ids, action);
        });
    });
}

mc_result MC_CALL mc_playback_play_queue_row(mc_playback* playback, const mc_play_queue* queue, size_t row) {
    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        if (!playback || !queue) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        return playback->WithService([&](auto& service) {
            const auto status = service.Queue().ValidateRow(*queue, row);
            if (status == MC_OK) {
                service.Play(row, queue->revision);
            }
            return status;
        });
    });
}

static mc_result editQueue(mc_playback* playback, QueueEdit edit, const mc_play_queue* queue, size_t from, size_t to) {
    return musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
        if (!playback || (!queue && edit != QueueEdit::Clear)) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        return playback->WithService([&](auto& service) {
            return service.Queue().ApplyEdit(edit, queue, from, to);
        });
    });
}

mc_result MC_CALL mc_playback_queue_move(mc_playback* playback, const mc_play_queue* queue, size_t from, size_t to) {
    return editQueue(playback, QueueEdit::Move, queue, from, to);
}

mc_result MC_CALL mc_playback_queue_remove(mc_playback* playback, const mc_play_queue* queue, size_t row) {
    return editQueue(playback, QueueEdit::Remove, queue, row, 0);
}

mc_result MC_CALL mc_playback_queue_clear(mc_playback* playback) {
    return editQueue(playback, QueueEdit::Clear, nullptr, 0, 0);
}
