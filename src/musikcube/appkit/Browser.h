#import <AppKit/AppKit.h>
#include <musikcore/musikcore.hpp>
#include <shared/queue-removal.h>
#include <shared/LibrarySettings.h>
#include "DataRefresh.h"
#import "TrackResults.h"
#import "LibraryBar.h"
#import "PlaylistEditor.h"
#import "SmartPlaylistEditor.h"
#include <array>
#include <map>
#include <set>

namespace api = musik::core::api;

namespace appkit {
std::string RuntimeDirectory();
inline NSString *const closeToMenuBarKey = @"CloseToMenuBar";

inline NSString *const defaultLocalTabID = @"local";

namespace remoteKey {
    inline NSString *const identifier = @"id";
    inline NSString *const name = @"name";
    inline NSString *const host = @"host";
    inline NSString *const password = @"password";
    inline NSString *const websocketPort = @"ws";
    inline NSString *const httpPort = @"http";
    inline NSString *const tls = @"tls";
    inline NSString *const allowUntrusted = @"allow_untrusted";
    inline NSString *const controlPlayback = @"playback";
    inline NSString *const transcode = @"transcode";
    inline NSString *const format = @"format";
    inline NSString *const bitrate = @"bitrate";
}

NSDictionary *Preferences();
const musik::cube::LibrarySettings &SavedLibraries();
NSString *LocalLibraryName(musik::cube::LibraryId identity);
mc_result SaveLibraries(musik::cube::LibrarySettings &draft);
mc_result SelectLibrary(musik::cube::LibraryId id);
NSArray<NSDictionary *> *RemoteConnections();
NSArray<NSString *> *OpenRemoteIDs();
musik::cube::SavedRemoteLibrary RemoteLibraryFromFields(NSDictionary *fields);
void SetPreference(NSString *key, id value);
mc_result SaveConnections(NSArray<NSDictionary *> *remotes, NSArray<NSString *> *open);
void SavePreferences();

constexpr CGFloat iconSize = 16;
constexpr CGFloat bodyFontSize = 12;
constexpr CGFloat secondaryFontSize = 11;
constexpr CGFloat panelMargin = 20;
constexpr CGFloat fieldHeight = 24;
constexpr double maxGainDb = 20;
constexpr size_t categoryPageSize = 64;
constexpr size_t categoryCount = 3;
constexpr CGFloat sidebarRowHeight = 26;
constexpr CGFloat playlistIndent = 12;
constexpr CGFloat sidebarButtonWidth = 22;
constexpr CGFloat searchInset = 6;
constexpr NSInteger searchRow = 3;
constexpr NSInteger allTracksRow = 1;
constexpr NSInteger queueRow = 2;
constexpr size_t playlistHeading = 2;

enum class SidebarGlyph { Add, Right, Down };

constexpr NSInteger maxSpectrumBands = 64;
using SpectrumLevels = std::array<float, maxSpectrumBands>;
NSInteger spectrumBands(CGFloat width);
int litRows(float level);

struct ControlStyle {
    static const ControlStyle &current();
    virtual void drawButton(NSButton *button, BOOL hovering) const = 0;
    virtual void drawTrack(NSRect bounds, CGFloat center, BOOL enabled) const = 0;
    virtual void drawThumb(NSRect thumb, BOOL dark, BOOL pressed) const = 0;

    struct SidebarRow {
        BOOL heading, selected, dropTarget;
        CGFloat selection, hover, indent, bandWidth, iconGap;
    };
    /* returns the leading inset for the heading or icon. */
    virtual CGFloat drawRow(NSRect bounds, const SidebarRow &row) const = 0;
    virtual NSColor *sidebarText(bool selected) const;
    void drawAcceptedSearch(NSRect bounds) const;
    void drawSidebarButton(NSRect bounds, SidebarGlyph glyph, CGFloat hover, bool pressed) const;
    void drawSpectrum(NSRect bounds, const SpectrumLevels &levels, bool colored, CGFloat captionWidth) const;
    const CGFloat sidebarInset;
    const double selectionFade;

