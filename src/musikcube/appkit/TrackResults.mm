#import "Browser.h"
#include <musikcore/track-list-window.hpp>
#include <charconv>

namespace {
constexpr size_t pageSize = 64;
constexpr size_t batchSize = 256;

NSString *RunningTime(double seconds) {
    constexpr NSInteger secondsPerMinute = 60;
    constexpr NSInteger minutesPerHour = 60;
    constexpr NSInteger hoursPerDay = 24;
    constexpr NSInteger daysPerWeek = 7;
    const auto total = static_cast<NSInteger>(std::max(0., seconds));
    const auto minutes = total / secondsPerMinute;
    const auto hours = minutes / minutesPerHour;
    const auto days = hours / hoursPerDay;
    if (!hours) {
        return Time(seconds);
    }
    if (!days) {
        return [NSString
            stringWithFormat:@"%ld:%02ld:%02ld", hours, minutes % minutesPerHour, total % secondsPerMinute];
    }

    NSMutableString *text = [NSMutableString string];
    if (days >= daysPerWeek) {
        [text appendFormat:@"%ldw ", days / daysPerWeek];
    }
    if (days % daysPerWeek) {
        [text appendFormat:@"%ldd ", days % daysPerWeek];
    }
    [text appendFormat:@"%ldh %02ldm %02lds", hours % hoursPerDay, minutes % minutesPerHour,
                       total % secondsPerMinute];
    return text;
}

/* a playlist can include the same track more than once. keep the occurrence index with the key. */
struct SortKey {
    size_t index;
    NSString *text;
    double number;
};
struct SortRead {
    uint64_t generation;
    std::string field;
    bool descending;
    std::vector<SortKey> keys;
    std::vector<api::Track> displayRows;
    bool displayOnly = false;
    bool preserveSelection = false;
};

} // namespace

@implementation TrackResults {
    __weak Browser *owner;
    api::Context *core;
    ListTable *table;
    NSTextField *status;
    std::unique_ptr<api::TrackListWindow> rows, sortedWindow, incoming;
    std::vector<size_t> displayOrder;
    std::vector<api::Track> displayRows;
    mc_request_id searchRequest, summaryRequest, sortRequest, scanRequest;
    uint64_t searchGeneration, summaryGeneration, sortGeneration;
}

- (instancetype)initWithContext:(api::Context &)context
                          table:(ListTable *)tracks
                         status:(NSTextField *)label
                          owner:(Browser *)browser {
    self = [super init];
    if (self) {
        owner = browser;
        core = &context;
        table = tracks;
        status = label;
    }
    return self;
}

- (const api::TrackList *)list {
    return rows ? &rows->Result() : nullptr;
}
- (size_t)count {
    return rows ? rows->Result().Size() : 0;
}
- (uint64_t)generation {
    return searchGeneration;
}
- (BOOL)pending {
    return searchRequest != 0;
}
- (BOOL)refreshingForScan {
    return scanRequest || incoming;
}
- (BOOL)sorting {
    return sortRequest != 0;
}

- (void)cancelSearch {
    ++searchGeneration;
    incoming.reset();
    if (scanRequest) {
        core->Cancel(std::exchange(scanRequest, 0));
    }
    if (searchRequest) {
        core->Cancel(std::exchange(searchRequest, 0));
    }
}

- (void)cancelSort {
    ++sortGeneration;
    if (sortRequest) {
        core->Cancel(std::exchange(sortRequest, 0));
    }
}

- (void)clear {
    /* accepted reads can still complete after cancellation. retire them before dropping either window. */
    [self cancelSearch];
    [self cancelSort];
    [self cancelSummary];
    displayOrder.clear();
    displayRows.clear();
    sortedWindow.reset();
    rows.reset();
    _reversed = NO;
}

- (std::unique_ptr<api::TrackListWindow>)windowFor:(api::TrackList)list staging:(bool)staging {
    std::vector<std::string> fields = {MC_TRACK_FIELD_TITLE,     MC_TRACK_FIELD_ARTIST,   MC_TRACK_FIELD_ALBUM,
                                       MC_TRACK_FIELD_GENRE,     MC_TRACK_FIELD_DURATION, MC_TRACK_FIELD_RATING,
                                       MC_TRACK_FIELD_SOURCE_ID, MC_TRACK_FIELD_TRACK};
    __weak TrackResults *weakSelf = self;
    return std::make_unique<api::TrackListWindow>(
        *core, std::move(list), std::move(fields),
        [weakSelf, staging](size_t offset, size_t count, mc_result result) mutable {
            TrackResults *current = weakSelf;
            if (!current) {
                return;
            }
            if (staging) {
                if (result != MC_OK || !current->incoming->Pending()) {
                    staging = false;
                    [current finishScanRead:result];
                }
                return;
            }
            if (result != MC_OK) {
                [current->owner report:result];
                return;
            }
            auto &window = current->sortedWindow ? current->sortedWindow : current->rows;
            if (count && window && window->IntersectsViewport(offset, count)) {
                [current->table setNeedsDisplay:YES];
            }
        });
}

