#pragma once

#include <musikcore/detail/state-version.hpp>
#include <musikcore/detail/track-page-cache.hpp>

namespace musik { namespace core { namespace api {

    /**
     * @ingroup cpp_library
     * Load metadata for the visible rows of a stable, ordered track result.
     * Search, album browse, and playlist views can share range loading,
     * prefetch, eviction, and stale-reply handling across local and remote
     * libraries. Callers select the metadata fields and decide when to redraw.
     * For a changing list such as the play queue, use a new window for each
     * ordered snapshot that the view displays.
     *
     * Neither copyable nor movable. Use on the dispatcher thread with a
     * longer-lived context.
     */
    class TrackListWindow {
    public:
        /* Set the memory/latency tradeoff when constructing a window: capacity
           bounds cached pages and prefetch limits read-ahead. Copyable and
           movable; both limits are measured in pages. */
        struct Options {
            size_t capacity = detail::TrackPageCache::DefaultCapacity;
            size_t prefetch = 1;
        };

        /* Called on dispatch with stored rows, if any, and the current load status. */
        /* Zero count means no rows changed. Status can include a failure to submit the next page. */
        using Changed = std::function<void(size_t offset, size_t count, mc_result status)>;

        /** Result of setting the visible range with SetViewport(). */
        enum class ViewportUpdate {
            Changed, /**< The visible range changed. */
            Unchanged, /**< The same range was already visible. */
            InvalidRange, /**< The page size is zero, the first row is outside the list, or the bounds are reversed. */
            ExceedsCapacity /**< The cache is too small for the requested range. */
        };

        TrackListWindow(Context& context, TrackList result, std::vector<std::string> fields, Changed changed)
            : TrackListWindow(context, std::move(result), std::move(fields), std::move(changed), Options{}) {}

        TrackListWindow(Context& context, TrackList result, std::vector<std::string> fields,
            Changed changed, Options options)
            : context(context), result(std::move(result)), fields(std::move(fields)),
              changed(changed ? std::make_shared<Changed>(std::move(changed)) : nullptr),
              options(options), pages(options.capacity)
        {
            if (!options.capacity) {
                throw Error(MC_ERROR_INVALID_ARGUMENT);
            }
        }

        ~TrackListWindow() { this->Clear(); }
        TrackListWindow(const TrackListWindow& other) = delete;
        TrackListWindow& operator=(const TrackListWindow& other) = delete;
        TrackListWindow(TrackListWindow&& other) = delete;
        TrackListWindow& operator=(TrackListWindow&& other) = delete;

        const TrackList& Result() const noexcept { return this->result; }
        bool Pending() const noexcept { return this->request != 0; }

        bool IntersectsViewport(size_t offset, size_t count) const noexcept {
            return this->viewportKnown && count && offset <= this->last &&
                (offset >= this->first || count > this->first - offset);
        }

        /* reuse this window's loaded page or the library's last-read metadata by ID.
           the returned view retains its storage across eviction or window destruction. */
        std::optional<Track> CachedTrack(size_t trackIndex) const {
            const auto offset = this->PageOffset(trackIndex);
            const auto* page = this->pages.Find(offset);
            if (!page || trackIndex - offset >= page->Size()) {
                return this->result.CachedTrack(
                    trackIndex, std::vector<std::string_view>(this->fields.begin(), this->fields.end()));
            }
            return page->Track(trackIndex - offset);
        }

        /* The inclusive range must fit the cache. Rejected updates leave the viewport intact. */
        ViewportUpdate SetViewport(size_t first, size_t last, size_t size) {
            if (!size || first > last || first >= this->result.Size()) return ViewportUpdate::InvalidRange;
            last = std::min(last, this->result.Size() - 1);
            if (last / size - first / size >= this->options.capacity) return ViewportUpdate::ExceedsCapacity;
            if (this->viewportKnown && size == this->pageSize && first == this->first && last == this->last) {
                return ViewportUpdate::Unchanged;
            }

            if (size != this->pageSize) this->Clear();
            if (first != this->first) this->forward = first > this->first;
            this->pageSize = size;
            this->first = first;
            this->last = last;
            this->viewportKnown = true;
            this->failed.reset();
            return ViewportUpdate::Changed;
        }

