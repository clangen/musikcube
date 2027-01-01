#ifndef MUSIKCORE_LIBRARY_TRACKS_HPP
#define MUSIKCORE_LIBRARY_TRACKS_HPP

#include <musikcore/detail/async.hpp>
#include <musikcore/detail/duration.hpp>
#include <musikcore/library/query.hpp>
#include <charconv>
#include <chrono>
#include <deque>

namespace musik { namespace core { namespace api {
    /** @addtogroup cpp_library
     * @{
     */

    /**
     * Metadata for one track. Copies share the page that owns its strings. Keep a Track or its
     * TrackPage alive while using returned string views.
     */
    class Track {
    public:
        Track(const Track& other) = default;
        Track& operator=(const Track& other) = default;
        Track(Track&& other) noexcept = default;
        Track& operator=(Track&& other) noexcept = default;
        int64_t Id() const noexcept { return mc_track_page_get_id(page.get(), trackIndex); }
        explicit operator bool() const noexcept { return trackIndex < mc_track_page_get_count(page.get()); }

        /** Missing fields have null data. An explicit empty value has non-null data. */
        std::string_view Title() const noexcept { return Value(MC_TRACK_FIELD_TITLE); }
        std::string_view Artist() const noexcept { return Value(MC_TRACK_FIELD_ARTIST); }
        std::string_view Album() const noexcept { return Value(MC_TRACK_FIELD_ALBUM); }
        std::string_view AlbumArtist() const noexcept { return Value(MC_TRACK_FIELD_ALBUM_ARTIST); }
        std::string_view Genre() const noexcept { return Value(MC_TRACK_FIELD_GENRE); }
        std::string_view Filename() const noexcept { return Value(MC_TRACK_FIELD_FILENAME); }
        std::optional<int64_t> TrackNumber() const noexcept { return Number(MC_TRACK_FIELD_TRACK); }
        std::optional<int64_t> DiscNumber() const noexcept { return Number(MC_TRACK_FIELD_DISC); }
        std::optional<mc_replay_gain_values> ReplayGain() const noexcept {
            mc_replay_gain_values gain = MC_REPLAY_GAIN_VALUES_DEFAULT;
            if (mc_track_page_get_replay_gain(page.get(), trackIndex, &gain) != MC_OK) {
                return std::nullopt;
            }
            return gain;
        }

        std::optional<int64_t> Rating() const noexcept { return Number(MC_TRACK_FIELD_RATING); }

        /** Seconds as stored in the library, including a fractional part when available. */
        std::optional<std::chrono::duration<double>> Duration() const {
            return detail::parseDuration(Value(MC_TRACK_FIELD_DURATION));
        }

        std::string_view Value(std::string_view key, size_t index = 0) const noexcept {
            return AsStringView(mc_track_page_get_string_at(page.get(), trackIndex, FieldIndex(key), index));
        }

        /** The vector owns its elements, not the string bytes. Keep the page or Track alive. */
        std::vector<std::string_view> Values(std::string_view key) const {
            const auto field = FieldIndex(key);
            const auto count = mc_track_page_get_value_count(page.get(), trackIndex, field);
            std::vector<std::string_view> result;
            result.reserve(count);
            for (size_t index = 0; index < count; ++index) {
                result.push_back(AsStringView(mc_track_page_get_string_at(page.get(), trackIndex, field, index)));
            }
            return result;
        }

        /**
         * True only for the same index in the same retained metadata page, not merely matching
         * IDs or values. Use to recognize repeated delivery.
         */
        bool SameSnapshot(const Track& other) const noexcept {
            return this->page == other.page && this->trackIndex == other.trackIndex;
        }

    private:
        friend class TrackPage;

        Track(std::shared_ptr<mc_track_page> page, size_t trackIndex) noexcept
        : page(std::move(page))
        , trackIndex(trackIndex) {}

