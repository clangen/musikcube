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

/* subscribe to paced writes only while a managed runtime test needs to
observe audio progress. every other wait uses the real host notifications. */
class NullOutputWrites {
public:
    explicit NullOutputWrites(const std::filesystem::path& path) {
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
        this->observe(nullptr, nullptr);
#ifdef _WIN32
        FreeLibrary(this->module);
#else
        dlclose(this->module);
#endif
    }

    class Subscription {
    public:
        Subscription(const NullOutputWrites& writes, mc_wakeup_fn callback, void* data) : writes(writes) {
            this->writes.observe(callback, data);
        }

        Subscription(const Subscription&) = delete;
        Subscription& operator=(const Subscription&) = delete;

        ~Subscription() { this->writes.observe(nullptr, nullptr); }

    private:
        const NullOutputWrites& writes;
    };

private:
    using Observe = void (MC_CALL*)(mc_wakeup_fn, void*);
    Observe observe = nullptr;
#ifdef _WIN32
    HMODULE module = nullptr;
#else
    void* module = nullptr;
#endif
};