- (api::TrackSearchCompletion)beginSearchReversed:(BOOL)reversed {
    /* keep the previous list visible while loading, but prevent its sort from changing the new selection. */
    [self cancelSearch];
    [self cancelSort];
    return
        [self, ticket = searchGeneration, reversed](mc_result result, api::TrackList found, std::string_view) {
            if (ticket != searchGeneration) {
                return;
            }
            searchRequest = 0;
            if (result != MC_OK) {
                [self clear];
                [owner trackResultsChanged];
                [owner report:result];
                return;
            }
            [self replaceWith:std::move(found) reversed:reversed];
        };
}

- (void)search:(const api::TrackSearch &)query inLibrary:(const api::Library &)library reversed:(BOOL)reversed {
    searchRequest = library.OpenTrackSearch(*core, query, [self beginSearchReversed:reversed]);
}

/* keep the displayed window usable for playback and selection until the new viewport is ready. */
- (void)refreshForScan:(const api::Library &)library order:(mc_track_search_order)order {
    api::TrackSearch query;
    query.order = order;
    try {
        scanRequest = library.OpenTrackSearch(*core, query,
            [self, ticket = searchGeneration](mc_result result, api::TrackList found, std::string_view) {
                if (ticket != searchGeneration) {
                    return;
                }
                scanRequest = 0;
                if (result != MC_OK || ![owner canRefreshScanTracks]) {
                    [self finishScanRead:result];
                    return;
                }
                incoming = [self windowFor:std::move(found) staging:true];
                [self loadScanViewport];
            });
    }
    catch (const api::Error &error) {
        [self finishScanRead:error.Result()];
    }
}

- (void)loadScanViewport {
    size_t count = incoming->Result().Size();
    mc_result result = MC_OK;
    if (count) {
        NSRange visible = [table rowsInRect:table.visibleRect];
        size_t first = visible.length ? std::min(visible.location, count - 1) : 0;
        size_t size = std::max(pageSize, (size_t)visible.length);
        size_t last = std::min(count, first + size) - 1;
        if (_reversed) {
            std::tie(first, last) = std::make_pair(count - last - 1, count - first - 1);
        }
        incoming->SetViewport(first, last, size);
        result = incoming->Load();
    }
    if (result != MC_OK || !incoming->Pending()) {
        [self finishScanRead:result];
    }
}

- (void)finishScanRead:(mc_result)result {
    auto ready = std::move(incoming);
    if (result != MC_OK || !ready || ![owner canRefreshScanTracks]) {
        [owner report:result];
        return;
    }
    const BOOL reversed = _reversed;
    [self clear];
    _reversed = reversed;
    rows = std::move(ready);
    /* the final refresh computes duration and size once instead of rereading the entire import per batch. */
    status.stringValue = [NSString stringWithFormat:@"%zu tracks", self.count];
    [owner trackResultsChanged];
}

- (void)openPlaylist:(int64_t)playlist inLibrary:(const api::Library &)library {
    searchRequest = library.OpenPlaylist(*core, playlist, [self beginSearchReversed:NO]);
}

- (void)showQueue:(api::TrackList)tracks {
    [self replaceWith:std::move(tracks) reversed:NO];
}

- (void)replaceWith:(api::TrackList)found reversed:(BOOL)reversed {
    [self clear];
    if (found) {
        _reversed = reversed;
        rows = [self windowFor:std::move(found) staging:false];
    }
    status.stringValue = [NSString stringWithFormat:@"%zu tracks", self.count];
    [self summaryFrom:0 seconds:0 bytes:0];
    [owner trackResultsChanged];
}

- (void)cancelSummary {
    ++summaryGeneration;
    if (summaryRequest) {
        core->Cancel(std::exchange(summaryRequest, 0));
    }
}

- (void)reloadMetadataWithSort:(NSSortDescriptor *)sort includingTotals:(BOOL)totals {
    if (!rows || self.pending) {
        return;
    }
    if (totals) {
        [self cancelSummary];
        [self summaryFrom:0 seconds:0 bytes:0];
    }
    rows->Clear();
    if (incoming) {
        /* a staged scan viewport may have read the old rating too. */
        incoming->Clear();
    }
    if (sort) {
        /* the old sorted window stays visible until the replacement order arrives. */
        [self reapplySort:sort];
    } else {
        [self updateViewport];
    }
}

