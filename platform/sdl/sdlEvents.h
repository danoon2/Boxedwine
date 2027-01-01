// Copyright (C) 2026 The BoxedWine Team
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <SDL3/SDL.h>

// Allocate the callback and mouse-confinement events together, even when
// the OpenGL tests initialize the queue before the input backend does.
extern Uint32 sdlCustomEvent;

bool registerBoxedwineEvents();

#if defined(__EMSCRIPTEN__) && defined(BOXEDWINE_MULTI_THREADED)
bool sdlDispatchInputEvent(SDL_Event* event);
#endif

inline Uint32 mouseConfinementEvent() {
    return sdlCustomEvent + 1;
}

// SDL3 listens for pointer events in addition to Boxedwine's browser mouse
// handlers. Only the latter map the visible canvas and track the locked cursor.
inline bool handledByBrowserMouse(const SDL_Event& event) {
    SDL_MouseID id;
    if (event.type == SDL_EVENT_MOUSE_MOTION) {
        id = event.motion.which;
    } else if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_BUTTON_UP) {
        id = event.button.which;
    } else {
        return false;
    }
    return id != SDL_TOUCH_MOUSEID && id != SDL_PEN_MOUSEID;
}

inline bool initBoxedwineEvents() {
    if (!SDL_InitSubSystem(SDL_INIT_EVENTS)) return false;
    if (registerBoxedwineEvents()) return true;
    SDL_QuitSubSystem(SDL_INIT_EVENTS);
    return false;
}
