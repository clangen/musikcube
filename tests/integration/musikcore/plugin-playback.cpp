#include "CoreRuntime.h"

#include <musikcore/audio/GaplessTransport.h>
#include <musikcore/audio/Outputs.h>
#include <musikcore/output.hpp>
#include <musikcore/playback.hpp>
#include <musikcore/visualizer.hpp>
#include <musikcore/support/SettingKeys.h>
#include <musikcore/support/Settings.h>

#include <chrono>
#include <cstdio>
#include <string_view>
#include <future>

namespace {
    using namespace musik::core;
    using namespace musik::core::audio;
    using namespace std::chrono_literals;
    using State = musik::core::audio::PlaybackState;

    constexpr char unavailableOutput[] = "Unavailable test output";
    constexpr std::string_view nullOutput = "Null Output";

    bool startPlayback(GaplessTransport& transport, const char* media) {
        std::promise<void> started;
        auto ready = started.get_future();
        auto connection = transport.StreamEvent.Subscribe([&](StreamState state, const std::string&, auto) {
            if (state == StreamState::Playing) {
                started.set_value();
            }
        });
        transport.Start(media, ITransport::Gain {}, ITransport::StartMode::Immediate);
        return ready.wait_for(5s) == std::future_status::ready;
    }

    bool reloadDuringPlayback(api::Context& context, const char* media) {
        if (!api::ListVisualizers(context).empty() || api::ShowVisualizer(context, 0) != MC_ERROR_NOT_FOUND ||
            api::HideVisualizer(context) != MC_ERROR_NOT_FOUND)
        {
            std::fputs("An empty visualizer registry did not return empty results\n", stderr);
            return false;
        }

        const auto output = api::ReadOutputConfiguration(context);
        if (output.drivers.size() != 1 || output.drivers.front() != nullOutput ||
            output.selectedDriver != nullOutput)
        {
            std::fputs("Expected only the headless output plugin\n", stderr);
            return false;
        }

        if (api::SelectOutputDriver(context, nullOutput) != MC_OK ||
            api::SelectOutputDriver(context, unavailableOutput) != MC_ERROR_NOT_FOUND ||
            api::SelectOutputDevice(context, unavailableOutput, {}) != MC_ERROR_NOT_FOUND)
        {
            std::fputs("Output selection accepted an unavailable driver\n", stderr);
            return false;
        }

        if (api::SetOutputTransport(MC_OUTPUT_CROSSFADE) != MC_OK ||
            api::ReadOutputConfiguration(context).transport != MC_OUTPUT_CROSSFADE ||
            api::SetOutputTransport(MC_OUTPUT_GAPLESS) != MC_OK ||
            api::ReadOutputConfiguration(context).transport != MC_OUTPUT_GAPLESS)
        {
            std::fputs("Output configuration did not preserve the selected transport\n", stderr);
            return false;
        }

        GaplessTransport transport;
        if (api::SetPreamp(3.5) != MC_OK || api::SetReplayGain(MC_REPLAY_GAIN_ALBUM) != MC_OK) {
            std::fputs("Could not configure playback gain\n", stderr);
            return false;
        }
        const auto gain = api::ReadPlaybackGainSettings();
        if (api::SetPreamp(21.0) != MC_ERROR_INVALID_ARGUMENT ||
            gain.preamp_db != 3.5 || gain.replay_gain != MC_REPLAY_GAIN_ALBUM ||
            api::ReadPlaybackGainSettings().preamp_db != gain.preamp_db)
        {
            std::fputs("Playback gain did not round trip or reject an invalid value\n", stderr);
            return false;
        }

        if (!startPlayback(transport, media)) {
            std::fputs("Playback did not start with the headless output\n", stderr);
            return false;
        }

        /* Reload the output while a decoder worker still owns buffers. */
        const auto prefs = Settings::ForComponent(prefs::components::Playback);
        prefs->SetString(prefs::keys::OutputPlugin, unavailableOutput);
        transport.ReloadOutput();
        if (transport.GetPlaybackState() != State::Stopped ||
            api::ReadOutputConfiguration(context).selectedDriver != nullOutput)
        {
            std::fputs("Reload did not stop playback and select the fallback output\n", stderr);
            return false;
        }

        if (!startPlayback(transport, media)) {
            std::fputs("Playback did not restart on the fallback output\n", stderr);
            return false;
        }
        return true;
    }
}

int main(int argc, char** argv) {
    if (argc != 2) {
        return 1;
    }

    /* output discovery must also work while the plugin service is offline. */
    if (!musik::core::audio::outputs::GetAllOutputs().empty()) {
        std::fputs("Found output plugins before startup\n", stderr);
        return 1;
    }

    {
        CoreRuntime runtime;
        if (!reloadDuringPlayback(runtime.Engine(), argv[1])) {
            return 1;
        }
    }

    if (!musik::core::audio::outputs::GetAllOutputs().empty()) {
        std::fputs("Found output plugins after shutdown\n", stderr);
        return 1;
    }
    return 0;
}
