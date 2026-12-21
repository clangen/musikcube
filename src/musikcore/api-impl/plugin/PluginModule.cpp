#include "PluginModule.h"
#include <musikcore/runtime/Dispatcher.h>
#include <musikcore/common/Contract.h>
#include "../common/error.h"
#include <musikcore/plugin/output.h>
#include <musikcore/plugin/decoder.h>
#include <musikcore/plugin/tag.h>
#include <musikcore/plugin/indexer.h>
#include <cmath>
#include <musikcore/plugin/dsp.h>
#include <musikcore/plugin/analyzer.h>
#include <musikcore/plugin/encoder.h>

#include "../common/primitives.h"
#include <musikcore/plugin/playback-remote.h>
#include <musikcore/plugin/visualizer.h>
#include <musikcore/plugin/settings.h>
#include <utf8.h>
#include <climits>
#include <cstring>
#include <unordered_set>
#include <utility>
#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace musik { namespace core { namespace ffi {
    namespace {
        /* accept empty text or valid UTF-8 without embedded NUL bytes, up to
        maximum bytes. nonempty views require data. bound metadata copies and
        reject invalid Unicode before passing text to logs or the UI. */
        bool validText(mc_string_view text, size_t maximum = MC_PLUGIN_METADATA_MAX_BYTES) {
            return text.length <= maximum && valid_text(text) &&
                (!text.length || utf8::is_valid(text.data, text.data + text.length));
        }

        bool validText(const char* text, size_t maximum = MC_PLUGIN_METADATA_MAX_BYTES) {
            if (!text) {
                return true;
            }
            size_t size = 0;
            while (size <= maximum && text[size]) {
                ++size;
            }
            return size <= maximum && utf8::is_valid(text, text + size);
        }

        /* accept 1..MC_PLUGIN_ID_MAX_BYTES ASCII characters from [A-Za-z0-9_.-].
        stable identifiers exclude whitespace and non-ASCII text so matching
        needs no locale rules or Unicode normalization. */
        bool validId(const char* id) {
            if (!id || !*id || !validText(id, MC_PLUGIN_ID_MAX_BYTES)) {
                return false;
            }
            for (size_t i = 0; id[i]; ++i) {
                const char c = id[i];
                if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' ||
                        c == '_' || c == '-'))
                {
                    return false;
                }
            }
            return true;
        }

        bool compatible(uint32_t version, uint32_t supported) {
            return version != 0 && MC_ABI_VERSION_MAJOR(version) == MC_ABI_VERSION_MAJOR(supported) &&
                MC_ABI_VERSION_MINOR(version) <= MC_ABI_VERSION_MINOR(supported);
        }

        template<typename Methods> constexpr size_t requiredMethodsSize = sizeof(Methods);
        template<> constexpr size_t requiredMethodsSize<mc_playback_remote_vtable> =
            offsetof(mc_playback_remote_vtable, library_changed);
        template<> constexpr size_t requiredMethodsSize<mc_output_vtable> = offsetof(mc_output_vtable, flush);
        template<> constexpr size_t requiredMethodsSize<mc_decoder_vtable> = offsetof(mc_decoder_vtable, get_format);
        template<> constexpr size_t requiredMethodsSize<mc_stream_vtable> = offsetof(mc_stream_vtable, set_seek_pending);

        /* validate a factory once, while it can still be rejected as a whole. */
        template<typename Factory, typename Check>
        bool validFactory(const mc_plugin_capability& capability, Check check) {
            if (capability.api_size < sizeof(Factory) || reinterpret_cast<uintptr_t>(capability.api) % alignof(Factory)) {
                return false;
            }
            const auto& factory = *static_cast<const Factory*>(capability.api);
            const auto* methods = factory.instance_api;
            using Methods = std::remove_pointer_t<decltype(methods)>;
            return factory.create && methods && reinterpret_cast<uintptr_t>(methods) % alignof(Methods) == 0 &&
                methods->struct_size >= requiredMethodsSize<std::remove_cv_t<Methods>> &&
                methods->destroy && check(factory, *methods);
        }

        bool validCapability(const std::string& id, const mc_plugin_capability& capability) {
            if (id == MC_PLUGIN_CAPABILITY_CONFIGURATION) {
                if (capability.api_size < sizeof(mc_configuration_api) ||
                    reinterpret_cast<uintptr_t>(capability.api) % alignof(mc_configuration_api))
                {
                    return false;
                }
                const auto& table = *static_cast<const mc_configuration_api*>(capability.api);
                const auto validArray = [](const auto* fields, size_t count) {
                    using Field = std::remove_reference_t<decltype(*fields)>;
                    return !count || (fields && reinterpret_cast<uintptr_t>(fields) % alignof(Field) == 0);
                };
                if (!validArray(table.integers, table.integer_count) || !validArray(table.booleans, table.boolean_count) ||
                    !validArray(table.numbers, table.number_count) || !validArray(table.texts, table.text_count))
                {
                    return false;
                }
                std::unordered_set<std::string_view> keys;
                const auto validFields = [&](const auto* fields, size_t count, auto validValue) {
                    for (size_t i = 0; i < count; ++i) {
                        const auto& field = fields[i];
                        if (!field.key || !*field.key || !validText(field.key) ||
                            !validValue(field) || !keys.emplace(field.key).second)
                        {
                            return false;
                        }
                    }
                    return true;
                };
                return validFields(table.integers, table.integer_count, [](const auto& field) {
                    return field.minimum <= field.default_value && field.default_value <= field.maximum;
                }) && validFields(table.booleans, table.boolean_count, [](const auto&) { return true; }) &&
                    validFields(table.numbers, table.number_count, [](const auto& field) {
                        return std::isfinite(field.minimum) && std::isfinite(field.maximum) &&
                            std::isfinite(field.default_value) && field.minimum <= field.default_value &&
                            field.default_value <= field.maximum && field.precision >= 0;
                    }) && validFields(table.texts, table.text_count, [](const auto& field) {
                        return validText(field.default_value);
                    });
            }
            if (id == MC_PLUGIN_CAPABILITY_TAG_READER) {
                return validFactory<mc_tag_reader_factory>(capability, [](const auto& factory, const auto& methods) {
                    return factory.can_read && methods.read;
                });
            }
            if (id == MC_PLUGIN_CAPABILITY_INDEXER_SOURCE) {
                return validFactory<mc_indexer_source_factory>(capability, [](const auto&, const auto& methods) {
                    return methods.get_info && methods.begin_scan && methods.scan && methods.validate_track &&
                        methods.end_scan && methods.interrupt;
                });
            }
            if (id == MC_PLUGIN_CAPABILITY_ENCODER) {
                if (capability.api_size < sizeof(mc_encoder_factory) ||
                    reinterpret_cast<uintptr_t>(capability.api) % alignof(mc_encoder_factory))
                {
                    return false;
                }
                const auto& factory = *static_cast<const mc_encoder_factory*>(capability.api);
                return factory.can_handle && factory.create;
            }
            if (id == MC_PLUGIN_CAPABILITY_STREAM) {
                return validFactory<mc_stream_factory>(capability, [](const auto& factory, const auto& methods) {
                    return factory.can_handle && methods.open && methods.close && methods.interrupt && methods.get_info &&
                        methods.read && methods.write && methods.seek && methods.tell;
                });
            }
            if (id == MC_PLUGIN_CAPABILITY_DECODER) {
                return validFactory<mc_decoder_factory>(capability, [](const auto& factory, const auto& methods) {
                    return factory.can_handle && methods.open && methods.interrupt && methods.decode && methods.seek &&
                        methods.get_duration && methods.set_preferred_sample_rate;
                });
            }
            if (id == MC_PLUGIN_CAPABILITY_DSP) {
                return validFactory<mc_dsp_factory>(capability, [](const auto& factory, const auto& methods) {
                    return factory.reload && methods.process;
                });
            }
            if (id == MC_PLUGIN_CAPABILITY_PLAYBACK_REMOTE) {
                return validFactory<mc_playback_remote_factory>(capability, [](const auto&, const auto& methods) {
                    return methods.changed && methods.queue_changed && methods.start && methods.request_stop &&
                        methods.join;
                });
            }
            if (id == MC_PLUGIN_CAPABILITY_ANALYZER) {
                return validFactory<mc_analyzer_factory>(capability, [](const auto&, const auto& methods) {
                    return methods.begin && methods.process && methods.finish;
                });
            }
            if (id == MC_PLUGIN_CAPABILITY_OUTPUT) {
                return validFactory<mc_output_factory>(capability, [](const auto& factory, const auto& methods) {
                    return factory.visit_devices && factory.read_default_device && methods.get_default_format &&
                        methods.prepare && methods.queue_audio_buffer && methods.pause && methods.resume &&
                        methods.set_volume && methods.get_volume && methods.stop && methods.drain && methods.get_timing;
                });
            }
            if (id == MC_PLUGIN_CAPABILITY_VISUALIZER) {
                return validFactory<mc_visualizer_factory>(capability, [](const auto& factory, const auto& methods) {
                    constexpr auto allowed = MC_VISUALIZER_INPUT_PCM | MC_VISUALIZER_INPUT_SPECTRUM;
                    return validText(factory.name) && factory.name && *factory.name && factory.inputs &&
                        !(factory.inputs & ~allowed) && methods.show && methods.hide && methods.is_visible &&
                        (!(factory.inputs & MC_VISUALIZER_INPUT_PCM) || methods.write_pcm) &&
                        (!(factory.inputs & MC_VISUALIZER_INPUT_SPECTRUM) || methods.write_spectrum);
                });
            }
            return true;
        }

        /* catch only the actual foreign entry/initialize call. host work stays
        outside this boundary, so its exceptions are not blamed on the plugin. */
        template<typename Work>
        mc_result invokePlugin(PluginCallState& calls, const char* operation, mc_error** error, Work&& work) {
            PluginCallState::Scope scope(calls);
            try {
                return work();
            }
            catch (...) {
                mc_error_destroy(error);
                return fail(MC_ERROR_PLUGIN, operation, error);
            }
        }

        /* the optional diagnostic is core-owned and may outlive native unload. */
        mc_result transferError(mc_result status, mc_error* detail, mc_error** error) {
            if (detail && mc_error_get_code(detail) != status) {
                mc_error_destroy(&detail);
                status = MC_ERROR_PLUGIN;
            }
            if (error && detail) {
                *error = detail;
            }
            else {
                mc_error_destroy(&detail);
                fail(status, "Provider initialization or negotiation failed", error);
            }
            return status;
        }
    }


    /* native handles never escape into the public C tables. */
    class NativeLibrary {
    public:
        explicit NativeLibrary(const std::string& filename) {
#ifdef _WIN32
            if (filename.size() >= static_cast<size_t>(INT_MAX)) {
                return;
            }
            const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, filename.c_str(), -1, nullptr, 0);
            if (!length) {
                return;
            }
            std::vector<wchar_t> wide(static_cast<size_t>(length));
            MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, filename.c_str(), -1, wide.data(), length);
            this->handle = LoadLibraryExW(
                wide.data(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
#else
            this->handle = dlopen(filename.c_str(), RTLD_NOW | RTLD_LOCAL);
#endif
        }
        ~NativeLibrary() { this->Close(); }

        void Close() {
            const auto handle = std::exchange(this->handle, nullptr);
            if (handle) {
#ifdef _WIN32
                FreeLibrary(handle);
#else
                dlclose(handle);
#endif
            }
        }

        MUSIK_DELETE_COPY_AND_MOVE(NativeLibrary);

        bool IsOpen() const { return this->handle != nullptr; }
        bool IsSame(const NativeLibrary& other) const { return this->handle == other.handle; }
        mc_plugin_get_api_fn Entry() const {
#ifdef _WIN32
            return reinterpret_cast<mc_plugin_get_api_fn>(GetProcAddress(this->handle, "mc_plugin_get_api"));
#else
            return reinterpret_cast<mc_plugin_get_api_fn>(dlsym(this->handle, "mc_plugin_get_api"));
#endif
        }

    private:
#ifdef _WIN32
        HMODULE handle = nullptr;
#else
        void* handle = nullptr;
#endif
    };


    std::unique_ptr<PluginModule> PluginModule::Open(const std::string& filename, runtime::Dispatcher& mainDispatcher,
        PluginLogger logger)
    {
        if (filename.empty() || filename.find('\0') != std::string::npos) {
            return {};
        }
        auto plugin = std::unique_ptr<PluginModule>(new PluginModule(filename, mainDispatcher, std::move(logger)));
        if (!plugin->native->IsOpen()) {
            return {};
        }
        return plugin;
    }

    PluginModule::PluginModule(const std::string& filename, runtime::Dispatcher& mainDispatcher, PluginLogger logger)
    : native(std::make_unique<NativeLibrary>(filename))
    , logger(std::move(logger))
    , dispatch(mainDispatcher, this->calls)
    , host { sizeof(mc_plugin_host), MC_PLUGIN_ABI_VERSION, this, Log, CreateError, DestroyError, Register,
        &dispatch.Table() }
    , metadata {
        .filename = filename,
    }
    {
        this->dispatch.Open();
        this->api.struct_size = static_cast<uint32_t>(sizeof(this->api));
    }

    PluginModule::~PluginModule() {
        const auto status = this->Stop();
        musik::contract::Assert(status == MC_OK, "Plugin destruction must run on its owning thread");
    }

    mc_result PluginModule::ValidateCallingThread() const {
        if (!this->calls.IsOwnerThread()) {
            return MC_ERROR_WRONG_THREAD;
        }
        musik::contract::Assert(!this->calls.IsActive(), "Plugin lifecycle reentered an active call");
        return MC_OK;
    }

    mc_result PluginModule::Stop() {
        if (!this->calls.IsOwnerThread()) {
            return MC_ERROR_WRONG_THREAD;
        }
        {
            std::lock_guard<std::mutex> lock(this->mutex);
            if (this->phase == Phase::Stopped) {
                return MC_OK;
            }
            musik::contract::Assert(!this->calls.IsActive(), "Plugin Stop reentered an active call");
            /* users and instances have already stopped. publish completion
            only after shutdown and native handle closure actually finish. */
            this->registrations.clear();
        }
        this->dispatch.Close();
        /* native unload can also execute DLL destructors, so keep the reentry
        guard through handle closure as well as the explicit shutdown hook. */
        PluginCallState::Scope scope(this->calls);
        if (this->needsShutdown) {
            this->needsShutdown = false;
            try {
                this->api.shutdown(this->pluginContext);
            }
            catch (...) {
                /* failed cleanup cannot prove workers stopped. never unload
                their code or continue as if this were a recoverable error. */
                musik::contract::Assert(false, "Plugin shutdown threw; cleanup is not safe");
            }
        }
        this->native->Close();
        std::lock_guard<std::mutex> lock(this->mutex);
        this->phase = Phase::Stopped;
        return MC_OK;
    }

    void MC_CALL PluginModule::Log(void* context, mc_log_level level, mc_string_view tag, mc_string_view text) noexcept {
        auto& plugin = *static_cast<PluginModule*>(context);
        if (plugin.logger && level <= MC_LOG_ERROR && validText(tag) && validText(text, MC_PLUGIN_DIAGNOSTIC_MAX_BYTES))
        {
            PluginCallState::Scope scope(plugin.calls);
            try {
                plugin.logger(level, tag, text);
            }
            catch (...) {
                /* diagnostics cannot unwind through provider code. */
            }
        }
    }

    mc_result MC_CALL PluginModule::CreateError(void*, mc_result code, mc_string_view message, mc_error** error) noexcept {
        if (!error) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        *error = nullptr;
        if (code == MC_OK || !validText(message, MC_PLUGIN_DIAGNOSTIC_MAX_BYTES)) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        try {
            const std::string text(message.data ? message.data : "", message.length);
            fail(code, text.c_str(), error);
            return *error ? MC_OK : MC_ERROR_INTERNAL;
        }
        catch (...) {
            return MC_ERROR_INTERNAL;
        }
    }

    void MC_CALL PluginModule::DestroyError(void*, mc_error** error) noexcept {
        mc_error_destroy(error);
    }

    mc_result MC_CALL PluginModule::Register(void* context, const mc_plugin_capability* capability) noexcept {
        auto& plugin = *static_cast<PluginModule*>(context);
        if (!plugin.calls.IsOwnerThread()) {
            return MC_ERROR_WRONG_THREAD;
        }
        return exception_barrier(nullptr, [&]() -> mc_result {
            std::lock_guard<std::mutex> lock(plugin.mutex);
            if (plugin.phase != Phase::Initializing) {
                return MC_ERROR_IN_FLIGHT;
            }
            if (!capability || capability->struct_size < sizeof(mc_plugin_capability) || !validId(capability->id) ||
                !capability->api || capability->api_size < sizeof(uint32_t))
            {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            uint32_t declaredSize = 0;
            std::memcpy(&declaredSize, capability->api, sizeof(declaredSize));
            if (declaredSize != capability->api_size) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            const std::string id(capability->id);
            if (!validCapability(id, *capability)) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            for (const auto& registration : plugin.registrations) {
                if (registration.id == id) {
                    return MC_ERROR_INVALID_ARGUMENT;
                }
            }
            plugin.registrations.push_back({ id, capability->api, capability->api_size, plugin.api.abi_version });
            return MC_OK;
        });
    }

    bool PluginModule::IsSameImage(const PluginModule& other) const {
        return this->native->IsSame(*other.native);
    }

    bool PluginModule::HasId(std::string_view id) const {
        std::lock_guard<std::mutex> lock(this->mutex);
        return !this->metadata.id.empty() && std::string_view(this->metadata.id) == id;
    }

    mc_result PluginModule::Identify(mc_error** error) {
        return exception_barrier(error, [&]() -> mc_result {
            const auto owner = this->ValidateCallingThread();
            if (owner != MC_OK) {
                return owner;
            }
            {
                std::lock_guard<std::mutex> lock(this->mutex);
                if (this->phase != Phase::Opened) {
                    return fail(MC_ERROR_IN_FLIGHT, "Plugin identification requires a fresh image", error);
                }
                /* a failed entry is terminal: retrying it could reuse partial
                plugin state without a defined cleanup/reset contract. */
                this->phase = Phase::Failed;
            }
            const auto entry = this->native->Entry();
            if (!entry) {
                return MC_ERROR_UNSUPPORTED;
            }
            mc_error* detail = nullptr;
            const auto status = invokePlugin(this->calls, "Plugin entry threw an exception", &detail, [&] {
                return entry(MC_PLUGIN_ABI_VERSION, &this->host, &this->api, &detail);
            });
            if (status != MC_OK) {
                return transferError(status, detail, error);
            }
            if (detail) {
                mc_error_destroy(&detail);
                return fail(MC_ERROR_PLUGIN, "Plugin returned an error with success", error);
            }
            constexpr auto required = offsetof(mc_plugin_api, application_abi_version) +
                sizeof(mc_plugin_api::application_abi_version);
            if (this->api.struct_size < required || this->api.struct_size > sizeof(mc_plugin_api) ||
                !compatible(this->api.abi_version, MC_PLUGIN_ABI_VERSION) ||
                !validId(this->api.id) || !this->api.name || !*this->api.name || !validText(this->api.name) ||
                !validText(this->api.version) || !validText(this->api.author) || !this->api.initialize ||
                !this->api.shutdown)
            {
                return fail(MC_ERROR_PLUGIN, "Invalid or incompatible plugin table", error);
            }

            if (this->api.required_application_abi || this->api.application_abi_version) {
                if (!compatible(this->api.required_application_abi, MC_ABI_VERSION)) {
                    return fail(MC_ERROR_UNSUPPORTED, "Incompatible musikcore application ABI", error);
                }
                if (this->api.application_abi_version != mc_abi_version) {
                    return fail(MC_ERROR_UNSUPPORTED, "Plugin must link the host's musikcore runtime", error);
                }
            }

            /* own metadata before initialization can start freeing plugin state.
            readers never need to follow plugin-owned views during teardown. */
            auto info = this->Describe();
            info.id = this->api.id;
            info.name = this->api.name;
            info.version = this->api.version ? this->api.version : "";
            info.author = this->api.author ? this->api.author : "";
            {
                std::lock_guard<std::mutex> lock(this->mutex);
                this->metadata = std::move(info);
                this->phase = Phase::Identified;
            }
            return MC_OK;
        });
    }

    mc_result PluginModule::Initialize(mc_error** error) {
        return exception_barrier(error, [&]() -> mc_result {
            const auto owner = this->ValidateCallingThread();
            if (owner != MC_OK) {
                return owner;
            }
            {
                std::lock_guard<std::mutex> lock(this->mutex);
                if (this->phase != Phase::Identified) {
                    return fail(MC_ERROR_IN_FLIGHT, "Plugin initialization requires successful identification", error);
                }
                this->phase = Phase::Initializing;
                this->needsShutdown = true;
            }
            mc_error* detail = nullptr;
            auto status = invokePlugin(this->calls, "Plugin initialization threw an exception", &detail, [&] {
                return this->api.initialize(&this->host, &this->pluginContext, &detail);
            });
            if (status == MC_OK && detail) {
                mc_error_destroy(&detail);
                status = MC_ERROR_PLUGIN;
            }
            {
                std::lock_guard<std::mutex> lock(this->mutex);
                this->phase = status == MC_OK ? Phase::Running : Phase::Failed;
            }
            return status == MC_OK ? MC_OK : transferError(status, detail, error);
        });
    }

    PluginInfo PluginModule::Describe() const {
        std::lock_guard<std::mutex> lock(this->mutex);
        return this->metadata;
    }

    std::optional<PluginModule::CapabilityTable> PluginModule::FindCapability(std::string_view capabilityId) const {
        std::lock_guard<std::mutex> lock(this->mutex);
        if (this->phase == Phase::Running) {
            for (const auto& registration : this->registrations) {
                if (std::string_view(registration.id) == capabilityId) {
                    return CapabilityTable { registration.api, registration.size, registration.version };
                }
            }
        }
        return {};
    }

} } }
