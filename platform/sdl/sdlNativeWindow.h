// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <SDL3/SDL.h>

#ifdef _WIN32
#include <windows.h>
struct NativeWindow {
    HWND window;
    HDC dc;
};
inline bool nativeWindow(SDL_Window* window, NativeWindow* result) {
    auto props = SDL_GetWindowProperties(window);
    result->window = (HWND)SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr);
    result->dc = (HDC)SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WIN32_HDC_POINTER, nullptr);
    return result->window != nullptr;
}
#elif defined(__linux__) && !defined(__EMSCRIPTEN__)
#include <X11/Xlib.h>
struct NativeWindow {
    Display* display;
    Window window;
};
inline bool nativeWindow(SDL_Window* window, NativeWindow* result) {
    auto props = SDL_GetWindowProperties(window);
    result->display = (Display*)SDL_GetPointerProperty(props, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr);
    result->window = SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0);
    return result->display && result->window;
}
#elif defined(__APPLE__) && defined(__OBJC__)
@class NSWindow;
inline NSWindow* cocoaWindow(SDL_Window* window) {
    if (!window) return nil;
    return (__bridge NSWindow*)SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, nullptr);
}
#endif
