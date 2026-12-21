#include <musikcore/plugin.h>
#include <musikcore/plugin/indexer.h>

#include <condition_variable>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <mutex>
#include <new>
#include <string_view>

namespace {
    struct Source {
        const mc_plugin_host* host;
        std::mutex mutex;
        std::condition_variable changed;
        bool interrupted = false;
        unsigned scanNumber = 0;
    };

    std::string_view testMode() {
        const char* mode = std::getenv("MUSIKCORE_TEST_INDEX_MODE");
        return mode ? mode : "";
    }

    void log(Source& source, const char* message) {
        source.host->log(source.host->host_context, MC_LOG_INFO, { "index-gate", 10 },
            { message, std::strlen(message) });
    }

    mc_result MC_CALL create(void* context, const mc_plugin_services* services, void** output, mc_error**) {
        if (testMode() == "create-fail") {
            /* requests made before creation fails must not retain a dead source. */
            services->indexer->request_rescan(services->indexer->context);
            return MC_ERROR_IO;
        }
        *output = new (std::nothrow) Source { static_cast<const mc_plugin_host*>(context) };
        return *output ? MC_OK : MC_ERROR_INTERNAL;
    }

    void MC_CALL destroy(void* instance) { delete static_cast<Source*>(instance); }

    mc_result MC_CALL info(void*, mc_indexer_source_info* output) {
        output->source_key = "index-gate";
        output->display_name = "Index fixture";
        output->stable_ids = 1;
        const auto mode = testMode();
        if (mode == "label-empty") {
            output->display_name = nullptr;
        }
        else if (mode == "label-invalid") {
            output->display_name = "\xff";
        }
        else if (mode == "label-long") {
            static const std::string oversized(MC_PLUGIN_METADATA_MAX_BYTES + 1, 'a');
            output->display_name = oversized.c_str();
        }
        output->validate_existing_tracks = mode == "playlist-validation" ||
            mode == "validation-fail" || mode == "validation-cancel";
        return MC_OK;
    }

    mc_result MC_CALL begin(void* instance, mc_error**) {
        auto& source = *static_cast<Source*>(instance);
        std::lock_guard lock(source.mutex);
        source.interrupted = false;
        return MC_OK;
    }

    /* each record has enough metadata to be visible through the real library. */
    mc_result save(const mc_indexer_writer& writer, const char* id, bool addArtwork = false, bool addMood = false) {
        mc_indexer_track_metadata* record = nullptr;
        auto result = writer.create_record(writer.context, &record);
        if (result != MC_OK) {
            return result;
        }
        mc_metadata_writer metadata = MC_METADATA_WRITER_DEFAULT;
        result = writer.get_writer(writer.context, record, &metadata);
        if (result == MC_OK) {
            const mc_string_view value { id, std::strlen(id) };
            result = metadata.set_value(metadata.context, { "filename", 8 }, value);
            if (result == MC_OK) {
                result = metadata.set_value(metadata.context, { "title", 5 }, value);
            }
            if (result == MC_OK) {
                result = metadata.set_value(metadata.context, { "filetime", 8 }, { "-1", 2 });
            }
            if (result == MC_OK) {
                result = metadata.set_value(metadata.context, { "fixture_a", 9 }, { "shared", 6 });
            }
            if (result == MC_OK) {
                result = metadata.set_value(metadata.context, { "fixture_b", 9 }, { "shared", 6 });
            }
            if (result == MC_OK && addMood) {
                result = metadata.set_value(metadata.context, { "mood", 4 }, { "calm", 4 });
                if (result == MC_OK) {
                    result = metadata.set_value(metadata.context, { "mood", 4 }, { "bright", 6 });
                }
                if (result == MC_OK) {
                    result = metadata.set_value(metadata.context, { "play_count", 10 }, { "often", 5 });
                }
            }
            if (result == MC_OK) {
                mc_replay_gain_values gain = MC_REPLAY_GAIN_VALUES_DEFAULT;
                gain.track_gain = { 1.0f, true };
                result = metadata.set_replay_gain(metadata.context, &gain);
            }
            if (result == MC_OK && addArtwork) {
                result = metadata.set_value(metadata.context, { "album", 5 }, { "Shared", 6 });
                if (result == MC_OK) {
                    result = metadata.set_value(metadata.context, { "artist", 6 }, { "Fixture", 7 });
                }
                if (result == MC_OK) {
                    result = metadata.set_value(metadata.context, { "session", 7 }, { "Live", 4 });
                }
                if (result == MC_OK) {
                    const uint8_t artwork[] = { 1, 2, 3 };
                    result = metadata.set_artwork(metadata.context, { artwork, sizeof(artwork) });
                }
            }
            if (result == MC_OK) {
                result = writer.save(writer.context, record, value);
            }
        }
        writer.destroy_record(writer.context, &record);
        return result;
    }