  protected:
    explicit ControlStyle(CGFloat inset, double fade = 0) : sidebarInset(inset), selectionFade(fade) {}
    ~ControlStyle() = default;
};

} // namespace appkit

inline NSString *Text(std::string_view value) {
    return [[NSString alloc] initWithBytes:value.data() length:value.size() encoding:NSUTF8StringEncoding]
               ?: @"";
}
inline NSString *Time(double seconds) {
    constexpr NSInteger secondsPerMinute = 60;
    auto n = (NSInteger)std::max(0., seconds);
    return [NSString stringWithFormat:@"%ld:%02ld", n / secondsPerMinute, n % secondsPerMinute];
}

#ifdef APPKIT_TEST
bool PrepareBackgroundWindow(NSWindow *window);
#endif

/* invisible windows may not receive animation frames while the screen is locked. */
inline bool AnimateWindow(NSWindow *window) {
    return window.alphaValue > 0 && !NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion;
}

inline void ShowWindow(NSWindow *window) {
#ifdef APPKIT_TEST
    if (PrepareBackgroundWindow(window)) {
        [window orderBack:nil];
        return;
    }
#endif
    [window makeKeyAndOrderFront:nil];
}

void ShowPlayerWindow(NSWindow *window);
void Confirm(NSWindow *window, NSAlert *alert, NSString *action, void (^accept)(void));
void CenterDialog(NSWindow *dialog, NSWindow *parent, NSSize size);
NSTextField *SettingsLabel(NSString *title);
NSGridView *SettingsGrid(NSArray *rows);
void FitSettingsPanel(NSView *view, NSWindow *parent);

NSArray<NSString *> *AppKitThemes();
NSInteger AppKitThemeIndex();
void ApplyAppKitTheme(NSInteger index);
BOOL AppKitSupportsGlass();
BOOL AppKitLiquidGlass();
BOOL PeakMeterColorsEnabled();
NSColor *AppKitTint();
void SetAppKitTint(NSColor *color);
NSColor *ThemeColor(NSString *key);
NSVisualEffectView *GlassBackdrop(NSRect frame, NSString *colorKey);
enum class ListHeader { Category, Track };
NSColor *ListHeaderColor(ListHeader header);
NSImage *ThemeIcon(NSString *name);

struct SourcePaneRow {
    enum Kind { Heading, AllTracks, Queue, Search, Source, Playlist, Draft, Pending };
    Kind kind;
    size_t index = 0;
    NSString *title = @"";
    NSString *icon = nil;
    int64_t id = 0;
    bool indented = false;
    size_t childIndex = 0, childCount = 0;
    int32_t parent = 0;
    bool expanded = false;

    auto Key() const { return std::make_tuple(this->kind, this->id, this->indented); }
};
enum class ScanRefresh { None, Categories, All };

struct Category {
    std::string field;
    size_t count = 0;
    uint64_t generation = 0;
    std::map<size_t, api::CategoryPage> pages;
    std::map<size_t, mc_request_id> pending;
    std::set<int64_t> selection;
    size_t selectionOrder = 0;
    std::string nameFilter;
    std::vector<int64_t> matchingKeys;
    mc_request_id filterRequest = 0;
};

class TableScrollPosition {
public:
    void Save(NSTableView *table);
    void Restore(NSTableView *table);
    void ScrollToTop(NSTableView *table);

private:
    std::optional<NSPoint> pending { NSZeroPoint };
};

struct LibraryView {
    std::string uuid;
    std::set<int32_t> expanded;
    std::optional<int32_t> savedSource;
    int64_t savedPlaylist = 0;
    bool savedNested = false;
    TableScrollPosition sources;
    std::array<TableScrollPosition, appkit::categoryCount> categories;
    TableScrollPosition tracks;
};

struct LocalTab {
    api::Library origin;
    api::Listener indexerListener;
    LibraryView view;
};

struct QueueOrigin {
    NSString *label = nil;
    bool offline = false;
};

