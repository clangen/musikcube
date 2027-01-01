#ifndef MUSIKCORE_LIBRARY_HPP
#define MUSIKCORE_LIBRARY_HPP

#include <musikcore/detail/library-query.hpp>
#include <musikcore/indexer.h>
#include <optional>

namespace musik { namespace core { namespace api {
    /** @addtogroup cpp_library
     * @{
     */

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

    /** Choose how to open a local database. */
    enum class LibraryAccess : uint32_t {
        ReadOnly = MC_LIBRARY_READ_ONLY, /**< Inspect an existing library. */
        ReadWrite = MC_LIBRARY_READ_WRITE, /**< Allow creation, migration and edits. */
        ReadWriteExisting = MC_LIBRARY_READ_WRITE_EXISTING, /**< Edit or migrate an existing library. */
    };

    /**
     * Owns a local or remote library handle. Moving transfers ownership. Accepted requests and
     * track references keep their library alive after this handle is released.
     */
    class Library {
    public:
        /**
         * Open a local library for this context without changing its selection.
         * Choose ReadOnly to inspect an existing library on first read, or ReadWrite
         * to allow creation, migration and edits. Use ReadWriteExisting to reject a
         * missing or empty database. The context keeps each writer and
         * optional indexer until shutdown. Throws Error on failure.
         * @thread_any
         */
        static Library OpenLocal(Context& context, std::string_view directory, LibraryAccess access) {
            const auto path = detail::checkedString(directory);
            mc_library* handle = nullptr;
            const auto result = mc_library_open_local(
                context.Get(), path.c_str(), static_cast<mc_library_access>(access), &handle);
            if (result != MC_OK) {
                throw Error(result);
            }
            return Library(handle);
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

        /** Read this library's connection and supported operations. @thread_any */
        LibraryStatus GetStatus() const {
            return detail::readLibraryStatus(this->Get(), mc_library_read_status);
        }

        /** Check whether the handles share library IDs, regardless of filters. @thread_any */
        bool SameLibrary(const Library& other) const noexcept {
            return mc_library_is_same(this->Get(), other.Get());
        }

        /** Read the current scan state. Throws Error if indexing is unavailable. @thread_any */
        mc_indexer_state IndexerState(Context& context) const {
            mc_indexer_state state;
            const auto status = mc_library_indexer_get_state(context.Get(), Get(), &state);
            if (status != MC_OK) {
                throw Error(status);
            }
            return state;
        }

        /** Copy this library’s configured indexer paths. Throws Error on failure. @thread_any */
        std::vector<std::string> IndexerPaths(Context& context) const {
            using Paths = std::vector<std::string>;
            std::optional<Paths> paths;
            const auto status = mc_library_indexer_read_paths(context.Get(), Get(),
                [](void* data, const char* const* values, size_t count) noexcept {
                    auto& output = *static_cast<std::optional<Paths>*>(data);
                    try {
                        auto& result = output.emplace();
                        result.reserve(count);
                        for (size_t i = 0; i < count; ++i) {
                            result.emplace_back(values[i]);
                        }
                    }
                    catch (const std::exception&) {
                        /* report allocation failure after returning through the C callback. */
                        output.reset();
                    }
                }, &paths);
            if (status != MC_OK) {
                throw Error(status);
            }
            if (!paths) {
                throw Error(MC_ERROR_INTERNAL);
            }
            return std::move(*paths);
        }

        /** Apply path changes together and scan once if the set changed. @thread_any */
        mc_result SetIndexerPaths(Context& context, const std::vector<std::string>& paths) {
            std::vector<const char*> values;
            values.reserve(paths.size());
            for (const auto& path : paths) {
                if (detail::hasEmbeddedNull(path)) {
                    return MC_ERROR_INVALID_ARGUMENT;
                }
                values.push_back(path.c_str());
            }
            return mc_library_indexer_set_paths(context.Get(), Get(), values.data(), values.size());
        }

        /** Add a path and scan if it is new. @thread_any */
        mc_result AddIndexerPath(Context& context, std::string_view path) {
            return detail::hasEmbeddedNull(path)
                ? MC_ERROR_INVALID_ARGUMENT
                : mc_library_indexer_add_path(context.Get(), Get(), std::string(path).c_str());
        }

        /** Remove a path and scan if it was present. @thread_any */
        mc_result RemoveIndexerPath(Context& context, std::string_view path) {
            return detail::hasEmbeddedNull(path)
                ? MC_ERROR_INVALID_ARGUMENT
                : mc_library_indexer_remove_path(context.Get(), Get(), std::string(path).c_str());
        }

        /** Queue a scan of this library. @thread_any */
        mc_result ScheduleScan(Context& context, mc_indexer_scan scan) {
            return mc_library_indexer_schedule(context.Get(), Get(), scan, nullptr, nullptr, nullptr);
        }

        /** Queue a scan and receive its result on the context dispatcher. @thread_any */
        mc_request_id ScheduleScan(Context& context, mc_indexer_scan scan, LibraryCompletion completion) {
            return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
                return mc_library_indexer_schedule(
                    context.Get(), Get(), scan, detail::completeLibraryChange, state, request);
            });
        }

