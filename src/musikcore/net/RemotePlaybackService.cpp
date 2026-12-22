#include "pch.hpp"
#include <musikcore/net/RemotePlaybackService.h>
#include <musikcore/library/RemoteLibraryService.h>
#include <musikcore/api-impl/sdk/library-handles.h>
#include <musikcore/library/query/util/Serialization.h>
#include <musikcore/net/ServerWebSocketProtocol.h>
#include <musikcore/debug.h>
#include <algorithm>

namespace musik { namespace core { namespace net {
    using Json = nlohmann::json;
    using namespace std::chrono_literals;

    namespace wire = server_websocket;

    constexpr char playbackRequestPrefix[] = "playback-";

    static mc_result sendPlaybackRequest(WebSocketClient& client, const char* name, Json options,
        StateVersion connectionVersion, std::string* sentId = nullptr, std::optional<std::vector<int64_t>> trackIds = std::nullopt)
    {
        static std::atomic<uint64_t> nextId { 0 };
        auto id = playbackRequestPrefix + std::to_string(nextId.fetch_add(1));
        /* allow for the envelope and up to 20 decimal characters and a comma per track. */
        const size_t bytes = 256 + options.dump().size() + (trackIds ? trackIds->size() * 21 : 0);
        const auto status = client.SendRequest(name, id, connectionVersion, bytes,
            [options = std::move(options), trackIds = std::move(trackIds)]() mutable {
                if (trackIds) {
                    options[wire::field::ids] = std::move(*trackIds);
                }
                return std::move(options);
            });
        if (sentId && status == MC_OK) {
            *sentId = std::move(id);
        }
        return status;
    }

    /* one display read can span several wire pages. only the reply for its
    current page is in the map. the SDK owns completion and cancellation. */
    struct RemotePlaybackService::MetadataRead {
        StateVersion connection;
        StateVersion queue;
        size_t offset;
        size_t count;
        std::shared_ptr<TrackListData::Page> page;
        std::stop_token stop;
        std::function<void(mc_result)> finish;
        Clock::time_point deadline;
    };

    RemotePlaybackService::RemotePlaybackService(const std::shared_ptr<library::RemoteLibraryService>& service,
        std::function<void(mc_playback_event_type)> changed, std::function<void()> queueChanged, TimeSource now)
    : service(service)
    , changed(std::move(changed))
    , queueChanged(std::move(queueChanged))
    , readClock(now) {
    }

    std::shared_ptr<RemotePlaybackService> RemotePlaybackService::Open(
        const std::shared_ptr<library::RemoteLibraryService>& service,
        std::function<void(mc_playback_event_type)> changed, std::function<void()> queueChanged, TimeSource now)
    {
        auto playback = std::shared_ptr<RemotePlaybackService>(
            new RemotePlaybackService(service, std::move(changed), std::move(queueChanged), now));
        service->ObservePlayback(playback);
        return playback;
    }

    void RemotePlaybackService::Retire() {
        decltype(this->metadataReads) reads;
        {
            std::lock_guard lock(this->mutex);
            this->status = MC_ERROR_STALE_SNAPSHOT;
            this->queue = {};
            reads.swap(this->metadataReads);
        }
        for (const auto& [id, read] : reads) {
            read->finish(MC_ERROR_STALE_SNAPSHOT);
        }
    }

    mc_playback_status RemotePlaybackService::GetStatus() const {
        std::lock_guard lock(this->mutex);
        mc_playback_status sampled = MC_PLAYBACK_STATUS_DEFAULT;
        sampled.destination = MC_PLAYBACK_DESTINATION_REMOTE;
        sampled.result = this->status;
        sampled.availability = this->status == MC_OK ? MC_PLAYBACK_READY :
            this->status == MC_ERROR_BUSY ? MC_PLAYBACK_CONNECTING : MC_PLAYBACK_UNAVAILABLE;
        return sampled;
    }

