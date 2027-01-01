#include "server.h"
#include "shared/text/encoding.h"
#include <algorithm>

const Server* FindServer(const Servers& profiles, LibraryId id) {
    for (const auto& profile : profiles) {
        if (profile.id == id) {
            return &profile;
        }
    }

    return nullptr;
}

std::wstring ValidateServers(const Servers& profiles) {
    for (auto it = profiles.begin(); it != profiles.end(); ++it) {
        if ((!it->connectLocal && it->host.empty()) || it->websocketPort <= 0 || it->websocketPort > UINT16_MAX || it->httpPort <= 0 ||
            it->httpPort > UINT16_MAX)
        {
            return L"Enter a host and ports from 1 to 65535.";
        }

        if (it->transcodeMode > MC_REMOTE_TRANSCODE_ALWAYS || it->encoder > MC_REMOTE_TRANSCODER_AAC || !it->bitrate ||
            it->bitrate > 9998)
        {
            return L"Invalid streaming options.";
        }

        const auto title = wtl::Wide(it->Title());
        for (auto prior = profiles.begin(); prior != it; ++prior) {
            if (CompareStringOrdinal(title.c_str(), -1, wtl::Wide(prior->Title()).c_str(), -1, TRUE) == CSTR_EQUAL) {
                return L"Connection names must be unique.";
            }
        }
    }

    return {};
}
