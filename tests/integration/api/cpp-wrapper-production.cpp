#include "cpp-wrapper-cases.h"
#include <musikcore/musikcore.hpp>
#include "../../support/CoreRuntime.h"
#include <musikcore/message-queue.hpp>
#include <musikcore/library/QueryRegistry.h>
#include <musikcore/library/query/SearchTrackListQuery.h>
#include <musikcore/library/query/CategoryListQuery.h>
#include <musikcore/library/query/SetTrackRatingQuery.h>
#include <musikcore/library/query/TrackMetadataBatchQuery.h>

#include <algorithm>
#include <array>
#include <filesystem>
#include <limits>
#include <set>

namespace wrapper_tests {
    /* Reenter the queue during payload destruction to catch cleanup-under-lock deadlocks and delivery to
       unregistered targets. */
    bool checkMessageCleanup() {
        using namespace musik::core::runtime;
        MessageQueue queue;
        struct Target final : IMessageTarget {
            /* Stay inert so the case observes cleanup/reentrancy, not a handler side effect. */
            void ProcessMessage(IMessage&) override {}
        } target, nested;
        queue.Register(&target);
        queue.Register(&nested);
        bool destroyed = false;
        struct Cleanup final : Message {
            /* Keep the queue and peer alive until payload destruction can reenter Unregister. */
            Cleanup(MessageQueue& queue, IMessageTarget* target, IMessageTarget& nested, bool& destroyed)
                : Message(target, 1, 0, 0), queue(queue), nested(nested), destroyed(destroyed) {}

            /* Real payload owners can unregister dependencies during teardown;
               doing this under the queue mutex used to deadlock. */
            ~Cleanup() {
                this->queue.Unregister(&this->nested);
                this->destroyed = true;
            }

            MessageQueue& queue;
            IMessageTarget& nested;
            bool& destroyed;
        };
        queue.Post(std::make_shared<Cleanup>(queue, &target, nested, destroyed));
        const bool passed = queue.Remove(&target) == 1 && destroyed && !queue.Contains(&target);
        queue.Unregister(&target);

        /* Both messages become dispatch-ready together. The first handler
           unregisters the second to expose stale target checks made too early. */
        struct Counter final : IMessageTarget {
            /* Any invocation means an unregistered target still received its batched message. */
            void ProcessMessage(IMessage&) override { ++this->calls; }
            unsigned calls = 0;
        } counter;
        struct Unsubscriber final : IMessageTarget {
            /* Reference the test-owned peer so the first callback can unregister the second target. */
            Unsubscriber(MessageQueue& queue, IMessageTarget& peer) : queue(queue), peer(peer) {}

            /* Invalidate a later target from inside dispatch, outside the queue's signal lock. */
            void ProcessMessage(IMessage&) override { this->queue.Unregister(&this->peer); }

            MessageQueue& queue;
            IMessageTarget& peer;
        } first(queue, counter);
        queue.Register(&first);
        queue.Register(&counter);
        queue.Post(Message::Create(&first, 1));
        queue.Post(Message::Create(&counter, 1));
        queue.Dispatch();
        queue.Unregister(&first);

        /* Destruction with undelivered messages must release their payloads
           while queue members still exist for any reentrant unregister calls. */
        bool releasedAtDestruction = false;
        Target pendingTarget, pendingPeer;
        {
            MessageQueue retiring;
            retiring.Register(&pendingTarget);
            retiring.Register(&pendingPeer);
            retiring.Post(std::make_shared<Cleanup>(retiring, &pendingTarget, pendingPeer, releasedAtDestruction));
        }
        return passed && counter.calls == 0 && releasedAtDestruction;
    }