    mc_result RemotePlaybackService::GetState(mc_playback_state& output) {
        std::lock_guard lock(this->mutex);
        if (this->status != MC_OK) {
            return this->status;
        }
        output = this->playbackState;
        if (output.transport_state == MC_PLAYBACK_PLAYING) {
            output.position += std::chrono::duration<double>(this->readClock() - this->received).count();
            if (output.duration > 0) {
                output.position = std::min(output.position, output.duration);
            }
        }
        return MC_OK;
    }

    mc_result RemotePlaybackService::CurrentTrack(mc_track_ref& track) {
        std::lock_guard lock(this->mutex);
        if (this->status != MC_OK) {
            return this->status;
        }
        if (!this->track.is_object() || this->track.at(wire::field::id) == 0) {
            return MC_ERROR_NOT_FOUND;
        }
        const auto library = this->service.lock();
        if (!library) {
            return MC_ERROR_NOT_FOUND;
        }
        track.id = this->track.at(wire::field::id).get<int64_t>();
        track.library = ffi::CreateLibrary(library);
        if (!track.library || track.library->ConnectionVersion() != this->connectionVersion) {
            return MC_ERROR_STALE_SNAPSHOT;
        }
        return MC_OK;
    }

    mc_result RemotePlaybackService::CurrentMetadata(mc_track_page& page) {
        std::lock_guard lock(this->mutex);
        if (this->status != MC_OK) {
            return this->status;
        }
        if (!this->track.is_object()) {
            return MC_ERROR_NOT_FOUND;
        }
        library::query::ProjectedTrackPage result;
        auto& row = result.rows.emplace_back();
        const bool localLibrary = this->track.at(wire::field::id) != 0;
        row.id = localLibrary ? this->track.at(wire::field::id).get<int64_t>() : 0;
        for (const auto& [name, value] : this->track.items()) {
            if ((localLibrary || wire::IsDisplayField(name)) && (value.is_string() || value.is_number())) {
                result.names.push_back(name == "track_num" ? MC_TRACK_FIELD_TRACK : name);
                row.fields.push_back({ value.is_string() ? value.get<std::string>() : value.dump() });
            }
        }
        result.total = 1;
        static_cast<library::query::ProjectedTrackPage&>(page) = std::move(result);
        return MC_OK;
    }

    mc_result RemotePlaybackService::GetQueueSnapshot(mc_play_queue& output) {
        std::lock_guard lock(this->mutex);
        if (this->status != MC_OK) {
            return this->status;
        }
        if (!this->queue.tracks) {
            return MC_ERROR_BUSY;
        }
        output = this->queue;
        return MC_OK;
    }

    mc_result RemotePlaybackService::Send(const char* name, Json options, StateVersion expectedConnectionVersion, StateVersion queueVersion,
        std::optional<std::vector<int64_t>> trackIds)
    {
        auto owner = this->service.lock();
        if (!owner) {
            return MC_ERROR_IO;
        }
        std::lock_guard lock(this->mutex);
        if (this->status != MC_OK) {
            return this->status;
        }
        if ((expectedConnectionVersion != StateVersion{} && expectedConnectionVersion != this->connectionVersion) || (queueVersion != StateVersion{} && queueVersion != this->pending.queueVersion)) {
            return MC_ERROR_STALE_SNAPSHOT;
        }
        return sendPlaybackRequest(owner->WebSocketClient(),
            name, std::move(options), this->connectionVersion, nullptr, std::move(trackIds));
    }

    mc_result RemotePlaybackService::SetVolume(double volume) {
        return this->Send(wire::request::set_volume, { { wire::field::volume, volume } }, {});
    }

    mc_result RemotePlaybackService::SetPosition(double seconds) {
        return this->Send(wire::request::seek_to, { { wire::field::position, seconds } }, {});
    }

