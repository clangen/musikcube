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
            return { playlist.id, std::string(AsStringView(playlist.name)), source, playlist.kind };
        }

        inline void MC_CALL completePredicateQuerySchema(
            mc_result status, const mc_track_predicate_query_schema* schema, const mc_error* error, void* data)
        {
            std::unique_ptr<TrackPredicateQuerySchemaCompletion> callback(static_cast<TrackPredicateQuerySchemaCompletion*>(data));
            TrackPredicateQuerySchema result;
            try {
                if (schema) {
                    result.fields.reserve(schema->field_count);
                    for (size_t i = 0; i < schema->field_count; ++i) {
                        result.fields.push_back({ schema->fields[i].key, schema->fields[i].type });
                    }
                    result.customTagType = schema->custom_tag_type;
                    if (schema->test_count) {
                        result.tests.assign(schema->tests, schema->tests + schema->test_count);
                    }
                    if (schema->order_count) {
                        result.orders.assign(schema->orders, schema->orders + schema->order_count);
                    }
                }
            }
            catch (const std::bad_alloc&) {
                (*callback)(MC_ERROR_INTERNAL, {}, "Could not retain track predicate query schema");
                return;
            }
            (*callback)(status, std::move(result), AsStringView(mc_error_get_message(error)));
        }

        /* core delivers one validated, depth-limited tree in preorder. */
        inline Predicate copyPredicate(const mc_predicate_node*& next) {
            const auto& node = *next++;
            Predicate result;
            result.op = node.op;
            result.field = node.field ? node.field : "";
            result.text = node.text ? node.text : "";
            result.number = node.number;
            result.children.reserve(node.child_count);
            for (uint32_t i = 0; i < node.child_count; ++i) {
                result.children.push_back(copyPredicate(next));
            }
            return result;
        }

        inline void MC_CALL completeSmartPlaylistDefinition(mc_result status, const mc_playlist_entry* entry,
            const mc_track_predicate_query* query, uint64_t revision, const mc_error* error, void* data)
        {
            std::unique_ptr<SmartPlaylistDefinitionCompletion> callback(
                static_cast<SmartPlaylistDefinitionCompletion*>(data));
            SmartPlaylistDefinition result;
            try {
                if (entry && query) {
                    const auto* next = query->predicate.nodes;
                    result.entry = copyEntry(*entry);
                    result.query.predicate = copyPredicate(next);
                    result.query.order = query->order;
                    result.query.maxTracks = query->max_tracks;
                    result.revision = revision;
                }
            }
            catch (const std::bad_alloc&) {
                (*callback)(MC_ERROR_INTERNAL, {}, "Could not retain smart playlist definition");
                return;
            }
            (*callback)(status, std::move(result), AsStringView(mc_error_get_message(error)));
        }

        template<typename Completion, typename Start>
        inline mc_request_id submitPredicateQuery(const TrackPredicateQuery& query, Completion completion, Start start) {
            /* the draft has no depth guarantee until core validates it. avoid recursive traversal. */
            std::vector<mc_predicate_node> nodes;
            std::vector<const Predicate*> pending { &query.predicate };
            while (!pending.empty()) {
                const auto& rule = *pending.back();
                pending.pop_back();
                if (hasEmbeddedNull(rule.field) || hasEmbeddedNull(rule.text)) {
                    throw Error(MC_ERROR_INVALID_ARGUMENT);
                }
                if (rule.children.size() > UINT32_MAX) {
                    throw Error(MC_ERROR_REQUEST_TOO_LARGE);
                }
                nodes.push_back({ rule.op, static_cast<uint32_t>(rule.children.size()),
                    rule.field.empty() ? nullptr : rule.field.c_str(),
                    rule.text.empty() ? nullptr : rule.text.c_str(), rule.number });
                for (auto it = rule.children.rbegin(); it != rule.children.rend(); ++it) {
                    pending.push_back(&*it);
                }
            }
            const mc_track_predicate_query options { sizeof(mc_track_predicate_query), { nodes.data(), nodes.size() },
                query.order, query.maxTracks };
            return submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
                return start(&options, state, request);
            });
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
            QueryStrings strings;
            const auto fields = strings.Fields(query.fields);

            mc_track_query options = MC_TRACK_QUERY_DEFAULT;
            options.filter = strings.Filter(query.filter);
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
            QueryStrings strings;
            mc_track_search options = MC_TRACK_SEARCH_DEFAULT;
            options.filter = strings.Filter(search.filter);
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
                return mc_library_open_category_async(context.Get(), library, checkedString(category).c_str(),
                    id, order, detail::completeLibraryRequest<mc_track_list, TrackList, TrackSearchCompletion>, state,
                    request);
            });
        }

        inline mc_request_id OpenDirectory(
            Context& context, const mc_library* library, std::string_view directory, TrackSearchCompletion completion) {
            return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
                return mc_library_open_directory_async(context.Get(), library, checkedString(directory).c_str(),
                    detail::completeLibraryRequest<mc_track_list, TrackList, TrackSearchCompletion>, state, request);
            });
        }

        inline mc_request_id FilterCategoriesByName(
            Context& context, const mc_library* library, const CategoryNameQuery& query, CategoryPageCompletion completion) {
            QueryStrings strings;
            auto options = mc_category_name_query MC_CATEGORY_NAME_QUERY_DEFAULT;
            options.field = strings.Copy(query.field);
            options.name_filter = strings.Copy(query.nameFilter);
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
            QueryStrings strings;
            auto options = mc_related_categories_query MC_RELATED_CATEGORIES_QUERY_DEFAULT;
            options.field = strings.Copy(query.field);
            options.name_filter = strings.Copy(query.nameFilter);
            options.filter = strings.Filter(query.filter);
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