- (std::optional<api::Track>)trackAtRow:(NSInteger)row {
    if (row < 0 || (size_t)row >= self.count) {
        return std::nullopt;
    }
    if (!displayRows.empty()) {
        return displayRows.at([self sourceRow:row]);
    }
    return sortedWindow ? sortedWindow->CachedTrack(row) : rows->CachedTrack([self sourceRow:row]);
}

- (BOOL)sourceRow:(size_t)index belongsTo:(int32_t)source {
    auto track = displayRows.empty() ? rows->CachedTrack(index) : displayRows.at(index);
    return track && track->Value(MC_TRACK_FIELD_SOURCE_ID) == std::to_string(source);
}

- (NSInteger)sourceRow:(NSInteger)row {
    if (row >= 0 && (size_t)row < displayOrder.size()) {
        return displayOrder[row];
    }
    return _reversed ? (NSInteger)rows->Result().Size() - 1 - row : row;
}
- (void)updateViewport {
    if (incoming) {
        [self loadScanViewport];
    }
    if (!rows || !displayRows.empty()) {
        return;
    }
    NSRange visible = [table rowsInRect:table.visibleRect];
    if (!visible.length || visible.location >= rows->Result().Size()) {
        return;
    }
    if (sortedWindow) {
        sortedWindow->SetViewport(visible.location, NSMaxRange(visible) - 1, pageSize);
        [owner report:sortedWindow->Load()];
        return;
    }
    auto first = [self sourceRow:visible.location];
    auto last = [self sourceRow:std::min(NSMaxRange(visible), rows->Result().Size()) - 1];
    rows->SetViewport(std::min(first, last), std::max(first, last), std::max(pageSize, (size_t)visible.length));
    [owner report:rows->Load()];
}
+ (NSString *)summaryForCount:(size_t)count seconds:(double)seconds bytes:(uint64_t)bytes {
    NSString *summary =
        [NSString stringWithFormat:@"song count: %zu  ·  running time: %@", count, RunningTime(seconds)];
    if (!bytes) {
        return summary;
    }
    NSString *size = [NSByteCountFormatter stringFromByteCount:bytes
                                                    countStyle:NSByteCountFormatterCountStyleFile];
    return [summary stringByAppendingFormat:@"  ·  size: %@", size];
}

- (void)summaryFrom:(size_t)offset seconds:(double)seconds bytes:(uint64_t)bytes {
    if (!rows || offset >= rows->Result().Size()) {
        return;
    }
    auto token = summaryGeneration;
    api::TrackRange range{offset, batchSize, {MC_TRACK_FIELD_DURATION, MC_TRACK_FIELD_FILESIZE}};
    summaryRequest = rows->Result().Read(
        *core, range,
        [self, token, offset, seconds, bytes](mc_result r, api::TrackPage page, std::string_view) mutable {
            if (token != summaryGeneration || !rows) {
                return;
            }
            summaryRequest = 0;
            if (r != MC_OK || !page.Size()) {
                return;
            }
            for (size_t i = 0; i < page.Size(); ++i) {
                auto track = page.Track(i);
                seconds += track.Duration().value_or(std::chrono::seconds(0)).count();
                auto size = track.Value(MC_TRACK_FIELD_FILESIZE);
                uint64_t n = 0;
                if (!size.empty() &&
                    std::from_chars(size.data(), size.data() + size.size(), n).ec == std::errc{}) {
                    bytes += n;
                }
            }
            if (offset + page.Size() < rows->Result().Size()) {
                [self summaryFrom:offset + page.Size() seconds:seconds bytes:bytes];
            } else {
                status.stringValue = [TrackResults summaryForCount:self.count seconds:seconds bytes:bytes];
            }
        });
}
- (void)sortBy:(NSSortDescriptor *)descriptor {
    [self sortBy:descriptor preservingSelection:NO];
}

- (void)reapplySort:(NSSortDescriptor *)descriptor {
    [self sortBy:descriptor preservingSelection:YES];
}