    /* Verify typed remote query serialization preserves ordering/grouping and rejects malformed payloads. */
    bool checkRemoteQueryPayloads() {
        using namespace musik::core;
        using namespace musik::core::library;
        using namespace musik::core::library::query;

        const auto local = musik::core::library::DefaultLocalService();
        const auto remote = musik::core::library::DefaultRemoteService();
        const auto roundTrip = [&](db::ISerializableQuery& remoteQuery) {
            const auto server = QueryRegistry::CreateLocalQueryFor(
                remoteQuery.SerializeQuery(), local);
            if (!server || !local->EnqueueAndWait(server) || server->GetStatus() != db::IQuery::Finished) {
                return false;
            }

            remoteQuery.DeserializeResult(server->SerializeResult());
            return remoteQuery.GetStatus() == db::IQuery::Finished;
        };

        /* Exercise the same query registry and payloads the WebSocket path uses. */
        SearchTrackListQuery search(SearchTrackListQuery::MatchType::Substring,
            "Fixture Artist", TrackSortType::Album);
        if (!roundTrip(search)) return false;

        const auto& rows = search.GetResult();
        if (rows.ids.size() != 2 || rows.albumStarts != std::vector<bool>{ true, false } ||
            rows.albumDurations.count(0) != 1 || rows.albumDurations.at(0) != 2) return false;

        /* the response is keyed by ID; retain search ordering. */
        constexpr auto missingId = std::numeric_limits<int64_t>::max();
        const auto firstId = rows.ids.at(0);
        const auto secondId = rows.ids.at(1);
        constexpr auto testRating = 4;
        const auto rating = std::make_shared<SetTrackRatingQuery>(firstId, testRating);
        if (!local->EnqueueAndWait(rating) || rating->GetStatus() != db::IQuery::Finished) return false;

        TrackMetadataBatchQuery batch({ firstId, missingId, secondId });
        if (!roundTrip(batch)) return false;

        /* legacy full-track responses distinguish an absent key from empty text. */
        TrackMetadataBatchQuery emptyValue({ firstId });
        const auto idText = std::to_string(firstId);
        emptyValue.DeserializeResult("{\"result\":{\"" + idText + "\":{\"id\":" + idText +
            ",\"title\":\"\"}}}");
        const auto& emptyPage = emptyValue.Page();
        const auto titleField = std::find(emptyPage.names.begin(), emptyPage.names.end(), MC_TRACK_FIELD_TITLE);
        const auto artistField = std::find(emptyPage.names.begin(), emptyPage.names.end(), MC_TRACK_FIELD_ARTIST);
        if (emptyPage.rows.size() != 1 || titleField == emptyPage.names.end() || artistField == emptyPage.names.end() ||
            emptyPage.rows[0].fields[titleField - emptyPage.names.begin()] != std::vector<std::string>{ "" } ||
            !emptyPage.rows[0].fields[artistField - emptyPage.names.begin()].empty()) return false;
        const auto& page = batch.Page();
        if (page.rows.size() != 2 || page.total != 2) return false;
        const auto rowFor = [&](int64_t id) -> const musik::core::library::query::ProjectedTrackPage::Row* {
            const auto found = std::find_if(page.rows.begin(), page.rows.end(),
                [id](const auto& row) { return row.id == id; });
            return found == page.rows.end() ? nullptr : &*found;
        };
        const auto value = [&](const musik::core::library::query::ProjectedTrackPage::Row& row, const char* field) -> std::string {
            const auto found = std::find(page.names.begin(), page.names.end(), field);
            if (found == page.names.end()) return {};
            const auto& values = row.fields[static_cast<size_t>(found - page.names.begin())];
            return values.empty() ? std::string() : values.front();
        };
        const auto* first = rowFor(firstId);
        const auto* second = rowFor(secondId);
        return !rowFor(missingId) && first && second &&
            value(*first, MC_TRACK_FIELD_RATING) == "4" &&
            value(*first, MC_TRACK_FIELD_TITLE) == "Morning Light" &&
            value(*second, MC_TRACK_FIELD_TITLE) == "Evening Flight" &&
            value(*first, MC_TRACK_FIELD_ARTIST) == "Fixture Artist" &&
            value(*first, MC_TRACK_FIELD_ALBUM) == "Fixture Album";

    }