        /** Cancel active and pending scans for this library. @thread_any */
        mc_result CancelScan(Context& context) {
            return mc_library_indexer_cancel(context.Get(), Get());
        }

        /** Watch scans even while another library is selected. Keep the listener alive. @thread_any */
        [[nodiscard]] Listener RegisterIndexerListener(
            Context& context, std::function<void(const mc_indexer_event&)> callback) const
        {
            return detail::registerListener(std::move(callback), [&](auto invoke, void* data, mc_subscription** out) {
                return mc_library_indexer_register_listener(context.Get(), Get(), invoke, data, out);
            });
        }

        /** Watch this library even when another library is selected. Keep the listener alive. @thread_any */
        [[nodiscard]] Listener RegisterPlaylistListener(
            Context& context, std::function<void(const mc_playlist_event&)> callback) const
        {
            if (!this->Get()) {
                throw Error(MC_ERROR_INVALID_ARGUMENT);
            }
            return detail::registerListener(std::move(callback), [&](auto invoke, void* data, mc_subscription** out) {
                return mc_playlist_register_listener(context.Get(), this->Get(), invoke, data, out);
            });
        }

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

        /**
         * Fetch one page of metadata for tracks matching the query.
         * @thread_any
         */
        mc_request_id QueryTracks(Context& context, const TrackQuery& query, TrackQueryCompletion completion) const {
            return detail::QueryTracks(context, Get(), query, std::move(completion));
        }

        /**
         * Open an ordered ID selection for repeated paging or playback. Metadata is loaded
         * separately, so large searches need not copy every track's tags.
         * @thread_any
         */
        mc_request_id OpenTrackSearch(
            Context& context, const TrackSearch& search, TrackSearchCompletion completion) const {
            return detail::OpenTrackSearch(context, Get(), search, std::move(completion));
        }

        /**
         * Discover rules for the browsing scope (nullptr) or a proposed playlist owner.
         * @thread_any
         */
        mc_request_id GetTrackPredicateQuerySchema(
            Context& context, const mc_playlist_owner* owner, TrackPredicateQuerySchemaCompletion completion) const
        {
            return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
                return mc_library_get_track_predicate_query_schema_async(
                    context.Get(), this->Get(), owner, detail::completePredicateQuerySchema, state, request);
            });
        }

        /**
         * Open an ordered query for the browsing scope (nullptr) or a playlist owner.
         * Use TrackList::Size() to count matches without loading track metadata.
         * @thread_any
         */
        mc_request_id OpenTrackPredicateQuery(Context& context, const mc_playlist_owner* owner,
            const TrackPredicateQuery& query, TrackSearchCompletion completion) const
        {
            return detail::submitPredicateQuery(query, std::move(completion),
                [&](const mc_track_predicate_query* options, void* state, mc_request_id* request) {
                    return mc_library_open_track_predicate_query_async(context.Get(), this->Get(), owner, options,
                        detail::completeLibraryRequest<mc_track_list, TrackList, TrackSearchCompletion>, state, request);
                });
        }

        /**
         * Save a reusable query at revision one. Core copies the name and rules on submission.
         * @thread_any
         */
        mc_request_id CreateSmartPlaylist(Context& context, const mc_playlist_create_options& options,
            const TrackPredicateQuery& query, PlaylistWriteCompletion completion) const
        {
            return detail::submitPredicateQuery(query, std::move(completion),
                [&](const mc_track_predicate_query* draft, void* state, mc_request_id* request) {
                    return mc_library_create_smart_playlist_async(context.Get(), this->Get(), &options, draft,
                        detail::completePlaylistWrite, state, request);
                });
        }

