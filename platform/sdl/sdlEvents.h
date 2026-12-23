// Copyright (C) 2026 The BoxedWine Team
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <SDL3/SDL.h>

// Allocate the callback and mouse-confinement events together, even when
// the OpenGL tests initialize the queue before the input backend does.
extern Uint32 sdlCustomEvent;

bool registerBoxedwineEvents();

inline Uint32 mouseConfinementEvent() {
    return sdlCustomEvent + 1;
}

inline bool initBoxedwineEvents() {
    if (!SDL_InitSubSystem(SDL_INIT_EVENTS)) return false;
    if (registerBoxedwineEvents()) return true;
    SDL_QuitSubSystem(SDL_INIT_EVENTS);
    return false;
}
