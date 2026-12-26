#include "session.h"
#include "shared/text/encoding.h"
#include <filesystem>
#include <stdexcept>

namespace api = musik::core::api;

void PlayerSession::Open(HWND target, UINT wake) {
    window = target;
    wakeMessage = wake;

    mc_context_options options = MC_CONTEXT_OPTIONS_DEFAULT;
    options.flags = MC_CONTEXT_START_LOCAL | MC_CONTEXT_ENABLE_LOGGING;
    wchar_t dllPath[32768];
    auto module = GetModuleHandleW(L"musikcore.dll");
    auto length = module ? GetModuleFileNameW(module, dllPath, _countof(dllPath)) : 0;

    if (!length || length == _countof(dllPath)) {
        throw std::runtime_error("Unable to locate musikcore.dll");
    }

    auto pluginPath = (std::filesystem::path(dllPath).parent_path() / L"plugins").u8string();
    options.plugin_directory = pluginPath.c_str();

    options.wakeup = [](void* user) {
        // Dispatch on the window thread. Wakeups may arrive on a worker.
        auto* session = static_cast<PlayerSession*>(user);
        PostMessageW(session->window, session->wakeMessage, 0, 0);
    };

    options.wakeup_user_data = this;

    options.log = [](void* user, mc_log_level level, mc_string_view tag, mc_string_view message) {
        if (level >= MC_LOG_WARNING) {
            auto* self = static_cast<PlayerSession*>(user);
            std::wstring text;

            if (tag.length) {
                text = wtl::Wide({ tag.data, tag.length }) + L" \u2014 ";
            }

            if (message.length) {
                text += wtl::Wide({ message.data, message.length });
            }

            self->activityLog.Append(text);
        }
    };

    options.log_user_data = this;

    musikcore = std::make_unique<api::Context>(options);
    playback = std::make_unique<api::Playback>(musikcore->GetPlayback());
    indexer = std::make_unique<api::Indexer>(*musikcore);
}

void PlayerSession::Close() {
    // Stop callbacks before tearing down the objects their handlers reference.
    playbackListener.UnregisterListener();
    queueListener.UnregisterListener();
    indexerListener.UnregisterListener();
    playlistListener.UnregisterListener();

    indexer.reset();
    playback.reset();
    musikcore.reset();
}
