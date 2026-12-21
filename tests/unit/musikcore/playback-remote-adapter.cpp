#include <musikcore/plugin/playback-remote.hpp>

#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>

/* fail with the specific contract that the generated C adapter violated. */
static void require(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "playback remote adapter: %s\n", message);
        std::abort();
    }
}

/* record calls made through the generated C table without inheriting an SDK class. */
struct TestRemote {
    explicit TestRemote(const mc_plugin_services&) {}

    /* remember the playback event delivered by the host. */
    void Changed(const mc_plugin_playback_event& event) noexcept { lastEvent = event.event; }

    /* distinguish queue notifications from playback-state notifications. */
    void QueueChanged() noexcept { ++queueChanges; }

    /* simulate a failed start after the plugin began preparing workers. */
    mc_result Start() { throw std::runtime_error("start failed"); }

    /* record the cleanup the host performs after a failed start. */
    void RequestStop() noexcept { stopped = true; }

    /* the host can join even when start did not succeed. */
    mc_result Join() { return stopped ? MC_OK : MC_ERROR_PLUGIN; }

    mc_playback_event_type lastEvent { MC_PLAYBACK_CHANGED_TRACK };
    unsigned queueChanges { 0 };
    bool stopped { false };
};

struct LibraryRemote : TestRemote {
    using TestRemote::TestRemote;

    void LibraryChanged(const mc_plugin_library_event& event) noexcept {
        ++this->calls;
        this->lastPlaylist = event.payload.playlist->payload.playlist_id;
    }

    unsigned calls { 0 };
    int64_t lastPlaylist { 0 };
};

/* capture the plugin-owned table, as the real registry does at registration. */
static mc_result MC_CALL capture(void* context, const mc_plugin_capability* capability) {
    *static_cast<const mc_playback_remote_factory**>(context) =
        static_cast<const mc_playback_remote_factory*>(capability->api);
    return MC_OK;
}

/* failed startup remains recoverable only if stop and join can still run. */
int main() {
    const mc_playback_remote_factory* factory = nullptr;
    mc_plugin_host host = MC_PLUGIN_HOST_DEFAULT;
    host.host_context = &factory;
    host.register_plugin_capability = capture;
    require(musik::core::plugin::RegisterPlaybackRemote<TestRemote>(host) == MC_OK && factory,
        "register factory");

    mc_plugin_services services = MC_PLUGIN_SERVICES_DEFAULT;
    void* instance = nullptr;
    require(factory->create(factory->context, &services, &instance, nullptr) == MC_OK && instance,
        "create instance");
    const auto* methods = factory->instance_api;
    require(!methods->library_changed, "a playback-only remote needs no library subscription");
    require(methods->start(instance, nullptr) == MC_ERROR_PLUGIN, "contain startup exception");
    mc_plugin_playback_event event = MC_PLUGIN_PLAYBACK_EVENT_DEFAULT;
    event.event = MC_PLAYBACK_CHANGED_VOLUME;
    methods->changed(instance, &event);
    methods->queue_changed(instance);
    const auto* remote = static_cast<const TestRemote*>(instance);
    require(remote->lastEvent == MC_PLAYBACK_CHANGED_VOLUME && remote->queueChanges == 1,
        "forward playback and queue notifications");
    methods->request_stop(instance);
    require(methods->join(instance, nullptr) == MC_OK, "join after failed startup");
    methods->destroy(instance);

    require(musik::core::plugin::RegisterPlaybackRemote<LibraryRemote>(host) == MC_OK,
        "register a library observer");
    methods = factory->instance_api;
    require(methods->library_changed, "install optional library callback");
    instance = nullptr;
    require(factory->create(factory->context, &services, &instance, nullptr) == MC_OK && instance,
        "create library observer");
    const auto* observer = static_cast<const LibraryRemote*>(instance);
    mc_playlist_event playlist = MC_PLAYLIST_EVENT_DEFAULT;
    playlist.type = MC_PLAYLIST_RENAMED;
    playlist.payload.playlist_id = 42;
    mc_plugin_library_event change = MC_PLUGIN_LIBRARY_EVENT_DEFAULT;
    change.payload.playlist = &playlist;
    change.type = static_cast<mc_plugin_library_event_type>(MC_PLUGIN_LIBRARY_PLAYLIST_CHANGED + 1);
    methods->library_changed(instance, &change);
    change.type = MC_PLUGIN_LIBRARY_PLAYLIST_CHANGED;
    change.struct_size = offsetof(mc_plugin_library_event, payload);
    methods->library_changed(instance, &change);
    require(!observer->calls, "ignore unknown and truncated library events");
    change.struct_size = sizeof(change);
    methods->library_changed(instance, &change);
    require(observer->calls == 1 && observer->lastPlaylist == 42, "forward the borrowed playlist event");
    methods->destroy(instance);
    return 0;
}
