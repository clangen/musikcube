#pragma once

#include "controls/list-view-model.h"
#include <algorithm>
#include <iterator>
#include <string>
#include <vector>

/* keep the sample data in the executable. selecting a different row only
updates the preview controls, so this demo needs no engine or media files. */
class SampleLibrary : public wtl::ListViewModel {
public:
    enum class Source { All, Favorites, ShortTracks, LongTracks };
    enum Column { Number, Title, Artist, Album, Time };

    struct Track {
        const wchar_t* title;
        const wchar_t* artist;
        const wchar_t* album;
        const wchar_t* genre;
        int seconds;
        bool favorite = false;
    };

    static std::wstring Clock(int seconds) {
        return std::to_wstring(seconds / 60) + (seconds % 60 < 10 ? L":0" : L":") + std::to_wstring(seconds % 60);
    }

    int Count() const override { return static_cast<int>(this->visible.size()); }

    Track& At(int row) { return this->tracks[this->visible[row]]; }

    std::wstring Text(int row, int column) const override {
        const auto& track = this->tracks[this->visible[row]];
        switch (column) {
            case Number:
                return std::to_wstring(row + 1);
            case Title:
                return track.title;
            case Artist:
                return track.artist;
            case Album:
                return track.album;
            case Time:
                return Clock(track.seconds);
            default:
                return {};
        }
    }

    std::vector<std::wstring> Values(const wchar_t* Track::* field) const {
        std::vector<std::wstring> values;
        for (const auto& track : this->tracks) {
            values.emplace_back(track.*field);
        }
        std::sort(values.begin(), values.end());
        values.erase(std::unique(values.begin(), values.end()), values.end());
        return values;
    }

    void Filter(Source source, const std::wstring& genre, const std::wstring& artist, const std::wstring& album,
        const wchar_t* query) {
        const auto matches = [query](const wchar_t* value) {
            return FindNLSStringEx(LOCALE_NAME_USER_DEFAULT, FIND_FROMSTART | NORM_IGNORECASE, value, -1, query, -1,
                       nullptr, nullptr, nullptr, 0) >= 0;
        };

        this->visible.clear();
        for (int i = 0; i < static_cast<int>(std::size(this->tracks)); ++i) {
            const auto& track = this->tracks[i];
            if ((source == Source::Favorites && !track.favorite) ||
                (source == Source::ShortTracks && track.seconds >= 180) ||
                (source == Source::LongTracks && track.seconds < 300))
            {
                continue;
            }
            if ((!genre.empty() && genre != track.genre) || (!artist.empty() && artist != track.artist) ||
                (!album.empty() && album != track.album))
            {
                continue;
            }
            if (!*query || matches(track.title) || matches(track.artist) || matches(track.album)) {
                this->visible.push_back(i);
            }
        }
    }

private:
    std::vector<int> visible;
    std::vector<Track> tracks = {
        { L"First Light", L"North Window", L"Blue Hour", L"Ambient", 232, true },
        { L"Coastal Road", L"North Window", L"Blue Hour", L"Ambient", 308 },
        { L"Slow Tide", L"North Window", L"Blue Hour", L"Ambient", 173 },
        { L"Counterpoint", L"Elena Park", L"Small Hours", L"Jazz", 268 },
        { L"After the Rain", L"Elena Park", L"Small Hours", L"Jazz", 375, true },
        { L"Last Table", L"Elena Park", L"Small Hours", L"Jazz", 218 },
        { L"Paper Planes", L"Silver Line", L"Open City", L"Indie", 149 },
        { L"The Long Way Home", L"Silver Line", L"Open City", L"Indie", 251, true },
        { L"Platform 12", L"Silver Line", L"Open City", L"Indie", 195 },
        { L"Halftone", L"Glass Relay", L"Overprint", L"Electronic", 314 },
        { L"Night Service", L"Glass Relay", L"Overprint", L"Electronic", 284 },
        { L"White Lines", L"Glass Relay", L"Overprint", L"Electronic", 161, true },
        { L"Shorebirds", L"The Pines", L"Headlands", L"Folk", 172 },
        { L"High Water", L"The Pines", L"Headlands", L"Folk", 183 },
        { L"Old Bridge", L"The Pines", L"Headlands", L"Folk", 221, true },
        { L"Orbit", L"Aster Quartet", L"Parallax", L"Classical", 441 },
        { L"Daybreak", L"Aster Quartet", L"Parallax", L"Classical", 284 },
        { L"Long Shadows", L"Aster Quartet", L"Parallax", L"Classical", 379, true },
    };
};
