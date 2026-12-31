// Copyright (C) 2026 The Boxedwine Team
// SPDX-License-Identifier: GPL-2.0-or-later

#ifdef __EMSCRIPTEN__
#include "../../../platform/sdl/sdlJoystick.h"
#include <emscripten/html5.h>

// SDL 3.4.2 caches the browser state at connection and forwards only changes
// to its joystick core. Give the driver's open-time poll a neutral baseline,
// then poll the real device before publishing anything to Wine. SDL keeps
// responsibility for browser indices, trigger conversion and D-pad mapping.
static thread_local bool openingJoystick;

extern "C" {
EMSCRIPTEN_RESULT __real_emscripten_get_gamepad_status(int, EmscriptenGamepadEvent*);
EMSCRIPTEN_RESULT __wrap_emscripten_get_gamepad_status(int index, EmscriptenGamepadEvent* data) {
    auto result = __real_emscripten_get_gamepad_status(index, data);
    if (openingJoystick && result == EMSCRIPTEN_RESULT_SUCCESS) {
        data->timestamp = 0; // force the next poll even if the user holds still
        SDL_zeroa(data->axis);
        SDL_zeroa(data->analogButton);
        SDL_zeroa(data->digitalButton);
    }
    return result;
}

// Driver entry point from SDL_joystick_c.h in the pinned SDL3 port.
void SDL_SendJoystickAxis(Uint64, SDL_Joystick*, Uint8, Sint16);
}

SDL_Joystick* SdlJoystick::openBrowserJoystick(SDL_JoystickID id, SDL_Gamepad** pad) {
    openingJoystick = true;
    SDL_Joystick* joy = SDL_OpenJoystick(id);
    openingJoystick = false;
    if (!joy) return nullptr;

    // Axes already at zero may have sent no update. Without a baseline SDL
    // consumes the first movement for calibration, and XInput assumes axis 2
    // is a resting trigger instead of the browser's right stick X.
    SDL_LockJoysticks();
    const Uint64 now = SDL_GetTicksNS();
    const int axes = SDL_GetNumJoystickAxes(joy);
    for (int i = 0; i < axes; ++i) SDL_SendJoystickAxis(now, joy, i, 0);
    SDL_UnlockJoysticks();

    // Only standard layouts have a hat. Opening the gamepad sets the trigger
    // zero points. Keep other devices in browser axis/button order.
    if (SDL_GetNumJoystickHats(joy) && SDL_IsGamepad(id)) {
        *pad = SDL_OpenGamepad(id);
        if (*pad) SDL_CloseJoystick(joy); // the gamepad owns a reference
    }
    SDL_UpdateJoysticks();
    return joy;
}

#ifdef BOXEDWINE_MULTI_THREADED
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
#endif