- (void)sortBy:(NSSortDescriptor *)descriptor preservingSelection:(BOOL)preserve {
    if (!self.count || self.pending) {
        return;
    }
    [self cancelSort];
    if (!descriptor) {
        displayOrder.clear();
        displayRows.clear();
        sortedWindow.reset();
        [owner trackOrderChangedPreservingSelection:NO];
        return;
    }
    NSDictionary *fields = @{
        @"Library" : @"Library",
        @"#" : @MC_TRACK_FIELD_TRACK,
        @"Title" : @MC_TRACK_FIELD_TITLE,
        @"Artist" : @MC_TRACK_FIELD_ARTIST,
        @"Album" : @MC_TRACK_FIELD_ALBUM,
        @"Genre" : @MC_TRACK_FIELD_GENRE,
        @"Time" : @MC_TRACK_FIELD_DURATION,
        @"Rating" : @MC_TRACK_FIELD_RATING
    };
    NSString *key = fields[descriptor.key];
    if (!key) {
        return;
    }
    auto sort = std::make_shared<SortRead>();
    sort->generation = sortGeneration;
    sort->preserveSelection = preserve;
    sort->descending = !descriptor.ascending;
    sort->field = key.UTF8String;
    // Display-only and unresolved rows cannot be copied into an actionable selection.
    for (size_t i = 0; i < rows->Result().Size(); ++i) {
        if (!rows->Result().Id(i)) {
            sort->displayOnly = true;
            break;
        }
    }
    [self readSort:sort];
}
- (void)readSort:(std::shared_ptr<SortRead>)sort {
    size_t offset = sort->keys.size(), count = rows->Result().Size();
    if (offset < count) {
        std::string_view field = sort->field;
        api::TrackRange range{offset, batchSize, {field == "Library" ? MC_TRACK_FIELD_TITLE : field}};
        if (sort->displayOnly) {
            range.fields = {MC_TRACK_FIELD_TITLE,     MC_TRACK_FIELD_ARTIST,   MC_TRACK_FIELD_ALBUM,
                            MC_TRACK_FIELD_GENRE,     MC_TRACK_FIELD_DURATION, MC_TRACK_FIELD_RATING,
                            MC_TRACK_FIELD_SOURCE_ID, MC_TRACK_FIELD_TRACK};
        }
        sortRequest = rows->Result().Read(
            *core, range, [self, sort, offset](mc_result r, api::TrackPage page, std::string_view) {
                if (sort->generation != sortGeneration) {
                    return;
                }
                sortRequest = 0;
                if (r != MC_OK || !page.Size()) {
                    [owner report:r];
                    return;
                }
                for (size_t i = 0; i < page.Size(); ++i) {
                    auto track = page.Track(i);
                    if (sort->displayOnly) {
                        sort->displayRows.push_back(track);
                    }
                    auto value = sort->field == "Library" ? [owner queueOrigin:offset + i].label
                                                          : Text(track.Value(sort->field));
                    bool numeric = sort->field == MC_TRACK_FIELD_TRACK ||
                                   sort->field == MC_TRACK_FIELD_DURATION ||
                                   sort->field == MC_TRACK_FIELD_RATING;
                    sort->keys.push_back({offset + i, numeric ? nil : value, value.doubleValue});
                }
                [self readSort:sort];
            });
        return;
    }
    std::stable_sort(sort->keys.begin(), sort->keys.end(), [sort](const SortKey &a, const SortKey &b) {
        if (a.text) {
            auto result = [a.text localizedStandardCompare:b.text];
            return result == (sort->descending ? NSOrderedDescending : NSOrderedAscending);
        }
        return sort->descending ? a.number > b.number : a.number < b.number;
    });
    std::vector<size_t> order;
    for (const auto &key : sort->keys) {
        order.push_back(key.index);
    }
    if (sort->displayOnly) {
        sortedWindow.reset();
    } else if (count) {
        try {
            auto ordered = rows->Result().CopyRows(order.data(), order.size());
            sortedWindow = [self windowFor:std::move(ordered) staging:false];
        } catch (const api::Error &error) {
            [owner report:error.Result()];
            return;
        }
    }
    /* a selection can change while the sort is reading. map occurrences just before installing it. */
    NSMutableIndexSet *selection = nil;
    NSInteger lead = -1, anchor = -1;
    if (sort->preserveSelection && table.selectedRow >= 0 && displayOrder != order) {
        selection = [NSMutableIndexSet indexSet];
        auto selected = [NSMutableIndexSet indexSet];
        [table.selectedRowIndexes enumerateIndexesUsingBlock:^(NSUInteger row, BOOL *stop) {
            [selected addIndex:[self sourceRow:row]];
        }];
        const size_t focused = [self sourceRow:table.selectedRow];
        const size_t start = [self sourceRow:table.selectionAnchor];
        for (size_t i = 0; i < order.size(); ++i) {
            if ([selected containsIndex:order[i]]) {
                [selection addIndex:i];
            }
            if (order[i] == focused) {
                lead = i;
            }
            if (order[i] == start) {
                anchor = i;
            }
        }
    }
    displayOrder = std::move(order);
    displayRows = std::move(sort->displayRows);
    [owner trackOrderChangedPreservingSelection:sort->preserveSelection];
    if (selection) {
        [table restoreSelection:selection lead:lead anchor:anchor];
    }
}
@end
