// Copyright (C) 2026 The BoxedWine Team
// SPDX-License-Identifier: GPL-2.0-or-later

#if defined(__TEST) && defined(__EMSCRIPTEN__) && defined(BOXEDWINE_MULTI_THREADED)
#include "boxedwine.h"
#include "knativesystem.h"
#include "../../platform/sdl/sdlEvents.h"
#include "../../platform/sdl/knativeinputSDL.h"
#include <emscripten/emscripten.h>
#include <emscripten/threading.h>
#include <thread>

void mainloop();

// Run in a fresh process. Only one frame is allowed, so the normal frame
// pump cannot hide a missed wake or repair an out-of-order mouse warp.
int runSDLWakeTest() {
    KSystem::startMicroCounter();
    KSystem::init(false);
    KSystem::videoOption = VIDEO_NO_WINDOW;
    KSystem::noErrorDialog = true;
    if (!initBoxedwineEvents()) return 1;
    KNativeSystem::initWindow(640, 480, 32, 100, 100, B("0"), 0, 0);
    mainloop();

    auto input = std::static_pointer_cast<KNativeInputSDL>(KNativeSystem::getCurrentInput());
    // A wheel event clamps an out-of-bounds pointer to the screen edge.
    // Observe that side effect before the queued warp overwrites it.
    input->setEmscriptenMousePosition(650, 30);
    SDL_Event wheel{};
    wheel.type = SDL_EVENT_MOUSE_WHEEL;
    wheel.wheel.y = 1;
    if (!SDL_PushEvent(&wheel)) return 1;

    static std::thread worker;
    worker = std::thread([input]() {
        input->runOnUiThread([input]() {
            int x, y;
            input->getEmscriptenMousePosition(&x, &y);
            if (!isMainthread() || emscripten_is_main_runtime_thread() || x != 639 || y != 30) {
                kpanic("SDL wake did not deliver the wheel on the SDL pthread before the warp");
            }
            input->setMousePos(400, 300);
            input->getEmscriptenMousePosition(&x, &y);
            if (x != 400 || y != 300) kpanic("SDL wake did not apply the mouse warp");
            emscripten_async_call([](void*) {
                worker.join();
                puts("PASS: SDL pthread delivered the wheel before the warp between frames");
                emscripten_force_exit(0);
            }, nullptr, 0);
        });
    });
    emscripten_async_call([](void*) {
        kpanic("Timed out waiting for the SDL wake between frames");
    }, nullptr, 5000);
    emscripten_exit_with_live_runtime();
}
#endif
