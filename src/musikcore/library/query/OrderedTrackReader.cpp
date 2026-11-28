#include "OrderedTrackReader.h"
#include <musikcore/library/LocalLibraryBackend.h>
#include <musikcore/library/QueryBase.h>

namespace query = musik::core::library::query;
using musik::core::library::LocalLibraryBackend;

namespace {
    /* the caller waits for the catalog worker to finish before releasing the
    borrowed reader, query, output, or cancellation flag. */
    template<typename Query, typename Result> class TrackReadCommand final : public query::QueryBase {
    public:
        TrackReadCommand(
            const query::TrackReadBackend& reader, const Query& query, Result& result, const std::atomic_bool& canceled)
        : reader(reader)
        , query(query)
        , result(result)
        , canceled(canceled)
        {
            this->SetOptions(SuppressCompletionBroadcast);
        }

        std::string Name() override { return "TrackReadCommand"; }

    private:
        bool OnRun(musik::core::db::Connection&) override {
            return this->reader.Run(this->query, this->result, this->canceled);
        }

        const query::TrackReadBackend& reader;
        const Query& query;
        Result& result;
        const std::atomic_bool& canceled;
    };

    /* plugin workers and context requests both submit managed local reads to
    the same queue as catalog updates. standalone reads use the SQLite reader directly. */
    class OrderedTrackReader final : public query::TrackReadBackend {
    public:
        explicit OrderedTrackReader(const std::shared_ptr<LocalLibraryBackend>& library)
        : library(library)
        , reader(query::OpenTrackReadBackend(library->GetDatabaseFilename())) {}

        bool Run(const query::TrackSearchQuery& query, query::TrackSearchRows& rows,
            const std::atomic_bool& canceled) const override
        {
            return this->Dispatch(query, rows, canceled);
        }

        bool Run(const query::TrackPageQuery& query, query::ProjectedTrackPage& page,
            const std::atomic_bool& canceled) const override
        {
            return this->Dispatch(query, page, canceled);
        }

    private:
        template<typename Query, typename Result>
        bool Dispatch(const Query& query, Result& result, const std::atomic_bool& canceled) const {
            const auto command =
                std::make_shared<TrackReadCommand<Query, Result>>(*this->reader, query, result, canceled);
            return this->library->EnqueueAndWait(command, musik::core::kWaitIndefinite) >= 0 &&
                command->GetStatus() == musik::core::db::IQuery::Finished;
        }

        const std::shared_ptr<LocalLibraryBackend> library;
        const std::shared_ptr<const query::TrackReadBackend> reader;
    };
}

namespace musik { namespace core { namespace library { namespace query {
    std::shared_ptr<const query::TrackReadBackend> OpenOrderedTrackReader(
        const std::shared_ptr<LocalLibraryBackend>& library)
    {
        return std::make_shared<OrderedTrackReader>(library);
    }
} } } }
