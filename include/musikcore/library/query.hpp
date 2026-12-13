#ifndef MUSIKCORE_LIBRARY_QUERY_HPP
#define MUSIKCORE_LIBRARY_QUERY_HPP

#include <musikcore/library.h>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace musik { namespace core { namespace api {
    /** @addtogroup cpp_library
     * @{
     */

    class TrackPage;
    class TrackList;

    /**
     * Retain a field and its opaque category key for later queries. The field view must remain
     * valid through submission.
     */
    struct CategorySelection {
        std::string_view field;
        int64_t key;
    };

    /**
     * Select tracks by text and category values. Text and field views must remain valid through
     * submission. Accepted requests copy them. Embedded NULs cause MC_ERROR_INVALID_ARGUMENT.
     */
    struct LibraryFilter {
        std::string_view trackFilter;
        mc_track_search_mode trackMatchMode = MC_TRACK_SEARCH_SUBSTRING;
        std::vector<CategorySelection> selections;
    };

    /** Project one page and its total; use TrackSearch for a stable result. */
    struct TrackQuery {
        LibraryFilter filter;
        std::vector<std::string_view> fields;
        size_t offset = 0;
        size_t limit = 0;
    };

    /** The callback owns its page; the error message is valid only until it returns. */
    using TrackQueryCompletion = std::function<void(mc_result status, TrackPage page, std::string_view diagnostic)>;

    /**
     * Selects text matching and sort order for OpenTrackSearch. Use it to open a stable result
     * across titles, albums, artists, or genres before paging metadata. Copyable and movable;
     * caller-owned text must remain alive through submission.
     */
    struct TrackSearch {
        LibraryFilter filter;
        mc_track_search_order order = MC_TRACK_SEARCH_ALBUM;
    };

    /**
     * Chooses result positions and metadata fields for TrackList::Read. Use a range to load only the
     * rows a list needs; zero limit uses the context default. Copyable and movable; caller-owned
     * field strings must remain alive through submission.
     */
    struct TrackRange {
        size_t offset = 0;
        size_t limit = 0;
        std::vector<std::string_view> fields = { MC_TRACK_FIELD_TITLE, MC_TRACK_FIELD_ARTIST, MC_TRACK_FIELD_ALBUM,
            MC_TRACK_FIELD_DURATION };
    };

    /**
     * Receives ownership of the stable result. The diagnostic string is valid only during this
     * callback, which runs when the Context dispatches.
     */
    using TrackSearchCompletion =
        std::function<void(mc_result status, TrackList result, std::string_view diagnostic)>;

    using LibraryCompletion = std::function<void(mc_result status, std::string_view diagnostic)>;

    /**
     * Playlist ID and name returned by ListPlaylists. Keep entries for menus or later operations
     * after the callback returns; IDs belong to the source library. Copyable and movable, owning
     * the UTF-8 name.
     */
    struct PlaylistEntry {
        int64_t id;
        std::string name;
        /** No owner means global; zero means ordinary files. */
        std::optional<int32_t> sourceId;
    };

    /**
     * List callbacks receive owned names/entries; write callbacks receive an ID. Both report
     * status and a diagnostic valid only during the callback.
     */
    using PlaylistListCompletion =
        std::function<void(mc_result status, std::vector<PlaylistEntry> playlists, std::string_view diagnostic)>;
    using PlaylistWriteCompletion = std::function<void(mc_result status, int64_t id, std::string_view diagnostic)>;

    /** Owns the category name and field-scoped key. Copyable and movable. */
    struct CategoryEntry {
        int64_t key;
        std::string value;
    };


    /** A library source and its owned UTF-8 display label. ID zero identifies ordinary files. */
    struct SourceEntry {
        int32_t id;
        std::string label;
    };

    using SourceListCompletion =
        std::function<void(mc_result status, std::vector<SourceEntry> sources, std::string_view diagnostic)>;
    /** Filter category names in one field and request a bounded page. */
    struct CategoryNameQuery {
        std::string_view field;
        std::string_view nameFilter;
        mc_track_search_mode nameMatchMode = MC_TRACK_SEARCH_SUBSTRING;
        std::optional<int64_t> anchorKey;
        size_t offset = 0;
        size_t limit = MC_CATEGORY_QUERY_DEFAULT_LIMIT;
    };
    /** List values for one field related to the supplied library filter. */
    struct RelatedCategoriesQuery {
        std::string_view field;
        std::string_view nameFilter;
        LibraryFilter filter;
        std::optional<int64_t> anchorKey;
        size_t offset = 0;
        size_t limit = MC_CATEGORY_QUERY_DEFAULT_LIMIT;
    };
    /** Own one page, its total, and an optional full-result anchor position. */
    struct CategoryPage {
        std::vector<CategoryEntry> entries;
        size_t total = 0;
        std::optional<size_t> anchorIndex;
    };
    using CategoryPageCompletion =
        std::function<void(mc_result status, CategoryPage page, std::string_view diagnostic)>;

    using CategoryFieldsCompletion =
        std::function<void(mc_result status, std::vector<std::string> fields, std::string_view diagnostic)>;

    /** @} */
}}}

#endif