    mc_result MC_CALL scan(void* instance, const mc_string_view*, size_t, const mc_indexer_writer* writer,
        mc_indexer_scan_decision* decision, mc_error**)
    {
        auto& source = *static_cast<Source*>(instance);
        if (testMode() == "metadata-rescan") {
            /* a fresh record with the same source and external ID drops its tags on the second scan. */
            *decision = MC_INDEXER_SCAN_COMMIT;
            return save(*writer, "rescan", false, ++source.scanNumber != 2);
        }
        /* A worker created by the source cannot use its scan's library connection. */
        mc_indexer_track_metadata* record = nullptr;
        if (writer->create_record(writer->context, &record) != MC_OK) {
            return MC_ERROR_PLUGIN;
        }
        mc_result foreignCheckpoint = MC_OK;
        std::thread worker([&] {
            foreignCheckpoint = writer->checkpoint(writer->context, 1);
            writer->destroy_record(writer->context, &record);
        });
        worker.join();
        if (foreignCheckpoint != MC_ERROR_WRONG_THREAD || !record) {
            return MC_ERROR_PLUGIN;
        }
        writer->destroy_record(writer->context, &record);
        /* the host must reject a foreign record before touching its contents. */
        if (writer->save(writer->context, reinterpret_cast<const mc_indexer_track_metadata*>(1), { "bad", 3 }) !=
            MC_ERROR_INVALID_ARGUMENT)
        {
            return MC_ERROR_PLUGIN;
        }
        if (writer->checkpoint(writer->context, (uint64_t) MC_INDEXER_PROGRESS_MAX + 1) !=
            MC_ERROR_INVALID_ARGUMENT)
        {
            return MC_ERROR_PLUGIN;
        }
        auto result = save(*writer, "committed");
        int64_t modified = 0;
        if (result == MC_OK && (writer->last_modified(writer->context, { "committed", 9 }, &modified) != MC_OK ||
            modified != -1))
        {
            return MC_ERROR_PLUGIN;
        }
        if (result == MC_OK) {
            result = writer->checkpoint(writer->context, 1);
        }
        const auto mode = testMode();
        if (result == MC_OK && (mode == "playlist-validation" || mode == "validation-fail" || mode == "validation-cancel")) {
            *decision = MC_INDEXER_SCAN_COMMIT;
            return MC_OK;
        }
        if (result == MC_OK && mode == "playlist") {
            log(source, "waiting");
            std::unique_lock lock(source.mutex);
            if (!source.changed.wait_for(lock, std::chrono::seconds(10),
                    [&] {
                        return source.interrupted;
                    }))
            {
                return MC_ERROR_PLUGIN;
            }
            return MC_ERROR_PLUGIN;
        }
        if (result == MC_OK) {
            result = save(*writer, "pending", mode == "cache-rollback");
        }
        if (result != MC_OK && mode == "ignore") {
            /* even a plugin that overlooks a failed write cannot commit it. */
            *decision = MC_INDEXER_SCAN_COMMIT;
            return MC_OK;
        }
        if (result != MC_OK) {
            return result;
        }
        if (mode == "cancel") {
            log(source, "waiting");
            std::unique_lock lock(source.mutex);
            if (!source.changed.wait_for(lock, std::chrono::seconds(10), [&] { return source.interrupted; })) {
                return MC_ERROR_PLUGIN;
            }
            if (writer->checkpoint(writer->context, 1) == MC_ERROR_CANCELLED) {
                log(source, "checkpoint cancelled");
            }
            *decision = MC_INDEXER_SCAN_COMMIT;
            return MC_OK;
        }
        return MC_ERROR_PLUGIN;
    }