    mc_result RemotePlaybackService::Control(mc_playback_command command) {
        switch (command) {
            case MC_PLAYBACK_TOGGLE_PAUSE:
                return this->Send(wire::request::pause_or_resume, Json::object(), {});
            case MC_PLAYBACK_STOP:
                return this->Send(wire::request::stop, Json::object(), {});
            case MC_PLAYBACK_NEXT:
                return this->Send(wire::request::next, Json::object(), {});
            case MC_PLAYBACK_PREVIOUS:
                return this->Send(wire::request::previous, Json::object(), {});
            case MC_PLAYBACK_PAUSE:
                return this->Send(wire::request::pause, Json::object(), {});
            case MC_PLAYBACK_RESUME:
                return this->Send(wire::request::resume, Json::object(), {});
            case MC_PLAYBACK_TOGGLE_REPEAT:
                return this->Send(wire::request::toggle_repeat, Json::object(), {});
            case MC_PLAYBACK_TOGGLE_SHUFFLE:
                return this->Send(wire::request::toggle_shuffle, Json::object(), {});
            case MC_PLAYBACK_TOGGLE_MUTE:
                return this->Send(wire::request::toggle_mute, Json::object(), {});
            case MC_PLAYBACK_VOLUME_UP:
                return this->Send(wire::request::set_volume, { { wire::field::relative, "up" } }, {});
            case MC_PLAYBACK_VOLUME_DOWN:
                return this->Send(wire::request::set_volume, { { wire::field::relative, "down" } }, {});
            case MC_PLAYBACK_SEEK_FORWARD:
                return this->Send(wire::request::seek_relative, { { wire::field::delta, 10.0 } }, {});
            case MC_PLAYBACK_SEEK_BACK:
                return this->Send(wire::request::seek_relative, { { wire::field::delta, -10.0 } }, {});
            case MC_PLAYBACK_SEEK_FORWARD_PROPORTIONAL:
                return this->Send(wire::request::seek_relative, { { wire::field::fraction, 0.05 } }, {});
            case MC_PLAYBACK_SEEK_BACK_PROPORTIONAL:
                return this->Send(wire::request::seek_relative, { { wire::field::fraction, -0.05 } }, {});
            default:
                return MC_ERROR_INVALID_ARGUMENT;
        }
    }

    mc_result RemotePlaybackService::SendTracks(const char* name, const TrackListData& tracks, Json options) {
        if (tracks.IsMixedLibrary()) {
            return MC_ERROR_LIBRARY_MISMATCH;
        }
        if (tracks.Libraries().empty()) {
            return MC_ERROR_NOT_FOUND;
        }
        const auto& library = tracks.Libraries().front();
        /* check and send against one socket. a zero version would allow
        the command to run on whichever database is connected next. */
        const auto connection = library->ConnectionVersion();
        if (connection == StateVersion{} || library->Service() != this->service.lock()) {
            return MC_ERROR_STALE_SNAPSHOT;
        }
        if (tracks.ids.size() > wire::MaxCommandIds) {
            return MC_ERROR_REQUEST_TOO_LARGE;
        }
        return this->Send(name, std::move(options), connection, {}, tracks.ids);
    }

    mc_result RemotePlaybackService::Play(const TrackListData& tracks, size_t index) {
        return this->SendTracks(wire::request::play_tracks, tracks, { { wire::field::index, index } });
    }

    mc_result RemotePlaybackService::Insert(const TrackListData& tracks, mc_playback_track_action placement) {
        switch (placement) {
            case MC_PLAYBACK_TRACK_PLAY_NEXT:
                return this->SendTracks(wire::request::add_queue_tracks, tracks, { { wire::field::position, wire::placement::after_current } });
            case MC_PLAYBACK_TRACK_APPEND:
                return this->SendTracks(wire::request::add_queue_tracks, tracks, { { wire::field::position, wire::placement::end } });
            case MC_PLAYBACK_TRACK_PREPEND:
                return this->SendTracks(wire::request::add_queue_tracks, tracks, { { wire::field::position, wire::placement::start } });
            default:
                return MC_ERROR_INVALID_ARGUMENT;
        }
    }