        size_t FieldIndex(std::string_view key) const noexcept {
            const auto count = mc_track_page_get_field_count(page.get());
            for (size_t index = 0; index < count; ++index) {
                if (AsStringView(mc_track_page_get_field_name(page.get(), index)) == key) {
                    return index;
                }
            }
            return count;
        }

        std::optional<int64_t> Number(std::string_view key) const noexcept {
            const auto text = Value(key);
            if (text.empty()) {
                return std::nullopt;
            }
            int64_t result = 0;
            const auto end = text.data() + text.size();
            const auto parsed = std::from_chars(text.data(), end, result);
            if (parsed.ec != std::errc {} || parsed.ptr != end) {
                return std::nullopt;
            }
            return result;
        }

        std::shared_ptr<mc_track_page> page;
        size_t trackIndex;
    };

    /**
     * Owns a batch of metadata returned by Library::QueryTracks, TrackList::Read, or TrackRef::Read. Use track and
     * field indices for indexed reads, or Track() for a named-field Track. Move-only; moving
     * leaves the source empty. Tracks share the page's storage and can keep it alive after this
     * wrapper is released.
     */
    class TrackPage {
    public:
        TrackPage() = default;
        /** Takes ownership of a page returned by the C ABI. */
        explicit TrackPage(mc_track_page* page) {
            if (page) {
                this->page = std::shared_ptr<mc_track_page>(page, Destroy {});
            }
        }

        TrackPage(const TrackPage& other) = delete;
        TrackPage& operator=(const TrackPage& other) = delete;
        TrackPage(TrackPage&& other) noexcept = default;
        TrackPage& operator=(TrackPage&& other) noexcept = default;

        explicit operator bool() const noexcept { return static_cast<bool>(page); }
        size_t Size() const noexcept { return mc_track_page_get_count(page.get()); }
        size_t Total() const noexcept { return mc_track_page_get_total(page.get()); }
        int64_t Id(size_t trackIndex) const noexcept { return mc_track_page_get_id(page.get(), trackIndex); }
        size_t FieldCount() const noexcept { return mc_track_page_get_field_count(page.get()); }
        api::Track Track(size_t trackIndex) const& noexcept { return api::Track(page, trackIndex); }
        api::Track Track(size_t trackIndex) const&& = delete;
        size_t ValueCount(size_t trackIndex, size_t field) const noexcept {
            return mc_track_page_get_value_count(page.get(), trackIndex, field);
        }

        /**
         * Views do not retain storage; keep a page or Track owner alive. Missing values have
         * null data.
         */
        std::string_view FieldName(size_t field) const& noexcept {
            return AsStringView(mc_track_page_get_field_name(page.get(), field));
        }
        std::string_view FieldName(size_t field) const&& = delete;
        std::string_view Value(size_t trackIndex, size_t field, size_t index = 0) const& noexcept {
            return AsStringView(mc_track_page_get_string_at(page.get(), trackIndex, field, index));
        }
        std::string_view Value(size_t trackIndex, size_t field, size_t index = 0) const&& = delete;

    private:
        /**
         * Releases C page storage when the last shared page/view owner goes away. Stateless,
         * copyable, and movable.
         */
        struct Destroy {
            void operator()(mc_track_page* page) const noexcept { mc_track_page_destroy(&page); }
        };
        std::shared_ptr<mc_track_page> page;
    };

    namespace detail {
        inline void MC_CALL completeLibraryChange(mc_result status, const mc_error* error, void* data) {
            const std::unique_ptr<LibraryCompletion> done(static_cast<LibraryCompletion*>(data));
            (*done)(status, AsStringView(mc_error_get_message(error)));
        }

        /* Shared C-to-C++ callback adapter. Adopt the transferred handle before
           invoking user code so normal return and exceptions release it safely. */
        template<typename Handle, typename Result, typename Completion>
        inline void MC_CALL completeLibraryRequest(
            mc_result result, Handle* handle, const mc_error* error, void* data) {
            std::unique_ptr<Completion> completion(static_cast<Completion*>(data));
            Result owned;
            try {
                /* Adopting page storage may allocate its shared lifetime control block. */
                if (handle) {
                    owned = Result(handle);
                }
            }
            catch (...) {
                (*completion)(MC_ERROR_INTERNAL, Result {}, "Could not retain result storage");
                return;
            }
            (*completion)(result, std::move(owned), AsStringView(mc_error_get_message(error)));
        }

