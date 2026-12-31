// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <SDL3/SDL.h>
#include <wayland-client.h>

struct WaylandWindow {
    wl_display* display;
    wl_surface* surface;
    void* xdgSurface;
};

inline bool waylandWindow(SDL_Window* window, WaylandWindow& info) {
    if (!window) return false;
    auto props = SDL_GetWindowProperties(window);
    info.display = (wl_display*)SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, nullptr);
    info.surface = (wl_surface*)SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, nullptr);
    info.xdgSurface = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_XDG_SURFACE_POINTER, nullptr);
    return info.display && info.surface;
}