        /* discard this window's pages and cancel work so Load() fetches fresh values.
           library-cached values remain available for display while the reload runs. */
        void Clear() {
            this->windowVersion->Advance();
            if (this->request) this->context.Cancel(std::exchange(this->request, 0));
            this->pages.Clear();
            this->failed.reset();
        }

        /* Start or reprioritize loading. Synchronous submission failures return an error. */
        mc_result Load() {
            if (!this->viewportKnown) return MC_OK;
            const auto firstPage = this->PageOffset(this->first);
            const auto lastPage = this->PageOffset(this->last);
            auto next = firstPage;
            while (next < lastPage && this->pages.Find(next)) next += this->pageSize;
            const bool visibleMissing = !this->pages.Find(next);

            /* A missing visible page takes precedence over work outside the viewport. */
            if (this->request) {
                if (visibleMissing && (this->pending < firstPage || this->pending > lastPage)) {
                    this->context.Cancel(this->request);
                }
                return MC_OK;
            }

            if (!visibleMissing) {
                const auto ahead = this->PrefetchCount(firstPage, lastPage);
                auto candidate = this->forward ? lastPage : firstPage;
                for (size_t i = 0; i < ahead; ++i) {
                    candidate = this->forward ? candidate + this->pageSize : candidate - this->pageSize;
                    if (!this->pages.Find(candidate)) {
                        next = candidate;
                        break;
                    }
                }
                if (this->pages.Find(next)) return MC_OK;
            }
            if (this->failed == next) return MC_OK;

            try {
                TrackRange range{ next, this->pageSize, {} };
                for (const auto& field : this->fields) range.fields.emplace_back(field);
                const auto version = *this->windowVersion;
                const std::weak_ptr<const StateVersion> lifetime = this->windowVersion;
                this->request = ReadTracks(this->context, this->result, range,
                    [this, lifetime, version, next](mc_result status, TrackPage page, std::string_view) {
                        /* Clear or destruction can precede a completion already queued for dispatch. */
                        const auto current = lifetime.lock();
                        if (!current || *current != version) return;
                        this->Complete(next, status, std::move(page));
                    });
                this->pending = next;
                return MC_OK;
            } catch (const Error& error) {
                /* A full request queue can accept this page on a later Load. */
                if (error.Result() != MC_ERROR_BUSY && error.Result() != MC_ERROR_QUEUE_FULL) this->failed = next;
                return error.Result();
            }
        }

    private:
        size_t PageOffset(size_t trackIndex) const noexcept { return trackIndex / this->pageSize * this->pageSize; }

        size_t PrefetchCount(size_t firstPage, size_t lastPage) const noexcept {
            const auto visible = (lastPage - firstPage) / this->pageSize + 1;
            const auto available = this->forward
                ? (this->result.Size() - 1 - lastPage) / this->pageSize : firstPage / this->pageSize;
            return std::min({ this->options.prefetch, this->options.capacity - visible, available });
        }

        void Complete(size_t offset, mc_result status, TrackPage page) {
            this->request = 0;
            size_t count = 0;
            if (status == MC_OK) {
                count = page.Size();
                auto firstPage = this->PageOffset(this->first);
                auto lastPage = this->PageOffset(this->last);
                const auto prefetchSpan = this->PrefetchCount(firstPage, lastPage) * this->pageSize;
                if (this->forward) lastPage += prefetchSpan;
                else firstPage -= prefetchSpan;
                if (!this->pages.Store(offset, std::move(page), firstPage, lastPage)) count = 0;
            } else if (status != MC_ERROR_CANCELLED && status != MC_ERROR_BUSY && status != MC_ERROR_QUEUE_FULL) {
                this->failed = offset;
            }

            const auto nextStatus = (status == MC_ERROR_BUSY || status == MC_ERROR_QUEUE_FULL) ? status : this->Load();
            const auto notify = this->changed;
            if (notify) {
                (*notify)(offset, count, nextStatus == MC_OK ? status : nextStatus);
            }
        }

        Context& context;
        TrackList result;
        const std::vector<std::string> fields;
        const std::shared_ptr<const Changed> changed;
        const Options options;
        detail::TrackPageCache pages;
        std::shared_ptr<StateVersion> windowVersion = std::make_shared<StateVersion>();
        size_t pageSize = 1;
        size_t first = 0;
        size_t last = 0;
        size_t pending = 0;
        bool forward = true;
        bool viewportKnown = false;
        mc_request_id request = 0;
        std::optional<size_t> failed;
    };

} } }