        /* keep pointers stable while copying slices for a single synchronous submission. */
        class QueryStrings {
        public:
            const char* Copy(std::string_view text) {
                if (detail::hasEmbeddedNull(text)) {
                    throw Error(MC_ERROR_INVALID_ARGUMENT);
                }
                return this->strings.emplace_back(text).c_str();
            }

            std::vector<const char*> Fields(const std::vector<std::string_view>& names) {
                std::vector<const char*> fields;
                fields.reserve(names.size());
                for (const auto name : names) {
                    fields.push_back(this->Copy(name));
                }
                return fields;
            }

            mc_library_filter Filter(const LibraryFilter& filter) {
                this->selections.reserve(filter.selections.size());
                for (const auto& item : filter.selections) {
                    this->selections.push_back({ this->Copy(item.field), item.key });
                }
                return { this->Copy(filter.trackFilter), filter.trackMatchMode, this->selections.data(),
                    this->selections.size() };
            }

        private:
            std::deque<std::string> strings;
            std::vector<mc_category_selection> selections;
        };
    }

    /**
     * Identifies one track in its original library. Keep a TrackRef for later metadata reads or
     * playback actions after releasing a result/page; it does not cache metadata. Move-only,
     * retaining its library identity separately from metadata storage.
     */
    class TrackRef {
    public:
        TrackRef() = default;
        explicit TrackRef(mc_track_ref* track) noexcept
        : identity(track) {}
        TrackRef(const TrackRef& other) = delete;
        TrackRef& operator=(const TrackRef& other) = delete;
        TrackRef(TrackRef&& other) noexcept = default;
        TrackRef& operator=(TrackRef&& other) noexcept = default;

        explicit operator bool() const noexcept { return static_cast<bool>(identity); }
        int64_t Id() const noexcept { return mc_track_ref_get_id(Get()); }
        /**
         * Get a handle to the library this track came from.
         * @thread_any
         */
        Library GetLibrary() const;
        const mc_track_ref* Get() const noexcept { return identity.get(); }

        /**
         * Set a rating from zero to five in the track’s library. Zero clears the rating.
         * @thread_any
         */
        mc_request_id SetRating(Context& context, uint32_t rating, LibraryCompletion completion) const {
            return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
                return mc_track_set_rating_async(
                    context.Get(), Get(), rating, detail::completeLibraryChange, state, request);
            });
        }

