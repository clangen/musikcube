#ifndef MUSIKCORE_DETAIL_LIBRARY_QUERY_HPP
#define MUSIKCORE_DETAIL_LIBRARY_QUERY_HPP

#include <musikcore/library/tracks.hpp>

namespace musik { namespace core { namespace api {
    namespace detail {
        /* Reuse one terminal adapter for playlist writes so callback state is
           released once while the C error remains valid during user delivery. */
        inline void MC_CALL completePlaylistWrite(mc_result status, int64_t id, const mc_error* error, void* data) {
            const std::unique_ptr<PlaylistWriteCompletion> callback(static_cast<PlaylistWriteCompletion*>(data));
            (*callback)(status, id, AsStringView(mc_error_get_message(error)));
        }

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

        inline mc_request_id QueryTracks(
            Context& context, const mc_library* library, const TrackQuery& query, TrackQueryCompletion completion) {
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
                return mc_library_query_tracks_async(context.Get(), library, &options,
                    detail::completeLibraryRequest<mc_track_page, TrackPage, TrackQueryCompletion>, state, request);
            });
        }

        inline mc_request_id OpenTrackSearch(
            Context& context, const mc_library* library, const TrackSearch& search, TrackSearchCompletion completion) {
            std::vector<mc_category_selection> selections;
            for (const auto& item : search.filter.selections) {
                selections.push_back({ { item.field.data(), item.field.size() }, item.key });
            }
            mc_track_search options = MC_TRACK_SEARCH_DEFAULT;
            options.filter = { { search.filter.trackFilter.data(), search.filter.trackFilter.size() },
                search.filter.trackMatchMode, selections.data(), selections.size() };
            options.order = search.order;
            return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
                return mc_library_open_track_search_async(context.Get(), library, &options,
                    detail::completeLibraryRequest<mc_track_list, TrackList, TrackSearchCompletion>, state, request);
            });
        }

        inline mc_request_id OpenPlaylist(
            Context& context, const mc_library* library, int64_t playlistId, TrackSearchCompletion completion) {
            return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
                return mc_library_open_playlist_async(context.Get(), library, playlistId,
                    detail::completeLibraryRequest<mc_track_list, TrackList, TrackSearchCompletion>, state, request);
            });
        }

        inline mc_request_id OpenCategory(
            Context& context, const mc_library* library, std::string_view category, int64_t id, mc_track_search_order order, TrackSearchCompletion completion) {
            return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
                return mc_library_open_category_async(context.Get(), library, std::string(category).c_str(),
                    id, order, detail::completeLibraryRequest<mc_track_list, TrackList, TrackSearchCompletion>, state,
                    request);
            });
        }

        inline mc_request_id OpenDirectory(
            Context& context, const mc_library* library, std::string_view directory, TrackSearchCompletion completion) {
            return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
                return mc_library_open_directory_async(context.Get(), library, std::string(directory).c_str(),
                    detail::completeLibraryRequest<mc_track_list, TrackList, TrackSearchCompletion>, state, request);
            });
        }

        inline mc_request_id FilterCategoriesByName(
            Context& context, const mc_library* library, const CategoryNameQuery& query, CategoryPageCompletion completion) {
            auto options = mc_category_name_query MC_CATEGORY_NAME_QUERY_DEFAULT;
            options.field = { query.field.data(), query.field.size() };
            options.name_filter = { query.nameFilter.data(), query.nameFilter.size() };
            options.name_match_mode = query.nameMatchMode;
            options.anchor_key = query.anchorKey ? &*query.anchorKey : nullptr;
            options.offset = query.offset;
            options.limit = query.limit;
            return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
                return mc_library_filter_categories_by_name_async(
                    context.Get(), library, &options, detail::completeCategoryPage, state, request);
            });
        }

        inline mc_request_id GetRelatedCategories(
            Context& context, const mc_library* library, const RelatedCategoriesQuery& query, CategoryPageCompletion completion) {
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
                    context.Get(), library, &options, detail::completeCategoryPage, state, request);
            });
        }

        inline mc_request_id ListPlaylists(
            Context& context, const mc_library* library, PlaylistListCompletion completion) {
            return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
                return mc_library_list_playlists_async(context.Get(), library,
                    detail::completeEntryList<PlaylistEntry, mc_playlist_entry>, state, request);
            });
        }
    }
}}}

#endif
