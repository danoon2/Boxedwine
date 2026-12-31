/*
 *  Copyright (C) 2012-2025  The BoxedWine Team
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program; if not, write to the Free Software
 *  Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA 02111-1307, USA.
 */

#include "boxedwine.h"
#include "sdlWindow.h"
#include "sdlStatusBar.h"
#ifdef BOXEDWINE_VULKAN
#include "../../source/x11/x11.h"
#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include "kvulkanSDL.h"
#include "knativesystem.h"
#include <unordered_map>
#if defined(BOXEDWINE_NATIVE_RUNTIME) && defined(__linux__)
#include "../../project/linux/nativeAppIdentity.h"
#endif
#ifdef BOXEDWINE_MSVC
#include "../windows/windowsAppIdentity.h"
#endif

class KVulkdanSDLImpl : public KVulkan {
public:
	KVulkdanSDLImpl(const KNativeScreenSDLPtr& screen) : screen(screen) {}
    ~KVulkdanSDLImpl() override;
	KNativeScreenSDLPtr screen;

	U64 createVulkanSurface(const XWindowPtr& wnd, void* instance) override;
    void resizeWindow(const XWindowPtr& wnd) override;
    void showWindow(const XWindowPtr& wnd, bool show) override;
    void destroyVulkanSurface(U64 surface) override;
    void focusWindow(U32 nativeId) override;
    void closeWindow(U32 nativeId) override;
    bool warpMouse(S32 x, S32 y) override;
    void restoreInput();
    void restoreQuitHint();
    bool restoreAutoQuit = false;
    U32 savedWidth = 0, savedHeight = 0, savedScaleX = 0, savedScaleY = 0, savedOffsetX = 0, savedOffsetY = 0;
    std::weak_ptr<XWindow> inputWindow;
    struct NativeWindow {
        SDL_Window* window;
        std::weak_ptr<XWindow> guest;
        ~NativeWindow() { sdlStatusBarWindowDestroyed(window); SDL_DestroyWindow(window); }
    };
    // All window/map access runs on SDL's thread, including surface creation on
    // macOS. Several VkSurfaces for one drawable share its native window.
    std::unordered_map<U64, std::shared_ptr<NativeWindow>> surfaces;
};

KVulkdanSDLImpl::~KVulkdanSDLImpl() {
    screen->input->runOnUiThread([this]() {
        surfaces.clear();
        restoreQuitHint();
    });
}

void KVulkdanSDLImpl::restoreQuitHint() {
    if (restoreAutoQuit) {
        SDL_ResetHint(SDL_HINT_QUIT_ON_LAST_WINDOW_CLOSE);
        restoreAutoQuit = false;
    }
}

void KVulkdanSDLImpl::resizeWindow(const XWindowPtr& wnd) {
    screen->input->runOnUiThread([this, wnd]() {
        for (const auto& entry : surfaces) if (entry.second->guest.lock() == wnd) {
            sdlStatusBarSetWindowSize(entry.second->window, std::max(1u, wnd->width()), std::max(1u, wnd->height()));
            if (SDL_GetKeyboardFocus() == entry.second->window) focusWindow(SDL_GetWindowID(entry.second->window));
            break;
        }
    });
}

void KVulkdanSDLImpl::showWindow(const XWindowPtr& wnd, bool show) {
    screen->input->runOnUiThread([this, wnd, show]() {
        for (const auto& entry : surfaces) if (entry.second->guest.lock() == wnd) {
            if (show && KSystem::videoOption == VIDEO_NORMAL) sdlStatusBarShowWindow(entry.second->window, true);
            else sdlStatusBarShowWindow(entry.second->window, false);
            break;
        }
    });
}

void KVulkdanSDLImpl::focusWindow(U32 nativeId) {
    // Called from the SDL focus event, or another operation already on its thread.
    for (const auto& entry : surfaces) if (SDL_GetWindowID(entry.second->window) == nativeId) {
        auto wnd = entry.second->guest.lock();
        if (wnd && XServer::getServer(true)) {
            XServer::getServer()->setFakeFullScreenWindow(wnd);
            if (!savedWidth) {
                savedWidth = screen->input->screenWidth(); savedHeight = screen->input->screenHeight();
                savedScaleX = screen->input->scaleX; savedScaleY = screen->input->scaleY;
                savedOffsetX = screen->input->scaleXOffset; savedOffsetY = screen->input->scaleYOffset;
            }
            inputWindow = wnd;
            screen->input->scaleX = screen->input->scaleY = 100;
            screen->input->scaleXOffset = screen->input->scaleYOffset = 0;
            screen->input->setScreenSize(std::max(1u, wnd->width()), std::max(1u, wnd->height()));
        }
        return;
    }
    restoreInput();
}

