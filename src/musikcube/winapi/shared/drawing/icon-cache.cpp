#include "icon-cache.h"
#include "theme/theme.h"
#include <filesystem>
#include <map>
#include <string>
#include <tuple>

namespace wtl {
    namespace {
        struct IconCache {
            std::map<std::tuple<std::wstring, int, std::filesystem::path, std::wstring>, HICON> handles;

            ~IconCache() {
                for (const auto& entry : this->handles) {
                    if (entry.second) {
                        DestroyIcon(entry.second);
                    }
                }
            }
        };
    }

    HICON LoadThemedIcon(const wchar_t* name, int size, bool selectedTab) {
        static IconCache cache;

        if (size <= 0) {
            return nullptr;
        }

        const auto& palette = Theme::Current();
        const auto suffix = selectedTab ? palette.selectedTabIconSuffix : std::wstring {};
        auto [entry, inserted] =
            cache.handles.try_emplace(std::make_tuple(std::wstring(name), size, palette.icons, suffix), nullptr);
        if (inserted) {
            const auto load = [&](const std::filesystem::path& directory, const std::wstring& variant) -> HICON {
                if (directory.empty()) {
                    return nullptr;
                }

                const auto path = directory / (name + variant + L".ico");

                return static_cast<HICON>(LoadImageW(nullptr, path.c_str(), IMAGE_ICON, size, size, LR_LOADFROMFILE));
            };

            auto& icon = entry->second;

            if (!suffix.empty()) {
                icon = load(palette.icons, suffix);
            }

            if (!icon) {
                icon = load(palette.icons, {});
            }

            if (!icon && palette.icons != Theme::FallbackIcons()) {
                icon = load(Theme::FallbackIcons(), {});
            }
        }

        return entry->second;
    }
}
