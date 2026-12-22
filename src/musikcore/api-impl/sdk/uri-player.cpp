#include "uri-player.h"
#include <musikcore/api-impl/common/error.h>
#include <musikcore/audio/Outputs.h>
#include <musikcore/audio/PlaybackWorkers.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <mutex>
#include <string>

namespace musik { namespace core { namespace ffi {
    namespace {
        /* file URIs require decoding before the regular-file fallback. provider
        URIs keep their spelling; library URIs containing credentials belong to track APIs. */
        mc_result normalizeUri(const char* path, std::string& uri) {
            uri.assign(path);
            const auto colon = uri.find(':');
            std::string scheme = uri.substr(0, colon);
            std::transform(scheme.begin(), scheme.end(), scheme.begin(), [](unsigned char c) {
                return std::tolower(c);
            });
            if (scheme == "musikcore") {
                return MC_ERROR_UNSUPPORTED;
            }
            if (scheme != "file" || colon == std::string::npos) {
                return MC_OK;
            }
            if (uri.substr(colon, 3) != "://") {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            const auto start = uri.find('/', colon + 3);
            if (start == std::string::npos ||
                (start != colon + 3 && uri.substr(colon + 3, start - colon - 3) != "localhost")) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            std::string decoded;
            for (size_t i = start; i < uri.size(); ++i) {
                unsigned char value = uri[i];
                if (value == '?' || value == '#') {
                    return MC_ERROR_INVALID_ARGUMENT;
                }
                if (value == '%') {
                    const auto hex = [](unsigned char c) -> int {
                        if (c >= '0' && c <= '9') {
                            return c - '0';
                        }
                        if (c >= 'a' && c <= 'f') {
                            return c - 'a' + 10;
                        }
                        if (c >= 'A' && c <= 'F') {
                            return c - 'A' + 10;
                        }
                        return -1;
                    };
                    if (i + 2 >= uri.size() || hex(uri[i + 1]) < 0 || hex(uri[i + 2]) < 0) {
                        return MC_ERROR_INVALID_ARGUMENT;
                    }
                    value = (unsigned char) (hex(uri[i + 1]) * 16 + hex(uri[i + 2]));
                    i += 2;
                    if (!value) {
                        return MC_ERROR_INVALID_ARGUMENT;
                    }
                }
                decoded.push_back((char) value);
            }
#ifdef WIN32
            if (decoded.size() > 2 && decoded[0] == '/' && decoded[2] == ':') {
                decoded.erase(0, 1);
            }
#endif
            uri = std::move(decoded);
            return MC_OK;
        }

    }

    UriPlayer::UriPlayer(std::shared_ptr<runtime::IMessageQueue> queue)
    : queue(std::move(queue))
    , output(audio::outputs::SelectedOutput()) {
        if (this->queue) {
            this->queue->Register(this);
        }
    }

    UriPlayer::~UriPlayer() { this->Shutdown(); }

    mc_result UriPlayer::Close() {
        if (this->delivering) {
            return MC_ERROR_BUSY;
        }
        this->Shutdown();
        return MC_OK;
    }

    void UriPlayer::Shutdown() {
        if (!this->active.exchange(false)) {
            return;
        }
        /* workers can still publish their final state while joining. */
        this->workers.Close();
        this->track.reset();
        this->output.reset();
        if (this->queue) {
            this->queue->Unregister(this);
        }
    }

    mc_result UriPlayer::Play(const char* path) {
        if (!this->IsActive()) {
            return MC_ERROR_NOT_FOUND;
        }
        std::string uri;
        const auto normalized = normalizeUri(path, uri);
        if (normalized != MC_OK) {
            return normalized;
        }
        std::lock_guard lock(this->mutex);
        this->StopTrack();
        if (this->output->Resume() == MC_OK) {
            /* publish the selection before a fast open can report failure. */
            this->track = this->workers.Start(std::make_unique<audio::Player>(
                uri, this->output, audio::Player::Drain::No, static_cast<audio::Player::EventListener&>(*this), audio::Player::Gain {}));
            this->state = MC_PLAYER_BUFFERING;
            this->track->Play();
        }
        else {
            this->state = MC_PLAYER_FAILED;
        }
        this->Notify();
        return MC_OK;
    }