struct TrackRow {
    std::optional<api::Track> item;
    QueueOrigin origin;

    bool Unavailable() const;
    id Value(NSString *column) const;
};

@interface DockView : NSView
@property(nonatomic) BOOL showsCategories;
@property(nonatomic) BOOL showsGenres;
@property(nonatomic, readonly) BOOL sourcesRight;
@property(nonatomic, readonly) CGFloat dividerThickness;
- (void)configureSources:(NSView *)sources categories:(NSArray<NSScrollView *> *)tables tracks:(NSView *)tracks;
@end

@interface SourceTable : NSTableView <NSTableViewDelegate>
@property(nonatomic, readonly) NSButton *globalPlaylistAdd;
- (void)resetAnimations;
- (void)toggleBranch:(int32_t)identity expanded:(BOOL)expanded;
- (BOOL)animatingBranch:(int32_t)identity;
- (void)syncSelection;
- (NSButton *)addButtonForSource:(int32_t)identity;
- (void)layoutActions;
@end

@class RemoteTab, MenuBarPlayer;

@interface Browser : NSObject <NSApplicationDelegate, NSTableViewDelegate, NSTableViewDataSource,
                               NSSearchFieldDelegate, NSMenuDelegate, NSWindowDelegate> {
  @private
    std::unique_ptr<api::Context> core;
    std::unique_ptr<api::Playback> playback;
    api::Listener playbackListener;
    api::Listener queueListener;
    api::Listener playlistListener;
    api::Listener equalizerListener;
    bool closing;

    NSWindow *window;
    NSStatusItem *menuBarItem;
    MenuBarPlayer *miniPlayer;
    BOOL hiddenToMenuBar;
    DockView *dockView;
    NSStackView *root, *transportContent, *transportButtons;
    NSView *transport, *sideView;
    NSVisualEffectView *tabBackdrop, *sidebarBackdrop, *playbackBackdrop, *summaryBackdrop;
    NSMutableDictionary<NSString *, NSPanel *> *floating;
    LibraryBar *libraryBar;
    NSTextField *connectionMessage;
    NSButton *reconnectButton;
    NSButton *editConnectionButton;
    std::map<musik::cube::LibraryId, LocalTab> localTabs;
    musik::cube::LibraryId activeLocal;
    NSMutableArray<RemoteTab *> *remoteTabs, *hiddenRemotes;
    /* a selected server may still be connecting when its tab becomes visible. */
    RemoteTab *daemonTab, *activeRemote, *pendingRemote, *playbackRemote;

    std::optional<api::Library> library;
    uint64_t libraryGeneration, listVersion;
    appkit::DataRefresh pendingRefresh;
    appkit::DataRefresh::Sidebar sidebarRead;
    bool dispatching, playlistsPending;
    SourceTable *sidebar;
    ListTable *tracks;
    NSArray<NSTableView *> *panes;
    NSSearchField *search;
    std::optional<decltype(SourcePaneRow{}.Key())> searchOrigin;
    std::string filterText;
    PlaylistEditor *playlistEditor;
    SmartPlaylistEditor *smartEditor;
    mc_library_capabilities libraryCapabilities;
    bool revealSavedPlaylist;
    bool nestedPlaylist, restoringView;
    std::array<Category, appkit::categoryCount> categoryStates;
    ScanRefresh scanRefresh;
    std::vector<SourcePaneRow> sourcePaneRows;
    std::vector<api::PlaylistEntry> playlists;
    std::vector<api::SourceEntry> sources;
    std::optional<int32_t> source;
    int64_t playlist;
    bool showingQueue, suppress;
    BOOL editing;

    TrackResults *rows;
    std::optional<api::PlayQueue> queue;
    QueueRemoval queueRemoval;
    std::vector<int64_t> selectionIds;
    NSSortDescriptor *manualSort;
    mc_track_search_order order;
    bool reverse;
    NSMenu *trackMenu;
    BOOL internalDrag;
    NSArray<NSNumber *> *dragRows;
    NSInteger dragCategory;
    int64_t draggedPlaylist;

    std::unique_ptr<api::Player> uriPlayer;
    std::optional<api::Track> activeTrack;
    bool loadingTrack;
    NSTextField *status, *song, *credits, *clockLabel, *durationLabel, *volumePercent;
    NSSlider *seek, *volume;
    NSButton *playButton, *shuffleButton, *repeatButton, *muteButton, *visualizerButton;
    NSArray<NSControl *> *playbackControls;
    CALayer *art;
    NSLayoutConstraint *artWidth;
    uint64_t artVersion;
    NSView *summaryPanel, *spectrumView;
    BOOL spectrumCapturing;
    NSTimer *spectrumTimer, *clockTimer, *visualizerTimer;

    NSPanel *settingsPanel;
    NSStackView *equalizer;
    NSButton *equalizerTool, *eqEnabled;
    NSPopUpButton *eqPreset, *appearanceChoice, *visualizerChoice;
    NSArray<NSSlider *> *eqSliders;
    NSArray<NSTextField *> *eqReadouts;
    NSMutableArray<NSString *> *activity;
    NSTableView *activityTable;
    NSPanel *activityPanel;
}
@property(nonatomic) BOOL queueDropTarget;
- (BOOL)resetFiltersFromCategory:(NSTableView *)table;
- (BOOL)handleCategoryKeyInTable:(NSTableView *)table event:(NSEvent *)event;
- (std::optional<api::LibraryFilter>)filterExcept:(NSInteger)pane;
- (BOOL)isPlayingRow:(NSInteger)row inTable:(NSTableView *)table;
- (void)presentError:(NSString *)message;
- (BOOL)browsingRemote;
- (void)displayLibrary:(std::optional<api::Library>)selection;
- (NSInteger)playlistIndexAtRow:(NSInteger)row;
- (void)refreshSidebar;
- (void)refreshPlaylists;
- (void)reloadSidebar;
- (void)layoutSearch;
- (void)layoutPlaylistControls;
- (const SourcePaneRow *)sidebarEntryAtRow:(NSInteger)row;
- (void)toggleSource:(int32_t)identity;
- (BOOL)showsSearchPrompt;
- (void)prepareForSearch;
- (void)refresh;
- (void)refreshTracks;
- (BOOL)canRefreshScanTracks;
- (void)clearTracks;

