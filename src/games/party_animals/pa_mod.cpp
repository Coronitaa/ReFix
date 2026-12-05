#include "include/refix_services.h"
#include "pa_hooks.h"
#include "pa_mod_context.h"

namespace pa {
const refix::IRefixServices* g_services = nullptr;
}

namespace {

void OnIl2CppReadyCallback(void* /*user_data*/) {
    pa::hooks::OnIl2CppReady();
}

} // namespace

extern "C" __declspec(dllexport) int refix_mod_init(const void* host_api) {
    if (!host_api) return -1;
    const auto* services = static_cast<const refix::IRefixServices*>(host_api);
    if (services->version < 2 || !services->il2cpp || !services->backend) {
        if (services->Log) {
            services->Log("[PA-Mod] Incompatible host services ABI (version=%u, il2cpp=%p, backend=%p)",
                          services->version, services->il2cpp, services->backend);
        }
        return -1;
    }
    pa::g_services = services;
    pa::PaLog("[PA-Mod] Party Animals LAN Overhaul mod initialized; waiting for IL2CPP runtime...");
    services->il2cpp->RegisterReadyCallback(&OnIl2CppReadyCallback, nullptr);
    return 0;
}

extern "C" __declspec(dllexport) void refix_mod_shutdown() {
    pa::hooks::Shutdown();
    pa::PaLog("[PA-Mod] Party Animals LAN Overhaul mod shut down.");
    pa::g_services = nullptr;
}

extern "C" __declspec(dllexport) void refix_mod_on_event(int /*event_id*/, const void* /*event_data*/) {
}
