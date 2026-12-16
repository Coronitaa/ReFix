#pragma once
#include "include/refix_services.h"
#include <cstdarg>
#include <cstdio>

namespace pa {

extern const refix::IRefixServices* g_services;

inline refix::IIl2CppRuntime* Il2cpp() {
    return g_services ? g_services->il2cpp : nullptr;
}

inline refix::ILocalBackend* Backend() {
    return g_services ? g_services->backend : nullptr;
}

inline refix::IEntitlements* Entitlements() {
    return g_services ? g_services->entitlements : nullptr;
}

inline void PaLog(const char* fmt, ...) {
    if (!g_services || !g_services->Log) return;
    char buf[1024];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    buf[sizeof(buf) - 1] = '\0';
    g_services->Log("%s", buf);
}

inline void* AutoSingleton(const char* ns, const char* className) {
    auto* rt = Il2cpp();
    if (!rt) return nullptr;
    void* klass = rt->FindClass(ns, className);
    if (!klass) return nullptr;
    void* instance = nullptr;
    for (int depth = 0; klass && depth < 6; ++depth, klass = rt->GetParentClass(klass)) {
        if (rt->GetStaticField(klass, "s_Singleton", &instance) && instance) return instance;
        if (rt->GetStaticField(klass, "s_SingletonMonoBehaviour", &instance) && instance) return instance;
    }
    return nullptr;
}

inline int ReadBoolGetter(void* obj, const char* getter) {
    auto* rt = Il2cpp();
    bool v = false;
    return (rt && obj && rt->CallBoolGetter(obj, getter, &v)) ? (v ? 1 : 0) : -1;
}

inline int ReadIntGetter(void* obj, const char* getter) {
    auto* rt = Il2cpp();
    int32_t v = 0;
    return (rt && obj && rt->CallInt32Getter(obj, getter, &v)) ? v : -1;
}

} // namespace pa
