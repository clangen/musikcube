#pragma once

#include <musikcore/context.h>
#include <cstdlib>
#include <cstdio>
#include <filesystem>
#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

/* observe admission or completion of a paced write in the instrumented sink. */
class NullOutputWrites {
public:
    enum class Stage { Admitted, Completed };

    explicit NullOutputWrites(const std::filesystem::path& path, Stage stage = Stage::Completed) : stage(stage) {
#ifdef _WIN32
        this->module = LoadLibraryW(path.c_str());
        if (this->module) {
            this->observe = reinterpret_cast<Observe>(GetProcAddress(this->module, "ObserveNullOutputWrites"));
        }
#else
        this->module = dlopen(path.c_str(), RTLD_NOW);
        if (this->module) {
            this->observe = reinterpret_cast<Observe>(dlsym(this->module, "ObserveNullOutputWrites"));
        }
#endif
        if (!this->observe) {
            std::fprintf(stderr, "missing Null Output test observer in %s\n", path.string().c_str());
            std::abort();
        }
    }

    NullOutputWrites(const NullOutputWrites&) = delete;
    NullOutputWrites& operator=(const NullOutputWrites&) = delete;

    ~NullOutputWrites() {
        this->observe(false, nullptr, nullptr);
#ifdef _WIN32
        FreeLibrary(this->module);
#else
        dlclose(this->module);
#endif
    }

    class Subscription {
    public:
        Subscription(const NullOutputWrites& writes, mc_wakeup_fn callback, void* data) : writes(writes) {
            this->writes.observe(writes.stage == Stage::Admitted, callback, data);
        }

        Subscription(const Subscription&) = delete;
        Subscription& operator=(const Subscription&) = delete;

        ~Subscription() { this->writes.observe(false, nullptr, nullptr); }

    private:
        const NullOutputWrites& writes;
    };

private:
    using Observe = void (MC_CALL*)(bool, mc_wakeup_fn, void*);
    Stage stage;
    Observe observe = nullptr;
#ifdef _WIN32
    HMODULE module = nullptr;
#else
    void* module = nullptr;
#endif
};
