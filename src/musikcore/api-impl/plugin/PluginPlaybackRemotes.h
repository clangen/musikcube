#pragma once

#include <musikcore/common/DeleteDefaults.h>
#include <memory>
#include <string_view>
#include <thread>
#include <vector>
#include <musikcore/abi.h>

namespace musik { namespace core { namespace audio { class LocalPlaybackService; } } }
namespace musik { namespace core { namespace runtime { class IMessageQueue; } } }
namespace musik { namespace core { class LibraryService; } }
struct mc_context;

namespace musik { namespace core { namespace plugin {

    /* starts and stops playback remote plugins for one managed runtime session. */
    class PluginPlaybackRemotes {
    public:
        MUSIK_DELETE_COPY_AND_MOVE(PluginPlaybackRemotes);

        PluginPlaybackRemotes(mc_context& context, std::shared_ptr<LibraryService> local,
            audio::LocalPlaybackService& playback, runtime::IMessageQueue& queue);
        ~PluginPlaybackRemotes();

        void Stop();
        mc_result Reload(std::string_view pluginId);

    private:
        class Remote;

        mc_result ValidateCallingThread() const;

        mc_context& context;
        std::shared_ptr<LibraryService> local;
        audio::LocalPlaybackService& playback;
        runtime::IMessageQueue& queue;
        std::thread::id owner;
        std::vector<std::unique_ptr<Remote>> remotes;
    };

} } }