- (void)trackResultsChanged;
- (void)trackOrderChangedPreservingSelection:(BOOL)preserve;
- (void)resetCategory:(NSUInteger)i;
- (void)refreshQueue;
- (void)reloadQueueMetadataForTab:(RemoteTab *)tab;
- (QueueOrigin)queueOrigin:(size_t)index;
- (TrackRow)trackRow:(NSInteger)row;
- (void)reportQueueError:(mc_result)result;
- (void)report:(mc_result)result;
- (void)find:(id)sender;
@end

@interface Browser (Window)
- (void)buildWindow;
- (void)zoomInterface:(NSMenuItem *)sender;
@end

@interface Browser (MenuBar)
- (void)restorePlayer:(id)sender;
- (void)dismissMiniPlayer;
- (void)setMenuBarEnabled:(BOOL)enabled;
@end

@interface Browser (Player)
- (void)command:(id)sender;
- (void)seek:(NSSlider *)sender;
- (void)updateTransport;
- (void)updateArt;
- (void)buildTransport;
- (BOOL)transportControlsFlipped;
- (void)toggleTransportControls:(id)sender;
- (void)buildMenus;
- (void)addLibrary:(NSButton *)sender;
- (LibraryBar *)buildLibraryBar;
- (BOOL)canScanLibrary;
- (void)rescan:(id)sender;
@end

/* contextual commands can outlive a row reorder or tab switch. */
@interface PlaylistMenuItem : NSMenuItem
@property(nonatomic) uint64_t generation;
@property(nonatomic) BOOL nested;
@end