    mc_result RemotePlaybackService::ReplaceQueue(const TrackListData& tracks) {
        return this->SendTracks(wire::request::replace_queue_tracks, tracks, Json::object());
    }

    mc_result RemotePlaybackService::HotSwapQueue(const TrackListData& tracks, size_t index) {
        return this->SendTracks(wire::request::replace_queue_tracks, tracks, { { wire::field::current_queue_index, index } });
    }

    mc_result RemotePlaybackService::ClearQueue() {
        return this->Send(wire::request::clear_queue, Json::object(), {});
    }

    mc_result RemotePlaybackService::SendQueueEdit(const char* action, const mc_play_queue& queue, size_t from, size_t to) {
        if (queue.lifetime.lock().get() != this) {
            return MC_ERROR_STALE_SNAPSHOT;
        }
        if (!queue.tracks || std::max(from, to) >= queue.tracks->Size()) {
            return MC_ERROR_NOT_FOUND;
        }
        Json options = { { wire::field::queue_version, queue.queueVersion.Value() }, { wire::field::index, from } };
        if (std::string_view(action) == wire::request::move_queue_entry) {
            options[wire::field::to] = to;
        }
        return this->Send(action, std::move(options), queue.connectionVersion, queue.queueVersion);
    }

    mc_result RemotePlaybackService::PlayQueueEntry(const mc_play_queue& queue, size_t index) {
        return this->SendQueueEdit(wire::request::play_at_index, queue, index, 0);
    }

    mc_result RemotePlaybackService::MoveQueueEntry(const mc_play_queue& queue, size_t from, size_t to) {
        return this->SendQueueEdit(wire::request::move_queue_entry, queue, from, to);
    }

    mc_result RemotePlaybackService::RemoveQueueEntry(const mc_play_queue& queue, size_t index) {
        return this->SendQueueEdit(wire::request::remove_queue_entry, queue, index, 0);
    }

    void RemotePlaybackService::Refresh(WebSocketClient& client) {
        if (this->overviewId.empty()) {
            if (sendPlaybackRequest(client,
                    wire::request::get_playback_overview, Json::object(), this->connectionVersion, &this->overviewId) != MC_OK)
            {
                this->status = MC_ERROR_IO;
            }
            this->overviewSent = this->readClock();
        }
    }

    bool RemotePlaybackService::UpdateQueuePosition() {
        const auto current = this->pending.current < 0 ? SIZE_MAX : static_cast<size_t>(this->pending.current);
        const auto retained = this->pending.retained < 0 ? SIZE_MAX : static_cast<size_t>(this->pending.retained);
        const bool changed = this->queue.currentIndex != current || this->queue.retainedIndex != retained ||
            this->queue.shuffled != this->pending.shuffled;
        this->queue.currentIndex = current;
        this->queue.retainedIndex = retained;
        this->queue.shuffled = this->pending.shuffled;
        return changed;
    }

