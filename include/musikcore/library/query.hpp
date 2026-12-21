#ifndef MUSIKCORE_LIBRARY_QUERY_HPP
#define MUSIKCORE_LIBRARY_QUERY_HPP

#include <musikcore/library.h>
#include <musikcore/detail/error.hpp>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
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
        /** Smart playlists compute their tracks each time they open. */
        mc_playlist_kind kind = MC_PLAYLIST_MANUAL;
    };

    /**
     * A group or field comparison. Copies own independent strings and subtrees. Moves transfer
     * their storage. An empty group is incomplete. Use MatchAll() to select the entire scope.
     */
    struct Predicate {
        /** Require every rule in a nonempty group. */
        static Predicate AllOf(std::vector<Predicate> rules) {
            return { MC_PRED_ALL, {}, {}, 0, std::move(rules) };
        }

        /** Require at least one rule in a nonempty group. */
        static Predicate AnyOf(std::vector<Predicate> rules) {
            return { MC_PRED_ANY, {}, {}, 0, std::move(rules) };
        }

        /** Negate a group or a single comparison. */
        static Predicate Not(Predicate rule) {
            Predicate result;
            result.op = MC_PRED_NOT;
            result.children.push_back(std::move(rule));
            return result;
        }

        /** Match the entire scope. */
        static Predicate MatchAll() {
            return { MC_PRED_MATCH_ALL, {}, {}, 0, {} };
        }

        /** Match a nonempty text value. An empty value throws Error with MC_ERROR_INVALID_ARGUMENT. */
        static Predicate Equals(std::string key, std::string value) {
            if (value.empty()) {
                throw Error(MC_ERROR_INVALID_ARGUMENT, "A text comparison requires a value");
            }
            return { MC_PRED_EQ, std::move(key), std::move(value), 0, {} };
        }

        /** Compare a numeric field in the units specified by the schema. */
        static Predicate AtLeast(std::string key, int64_t value) {
            return { MC_PRED_GE, std::move(key), {}, value, {} };
        }

        /** Match when a field has no value. */
        static Predicate IsMissing(std::string key) {
            return { MC_PRED_IS_MISSING, std::move(key), {}, 0, {} };
        }

        /** Require a timestamp strictly before the rolling cutoff. */
        static Predicate OlderThanDays(std::string key, int64_t days) {
            return { MC_PRED_OLDER_THAN_DAYS, std::move(key), {}, days, {} };
        }

        mc_predicate_op op = MC_PRED_ALL; /**< Group or comparison. */
        std::string field; /**< Built-in key or tag: followed by the exact custom key. */
        std::string text; /**< UTF-8 text operand, otherwise empty. */
        int64_t number = 0; /**< Numeric operand in the test's units, otherwise zero. */
        std::vector<Predicate> children; /**< Immediate children in order. Empty for leaves. */
    };

    /** A reusable query. Copies duplicate the tree. Moves transfer it. */
    struct TrackPredicateQuery {
        Predicate predicate; /**< Required root. */
        mc_track_search_order order = MC_TRACK_SEARCH_ALBUM; /**< Order before limiting. */
        uint32_t maxTracks = 0; /**< Maximum tracks, or zero for no limit. */
    };

    /** A field with an owned, copyable UTF-8 key. */
    struct PredicateField {
        std::string key; /**< Stable field key. */
        mc_predicate_field_type type; /**< Identifies the applicable comparisons. */
    };

    /**
     * Available rules for a library view. Copies retain independent fields, tests and orders.
     * Moves transfer them. An absent custom key still uses the custom tag type.
     */
    struct TrackPredicateQuerySchema {
        /** Return the available comparisons for a field or an empty list for an unknown key. */
        std::vector<mc_predicate_test> TestsFor(std::string_view field) const {
            const auto type = this->TypeOf(field);
            std::vector<mc_predicate_test> result;
            for (const auto& test : this->tests) {
                if (test.type == type) {
                    result.push_back(test);
                }
            }
            return result;
        }

        /** Return a pointer into tests, valid until the vector changes, or nullptr if unavailable. */
        const mc_predicate_test* FindTest(std::string_view field, mc_predicate_op op) const noexcept {
            const auto type = this->TypeOf(field);
            for (const auto& test : this->tests) {
                if (test.type == type && test.op == op) {
                    return &test;
                }
            }
            return nullptr;
        }

        std::vector<PredicateField> fields; /**< Built-ins and visible custom tags. */
        mc_predicate_field_type customTagType = MC_PRED_FIELD_TEXT; /**< Type of custom tags. */
        std::vector<mc_predicate_test> tests; /**< Supported leaf comparisons. */
        std::vector<mc_track_search_order> orders; /**< Default order first. */

    private:
        std::optional<mc_predicate_field_type> TypeOf(std::string_view key) const noexcept {
            constexpr std::string_view prefix = "tag:";
            if (key.size() > prefix.size() && key.substr(0, prefix.size()) == prefix &&
                key.find('\0') == std::string_view::npos)
            {
                return this->customTagType;
            }
            for (const auto& field : this->fields) {
                if (field.key == key) {
                    return field.type;
                }
            }
            return std::nullopt;
        }
    };

    /** Owned snapshot for editing. Copies duplicate the name and tree. Moves transfer them. */
    struct SmartPlaylistDefinition {
        PlaylistEntry entry {}; /**< Playlist identity, name and owner. */
        TrackPredicateQuery query; /**< Saved query. */
        uint64_t revision = 0; /**< Positive revision to pass to UpdateSmartPlaylist(). */
    };

    /** Receives the owned schema. The diagnostic is valid only during the callback. */
    using TrackPredicateQuerySchemaCompletion =
        std::function<void(mc_result status, TrackPredicateQuerySchema schema, std::string_view diagnostic)>;

    /** Receives the owned definition. The diagnostic is valid only during the callback. */
    using SmartPlaylistDefinitionCompletion =
        std::function<void(mc_result status, SmartPlaylistDefinition definition, std::string_view diagnostic)>;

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
