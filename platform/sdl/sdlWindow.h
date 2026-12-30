// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <SDL3/SDL.h>
#include "sdlStatusBar.h"

inline SDL_Window* createSdlWindow(const char* title, int x, int y, int width, int height, SDL_WindowFlags flags, bool customRole = false) {
    SDL_PropertiesID props = SDL_CreateProperties();
    if (!props) return nullptr;
    SDL_SetStringProperty(props, SDL_PROP_WINDOW_CREATE_TITLE_STRING, title);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_X_NUMBER, x);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_Y_NUMBER, y);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER, width);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER, height);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_FLAGS_NUMBER, flags);
    if (customRole) SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_WAYLAND_SURFACE_ROLE_CUSTOM_BOOLEAN, true);
    SDL_Window* window = SDL_CreateWindowWithProperties(props);
    SDL_DestroyProperties(props);
    return window;
}

inline int sdlSwapInterval() {
    int interval = 0;
    SDL_GL_GetSwapInterval(&interval);
    return interval;
}

// Keep partial ticks separate for the guest and the disc menu. SDL's
// integer_y is shared across targets and unavailable before SDL 3.2.12.
inline int sdlWheelTicks(float delta, float& remainder) {
    float ticks;
    remainder = SDL_modff(remainder + delta, &ticks);
    return static_cast<int>(ticks);
}

inline SDL_MouseButtonFlags sdlMouseState(int* x, int* y) {
    float fx, fy;
    SDL_MouseButtonFlags buttons = SDL_GetMouseState(&fx, &fy);
    if (x) *x = static_cast<int>(fx);
    if (y) *y = static_cast<int>(fy);
    return buttons;
}

inline void warpSdlMouse(SDL_Window* window, float x, float y) {
#ifndef __EMSCRIPTEN__
    // Alice keeps recentering even after the host loses keyboard focus.
    // SDL can still move the desktop pointer without a grab. Only allow the
    // focused window or its embedded guest to move it.
    SDL_Window* focused = SDL_GetKeyboardFocus();
    if (!focused || (window != focused && window != sdlStatusBarInputWindow(focused))) return;
#endif
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
    // SDL's X11 backend skips window-relative warps while an XFixes
    // barrier is active. Keep the window grab, lifting only the rectangle
    // for the synchronous warp, then restore it before processing input.
    const char* driver = SDL_GetCurrentVideoDriver();
    if (driver && SDL_strcmp(driver, "x11") == 0) {
        if (const SDL_Rect* rect = SDL_GetWindowMouseRect(window)) {
            SDL_Rect saved = *rect;
            SDL_SetWindowMouseRect(window, nullptr);
            SDL_WarpMouseInWindow(window, x, y);
            SDL_SetWindowMouseRect(window, &saved);
            return;
        }
    }
#endif
    SDL_WarpMouseInWindow(window, x, y);
}

inline void warpSdlMouse(SDL_Window* window, int x, int y) {
    warpSdlMouse(window, (float)x, (float)y);
}