        /**
         * Read an owned definition including the revision needed to save edits.
         * @thread_any
         */
        mc_request_id ReadSmartPlaylistDefinition(
            Context& context, int64_t playlistId, SmartPlaylistDefinitionCompletion completion) const
        {
            return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
                return mc_library_read_smart_playlist_definition_async(context.Get(), this->Get(), playlistId,
                    detail::completeSmartPlaylistDefinition, state, request);
            });
        }

        /**
         * Save name, ownership and query together at the revision read by the editor.
         * @thread_any
         */
        mc_request_id UpdateSmartPlaylist(Context& context, int64_t playlistId, uint64_t expectedRevision,
            const mc_playlist_create_options& options, const TrackPredicateQuery& query,
            PlaylistWriteCompletion completion) const
        {
            return detail::submitPredicateQuery(query, std::move(completion),
                [&](const mc_track_predicate_query* draft, void* state, mc_request_id* request) {
                    return mc_library_update_smart_playlist_async(context.Get(), this->Get(), playlistId,
                        expectedRevision, &options, draft, detail::completePlaylistWrite, state, request);
                });
        }

        /**
         * Open a stable snapshot of a manual sequence or evaluate a smart playlist in its saved scope.
         * @thread_any
         */
        mc_request_id OpenPlaylist(Context& context, int64_t playlistId, TrackSearchCompletion completion) const {
            return detail::OpenPlaylist(context, Get(), playlistId, std::move(completion));
        }

        /**
         * Open a category, such as an album or artist, using its ID in this library. Use the same
         * ordered-result flow as searches and playlists.
         * @thread_any
         */
        mc_request_id OpenCategory(
            Context& context, std::string_view category, int64_t id, mc_track_search_order order, TrackSearchCompletion completion) const {
            return detail::OpenCategory(context, Get(), category, id, order, std::move(completion));
        }

        /**
         * Open the library's ordered selection below a directory for a file-browse view. The backend
         * resolves the path; the wrapper does not scan files.
         * @thread_any
         */
        mc_request_id OpenDirectory(
            Context& context, std::string_view directory, TrackSearchCompletion completion) const {
            return detail::OpenDirectory(context, Get(), directory, std::move(completion));
        }

        /**
         * Copy known library-scoped IDs into a stable result for reads or playback, preserving order
         * and duplicates. This does not load metadata or check whether every positive ID still
         * exists; invalid arguments throw Error.
         * @thread_any
         */
        TrackList MakeTrackList(const int64_t* ids, size_t count) const {
            mc_track_list* result = nullptr;
            const auto status = mc_library_make_track_list(Get(), ids, count, &result);
            if (status != MC_OK) {
                throw Error(status);
            }
            return TrackList(result);
        }

        /**
         * Search the names of values in one category, such as artist names.
         * @thread_any
         */
        mc_request_id FilterCategoriesByName(
            Context& context, const CategoryNameQuery& query, CategoryPageCompletion completion) const {
            return detail::FilterCategoriesByName(context, Get(), query, std::move(completion));
        }

        /**
         * List values in one category for tracks matching the supplied filter.
         * @thread_any
         */
        mc_request_id GetRelatedCategories(
            Context& context, const RelatedCategoriesQuery& query, CategoryPageCompletion completion) const {
            return detail::GetRelatedCategories(context, Get(), query, std::move(completion));
        }

        /**
         * List all sources, including empty sources. The callback receives a vector with its own
         * copies of the labels.
         * @thread_any
         */
        mc_request_id ListSources(Context& context, SourceListCompletion completion) const {
            return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
                return mc_library_list_sources_async(context.Get(), Get(),
                    detail::completeEntryList<SourceEntry, mc_library_source>, state, request);
            });
        }

        /**
         * List saved playlists for a picker or later edits. Copies the C callback's temporary names
         * into PlaylistEntry values that can outlive the callback.
         * @thread_any
         */
        mc_request_id ListPlaylists(Context& context, PlaylistListCompletion completion) const {
            return detail::ListPlaylists(context, Get(), std::move(completion));
        }

        /**
         * Save ordered IDs, including duplicates. Zero creates a playlist using name; a positive ID
         * replaces its tracks. Use RenamePlaylist to rename.
         * @thread_any
         */
        mc_request_id SavePlaylistByIds(
            Context& context, int64_t id, std::string_view name, const std::vector<int64_t>& tracks, PlaylistWriteCompletion completion) const {
            return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
                return mc_library_save_playlist_async(context.Get(), Get(), id, detail::checkedString(name).c_str(),
                    tracks.data(), tracks.size(), detail::completePlaylistWrite, state, request);
            });
        }

        /**
         * Add IDs to the end of an existing playlist without replacing its saved tracks. Use for an
         * Add to Playlist action; order/duplicates are preserved.
         * @thread_any
         */
        mc_request_id AppendPlaylistByIds(
            Context& context, int64_t id, const std::vector<int64_t>& tracks, PlaylistWriteCompletion completion) const {
            return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
                return mc_library_append_playlist_async(context.Get(), Get(), id, tracks.data(), tracks.size(),
                    detail::completePlaylistWrite, state, request);
            });
        }

        /**
         * Save a captured selection, checking its library against the destination playlist.
         * @thread_any
         */
        mc_request_id SavePlaylist(
            Context& context, int64_t id, std::string_view name, const TrackList& tracks, PlaylistWriteCompletion completion) const {
            return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
                return mc_library_save_playlist_from_tracks_async(context.Get(), Get(), id, detail::checkedString(name).c_str(),
                    tracks.Get(), detail::completePlaylistWrite, state, request);
            });
        }

        /**
         * Append a selection from the same library, preserving order and duplicates.
         * @thread_any
         */
        mc_request_id AppendTracksToPlaylist(
            Context& context, int64_t id, const TrackList& tracks, PlaylistWriteCompletion completion) const {
            return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
                return mc_library_append_tracks_to_playlist_async(context.Get(), Get(), id, tracks.Get(),
                    detail::completePlaylistWrite, state, request);
            });
        }

        /**
         * Move selected playlist rows to a gap in the original playlist order.
         * @thread_any
         */
        mc_request_id MovePlaylistRows(
            Context& context, int64_t playlistId, const std::vector<size_t>& rows, size_t destination, PlaylistWriteCompletion completion) const {
            return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
                return mc_library_move_playlist_rows_async(context.Get(), Get(), playlistId, rows.data(),
                    rows.size(), destination, detail::completePlaylistWrite, state, request);
            });
        }

        /**
         * Remove selected playlist rows without replacing the remaining entries.
         * @thread_any
         */
        mc_request_id RemovePlaylistRows(
            Context& context, int64_t playlistId, const std::vector<size_t>& rows, PlaylistWriteCompletion completion) const {
            return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
                return mc_library_remove_playlist_rows_async(context.Get(), Get(), playlistId, rows.data(),
                    rows.size(), detail::completePlaylistWrite, state, request);
            });
        }

        /**
         * Change a saved playlist's name while keeping its track sequence intact.
         * @thread_any
         */
        mc_request_id RenamePlaylist(
            Context& context, int64_t id, std::string_view name, PlaylistWriteCompletion completion) const {
            return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
                return mc_library_rename_playlist_async(context.Get(), Get(), id, detail::checkedString(name).c_str(),
                    detail::completePlaylistWrite, state, request);
            });
        }

        /**
         * Delete a saved playlist from its library. The music files stay on disk.
         * @thread_any
         */
        mc_request_id DeletePlaylist(Context& context, int64_t id, PlaylistWriteCompletion completion) const {
            return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
                return mc_library_delete_playlist_async(
                    context.Get(), Get(), id, detail::completePlaylistWrite, state, request);
            });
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

    /** @} */

    inline Library TrackRef::GetLibrary() const {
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

    inline Library Context::GetDefaultLocalLibrary() const {
        mc_library* library = nullptr;
        const auto status = mc_context_get_default_local_library(this->Get(), &library);
        if (status != MC_OK) {
            throw Error(status);
        }
        return Library(library);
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

    /* A null library asks the C API to cancel the request if the selected library changes. */
    inline mc_request_id Context::FilterCategoriesByName(
        const CategoryNameQuery& query, CategoryPageCompletion completion) {
        return detail::FilterCategoriesByName(*this, nullptr, query, std::move(completion));
    }

    inline mc_request_id Context::GetRelatedCategories(
        const RelatedCategoriesQuery& query, CategoryPageCompletion completion) {
        return detail::GetRelatedCategories(*this, nullptr, query, std::move(completion));
    }

    inline mc_request_id Context::ListCategoryFields(CategoryFieldsCompletion completion) {
        return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
            return mc_library_list_category_fields_async(Get(), nullptr,
                detail::completeEntryList<std::string, const char*>, state, request);
        });
    }

    inline mc_request_id Context::QueryTracks(const TrackQuery& query, TrackQueryCompletion completion) {
        return detail::QueryTracks(*this, nullptr, query, std::move(completion));
    }

    inline mc_request_id Context::OpenTrackSearch(const TrackSearch& search, TrackSearchCompletion completion) {
        return detail::OpenTrackSearch(*this, nullptr, search, std::move(completion));
    }

    inline mc_request_id Context::OpenPlaylist(int64_t id, TrackSearchCompletion completion) {
        return detail::OpenPlaylist(*this, nullptr, id, std::move(completion));
    }

    inline mc_request_id Context::OpenCategory(
        std::string_view category, int64_t id, mc_track_search_order order, TrackSearchCompletion completion) {
        return detail::OpenCategory(*this, nullptr, category, id, order, std::move(completion));
    }

    inline mc_request_id Context::OpenDirectory(std::string_view directory, TrackSearchCompletion completion) {
        return detail::OpenDirectory(*this, nullptr, directory, std::move(completion));
    }

    inline mc_request_id Context::ListPlaylists(PlaylistListCompletion completion) {
        return detail::ListPlaylists(*this, nullptr, std::move(completion));
    }

}}}

#endif
