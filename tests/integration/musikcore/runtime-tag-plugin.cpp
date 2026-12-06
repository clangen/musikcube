#include <musikcore/plugin/registration.hpp>
#include <condition_variable>
#include <mutex>
#include <string_view>
#include <vector>

namespace {
    std::mutex mutex;
    std::condition_variable changed;
    unsigned completed = 0;
    unsigned serialReads = 0;
    unsigned started = 0;
    bool firstReleased = false;
    bool lastEntered = false;
    bool released = false;

    mc_result MC_CALL canRead(void*, mc_string_view extension, uint32_t* supported) {
        const std::string_view name(extension.data, extension.length);
        *supported = name == "scanfixture" || name == ".scanfixture";
        return MC_OK;
    }

    mc_result MC_CALL create(void*, const mc_plugin_services*, void** instance, mc_error**) {
        *instance = &mutex;
        return MC_OK;
    }

    void MC_CALL destroy(void*) {}

    mc_result MC_CALL read(void*, mc_string_view uri, const mc_metadata_writer* writer, mc_error**) {
        const std::string_view name(uri.data, uri.length);
        const auto filename = name.substr(name.find_last_of("/\\") + 1);
        if (filename == "sibling.scanfixture" || filename == "cover.scanfixture") {
            auto result = writer->set_value(writer->context, { "album", 5 }, { "Shared", 6 });
            if (result == MC_OK) {
                result = writer->set_value(writer->context, { "artist", 6 }, { "Fixture", 7 });
            }
            if (result == MC_OK) {
                result = writer->set_value(writer->context, { "session", 7 }, { "Live", 4 });
            }
            if (result == MC_OK && filename == "cover.scanfixture") {
                const uint8_t artwork[] = { 4, 5 };
                result = writer->set_artwork(writer->context, { artwork, sizeof(artwork) });
            }
            return result;
        }
        if (filename == "last.scanfixture" || filename.find("serial-") == 0) {
            std::unique_lock lock(mutex);
            if (filename == "last.scanfixture" || ++serialReads == 2) {
                lastEntered = true;
                changed.notify_all();
                if (!changed.wait_for(lock, std::chrono::seconds(10), [] { return released; })) {
                    return MC_ERROR_PLUGIN;
                }
            }
        }
        else {
            if (filename.find("bounded-") == 0) {
                std::unique_lock lock(mutex);
                ++started;
                changed.notify_all();
                if (started == 1 && !changed.wait_for(lock, std::chrono::seconds(10), [] { return firstReleased; })) {
                    return MC_ERROR_PLUGIN;
                }
            }
            /* One image exceeds the indexer's limit for saving a completed batch. */
            static const std::vector<uint8_t> artwork(9 * 1024 * 1024, 'x');
            const auto result = writer->set_artwork(writer->context, {artwork.data(), artwork.size()});
            if (result != MC_OK) {
                return result;
            }
            std::lock_guard lock(mutex);
            ++completed;
            changed.notify_all();
        }
        return writer->set_value(writer->context, {"title", 5}, {"Fixture", 7});
    }

    mc_result MC_CALL initialize(const mc_plugin_host* host, void**, mc_error**) {
        static const mc_tag_reader_vtable methods {sizeof(methods), destroy, read};
        static const mc_tag_reader_factory factory {sizeof(factory), nullptr, &methods, canRead, create};
        return musik::core::plugin::RegisterTagReader(*host, factory);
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
    plugin->id = {"org.musikcube.test.runtime-tag", sizeof("org.musikcube.test.runtime-tag") - 1};
    plugin->name = {"Runtime tag reader", sizeof("Runtime tag reader") - 1};
    plugin->version = {"1", 1};
    plugin->initialize = initialize;
    plugin->shutdown = shutdown;
    return MC_OK;
}

extern "C" MC_PLUGIN_API bool tag_fixture_check_read_ahead() {
    std::unique_lock lock(mutex);
    const bool loaded = changed.wait_for(lock, std::chrono::seconds(5), [] { return completed >= 2; });
    const bool excess = changed.wait_for(lock, std::chrono::milliseconds(100), [] { return started > 3; });
    firstReleased = true;
    changed.notify_all();
    return loaded && !excess;
}

extern "C" MC_PLUGIN_API bool tag_fixture_saturated() {
    std::unique_lock lock(mutex);
    return changed.wait_for(lock, std::chrono::seconds(5), [] { return completed >= 3; });
}

extern "C" MC_PLUGIN_API bool tag_fixture_wait_last() {
    std::unique_lock lock(mutex);
    return changed.wait_for(lock, std::chrono::seconds(5), [] { return lastEntered; });
}

extern "C" MC_PLUGIN_API void tag_fixture_release() {
    std::lock_guard lock(mutex);
    released = true;
    changed.notify_all();
}