    /* Compare category/directory selections and read reordered duplicate IDs through the selected backend. */
    bool checkBrowseReads(const char* directory, const char* mediaDirectory) {
        using namespace musik::core;
        const auto selected = musik::core::library::DefaultLocalService();
        const auto source = OpenFixtureLibrary();
        if (!source) return false;

        mc_context_options options = MC_CONTEXT_OPTIONS_DEFAULT;
        options.services = MC_SERVICE_NONE;
        options.wakeup = query_test_wakeup;
        api::Context context(options);
        api::TrackList album;
        api::TrackList artist;
        api::TrackList folder;
        auto wake = query_test_wakeup_count();
        const auto receive = [](api::TrackList& result) {
            return [&result](mc_result status, api::TrackList tracks, std::string_view) {
                if (status == MC_OK) result = std::move(tracks);
            };
        };
        for (const auto& [key, result] : std::array{
            std::pair{MC_TRACK_FIELD_ALBUM, &album}, std::pair{MC_TRACK_FIELD_ARTIST, &artist}}) {
            using Categories = library::query::CategoryListQuery;
            const auto categories = std::make_shared<Categories>(Categories::MatchType::Substring, key);
            if (!selected->EnqueueAndWait(categories, kWaitIndefinite) || !categories->GetResult()->size()) return false;
            source->OpenCategory(context, key, categories->GetResult()->at(0).id,
                MC_TRACK_SEARCH_ALBUM, receive(*result));
            if (!query_test_wait_for_wakeup(++wake) || context.Dispatch() != MC_OK ||
                result->Size() != 2 || !result->StartsAlbum(0) || result->StartsAlbum(1) ||
                result->AlbumDurationSeconds(0) != 2) return false;
        }
        const auto path = (mediaDirectory
            ? std::filesystem::path(mediaDirectory)
            : std::filesystem::path(directory) / ".." / ".." / "media").lexically_normal();
        context.SetLibrary(*source);
        bool fieldsListed = false;
        context.ListCategoryFields([&](mc_result status, std::vector<std::string> fields, std::string_view) {
            fieldsListed = status == MC_OK &&
                std::ranges::find(fields, MC_TRACK_FIELD_ALBUM) != fields.end() &&
                std::ranges::find(fields, MC_TRACK_FIELD_ARTIST) != fields.end();
        });
        if (!query_test_wait_for_wakeup(++wake) || context.Dispatch() != MC_OK || !fieldsListed) {
            return false;
        }
        /* a valid prefix must not silently select a different directory. */
        const auto invalidPath = path.string() + '\0' + "suffix";
        for (const bool explicitLibrary : { false, true }) {
            try {
                if (explicitLibrary) {
                    source->OpenDirectory(context, invalidPath, receive(folder));
                }
                else {
                    context.OpenDirectory(invalidPath, receive(folder));
                }
                std::fputs("accepted a directory with an embedded NUL\n", stderr);
                return false;
            }
            catch (const api::Error& error) {
                if (error.Result() != MC_ERROR_INVALID_ARGUMENT) {
                    return false;
                }
            }
        }

        source->OpenDirectory(context, path.string(), receive(folder));
        if (!query_test_wait_for_wakeup(++wake) || context.Dispatch() != MC_OK ||
            folder.Size() != 2 || !folder.StartsAlbum(0) || folder.AlbumDurationSeconds(0) != 2 ||
            folder.Id(0) != album.Id(0) || folder.Id(1) != album.Id(1) ||
            artist.Id(0) != album.Id(0) || artist.Id(1) != album.Id(1)) return false;

        const std::array ids{album.Id(1), album.Id(0), album.Id(1)};
        const auto queue = source->MakeTrackList(ids.data(), ids.size());
        api::TrackPage page;
        queue.Read(context, {0, ids.size(), {MC_TRACK_FIELD_TITLE}},
            [&](mc_result status, api::TrackPage tracks, std::string_view) {
                if (status == MC_OK) page = std::move(tracks);
            });
        return query_test_wait_for_wakeup(++wake) && context.Dispatch() == MC_OK && page.Size() == ids.size() &&
            page.Id(0) == ids[0] && page.Id(1) == ids[1] && page.Id(2) == ids[2] &&
            page.Track(0).Title() == "Evening Flight" && page.Track(1).Title() == "Morning Light" &&
            page.Track(2).Title() == "Evening Flight";
    }

    /* Switch the selected backend while retaining an identity so reads cannot silently use another
       library with colliding IDs. */
    bool checkSelectedBackend() {
        using namespace musik::core::api;

        using namespace musik::core;
        const auto library = OpenFixtureLibrary();
        if (!library) return false;
        mc_result completed = MC_OK;
        TrackList tracks;
        mc_context_options options = MC_CONTEXT_OPTIONS_DEFAULT;
        options.services = MC_SERVICE_NONE;
        options.wakeup = query_test_wakeup;
        Context context(options);
        const auto wakes = query_test_wakeup_count();

        /* A retained handle keeps its backend after the current selection clears. */
        context.SetLibrary(*library);
        if (mc_context_set_library(context.Get(), nullptr) != MC_OK || context.GetLibrary()) {
            return false;
        }

        library->OpenTrackSearch(context, TrackSearch{ { "Fixture Artist" } },
            [&](mc_result status, TrackList result, std::string_view) {
                if (status == MC_OK) tracks = std::move(result);
            });
        if (!query_test_wait_for_wakeup(wakes + 1) || context.Dispatch() != MC_OK || tracks.Size() != 2) return false;

        /* Closing the library rejects reads even while its database file is present. */
        musik::core::library::DefaultLocalService()->Close();
        library->OpenTrackSearch(context, TrackSearch{ { "Fixture Artist" } },
            [&](mc_result status, TrackList, std::string_view) { completed = status; });
        return query_test_wait_for_wakeup(wakes + 2) && context.Dispatch() == MC_OK && completed == MC_ERROR_IO;
    }
}
