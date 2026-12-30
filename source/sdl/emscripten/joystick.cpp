// Copyright (C) 2026 The Boxedwine Team
// SPDX-License-Identifier: GPL-2.0-or-later

#if defined(__EMSCRIPTEN__) && defined(BOXEDWINE_MULTI_THREADED)
#include <emscripten/emscripten.h>
#include <emscripten/proxying.h>
#include <emscripten/threading.h>

// SDL 3.4.2 uses Emscripten's proxied gamepad API for polling, but its three
// device ID helpers call navigator.getGamepads() directly. With PROXY_TO_PTHREAD
// the SDL thread is a worker. Keep the SDL locks and callbacks on that worker.
static int queryGamepad(int index, int (*query)(int)) {
    int result = 0;
    auto read = [&] {
        // The controller may be gone by the time a connection event arrives.
        if (EM_ASM_INT({ return !!navigator.getGamepads()[$0]; }, index)) {
            result = query(index);
        }
    };
    if (emscripten_is_main_runtime_thread()) {
        read();
    } else {
        static emscripten::ProxyingQueue queue;
        queue.proxySync(emscripten_main_runtime_thread_id(), read);
    }
    return result;
}

extern "C" {
int __real_SDL_GetEmscriptenJoystickVendor(int);
int __real_SDL_GetEmscriptenJoystickProduct(int);
int __real_SDL_IsEmscriptenJoystickXInput(int);

int __wrap_SDL_GetEmscriptenJoystickVendor(int index) {
    return queryGamepad(index, __real_SDL_GetEmscriptenJoystickVendor);
}
int __wrap_SDL_GetEmscriptenJoystickProduct(int index) {
    return queryGamepad(index, __real_SDL_GetEmscriptenJoystickProduct);
}
int __wrap_SDL_IsEmscriptenJoystickXInput(int index) {
    return queryGamepad(index, __real_SDL_IsEmscriptenJoystickXInput);
}
}
#endif