void KVulkdanSDLImpl::closeWindow(U32 nativeId) {
    for (const auto& entry : surfaces) if (SDL_GetWindowID(entry.second->window) == nativeId) {
        auto server = XServer::getServer(true);
        auto guest = entry.second->guest.lock();
        if (server && guest && !server->requestCloseWindow(guest)) {
            auto display = server->getDisplayDataById(guest->displayId);
            if (display) KNativeSystem::forceShutdown(display->processId);
        }
        return;
    }
}

void KVulkdanSDLImpl::restoreInput() {
    if (!savedWidth) return;
    if (XServer::getServer(true)) XServer::getServer()->clearFakeFullScreenWindow(inputWindow.lock());
    inputWindow.reset();
    screen->input->scaleX = savedScaleX; screen->input->scaleY = savedScaleY;
    screen->input->scaleXOffset = savedOffsetX; screen->input->scaleYOffset = savedOffsetY;
    screen->input->setScreenSize(savedWidth, savedHeight);
    savedWidth = 0;
}

bool KVulkdanSDLImpl::warpMouse(S32 x, S32 y) {
    bool handled = false;
    screen->input->runOnUiThread([this, x, y, &handled]() {
        auto wnd = inputWindow.lock();
        if (!wnd) return;
        for (const auto& entry : surfaces) if (entry.second->guest.lock() == wnd) {
            warpSdlMouse(entry.second->window, x, y);
            handled = true;
            break;
        }
    });
    return handled;
}

void KVulkdanSDLImpl::destroyVulkanSurface(U64 surface) {
    screen->input->runOnUiThread([this, surface]() {
        auto found = surfaces.find(surface);
        if (found == surfaces.end()) return;
        auto window = found->second;
        surfaces.erase(found);
        if (window.use_count() == 1 && window->guest.lock() == inputWindow.lock()) restoreInput();
        if (window.use_count() == 1 && XServer::getServer(true))
            XServer::getServer()->clearFakeFullScreenWindow(window->guest.lock());
        window.reset();
        if (surfaces.empty()) {
            restoreQuitHint();
            screen->showWindow(true);
        }
    });
}

U64 KVulkdanSDLImpl::createVulkanSurface(const XWindowPtr& wnd, void* instance) {
    VkSurfaceKHR result = 0;
    screen->input->runOnUiThread([this, wnd, instance, &result]() {
        std::shared_ptr<NativeWindow> window;
        for (const auto& entry : surfaces) if (entry.second->guest.lock() == wnd) {
            window = entry.second;
            break;
        }
        if (!window) {
            S32 x = 0, y = 0;
            screen->getPos(x, y);
            const char* title = KSystem::title.length() ? KSystem::title.c_str() : "BoxedWine Vulkan";
            SDL_WindowFlags flags = SDL_WINDOW_VULKAN | SDL_WINDOW_HIDDEN;
            const SDL_DisplayMode* display = SDL_GetDesktopDisplayMode(SDL_GetPrimaryDisplay());
            if (display && wnd->width() == (U32)display->w && wnd->height() == (U32)display->h)
                flags |= SDL_WINDOW_BORDERLESS;
            SDL_Window* native = createSdlWindow(title, x, y, std::max(1u, wnd->width()), std::max(1u, wnd->height()), flags);
            if (!native) { kwarn_fmt("Failed to create Vulkan window: %s", SDL_GetError()); return; }
#ifdef BOXEDWINE_MSVC
            windowsAppSetWindowIcon(native);
#endif
#if defined(BOXEDWINE_NATIVE_RUNTIME) && defined(__linux__)
            linuxAppSetWindowIcon(native);
#endif
            window = std::make_shared<NativeWindow>();
            window->window = native;
            window->guest = wnd;
        }
        if (!SDL_Vulkan_CreateSurface(window->window, (VkInstance)instance, nullptr, &result)) {
            kwarn_fmt("Failed to create Vulkan surface: %s", SDL_GetError());
            result = 0;
            return;
        }
        // SDL3 ignores the hidden software window when counting visible
        // windows. A synthetic QUIT after CLOSE_REQUESTED would kill the
        // process before it could answer WM_DELETE_WINDOW.
        if (surfaces.empty() && SDL_GetHintBoolean(SDL_HINT_QUIT_ON_LAST_WINDOW_CLOSE, true)) {
            restoreAutoQuit = SDL_SetHintWithPriority(SDL_HINT_QUIT_ON_LAST_WINDOW_CLOSE, "0", SDL_HINT_OVERRIDE);
        }
        surfaces[(U64)result] = window;
        screen->showWindow(false);
        if (KSystem::videoOption == VIDEO_NORMAL) {
            sdlStatusBarShowWindow(window->window, true);
            focusWindow(SDL_GetWindowID(window->window));
        }
    });
    return (U64)result;
}

KVulkanPtr KVulkanSDL::create(const KNativeScreenSDLPtr& screen) {
	return std::make_shared<KVulkdanSDLImpl>(screen);
}

#endif
