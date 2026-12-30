#pragma once

#include <SDL3/SDL.h>

namespace SdlJoystick {
    void init();
    void shutdown();
    void handleEvent(const SDL_Event& event);
}