    mc_result MC_CALL validate(
        void* instance, mc_string_view id, int64_t lastModified, const mc_indexer_writer* writer, mc_error**)
    {
        if (lastModified != -1) {
            return MC_ERROR_PLUGIN;
        }
        auto& source = *static_cast<Source*>(instance);
        const auto mode = testMode();
        if (mode == "validation-fail" || mode == "validation-cancel") {
            if (writer->remove_external_id(writer->context, id) != MC_OK) {
                return MC_ERROR_PLUGIN;
            }
            log(source, "removed");
            /* hold the deletion past the indexer's 250 ms checkpoint deadline. */
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            if (mode == "validation-fail") {
                return MC_ERROR_PLUGIN;
            }
        }
        log(source, "waiting");
        std::unique_lock lock(source.mutex);
        if (!source.changed.wait_for(lock, std::chrono::seconds(10),
                [&] {
                    return source.interrupted;
                }))
        {
            return MC_ERROR_PLUGIN;
        }
        return MC_OK;
    }

    mc_result MC_CALL end(void* instance, mc_indexer_scan_decision decision, mc_error**) {
        log(*static_cast<Source*>(instance), decision == MC_INDEXER_SCAN_ROLLBACK ? "rolled back" : "unexpected commit");
        return MC_OK;
    }

    void MC_CALL interrupt(void* instance) {
        auto& source = *static_cast<Source*>(instance);
        std::lock_guard lock(source.mutex);
        source.interrupted = true;
        source.changed.notify_all();
    }

    mc_result MC_CALL initialize(const mc_plugin_host* host, void**, mc_error**) {
        static const mc_indexer_source_vtable operations {
            .struct_size = sizeof(mc_indexer_source_vtable),
            .destroy = destroy,
            .get_info = info,
            .begin_scan = begin,
            .scan = scan,
            .validate_track = validate,
            .end_scan = end,
            .interrupt = interrupt,
        };
        /* the fixture has one session, and registration owns no resources. */
        static mc_indexer_source_factory factory = MC_INDEXER_SOURCE_FACTORY_DEFAULT;
        factory.context = const_cast<mc_plugin_host*>(host);
        factory.instance_api = &operations;
        factory.create = create;
        mc_plugin_capability capability = MC_PLUGIN_CAPABILITY_DEFAULT;
        capability.id = MC_PLUGIN_CAPABILITY_INDEXER_SOURCE;
        capability.api = &factory;
        capability.api_size = sizeof(factory);
        return host->register_plugin_capability(host->host_context, &capability);
    }

    void MC_CALL shutdown(void*) {}
}

extern "C" MC_PLUGIN_API mc_result MC_CALL mc_plugin_get_api(
    uint32_t version, const mc_plugin_host* host, mc_plugin_api* plugin, mc_error** error)
{
    const auto result = mc_plugin_host_validate(version, host, plugin, error);
    if (result != MC_OK) {
        return result;
    }
    *plugin = MC_PLUGIN_API_DEFAULT;
    plugin->id = "org.musikcube.test.index-gate";
    plugin->name = "Index gate fixture";
    plugin->version = "1";
    plugin->initialize = initialize;
    plugin->shutdown = shutdown;
    return MC_OK;
}