    mc_result UriPlayer::Control(PlayerCommand command, double value) {
        if (!this->IsActive()) {
            return MC_ERROR_NOT_FOUND;
        }
        std::lock_guard lock(this->mutex);
        switch (command) {
            case PlayerCommand::Pause:
            case PlayerCommand::Resume: {
                if (!this->track) {
                    return MC_ERROR_NOT_FOUND;
                }
                const bool pause = command == PlayerCommand::Pause;
                const auto result = pause ? this->output->Pause() : this->output->Resume();
                if (result != MC_OK) {
                    return result;
                }
                this->state = pause ? MC_PLAYER_PAUSED : MC_PLAYER_PLAYING;
            }
            break;
            case PlayerCommand::Stop:
                this->StopTrack();
                break;
            case PlayerCommand::Seek:
                if (!this->track) {
                    return MC_ERROR_NOT_FOUND;
                }
                if (this->track->GetStreamState() == musik::core::audio::StreamState::Buffering) {
                    return MC_ERROR_BUSY;
                }
                if (!this->track->SetPosition(value)) {
                    return MC_ERROR_NOT_FOUND;
                }
                this->state = MC_PLAYER_PLAYING;
                break;
            case PlayerCommand::Volume:
                this->output->SetVolume(value);
                break;
        }
        this->Notify();
        return MC_OK;
    }

    mc_result UriPlayer::Snapshot(mc_player_snapshot& result) const {
        if (!this->IsActive()) {
            return MC_ERROR_NOT_FOUND;
        }
        std::lock_guard lock(this->mutex);
        result.state = this->state;
        result.position = this->track ? this->track->GetPosition() : 0.0;
        result.duration = this->track ? this->track->GetDuration() : -1.0;
        result.volume = this->output->GetVolume();
        return MC_OK;
    }

    mc_result UriPlayer::Subscribe(mc_player_changed_fn callback, void* data, mc_subscription** out) {
        if (!this->IsActive()) return MC_ERROR_NOT_FOUND;
        if (!this->queue) return MC_ERROR_UNSUPPORTED;
        return register_listener(this->subscribers, callback, data, out);
    }

    void UriPlayer::ProcessMessage(runtime::IMessage&) {
        auto listeners = [&] {
            std::lock_guard lock(this->mutex);
            return std::exchange(this->pending, {});
        }();
        if (listeners && *listeners && this->active.load()) {
            mc_player_event event {
                .struct_size = sizeof(mc_player_event),
                .type = MC_PLAYER_STATE_CHANGED,
                .payload = {
                    .snapshot = MC_PLAYER_SNAPSHOT_DEFAULT,
                },
            };
            this->Snapshot(event.payload.snapshot);
            this->delivering = true;
            (*listeners)(&event);
            this->delivering = false;
        }
    }

    void UriPlayer::StopTrack() {
        if (this->track) {
            this->track->RequestStop();
            this->track.reset();
        }
        this->output->Stop();
        this->state = MC_PLAYER_STOPPED;
    }

    void UriPlayer::OnPlayerBuffered(audio::Player* sender) {
        std::lock_guard lock(this->mutex);
        if (sender == this->track.get()) {
            /* duration becomes available even if the listener paused during open. */
            this->Notify();
        }
    }

    void UriPlayer::OnPlayerStarted(audio::Player* sender) {
        std::lock_guard lock(this->mutex);
        if (sender == this->track.get() && this->state == MC_PLAYER_BUFFERING) {
            this->state = MC_PLAYER_PLAYING;
            this->Notify();
        }
    }

    void UriPlayer::OnPlayerFinished(audio::Player* sender) {
        this->Finish(sender, MC_PLAYER_FINISHED);
    }

    void UriPlayer::OnPlayerFailed(audio::Player* sender, audio::StreamState) {
        this->Finish(sender, MC_PLAYER_FAILED);
    }

    void UriPlayer::Finish(audio::Player* sender, mc_player_state terminal) {
        std::lock_guard lock(this->mutex);
        if (sender == this->track.get()) {
            this->track.reset();
            this->state = terminal;
            this->Notify();
        }
    }

    void UriPlayer::Notify() {
        if (!this->queue || !this->active.load()) {
            return;
        }
        /* apps can wait for a wakeup and read the snapshot without a listener. */
        if (!this->pending) {
            this->queue->Post(runtime::Message::Create(this, Changed));
        }
        /* a listener added later should only hear about the next change. */
        this->pending = this->subscribers.Capture();
    }
} } }
