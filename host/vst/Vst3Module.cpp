#include "vst/Vst3Module.hpp"

#ifndef HEM_VST3_HOST_NAME
#define HEM_VST3_HOST_NAME "Hybrid Elite Mafia"
#endif

#include "vst/Vst3Scanner.hpp"

#include "pluginterfaces/base/ustring.h"
#include "public.sdk/source/vst/hosting/hostclasses.h"

#include <atomic>
#include <cstdio>
#include <exception>
#include <map>
#include <mutex>

#ifdef _WIN32
#  include <windows.h>
#endif

namespace hem::vst::detail {

namespace {

class HemHostApplication final : public Steinberg::Vst::HostApplication {
public:
    Steinberg::tresult PLUGIN_API getName(Steinberg::Vst::String128 name) override {
        Steinberg::UString(name, 128).fromAscii(HEM_VST3_HOST_NAME);
        return Steinberg::kResultTrue;
    }
};

struct LoadCall {
    const std::string* path  = nullptr;
    std::string*       error = nullptr;
    ModulePtr          result;
};

void loadCall(void* opaque) {
    auto* call = static_cast<LoadCall*>(opaque);
    try {
        call->result = VST3::Hosting::Module::create(*call->path, *call->error);
    } catch (const std::exception& e) {
        call->result.reset();
        *call->error = std::string("the plugin threw an exception while loading: ") + e.what();
    } catch (...) {
        call->result.reset();
        *call->error = "the plugin threw an unknown exception while loading";
    }
}

#if defined(_MSC_VER)
// Windows structured exceptions (access violations and friends) are not C++
// exceptions. This catches them so one broken plugin cannot take the studio
// down when plugins are loaded inside the app's own process.
bool runGuarded(void (*fn)(void*), void* opaque, unsigned long& code) noexcept {
    __try {
        fn(opaque);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        code = GetExceptionCode();
        return false;
    }
}
#endif

std::mutex& registryMutex() {
    static std::mutex m;
    return m;
}

std::map<std::string, std::weak_ptr<VST3::Hosting::Module>>& registry() {
    static std::map<std::string, std::weak_ptr<VST3::Hosting::Module>> r;
    return r;
}

std::atomic<std::uint64_t> g_loadCount{0};

} // namespace

Steinberg::FUnknown* hostContext() {
    // Lives for the whole process: plugins may hold on to it until exit.
    static HemHostApplication* app = new HemHostApplication();
    return app;
}

std::uint64_t moduleLoadCount() noexcept {
    return g_loadCount.load(std::memory_order_relaxed);
}

ModulePtr acquireModule(const std::filesystem::path& path, std::string& error) {
    error.clear();
    std::error_code ec;
    std::filesystem::path resolved = std::filesystem::weakly_canonical(path, ec);
    if (ec) resolved = path;
    const std::string key = pathToUtf8(resolved);

    std::lock_guard<std::mutex> lock(registryMutex());
    auto& reg = registry();
    if (auto it = reg.find(key); it != reg.end()) {
        if (auto alive = it->second.lock()) return alive;
        reg.erase(it);
    }

    LoadCall call;
    call.path  = &key;
    call.error = &error;
#if defined(_MSC_VER)
    unsigned long code = 0;
    if (!runGuarded(&loadCall, &call, code)) {
        char buf[96];
        std::snprintf(buf, sizeof(buf),
                      "the plugin crashed while loading (Windows exception 0x%08lX)", code);
        error = buf;
        return nullptr;
    }
#else
    loadCall(&call);
#endif
    if (!call.result) {
        if (error.empty()) error = "the file could not be loaded as a VST3 plugin";
        return nullptr;
    }
    call.result->getFactory().setHostContext(hostContext());
    g_loadCount.fetch_add(1, std::memory_order_relaxed);
    reg[key] = call.result;
    return call.result;
}

} // namespace hem::vst::detail