@interface Browser (Playlists)
- (BOOL)canWritePlaylists;
- (BOOL)canEditSmartPlaylists;
- (BOOL)isCurrentLibrary:(uint64_t)generation;
- (const api::PlaylistEntry *)selectedPlaylist;
- (const api::PlaylistEntry *)playlistForAction:(id)sender;
- (BOOL)manualPlaylist;
- (NSMenu *)creationMenu:(NSButton *)button;
- (void)choosePlaylistType:(NSButton *)sender;
- (void)newSmartPlaylist:(id)sender;
- (void)editRules:(id)sender;
- (void)saveFixedCopy:(id)sender;
- (void)openSavedPlaylist:(int64_t)identity owner:(std::optional<int32_t>)owner;
- (void)endSmartEditor:(SmartPlaylistEditor *)editor;
- (void)newPlaylist:(id)sender;
- (void)renamePlaylist:(id)sender;
- (void)deletePlaylist:(id)sender;
- (void)cancelPlaylistEdit;
@end

@interface Browser (RemoteLibraries)
- (NSString *)serverName:(const api::Library &)origin;
- (void)shutdownRemoteLibraries;
- (void)newRemoteLibrary:(id)sender;
- (void)showRemoteLibraries:(id)sender;
- (void)toggleLocalDaemon:(id)sender;
- (void)startLocalDaemon;
- (void)reconnect:(id)sender;
@end

@interface Browser (LibraryTabs)
- (void)restoreLibraryTabs;
- (LocalTab)localTab:(api::Library)origin identity:(musik::cube::LibraryId)identity;
- (LocalTab)openLocalSource:(const musik::cube::SavedLocalLibrary &)saved;
- (const api::Library &)localSource:(musik::cube::LibraryId)identity;
- (void)updateLocalTabs;
- (void)defaultLocalLibrary:(id)sender;
- (BOOL)playbackMatchesTab;
- (LibraryView &)libraryView;
- (const api::Library &)playlistLibrary;
- (void)syncTabs;
- (void)chooseLibrary:(NSSegmentedControl *)sender;
- (NSMenu *)menuForLibraryTab:(NSInteger)tag;
- (void)closeLibraryTab:(NSButton *)sender;
@end

@interface Browser (Docking)
- (void)configureDocking;
- (void)updateEqualizerPane;
- (void)toggleGenres:(id)sender;
- (void)resetLayout:(id)sender;
- (void)dockSourcesOnRight:(BOOL)right;
- (void)dockPlaybackAtTop:(BOOL)top;
- (void)dockTabsAtBottom:(BOOL)bottom;
@end

@interface Browser (Drag)
- (void)configureDragging;
- (std::vector<size_t>)selectedPositions;
- (void)playSelection:(id)sender;
- (void)playRow:(NSInteger)row;
- (void)removeRows:(id)sender;
- (void)queueSelection:(id)sender;
- (void)addSelection:(id)sender;
- (void)rate:(id)sender;
- (void)clickRating:(NSInteger)slot row:(NSInteger)row;
@end

@interface Browser (PluginSettings)
- (void)advancedSettings:(id)sender;
- (void)serverSettings:(id)sender;
- (void)plugins:(id)sender;
@end

@interface Browser (Settings)
- (void)showAppearance:(id)sender;
- (void)applyLiquidGlass;
- (void)toggleLiquidGlass:(id)sender;
- (void)togglePeakMeterColors:(id)sender;
- (void)configureOutput:(id)sender;
- (void)settings:(NSString *)name view:(NSView *)view;
@end

@interface Browser (LocalLibraries)
- (void)newLocalLibrary:(id)sender;
- (void)librarySettings:(id)sender;
@end

@interface Browser (Equalizer)
- (void)refreshEqualizer;
- (void)showEqualizer:(id)sender;
@end

@interface Browser (Extras)
- (void)showActivity:(id)sender;
- (void)record:(NSString *)line;
- (void)startSpectrum;
- (void)setSpectrumPlaying:(BOOL)playing;
- (void)openURI:(id)sender;
@end
