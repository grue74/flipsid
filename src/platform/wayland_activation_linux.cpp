// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise

#include "flipsid/platform/wayland_activation.h"

#include <cstdint>
#include <cstring>
#include <dlfcn.h>

namespace flipsid::platform {

namespace {

// libwayland-client's ABI, declared here instead of including its headers: the layouts
// are fixed since Wayland 1.0, and the build then needs no Wayland development files.
struct WlInterface;
struct WlMessage {
    const char* name;
    const char* signature;
    const WlInterface** types;
};
struct WlInterface {
    const char* name;
    int version;
    int methodCount;
    const WlMessage* methods;
    int eventCount;
    const WlMessage* events;
};

using CreateQueue = void* (*)(void* display);
using DestroyQueue = void (*)(void* queue);
using CreateWrapper = void* (*)(void* proxy);
using DestroyWrapper = void (*)(void* wrapper);
using SetQueue = void (*)(void* proxy, void* queue);
using MarshalConstructor = void* (*)(void* proxy, std::uint32_t opcode, const WlInterface* interface, ...);
using MarshalConstructorVersioned = void* (*)(void* proxy, std::uint32_t opcode, const WlInterface* interface,
                                               std::uint32_t version, ...);
using Marshal = void (*)(void* proxy, std::uint32_t opcode, ...);
using AddListener = int (*)(void* proxy, void (**implementation)(), void* data);
using DestroyProxy = void (*)(void* proxy);
using RoundtripQueue = int (*)(void* display, void* queue);
using Flush = int (*)(void* display);

struct Api {
    CreateQueue createQueue;
    DestroyQueue destroyQueue;
    CreateWrapper createWrapper;
    DestroyWrapper destroyWrapper;
    SetQueue setQueue;
    MarshalConstructor marshalConstructor;
    MarshalConstructorVersioned marshalConstructorVersioned;
    Marshal marshal;
    AddListener addListener;
    DestroyProxy destroyProxy;
    RoundtripQueue roundtripQueue;
    Flush flush;
    const WlInterface* registryInterface;
    const WlInterface* surfaceInterface;
};

template <typename T>
bool load(void* library, const char* name, T& out)
{
    out = reinterpret_cast<T>(dlsym(library, name));
    return out != nullptr;
}

bool loadApi(Api& api)
{
    // Only the copy SDL has loaded already: on X11 there's none, and nothing to do.
    void* library = dlopen("libwayland-client.so.0", RTLD_LAZY | RTLD_NOLOAD);
    if (library == nullptr) {
        return false;
    }
    const bool ok = load(library, "wl_display_create_queue", api.createQueue) &&
                    load(library, "wl_event_queue_destroy", api.destroyQueue) &&
                    load(library, "wl_proxy_create_wrapper", api.createWrapper) &&
                    load(library, "wl_proxy_wrapper_destroy", api.destroyWrapper) &&
                    load(library, "wl_proxy_set_queue", api.setQueue) &&
                    load(library, "wl_proxy_marshal_constructor", api.marshalConstructor) &&
                    load(library, "wl_proxy_marshal_constructor_versioned",
                         api.marshalConstructorVersioned) &&
                    load(library, "wl_proxy_marshal", api.marshal) &&
                    load(library, "wl_proxy_add_listener", api.addListener) &&
                    load(library, "wl_proxy_destroy", api.destroyProxy) &&
                    load(library, "wl_display_roundtrip_queue", api.roundtripQueue) &&
                    load(library, "wl_display_flush", api.flush) &&
                    load(library, "wl_registry_interface", api.registryInterface) &&
                    load(library, "wl_surface_interface", api.surfaceInterface);
    dlclose(library); // SDL keeps its own reference
    return ok;
}

// Opcodes from wayland.xml and xdg-activation-v1.xml.
constexpr std::uint32_t displayGetRegistry = 1;
constexpr std::uint32_t registryBind = 0;
constexpr std::uint32_t activationDestroy = 0;
constexpr std::uint32_t activationActivate = 2;

// xdg_activation_v1 as wayland-scanner would describe it. The token object is never made
// here, so its interface has no messages.
const WlInterface tokenInterface = {"xdg_activation_token_v1", 1, 0, nullptr, 0, nullptr};
const WlInterface* getTokenTypes[] = {&tokenInterface};
const WlInterface* activateTypes[] = {nullptr, nullptr}; // the wl_surface, set at run time
const WlMessage activationRequests[] = {
    {"destroy", "", nullptr},
    {"get_activation_token", "n", getTokenTypes},
    {"activate", "so", activateTypes},
};
const WlInterface activationInterface = {"xdg_activation_v1", 1, 3, activationRequests, 0, nullptr};

struct Globals {
    std::uint32_t activationName = 0;
};

void onGlobal(void* data, void*, std::uint32_t name, const char* interface, std::uint32_t)
{
    if (std::strcmp(interface, activationInterface.name) == 0) {
        static_cast<Globals*>(data)->activationName = name;
    }
}

void onGlobalRemove(void*, void*, std::uint32_t) {}

} // namespace

bool activateWaylandSurface(void* display, void* surface, const std::string& token)
{
    if (display == nullptr || surface == nullptr) {
        return false;
    }
    Api api{};
    if (!loadApi(api)) {
        return false;
    }
    activateTypes[1] = api.surfaceInterface;

    // A queue of our own, so SDL's queue never sees our registry's events.
    void* queue = api.createQueue(display);
    if (queue == nullptr) {
        return false;
    }
    void* wrapper = api.createWrapper(display);
    if (wrapper == nullptr) {
        api.destroyQueue(queue);
        return false;
    }
    api.setQueue(wrapper, queue);
    void* registry = api.marshalConstructor(wrapper, displayGetRegistry, api.registryInterface, nullptr);
    bool asked = false;
    if (registry != nullptr) {
        Globals globals;
        // The registry's listener: global, then global_remove.
        void (*implementation[2])() = {reinterpret_cast<void (*)()>(&onGlobal),
                                       reinterpret_cast<void (*)()>(&onGlobalRemove)};
        api.addListener(registry, implementation, &globals);
        api.roundtripQueue(display, queue);
        if (globals.activationName != 0) {
            void* activation = api.marshalConstructorVersioned(registry, registryBind, &activationInterface, 1u,
                                                               globals.activationName, activationInterface.name,
                                                               1u, nullptr);
            if (activation != nullptr) {
                api.marshal(activation, activationActivate, token.c_str(), surface);
                api.marshal(activation, activationDestroy);
                api.destroyProxy(activation);
                asked = true;
            }
        }
        api.destroyProxy(registry);
    }
    api.destroyWrapper(wrapper);
    api.flush(display);
    api.destroyQueue(queue);
    return asked;
}

} // namespace flipsid::platform
