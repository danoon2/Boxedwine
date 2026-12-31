#pragma once

#include <SDL3/SDL.h>

namespace SdlJoystick {
#ifdef __EMSCRIPTEN__
    SDL_Joystick* openBrowserJoystick(SDL_JoystickID id, SDL_Gamepad** pad);
#endif
    void init();
    void shutdown();
    void handleEvent(const SDL_Event& event);
}