    bool RemotePlaybackService::ContinueQueueRead(WebSocketClient& client) {
        if (!this->pending.localLibrary || this->pending.ids.size() == this->pending.count) {
            /* each queue version owns one immutable result. a position update can
            publish new row numbers while older snapshots keep using these IDs. */
            if (this->pending.localLibrary) {
                const auto library = this->service.lock();
                if (!library) {
                    this->status = MC_ERROR_IO;
                    return false;
                }
                auto source = ffi::CreateLibrary(library);
                if (!source || source->ConnectionVersion() != this->connectionVersion) {
                    this->status = MC_ERROR_STALE_SNAPSHOT;
                    return false;
                }
                this->queue.tracks = std::make_shared<TrackListData>(std::move(this->pending.ids), std::move(source));
            }
            else {
                /* foreign rows have positions and display metadata, but no usable library IDs. */
                auto readPage = [weak = weak_from_this(), connection = this->connectionVersion,
                    queue = this->pending.queueVersion](size_t offset, size_t count, auto page,
                    std::stop_token stop, auto finish) -> mc_result
                {
                    if (auto player = weak.lock()) {
                        auto read = std::make_shared<MetadataRead>(MetadataRead {
                            .connection = connection,
                            .queue = queue,
                            .offset = offset,
                            .count = count,
                            .page = std::move(page),
                            .stop = stop,
                            .finish = std::move(finish),
                            .deadline = player->readClock() + 8s,
                        });
                        return player->ReadQueueMetadata(read);
                    }
                    return MC_ERROR_STALE_SNAPSHOT;
                };
                this->queue.tracks = std::make_shared<TrackListData>(this->pending.count, std::move(readPage));
            }
            this->queue.lifetime = weak_from_this();
            this->queue.queueVersion = this->pending.queueVersion;
            this->queue.connectionVersion = this->connectionVersion;
            this->UpdateQueuePosition();
            return true;
        }
        const auto limit = std::min(wire::MaxPageSize, this->pending.count - this->pending.ids.size());
        if (sendPlaybackRequest(client, wire::request::query_play_queue_track_ids,
                {
                    { wire::field::queue_version, this->pending.queueVersion.Value() },
                    { wire::field::offset, this->pending.ids.size() },
                    { wire::field::limit, limit },
                },
                this->connectionVersion, &this->pageId) != MC_OK)
        {
            this->status = MC_ERROR_IO;
        }
        this->pageSent = this->readClock();
        return false;
    }