        /**
         * Resolve one retained identity against its original library. Use after releasing the source
         * result/page; missing tracks report NOT_FOUND.
         * @thread_any
         */
        mc_request_id Read(
            Context& context, const std::vector<std::string_view>& names, TrackQueryCompletion completion) const {
            detail::QueryStrings strings;
            const auto fields = strings.Fields(names);
            return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
                return mc_track_ref_read_async(context.Get(), Get(), fields.data(), fields.size(),
                    detail::completeLibraryRequest<mc_track_page, TrackPage, TrackQueryCompletion>, state, request);
            });
        }

        /**
         * Read one identity using the wrapper's default display fields: title, artist, album, and
         * duration. Use the overload above for other fields.
         * @thread_any
         */
        mc_request_id Read(Context& context, TrackQueryCompletion completion) const {
            return Read(context, TrackRange {}.fields, std::move(completion));
        }

    private:
        /**
         * Releases the C identity when its unique wrapper owner is released. Stateless,
         * copyable, and movable.
         */
        struct Destroy {
            void operator()(mc_track_ref* track) const noexcept { mc_track_ref_destroy(&track); }
        };
        std::unique_ptr<mc_track_ref, Destroy> identity;
    };

    /**
     * Owns an ordered track selection and its album grouping. searching, browsing and opening a
     * playlist all return tracks in this form. Use `Read()` to fetch current metadata for
     * a page. Membership and order stay fixed. Move-only; moving transfers the handle and leaves
     * the source empty.
     */
    class TrackList {
    public:
        TrackList() = default;
        explicit TrackList(mc_track_list* tracks) noexcept
        : tracks(tracks) {}

        TrackList(const TrackList& other) = delete;
        TrackList& operator=(const TrackList& other) = delete;
        TrackList(TrackList&& other) noexcept = default;
        TrackList& operator=(TrackList&& other) noexcept = default;

        explicit operator bool() const noexcept { return static_cast<bool>(tracks); }
        const mc_track_list* Get() const noexcept { return tracks.get(); }
        size_t Size() const noexcept { return mc_track_list_get_count(Get()); }
        int64_t Id(size_t trackIndex) const noexcept { return mc_track_list_get_id(Get(), trackIndex); }
        /** Copy rows in the supplied order, keeping duplicates and each track's library. */
        TrackList CopyRows(const size_t* indices, size_t count) const {
            mc_track_list* result = nullptr;
            const auto status = mc_track_list_copy_rows(Get(), indices, count, &result);
            if (status != MC_OK) {
                throw Error(status);
            }
            return TrackList(result);
        }
        /** Zero when this result has no playlist-entry ID for this entry. */
        int64_t PlaylistTrackId(size_t trackIndex) const noexcept { return mc_track_list_get_playlist_track_id(Get(), trackIndex); }
        bool StartsAlbum(size_t trackIndex) const noexcept { return mc_track_list_starts_album(Get(), trackIndex); }
        uint64_t AlbumDurationSeconds(size_t trackIndex) const noexcept {
            return mc_track_list_get_album_duration(Get(), trackIndex);
        }
        /**
         * Reuse last-read metadata from this library without I/O. a miss returns no value; use
         * Read() to obtain current metadata asynchronously.
         */
        std::optional<Track> CachedTrack(size_t trackIndex, const std::vector<std::string_view>& names) const {
            detail::QueryStrings strings;
            const auto fields = strings.Fields(names);
            mc_track_page* cached = nullptr;
            const auto status = mc_track_list_get_cached_track(
                Get(), trackIndex, fields.data(), fields.size(), &cached);
            if (status == MC_ERROR_NOT_FOUND) {
                return std::nullopt;
            }
            if (status != MC_OK) {
                throw Error(status);
            }
            TrackPage page(cached);
            return page.Track(0);
        }

        /**
         * Keep a reference to this track for later reads or rating changes.
         * @thread_any
         */
        TrackRef Ref(size_t trackIndex) const {
            mc_track_ref* track = nullptr;
            const auto status = mc_track_list_get_ref(Get(), trackIndex, &track);
            if (status != MC_OK) {
                throw Error(status);
            }
            return TrackRef(track);
        }

        /**
         * Read current metadata for a range of positions in the supplied track list.
         * @thread_any
         */
        mc_request_id Read(Context& context, const TrackRange& range, TrackQueryCompletion completion) const {
            detail::QueryStrings strings;
            const auto fields = strings.Fields(range.fields);
            mc_track_range options = MC_TRACK_RANGE_DEFAULT;
            options.offset = range.offset;
            options.limit = range.limit;
            options.fields = fields.data();
            options.field_count = fields.size();
            return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
                return mc_track_list_read_async(context.Get(), Get(), &options,
                    detail::completeLibraryRequest<mc_track_page, TrackPage, TrackQueryCompletion>, state, request);
            });
        }

    private:
        /**
         * Releases the C result handle, leaving separately retained references and accepted
         * reads intact. Stateless, copyable, and movable.
         */
        struct Destroy {
            void operator()(mc_track_list* tracks) const noexcept { mc_track_list_destroy(&tracks); }
        };
        std::unique_ptr<mc_track_list, Destroy> tracks;
    };

    /** @} */
}}}

#endif
