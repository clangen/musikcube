#ifndef MUSIKCORE_LIBRARY_HPP
#define MUSIKCORE_LIBRARY_HPP

#include <musikcore/context.hpp>
#include <musikcore/detail/async.hpp>
#include <musikcore/detail/duration.hpp>
#include <musikcore/library.h>

#include <charconv>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace musik { namespace core { namespace api {
    /** @addtogroup cpp_library
     * @{
     */

    /**
     * Observe edits to saved playlists. Pass nullptr to stop receiving changes.
     * @thread_any
     */
    inline mc_result SetPlaylistChangedCallback(
        Context& context, mc_playlist_changed_fn callback, void* userData = nullptr) {
        return mc_context_set_playlist_changed_callback(context.Get(), callback, userData);
    }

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
     * Owns a batch of metadata returned by QueryTracks, ReadTracks, or ReadTrack. Use track and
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
     * submission; accepted requests copy them.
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
        Library Origin() const;
        const mc_track_ref* Get() const noexcept { return identity.get(); }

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
     * playlist all return tracks in this form. Use `ReadTracks()` to fetch current metadata for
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
        /** Zero when this result has no playlist-entry ID for this entry. */
        int64_t PlaylistTrackId(size_t trackIndex) const noexcept { return mc_track_list_get_playlist_track_id(Get(), trackIndex); }
        bool StartsAlbum(size_t trackIndex) const noexcept { return mc_track_list_starts_album(Get(), trackIndex); }
        uint64_t AlbumDurationSeconds(size_t trackIndex) const noexcept {
            return mc_track_list_get_album_duration(Get(), trackIndex);
        }
        /**
         * Reuse last-read metadata from this library without I/O. a miss returns no value; use
         * ReadTracks() to obtain current metadata asynchronously.
         */
        std::optional<Track> CachedTrack(size_t trackIndex, const std::vector<std::string_view>& names) const {
            std::vector<mc_string_view> fields;
            fields.reserve(names.size());
            for (const auto name : names) {
                fields.push_back({ name.data(), name.size() });
            }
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
     * Chooses result positions and metadata fields for ReadTracks. Use a range to load only the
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

    namespace detail {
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

        /* Build the C field array for a submission. It does not copy string
           bytes; the C API copies them before the submitting call returns. */
        inline std::vector<mc_string_view> fieldViews(const std::vector<std::string_view>& names) {
            std::vector<mc_string_view> fields;
            fields.reserve(names.size());
            for (const auto name : names) {
                fields.push_back({ name.data(), name.size() });
            }
            return fields;
        }
    }

    /** Owns a captured C scope. Copies are disabled; moves transfer ownership. */
    class LibraryScope {
    public:
        explicit LibraryScope(mc_library_scope_snapshot* value) noexcept
        : value(value) {}
        LibraryScope(const LibraryScope& other) = delete;
        LibraryScope(LibraryScope&& other) noexcept
        : value(std::exchange(other.value, nullptr)) {}
        ~LibraryScope() { mc_library_scope_destroy(&this->value); }
        LibraryScope& operator=(const LibraryScope& other) = delete;
        LibraryScope& operator=(LibraryScope&& other) noexcept {
            if (this != &other) {
                mc_library_scope_destroy(&this->value);
                this->value = std::exchange(other.value, nullptr);
            }
            return *this;
        }
        const mc_library_scope* Get() const noexcept { return mc_library_scope_read(this->value); }

    private:
        mc_library_scope_snapshot* value;
    };

    /**
     * Owns a local or remote library handle. Moving transfers ownership. Accepted requests and
     * track references keep their library alive after this handle is released.
     */
    class Library {
    public:
        explicit Library(std::string_view locator, mc_library_kind kind = MC_LIBRARY_LOCAL) {
            mc_library_options options = MC_LIBRARY_OPTIONS_DEFAULT;
            options.kind = kind;
            if (locator.find('\0') != std::string_view::npos) {
                throw Error(MC_ERROR_INVALID_ARGUMENT);
            }
            const std::string path(locator);
            options.locator = path.c_str();
            mc_library* handle = nullptr;
            const auto result = mc_library_create(&options, &handle);
            if (result != MC_OK) {
                throw Error(result);
            }
            library.reset(handle);
        }

        /** Takes ownership of a handle created by the C API. */
        explicit Library(mc_library* handle) noexcept
        : library(handle) {}

        Library(const Library& other) = delete;
        Library& operator=(const Library& other) = delete;
        Library(Library&& other) noexcept = default;
        Library& operator=(Library&& other) noexcept = default;

        /** Wrapper-owned handle. Do not destroy it; valid until this wrapper releases it. */
        const mc_library* Get() const noexcept { return library.get(); }

        /** Entries and labels are valid only during the completion callback. */
        mc_request_id ListSources(
            Context& context, mc_library_sources_completion_fn completion, void* userData = nullptr) const {
            mc_request_id request = 0;
            const auto status =
                mc_library_list_sources_async(context.Get(), this->Get(), completion, userData, &request);
            if (status != MC_OK) {
                throw Error(status);
            }
            return request;
        }

        /**
         * Save a copy of the current browsing filters.
         * @thread_any
         */
        LibraryScope GetScope() const {
            mc_library_scope_snapshot* scope = nullptr;
            const auto status = mc_library_get_scope(this->Get(), &scope);
            if (status != MC_OK) {
                throw Error(status);
            }
            return LibraryScope(scope);
        }

        /**
         * Replace the browsing filters on this library and all handles referring to it.
         * @thread_any
         */
        void SetScope(const mc_library_scope& scope) {
            const auto status = mc_library_set_scope(this->library.get(), &scope);
            if (status != MC_OK) {
                throw Error(status);
            }
        }

        /**
         * Browse only tracks from these sources. An empty list matches no tracks.
         * @thread_any
         */
        void SelectSources(const std::vector<int32_t>& ids) {
            mc_library_scope scope = MC_LIBRARY_SCOPE_DEFAULT;
            mc_library_source_filter sources = MC_LIBRARY_SOURCE_FILTER_DEFAULT;
            sources.ids = ids.data();
            sources.count = ids.size();
            scope.sources = &sources;
            this->SetScope(scope);
        }

        /**
         * Include every source in future browsing requests.
         * @thread_any
         */
        void ClearScope() {
            const auto status = mc_library_clear_scope(this->library.get());
            if (status != MC_OK) {
                throw Error(status);
            }
        }

        /**
         * Create a playlist with the supplied source ownership and ordered track IDs.
         * @thread_any
         */
        mc_request_id CreatePlaylist(Context& context, const mc_playlist_create_options& options,
            const std::vector<int64_t>& tracks, mc_playlist_write_completion_fn completion, void* data = nullptr) {
            mc_request_id request = 0;
            const auto status = mc_library_create_playlist_async(
                context.Get(), this->Get(), &options, tracks.data(), tracks.size(), completion, data, &request);
            if (status != MC_OK) {
                throw Error(status);
            }
            return request;
        }

    private:
        /**
         * Releases the C library handle when this wrapper releases ownership. Stateless; copying
         * or moving the deleter has no effect on ownership.
         */
        struct Deleter {
            void operator()(mc_library* handle) const noexcept { mc_library_destroy(&handle); }
        };
        std::unique_ptr<mc_library, Deleter> library;
    };

    inline Library TrackRef::Origin() const {
        mc_library* library = nullptr;
        const auto status = mc_track_ref_get_library(this->Get(), &library);
        if (status != MC_OK) {
            throw Error(status);
        }
        return Library(library);
    }

    inline mc_result Context::ConfigurePlaybackDestination(const Library& serverLibrary) {
        return serverLibrary.Get() ? mc_context_configure_playback_destination(this->context, MC_PLAYBACK_DESTINATION_REMOTE, serverLibrary.Get())
                                   : MC_ERROR_INVALID_ARGUMENT;
    }

    inline void Context::SetLibrary(const Library& library) {
        const auto status = mc_context_set_library(this->context, library.Get());
        if (status != MC_OK) {
            throw Error(status);
        }
    }

    inline void Context::ClearLibrary() {
        const auto status = mc_context_set_library(this->context, nullptr);
        if (status != MC_OK) {
            throw Error(status);
        }
    }

    inline std::optional<Library> Context::GetLibrary() const {
        mc_library* library = nullptr;
        const auto status = mc_context_get_library(this->context, &library);
        if (status == MC_ERROR_NOT_FOUND) {
            return std::nullopt;
        }
        if (status != MC_OK) {
            throw Error(status);
        }
        return Library(library);
    }

    namespace detail {
        /* Passing a null handle lets the C entry point capture the active identity. */
        inline const Library& activeLibrary() {
            static const Library library(static_cast<mc_library*>(nullptr));
            return library;
        }
    }

    /**
     * Owns one independently configured remote connection. Move-only. OpenLibrary returns the
     * same wrapper used for a local library.
     */
    class RemoteSession {
    public:
        using ConnectCompletion =
            std::function<void(mc_result status, mc_remote_state state, std::string_view diagnostic)>;

        explicit RemoteSession(const mc_remote_options& options) {
            mc_remote_session* handle = nullptr;
            const auto result = mc_remote_session_create(&options, &handle);
            if (result != MC_OK) {
                throw Error(result);
            }
            this->session.reset(handle);
        }

        RemoteSession(const RemoteSession& other) = delete;
        RemoteSession(RemoteSession&& other) noexcept = default;
        RemoteSession& operator=(const RemoteSession& other) = delete;
        RemoteSession& operator=(RemoteSession&& other) noexcept {
            if (this != &other) {
                this->session.reset();
                this->observer = std::move(other.observer);
                this->session = std::move(other.session);
            }
            return *this;
        }

        /**
         * Start a connection attempt. The context dispatcher reports its outcome to completion.
         * @thread_any
         */
        mc_request_id Connect(Context& context, ConnectCompletion completion) {
            return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
                return mc_remote_session_connect_async(
                    context.Get(), this->session.get(), CompleteConnect, state, request);
            });
        }

        /** Observers run only on context dispatch and may remove themselves. */
        mc_result SetCallback(Context& context, std::function<void(mc_remote_state state)> callback) {
            /* keep ownership changes on the callback thread. a callback can even replace itself. */
            return context.PostSync([&] {
                auto next = callback ? std::make_shared<Observer>(std::move(callback)) : nullptr;
                const auto status = mc_remote_session_set_callback(
                    context.Get(), this->session.get(), next ? Changed : nullptr, next.get());
                if (status == MC_OK) {
                    this->observer = std::move(next);
                }
                return status;
            });
        }

        mc_remote_state State() const noexcept { return mc_remote_session_state(this->session.get()); }
        /**
         * Disconnect the session. Existing library handles can no longer submit requests.
         * @thread_any
         */
        mc_result Disconnect() { return mc_remote_session_disconnect(this->session.get()); }

        /**
         * Open the connected remote library. Reopen it after reconnecting.
         * @thread_any
         */
        Library OpenLibrary() const {
            mc_library* library = nullptr;
            const auto result = mc_remote_session_open_library(this->session.get(), &library);
            if (result != MC_OK) {
                throw Error(result);
            }
            return Library(library);
        }

    private:
        /** Stateless. Copying and moving the deleter leave ownership with unique_ptr. */
        struct Deleter {
            void operator()(mc_remote_session* handle) const noexcept { mc_remote_session_destroy(&handle); }
        };

        struct Observer : std::enable_shared_from_this<Observer> {
            explicit Observer(std::function<void(mc_remote_state)> callback)
            : callback(std::move(callback)) {}

            const std::function<void(mc_remote_state)> callback;
        };

        static void MC_CALL CompleteConnect(
            mc_result status, mc_remote_state state, const mc_error* error, void* data) {
            const std::unique_ptr<ConnectCompletion> completion(static_cast<ConnectCompletion*>(data));
            (*completion)(status, state, AsStringView(mc_error_get_message(error)));
        }

        static void MC_CALL Changed(void* data, mc_remote_state state) {
            /* removal or session destruction inside the callback can release its
            storage; keep this invocation alive until user code returns. */
            const auto observer = static_cast<Observer*>(data)->shared_from_this();
            observer->callback(state);
        }

        std::shared_ptr<Observer> observer;
        std::unique_ptr<mc_remote_session, Deleter> session;
    };

    /* Async helpers below throw Error if submission is rejected. Accepted
       requests return an ID for Context::Cancel and deliver status/value during
       Context::Dispatch or shutdown. Input strings/arrays are copied during
       submission; callback error strings are valid only until the callback returns. */

    using LibraryCompletion = std::function<void(mc_result status, std::string_view diagnostic)>;

    /**
     * Set a rating from zero to five in the track’s library. Zero clears the rating.
     * @thread_any
     */
    inline mc_request_id SetTrackRating(
        Context& context, const TrackRef& track, uint32_t rating, LibraryCompletion completion) {
        return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
            return mc_track_set_rating_async(
                context.Get(), track.Get(), rating,
                [](mc_result status, const mc_error* error, void* data) {
                    const std::unique_ptr<LibraryCompletion> done(static_cast<LibraryCompletion*>(data));
                    (*done)(status, AsStringView(mc_error_get_message(error)));
                },
                state, request);
        });
    }

    /**
     * Fetch one page of metadata for tracks matching the query.
     * @thread_any
     */
    inline mc_request_id QueryTracks(
        Context& context, const Library& library, const TrackQuery& query, TrackQueryCompletion completion) {
        const auto fields = detail::fieldViews(query.fields);

        std::vector<mc_category_selection> selections;
        for (const auto& item : query.filter.selections) {
            selections.push_back({ { item.field.data(), item.field.size() }, item.key });
        }
        mc_track_query options = MC_TRACK_QUERY_DEFAULT;
        options.filter = { { query.filter.trackFilter.data(), query.filter.trackFilter.size() },
            query.filter.trackMatchMode, selections.data(), selections.size() };
        options.fields = fields.data();
        options.field_count = fields.size();
        options.offset = query.offset;
        options.limit = query.limit;

        return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
            return mc_library_query_tracks_async(context.Get(), library.Get(), &options,
                detail::completeLibraryRequest<mc_track_page, TrackPage, TrackQueryCompletion>, state, request);
        });
    }

    /**
     * Open an ordered ID selection for repeated paging or playback. Metadata is loaded
     * separately, so large searches need not copy every track's tags.
     * @thread_any
     */
    inline mc_request_id OpenTrackSearch(
        Context& context, const Library& library, const TrackSearch& search, TrackSearchCompletion completion) {
        std::vector<mc_category_selection> selections;
        for (const auto& item : search.filter.selections) {
            selections.push_back({ { item.field.data(), item.field.size() }, item.key });
        }
        mc_track_search options = MC_TRACK_SEARCH_DEFAULT;
        options.filter = { { search.filter.trackFilter.data(), search.filter.trackFilter.size() },
            search.filter.trackMatchMode, selections.data(), selections.size() };
        options.order = search.order;
        return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
            return mc_library_open_track_search_async(context.Get(), library.Get(), &options,
                detail::completeLibraryRequest<mc_track_list, TrackList, TrackSearchCompletion>, state, request);
        });
    }

    /**
     * Open a saved playlist as a stable result in playlist order, including repeated tracks. Use
     * for display, metadata paging, or queue replacement.
     * @thread_any
     */
    inline mc_request_id OpenPlaylist(
        Context& context, const Library& library, int64_t playlistId, TrackSearchCompletion completion) {
        return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
            return mc_library_open_playlist_async(context.Get(), library.Get(), playlistId,
                detail::completeLibraryRequest<mc_track_list, TrackList, TrackSearchCompletion>, state, request);
        });
    }

    /**
     * Open a browse category, such as an album or artist, using its library library ID. Use the
     * same ordered-result flow as search and playlists.
     * @thread_any
     */
    inline mc_request_id OpenCategory(Context& context, const Library& library, std::string_view category, int64_t id,
        mc_track_search_order order, TrackSearchCompletion completion) {
        return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
            return mc_library_open_category_async(context.Get(), library.Get(), std::string(category).c_str(),
                id, order, detail::completeLibraryRequest<mc_track_list, TrackList, TrackSearchCompletion>, state,
                request);
        });
    }

    /**
     * Open the library's ordered selection below a directory for a file-browse view. The backend
     * resolves the path; the wrapper does not scan files.
     * @thread_any
     */
    inline mc_request_id OpenDirectory(
        Context& context, const Library& library, std::string_view directory, TrackSearchCompletion completion) {
        return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
            return mc_library_open_directory_async(context.Get(), library.Get(), std::string(directory).c_str(),
                detail::completeLibraryRequest<mc_track_list, TrackList, TrackSearchCompletion>, state, request);
        });
    }

    /**
     * Copy known library-scoped IDs into a stable result for reads or playback, preserving order
     * and duplicates. This does not load metadata or check whether every positive ID still
     * exists; invalid arguments throw Error.
     * @thread_any
     */
    inline TrackList MakeTrackList(const Library& library, const int64_t* ids, size_t count) {
        mc_track_list* result = nullptr;
        const auto status = mc_library_make_track_list(library.Get(), ids, count, &result);
        if (status != MC_OK) {
            throw Error(status);
        }
        return TrackList(result);
    }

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

    namespace detail {
        /* Reuse one terminal adapter for playlist writes so callback state is
           released once while the C error remains valid during user delivery. */
        inline void MC_CALL completePlaylistWrite(mc_result status, int64_t id, const mc_error* error, void* data) {
            const std::unique_ptr<PlaylistWriteCompletion> callback(static_cast<PlaylistWriteCompletion*>(data));
            (*callback)(status, id, AsStringView(mc_error_get_message(error)));
        }
    }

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

    namespace detail {
        inline void MC_CALL completeCategoryPage(
            mc_result status, const mc_category_page* page, const mc_error* error, void* data) {
            std::unique_ptr<CategoryPageCompletion> callback(static_cast<CategoryPageCompletion*>(data));
            CategoryPage result;
            try {
                if (page) {
                    result.total = page->total;
                    if (page->anchor_index != SIZE_MAX) {
                        result.anchorIndex = page->anchor_index;
                    }
                    result.entries.reserve(page->count);
                    for (size_t i = 0; i < page->count; ++i) {
                        result.entries.push_back(
                            { page->entries[i].key, std::string(AsStringView(page->entries[i].value)) });
                    }
                }
            }
            catch (const std::bad_alloc&) {
                (*callback)(MC_ERROR_INTERNAL, {}, "Could not retain category page");
                return;
            }
            (*callback)(status, std::move(result), AsStringView(mc_error_get_message(error)));
        }
    }
    /**
     * Search the names of values in one category, such as artist names.
     * @thread_any
     */
    inline mc_request_id FilterCategoriesByName(
        Context& context, const Library& library, const CategoryNameQuery& query, CategoryPageCompletion completion) {
        auto options = mc_category_name_query MC_CATEGORY_NAME_QUERY_DEFAULT;
        options.field = { query.field.data(), query.field.size() };
        options.name_filter = { query.nameFilter.data(), query.nameFilter.size() };
        options.name_match_mode = query.nameMatchMode;
        options.anchor_key = query.anchorKey ? &*query.anchorKey : nullptr;
        options.offset = query.offset;
        options.limit = query.limit;
        return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
            return mc_library_filter_categories_by_name_async(
                context.Get(), library.Get(), &options, detail::completeCategoryPage, state, request);
        });
    }
    /**
     * List values in one category for tracks matching the supplied filter.
     * @thread_any
     */
    inline mc_request_id GetRelatedCategories(Context& context, const Library& library,
        const RelatedCategoriesQuery& query, CategoryPageCompletion completion) {
        std::vector<mc_category_selection> selections;
        for (const auto& item : query.filter.selections) {
            selections.push_back({ { item.field.data(), item.field.size() }, item.key });
        }
        auto options = mc_related_categories_query MC_RELATED_CATEGORIES_QUERY_DEFAULT;
        options.field = { query.field.data(), query.field.size() };
        options.name_filter = { query.nameFilter.data(), query.nameFilter.size() };
        options.filter = { { query.filter.trackFilter.data(), query.filter.trackFilter.size() },
            query.filter.trackMatchMode, selections.data(), selections.size() };
        options.anchor_key = query.anchorKey ? &*query.anchorKey : nullptr;
        options.offset = query.offset;
        options.limit = query.limit;
        return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
            return mc_library_get_related_categories_async(
                context.Get(), library.Get(), &options, detail::completeCategoryPage, state, request);
        });
    }
    /**
     * Search the names of values in one category, such as artist names.
     * @thread_any
     */
    inline mc_request_id FilterCategoriesByName(
        Context& context, const CategoryNameQuery& query, CategoryPageCompletion completion) {
        return FilterCategoriesByName(context, detail::activeLibrary(), query, std::move(completion));
    }
    /**
     * List values in one category for tracks matching the supplied filter.
     * @thread_any
     */
    inline mc_request_id GetRelatedCategories(
        Context& context, const RelatedCategoriesQuery& query, CategoryPageCompletion completion) {
        return GetRelatedCategories(context, detail::activeLibrary(), query, std::move(completion));
    }

    namespace detail {
        inline SourceEntry copyEntry(const mc_library_source& source) {
            return { source.id, std::string(AsStringView(source.label)) };
        }

        inline CategoryEntry copyEntry(const mc_category_entry& category) {
            return { category.key, std::string(AsStringView(category.value)) };
        }

        inline std::string copyEntry(const char* field) {
            return std::string(field);
        }

        inline PlaylistEntry copyEntry(const mc_playlist_entry& playlist) {
            const auto source = playlist.ownership == MC_PLAYLIST_SOURCE
                ? std::optional<int32_t>(playlist.source_id)
                : std::nullopt;
            return { playlist.id, std::string(AsStringView(playlist.name)), source };
        }

        template<typename Entry, typename NativeEntry>
        inline void MC_CALL completeEntryList(
            mc_result status, const NativeEntry* entries, size_t count, const mc_error* error, void* data) {
            using Completion =
                std::function<void(mc_result status, std::vector<Entry> entries, std::string_view diagnostic)>;
            std::unique_ptr<Completion> callback(static_cast<Completion*>(data));
            std::vector<Entry> owned;
            try {
                owned.reserve(count);
                for (size_t i = 0; i < count; ++i) {
                    owned.push_back(copyEntry(entries[i]));
                }
            }
            catch (const std::bad_alloc&) {
                (*callback)(MC_ERROR_INTERNAL, {}, "Could not retain library entries");
                return;
            }
            (*callback)(status, std::move(owned), AsStringView(mc_error_get_message(error)));
        }
    }

    /**
     * List all sources, including empty sources. The callback receives a vector with its own
     * copies of the labels.
     * @thread_any
     */
    inline mc_request_id ListSources(Context& context, const Library& library, SourceListCompletion completion) {
        return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
            return mc_library_list_sources_async(context.Get(), library.Get(),
                detail::completeEntryList<SourceEntry, mc_library_source>, state, request);
        });
    }

    using CategoryFieldsCompletion =
        std::function<void(mc_result status, std::vector<std::string> fields, std::string_view diagnostic)>;

    /**
     * List the metadata fields available for category browsing.
     * @thread_any
     */
    inline mc_request_id ListCategoryFields(Context& context, CategoryFieldsCompletion completion) {
        return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
            return mc_library_list_category_fields_async(context.Get(), nullptr,
                detail::completeEntryList<std::string, const char*>, state, request);
        });
    }

    /**
     * List saved playlists for a picker or later edits. Copies the C callback's temporary names
     * into PlaylistEntry values that can outlive the callback.
     * @thread_any
     */
    inline mc_request_id ListPlaylists(Context& context, const Library& library, PlaylistListCompletion completion) {
        return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
            return mc_library_list_playlists_async(context.Get(), library.Get(),
                detail::completeEntryList<PlaylistEntry, mc_playlist_entry>, state, request);
        });
    }

    /**
     * Save ordered IDs, including duplicates. Zero creates a playlist using name; a positive ID
     * replaces its tracks. Use RenamePlaylist to rename.
     * @thread_any
     */
    inline mc_request_id SavePlaylistByIds(Context& context, const Library& library, int64_t id, std::string_view name,
        const std::vector<int64_t>& tracks, PlaylistWriteCompletion completion) {
        return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
            return mc_library_save_playlist_async(context.Get(), library.Get(), id, std::string(name).c_str(),
                tracks.data(), tracks.size(), detail::completePlaylistWrite, state, request);
        });
    }

    /**
     * Add IDs to the end of an existing playlist without replacing its saved tracks. Use for an
     * Add to Playlist action; order/duplicates are preserved.
     * @thread_any
     */
    inline mc_request_id AppendPlaylistByIds(Context& context, const Library& library, int64_t id,
        const std::vector<int64_t>& tracks, PlaylistWriteCompletion completion) {
        return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
            return mc_library_append_playlist_async(context.Get(), library.Get(), id, tracks.data(), tracks.size(),
                detail::completePlaylistWrite, state, request);
        });
    }

    /**
     * Save a captured selection, checking its library against the destination playlist.
     * @thread_any
     */
    inline mc_request_id SavePlaylist(Context& context, const Library& library, int64_t id, std::string_view name,
        const TrackList& tracks, PlaylistWriteCompletion completion) {
        return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
            return mc_library_save_playlist_from_tracks_async(context.Get(), library.Get(), id, std::string(name).c_str(),
                tracks.Get(), detail::completePlaylistWrite, state, request);
        });
    }

    /**
     * Append a selection from the same library, preserving order and duplicates.
     * @thread_any
     */
    inline mc_request_id AppendTracksToPlaylist(Context& context, const Library& library, int64_t id,
        const TrackList& tracks, PlaylistWriteCompletion completion) {
        return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
            return mc_library_append_tracks_to_playlist_async(context.Get(), library.Get(), id, tracks.Get(),
                detail::completePlaylistWrite, state, request);
        });
    }

    /**
     * Move selected playlist rows to a gap in the original playlist order.
     * @thread_any
     */
    inline mc_request_id MovePlaylistRows(Context& context, const Library& library, int64_t playlistId,
        const std::vector<size_t>& rows, size_t destination, PlaylistWriteCompletion completion) {
        return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
            return mc_library_move_playlist_rows_async(context.Get(), library.Get(), playlistId, rows.data(),
                rows.size(), destination, detail::completePlaylistWrite, state, request);
        });
    }

    /**
     * Remove selected playlist rows without replacing the remaining entries.
     * @thread_any
     */
    inline mc_request_id RemovePlaylistRows(Context& context, const Library& library, int64_t playlistId,
        const std::vector<size_t>& rows, PlaylistWriteCompletion completion) {
        return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
            return mc_library_remove_playlist_rows_async(context.Get(), library.Get(), playlistId, rows.data(),
                rows.size(), detail::completePlaylistWrite, state, request);
        });
    }

    /**
     * Change a saved playlist's name while keeping its track sequence intact.
     * @thread_any
     */
    inline mc_request_id RenamePlaylist(Context& context, const Library& library, int64_t id, std::string_view name,
        PlaylistWriteCompletion completion) {
        return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
            return mc_library_rename_playlist_async(context.Get(), library.Get(), id, std::string(name).c_str(),
                detail::completePlaylistWrite, state, request);
        });
    }

    /**
     * Delete a saved playlist from its library. The music files stay on disk.
     * @thread_any
     */
    inline mc_request_id DeletePlaylist(
        Context& context, const Library& library, int64_t id, PlaylistWriteCompletion completion) {
        return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
            return mc_library_delete_playlist_async(
                context.Get(), library.Get(), id, detail::completePlaylistWrite, state, request);
        });
    }

    /**
     * Fetch one page of metadata for tracks matching the query.
     * @thread_any
     */
    inline mc_request_id QueryTracks(Context& context, const TrackQuery& query, TrackQueryCompletion completion) {
        return QueryTracks(context, detail::activeLibrary(), query, std::move(completion));
    }

    /**
     * Open a track list whose membership and ordering stay fixed.
     * @thread_any
     */
    inline mc_request_id OpenTrackSearch(
        Context& context, const TrackSearch& search, TrackSearchCompletion completion) {
        return OpenTrackSearch(context, detail::activeLibrary(), search, std::move(completion));
    }

    /**
     * Open a saved playlist in playlist order, including duplicate tracks.
     * @thread_any
     */
    inline mc_request_id OpenPlaylist(Context& context, int64_t id, TrackSearchCompletion completion) {
        return OpenPlaylist(context, detail::activeLibrary(), id, std::move(completion));
    }

    /**
     * Open the tracks belonging to the specified category value.
     * @thread_any
     */
    inline mc_request_id OpenCategory(Context& context, std::string_view category, int64_t id,
        mc_track_search_order order, TrackSearchCompletion completion) {
        return OpenCategory(context, detail::activeLibrary(), category, id, order, std::move(completion));
    }

    /**
     * Return the ordered tracks below a library directory.
     * @thread_any
     */
    inline mc_request_id OpenDirectory(Context& context, std::string_view directory, TrackSearchCompletion completion) {
        return OpenDirectory(context, detail::activeLibrary(), directory, std::move(completion));
    }

    /**
     * List saved playlists in the selected library.
     * @thread_any
     */
    inline mc_request_id ListPlaylists(Context& context, PlaylistListCompletion completion) {
        return ListPlaylists(context, detail::activeLibrary(), std::move(completion));
    }

    /**
     * Read current metadata for a range of positions in the supplied track list.
     * @thread_any
     */
    inline mc_request_id ReadTracks(
        Context& context, const TrackList& tracks, const TrackRange& range, TrackQueryCompletion completion) {
        const auto fields = detail::fieldViews(range.fields);
        mc_track_range options = MC_TRACK_RANGE_DEFAULT;
        options.offset = range.offset;
        options.limit = range.limit;
        options.fields = fields.data();
        options.field_count = fields.size();
        return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
            return mc_track_list_read_async(context.Get(), tracks.Get(), &options,
                detail::completeLibraryRequest<mc_track_page, TrackPage, TrackQueryCompletion>, state, request);
        });
    }

    /**
     * Resolve one retained identity against its original library. Use after releasing the source
     * result/page; missing tracks report NOT_FOUND.
     * @thread_any
     */
    inline mc_request_id ReadTrack(Context& context, const TrackRef& track, const std::vector<std::string_view>& names,
        TrackQueryCompletion completion) {
        const auto fields = detail::fieldViews(names);
        return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
            return mc_track_ref_read_async(context.Get(), track.Get(), fields.data(), fields.size(),
                detail::completeLibraryRequest<mc_track_page, TrackPage, TrackQueryCompletion>, state, request);
        });
    }

    /**
     * Read one identity using the wrapper's default display fields: title, artist, album, and
     * duration. Use the overload above for other fields.
     * @thread_any
     */
    inline mc_request_id ReadTrack(Context& context, const TrackRef& track, TrackQueryCompletion completion) {
        return ReadTrack(context, track, TrackRange {}.fields, std::move(completion));
    }

    /** @} */
}}}

#endif