    bool RemotePlaybackService::AcceptOverview(WebSocketClient& client, const Json& data,
        std::vector<mc_playback_event_type>& events, bool& queueChanged)
    {
        mc_playback_state sample = MC_PLAYBACK_STATE_DEFAULT;
        const auto& state = data.at(wire::field::playback_state);
        if (state == wire::state::playing) {
            sample.transport_state = MC_PLAYBACK_PLAYING;
        }
        else if (state == wire::state::paused) {
            sample.transport_state = MC_PLAYBACK_PAUSED;
        }
        else if (state == wire::state::prepared) {
            sample.transport_state = MC_PLAYBACK_PREPARED;
        }
        else if (state != wire::state::stopped) {
            return false;
        }
        const auto& repeat = data.at(wire::field::repeat_mode);
        if (repeat == wire::repeat::track) {
            sample.repeat = MC_PLAYBACK_REPEAT_TRACK;
        }
        else if (repeat == wire::repeat::list) {
            sample.repeat = MC_PLAYBACK_REPEAT_LIST;
        }
        else if (repeat != wire::repeat::none) {
            return false;
        }
        sample.position = data.at(wire::field::playing_current_time).get<double>();
        sample.duration = data.at(wire::field::playing_duration).get<double>();
        sample.volume = data.at(wire::field::volume).get<double>();
        sample.stream = static_cast<mc_playback_stream_state>(data.at(wire::field::stream_state).get<uint32_t>());
        sample.has_replay_gain = data.at(wire::field::has_replay_gain).get<bool>();
        sample.shuffled = data.at(wire::field::shuffled).get<bool>();
        sample.muted = data.at(wire::field::muted).get<bool>();
        const auto& version = data.at(wire::field::queue_version);
        if (!version.is_number_unsigned()) {
            return false;
        }
        const auto queueVersion = StateVersion::FromValue(version.get<uint64_t>());
        const auto count = data.at(wire::field::track_count).get<int64_t>();
        const auto current = data.at(wire::field::play_queue_position).get<int64_t>();
        const auto retained = data.at(wire::field::current_queue_index).get<int64_t>();
        const bool localLibrary = data.at(wire::field::queue_uses_server_library).get<bool>();
        if (queueVersion == StateVersion{} || count < 0 || static_cast<uint64_t>(count) > SIZE_MAX ||
            (queueVersion == this->pending.queueVersion && static_cast<uint64_t>(count) != this->pending.count) ||
            current < -1 || current >= count || retained < -1 || retained >= count ||
            sample.stream > MC_PLAYBACK_STREAM_OPEN_FAILED || sample.volume < 0 || sample.volume > 1)
        {
            return false;
        }
        auto track = data.value(wire::field::playing_track, Json(nullptr));
        if (!track.is_object() || !track.contains(wire::field::id) || !track.at(wire::field::id).is_number_integer()) {
            track = nullptr;
        }
        const auto& old = this->playbackState;
        if (this->track != track || old.has_replay_gain != sample.has_replay_gain || this->pending.current != current ||
            this->pending.localLibrary != localLibrary)
        {
            events.push_back(MC_PLAYBACK_CHANGED_TRACK);
        }
        if (old.transport_state != sample.transport_state) {
            events.push_back(MC_PLAYBACK_CHANGED_STATE);
        }
        if (old.stream != sample.stream) {
            events.push_back(MC_PLAYBACK_CHANGED_STREAM);
        }
        if (old.position != sample.position || old.duration != sample.duration) {
            events.push_back(MC_PLAYBACK_CHANGED_POSITION);
        }
        if (old.volume != sample.volume || old.muted != sample.muted) {
            events.push_back(MC_PLAYBACK_CHANGED_VOLUME);
        }
        if (old.repeat != sample.repeat || old.shuffled != sample.shuffled) {
            events.push_back(MC_PLAYBACK_CHANGED_MODE);
        }
        this->track = std::move(track);
        this->status = MC_OK;
        this->playbackState = sample;
        this->received = this->readClock();
        if (this->pending.queueVersion != queueVersion || this->pending.localLibrary != localLibrary) {
            this->pending = {};
            this->pending.queueVersion = queueVersion;
            this->pageId.clear();
        }
        this->pending.count = static_cast<size_t>(count);
        this->pending.current = current;
        this->pending.retained = retained;
        this->pending.shuffled = sample.shuffled;
        this->pending.localLibrary = localLibrary;
        if (this->queue.tracks && this->queue.queueVersion == queueVersion &&
            (this->queue.tracks->readDisplayPage == nullptr) == localLibrary)
        {
            queueChanged = this->UpdateQueuePosition();
        }
        else {
            queueChanged = this->pageId.empty() && this->ContinueQueueRead(client);
        }
        return true;
    }

    bool RemotePlaybackService::AcceptPage(WebSocketClient& client, const Json& data) {
        this->pageId.clear();
        if (data.value(wire::field::success, true) && data.at(wire::field::queue_version).is_number_unsigned() &&
            data.at(wire::field::queue_version) == this->pending.queueVersion.Value() &&
            data.at(wire::field::offset) == this->pending.ids.size())
        {
            const auto& ids = data.at(wire::field::data);
            if (ids.is_array() && !ids.empty() && ids.size() <= wire::MaxPageSize &&
                ids.size() <= this->pending.count - this->pending.ids.size())
            {
                auto part = ids.get<std::vector<int64_t>>();
                this->pending.ids.insert(this->pending.ids.end(), part.begin(), part.end());
                return this->ContinueQueueRead(client);
            }
        }
        this->Refresh(client);
        return false;
    }

    mc_result RemotePlaybackService::ReadQueueMetadata(const std::shared_ptr<MetadataRead>& read, const Json* reply) {
        auto library = this->service.lock();
        if (!library) {
            return MC_ERROR_IO;
        }
        std::unique_lock lock(this->mutex);
        if (read->stop.stop_requested()) {
            return MC_ERROR_CANCELLED;
        }
        if (this->connectionVersion != read->connection || this->pending.queueVersion != read->queue) {
            return MC_ERROR_STALE_SNAPSHOT;
        }
        if (this->status != MC_OK) {
            return this->status;
        }

        auto& page = *read->page;
        page.total = this->pending.count;
        const auto count = std::min(read->count, page.total - std::min(read->offset, page.total));
        if (reply) {
            try {
                if (!reply->value(wire::field::success, true)) {
                    return reply->value(wire::field::error_code, static_cast<mc_result>(MC_ERROR_IO));
                }
                const auto& rows = reply->at(wire::field::data);
                if (!rows.is_array() || rows.size() != std::min(wire::MaxPageSize, count - page.rows.size()) ||
                    reply->at(wire::field::queue_version) != read->queue.Value() ||
                    reply->at(wire::field::offset) != read->offset + page.rows.size() ||
                    reply->at(wire::field::total) != page.total || reply->at(wire::field::fields) != page.names)
                {
                    return MC_ERROR_IO;
                }
                for (const auto& row : rows) {
                    auto track = library::query::serialization::ProjectedRowFromJson(row);
                    if (track.id || track.fields.size() != page.names.size()) {
                        return MC_ERROR_IO;
                    }
                    for (size_t i = 0; i < page.names.size(); ++i) {
                        if (!wire::IsDisplayField(page.names[i])) {
                            track.fields[i].clear();
                        }
                    }
                    page.rows.push_back(std::move(track));
                }
            }
            catch (const Json::exception&) {
                return MC_ERROR_IO;
            }
        }
        if (page.rows.size() == count) {
            lock.unlock();
            read->finish(MC_OK);
            return MC_OK;
        }

        std::erase_if(this->metadataReads, [](const auto& entry) { return entry.second->stop.stop_requested(); });
        if (this->metadataReads.size() >= library::RemoteLibraryService::DefaultMaxPendingQueries) {
            return MC_ERROR_QUEUE_FULL;
        }
        const Json options {
            { wire::field::queue_version, read->queue.Value() },
            { wire::field::offset, read->offset + page.rows.size() },
            { wire::field::limit, std::min(wire::MaxPageSize, count - page.rows.size()) },
            { wire::field::fields, page.names },
        };
        std::string id;
        const auto sent = sendPlaybackRequest(library->WebSocketClient(),
            wire::request::query_play_queue_tracks, options, read->connection, &id);
        if (sent == MC_OK) {
            this->metadataReads.emplace(std::move(id), read);
        }
        return sent;
    }

    bool RemotePlaybackService::IsPlaybackMessage(const Json& message) {
        const auto& type = message.at(wire::field::type);
        if (type == wire::type::broadcast) {
            const auto& name = message.at(wire::field::name);
            return name == wire::broadcast::playback_overview_changed || name == wire::broadcast::play_queue_changed;
        }
        return type == wire::type::response &&
            message.at(wire::field::id).get_ref<const std::string&>().starts_with(playbackRequestPrefix);
    }

    void RemotePlaybackService::Update(WebSocketClient& client, const Json* message) {
        std::unique_lock lock(this->mutex);
        if (this->status == MC_ERROR_STALE_SNAPSHOT) {
            return;
        }
        const auto info = client.GetConnectionInfo();
        /* the destination can be selected before its first connection attempt starts. */
        if (info.connectionVersion == StateVersion{}) {
            return;
        }
        const StateVersion connection = info.state == WebSocketClient::State::Connected ? info.connectionVersion : StateVersion{};
        const auto previous = this->status;
        const auto now = this->readClock();
        std::vector<mc_playback_event_type> events;
        bool queueChanged = false;
        const bool reconnected = this->connectionVersion != connection;
        if (reconnected) {
            this->connectionVersion = connection;
            this->queue = {};
            this->pending = {};
            this->track = {};
            this->overviewId.clear();
            this->refreshAfterReply = false;
            this->pageId.clear();
            this->status = MC_ERROR_BUSY;
        }
        if (connection == StateVersion{}) {
            this->status =
                info.state == WebSocketClient::State::Disconnected ? MC_ERROR_IO : MC_ERROR_BUSY;
        }
        else if (info.apiVersion < wire::MinimumPlaybackApiVersion) {
            this->status = MC_ERROR_UNSUPPORTED;
        }
        else if (!message) {
            if ((!this->overviewId.empty() && now - this->overviewSent > 8s) ||
                (!this->pageId.empty() && now - this->pageSent > 8s))
            {
                this->status = MC_ERROR_IO;
                this->overviewId.clear();
                this->pageId.clear();
                this->pending.queueVersion = {};
            }
            if (this->status != MC_OK || (this->playbackState.transport_state == MC_PLAYBACK_PLAYING && now - this->received >= 5s))
            {
                this->Refresh(client);
            }
        }
        else {
            const auto& msg = *message;
            const bool broadcast = msg[wire::field::type] == wire::type::broadcast;
            const bool reply = msg[wire::field::type] == wire::type::response;
            const auto& name = msg[wire::field::name];
            const auto& id = msg[wire::field::id];
            try {
                const auto& data = msg.at(wire::field::options);
                const bool overviewReply = reply && name == wire::request::get_playback_overview && id == this->overviewId;
                if (overviewReply || (broadcast && name == wire::broadcast::playback_overview_changed)) {
                    /* a full broadcast supersedes an outstanding overview reply. */
                    this->overviewId.clear();
                    if (!this->AcceptOverview(client, data, events, queueChanged)) {
                        this->status = MC_ERROR_IO;
                    }
                    if (std::exchange(this->refreshAfterReply, false)) {
                        this->Refresh(client);
                    }
                }
                else if (!data.is_object()) {
                    return;
                }
                else if (reply && name == wire::request::query_play_queue_tracks) {
                    auto next = this->metadataReads.extract(id.get_ref<const std::string&>());
                    if (next) {
                        lock.unlock();
                        const auto& read = next.mapped();
                        const auto status = ReadQueueMetadata(read, &data);
                        if (status != MC_OK) {
                            read->finish(status);
                        }
                        return;
                    }
                }
                else if (reply && name == wire::request::query_play_queue_track_ids && !this->pageId.empty() && id == this->pageId) {
                    queueChanged = this->AcceptPage(client, data);
                }
                else if ((broadcast && name == wire::broadcast::play_queue_changed) ||
                    (reply && name != wire::request::get_playback_overview && name != wire::request::query_play_queue_track_ids))
                {
                    if (reply && !data.value(wire::field::success, true)) {
                        musik::debug::warning("remote playback", "server rejected " + name.get<std::string>());
                    }
                    if (this->overviewId.empty()) {
                        this->Refresh(client);
                    }
                    else {
                        this->refreshAfterReply = true;
                    }
                }
            }
            catch (const Json::exception&) {
                this->status = MC_ERROR_IO;
            }
        }
        const bool refreshAll = reconnected || this->status != previous;
        decltype(this->metadataReads) obsolete;
        for (auto it = this->metadataReads.begin(); it != this->metadataReads.end();) {
            const auto& read = it->second;
            if (read->stop.stop_requested() || read->connection != connection ||
                read->queue != this->pending.queueVersion || this->status != MC_OK || now >= read->deadline)
            {
                obsolete.insert(this->metadataReads.extract(it++));
            }
            else {
                ++it;
            }
        }
        const auto queue = this->pending.queueVersion;
        lock.unlock();
        for (const auto& [id, read] : obsolete) {
            read->finish(read->connection != connection || read->queue != queue ? MC_ERROR_STALE_SNAPSHOT : MC_ERROR_IO);
        }
        if (refreshAll) {
            this->changed(MC_PLAYBACK_CHANGED_TARGET);
            return;
        }
        for (const auto event : events) {
            this->changed(event);
        }
        if (queueChanged) {
            this->queueChanged();
        }
    }
} } }
