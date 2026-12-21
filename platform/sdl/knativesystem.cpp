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
#include "knativesystem.h"
#include <SDL.h>
#include "knativescreenSDL.h"
#include "sdlcallback.h"
#include "sdlStatusBar.h"
#ifdef __EMSCRIPTEN__
#include "knativeinputSDL.h"
#endif
#include "kvulkanSDL.h"
#include "../../source/x11/x11.h"
#include "../../source/util/threadutils.h"
#ifdef BOXEDWINE_MSVC
#include "../windows/windowsAppIdentity.h"
#endif

#ifdef __APPLE__
#include "../mac/macCursor.h"
#ifdef BOXEDWINE_NATIVE_RUNTIME
#include "../mac/macLaunch.h"
#endif
#endif

#include UNISTD

#ifdef BOXEDWINE_OPENGL_OSMESA
#include "../../source/opengl/osmesa/osmesa.h"
#endif
#ifdef BOXEDWINE_OPENGL_SDL
#include "../../source/opengl/sdl/sdlgl.h"
#endif

#ifndef __TEST
int boxedmain(int argc, const char** argv);

int main(int argc, char** argv) {
#if defined(__APPLE__) && defined(BOXEDWINE_NATIVE_RUNTIME)
    return macLaunch(argc, (const char**)argv, boxedmain);
#else
    return boxedmain(argc, (const char**)argv);
#endif
}
#endif

#if defined(__APPLE__) && defined(BOXEDWINE_NATIVE_RUNTIME)
extern "C" void MacPlatformSetRuntimeDockIcon(void);
#endif

static KNativeScreenSDLPtr screen;
static KOpenGLPtr opengl;
static KVulkanPtr vulkan;

#ifdef __TEST
// Exercise backend publication without loading a host graphics driver.
std::function<KOpenGLPtr()> testOpenGLFactory;
#endif

bool KNativeSystem::init(VideoOption videoOption, bool allowAudio) {
    U32 flags = SDL_INIT_EVENTS;

#ifdef BOXEDWINE_MSVC
    windowsAppInitialize();
    // GDI and GL exchange focus between two borderless fullscreen windows.
    // SDL's default focus-loss minimization can minimize the replacement too.
    SDL_SetHint(SDL_HINT_VIDEO_MINIMIZE_ON_FOCUS_LOSS, "0");
#endif

#ifdef __APPLE__
    // GDI and OpenGL use separate SDL windows for the same game. Keep them on
    // the current desktop so switching renderers does not switch fullscreen
    // Spaces or leave the replacement window behind another application.
    SDL_SetHint(SDL_HINT_VIDEO_MAC_FULLSCREEN_SPACES, "0");
    if (videoOption == VIDEO_HIDE_WINDOW) {
        SDL_SetHintWithPriority(SDL_HINT_MAC_BACKGROUND_APP, "1", SDL_HINT_OVERRIDE);
    }
#endif

    if (videoOption != VIDEO_NO_WINDOW) {
        flags |= SDL_INIT_VIDEO;
    }
    if (allowAudio
#if defined(__EMSCRIPTEN__) && defined(BOXEDWINE_WEB_WORKER)
        && false
#endif
        ) {
        flags |= SDL_INIT_AUDIO;
    }
    if (SDL_Init(flags) != 0) {
        klog_fmt("SDL_Init Error: %s", SDL_GetError());
        return false;
    }
#if defined(__linux__) && defined(BOXEDWINE_NATIVE_RUNTIME)
    // SDL enables host text input by default. The guest receives physical key
    // events instead; leaving an IME active lets Plasma's hold-for-accents
    // picker intercept game controls. The native launcher is a separate process.
    SDL_StopTextInput();
#endif
#if defined(__APPLE__) && defined(BOXEDWINE_NATIVE_RUNTIME)
    macLaunchFinishApplication(videoOption == VIDEO_NORMAL);
    // Publish the guest artwork after AppKit creates the visible Dock tile.
    MacPlatformSetRuntimeDockIcon();
#endif
    return true;
}

void KNativeSystem::initWindow(U32 cx, U32 cy, U32 bpp, int scaleX, int scaleY, const BString& scaleQuality, U32 fullScreen, U32 vsync) {
    screen = std::make_shared<KNativeScreenSDL>(cx, cy, bpp, scaleX, scaleY, scaleQuality, fullScreen, vsync);
}

KNativeInputPtr KNativeSystem::getCurrentInput() {
    return screen->getInput();
}

KNativeScreenPtr KNativeSystem::getScreen() {
    return screen;
}

void KNativeSystem::tick() {
    flushLogFileIfDue();
    Fs::refreshSharedFolder();
#if defined(__EMSCRIPTEN__) && !defined(BOXEDWINE_MULTI_THREADED)
    return;
#endif
    auto gl = getOpenGL(true);
    if (!gl || !screen) return;
    const U32 lastGL = gl->getLastUpdateTime();
    if ((S32)(screen->getLastUpdateTime() - lastGL) <= 100) return;
#ifdef __APPLE__
    if (KSystem::videoOption == VIDEO_NORMAL && !screen->confirmDesktopSwitch(lastGL, SDL_GetTicks())) return;
#endif
    gl->hideCurrentWindow();
}

void KNativeSystem::showScreen(bool show) {
    if (screen) {
        screen->showWindow(show);
    }
}

void KNativeSystem::warpMouse(S32 x, S32 y) {
    if (screen && screen->input->isMouseCaptureReleased()) return;
#ifdef __EMSCRIPTEN__
    if (screen) {
        std::static_pointer_cast<KNativeInputSDL>(screen->getInput())->setEmscriptenMousePosition(x, y);
    }
#endif
    if (vulkan && vulkan->warpMouse(x, y)) return;
    auto gl = getOpenGL(true);
    if (!gl || screen->isVisible()) {
        screen->warpMouse(x, y);
    } else {
        gl->warpMouse(x, y);
    }    
}

KOpenGLPtr KNativeSystem::getOpenGL(bool existingOnly) {
    KOpenGLPtr result = std::atomic_load(&opengl);
    if (result || existingOnly) return result;

    // SDL video/GL initialization belongs to the UI thread. Guest threads can
    // query GL simultaneously, so recheck there and publish only after all GL
    // entry points are ready. A mutex held across UI dispatch would deadlock
    // when the UI itself asks for the backend while servicing another event.
    KOpenGLPtr* resultPtr = &result;
    DISPATCH_MAIN_THREAD_BLOCK_BEGIN
        *resultPtr = std::atomic_load(&opengl);
        if (!*resultPtr) {
#ifdef __TEST
            if (testOpenGLFactory) {
                *resultPtr = testOpenGLFactory();
            } else
#endif
            {
#ifdef BOXEDWINE_OPENGL_OSMESA
                if (KSystem::openglLib == "osmesa") {
                    *resultPtr = OsMesaGL::create();
                } else
#endif
                {
#ifdef BOXEDWINE_OPENGL_SDL
                    *resultPtr = SDLGL::create();
#else
                    klog("Failed to load OpenGL, will probably crash");
#endif
                }
            }
            std::atomic_store(&opengl, *resultPtr);
        }
    DISPATCH_MAIN_THREAD_BLOCK_END
    return result;
}

KVulkanPtr KNativeSystem::getVulkan() {
    if (!vulkan) {
#ifdef BOXEDWINE_VULKAN
        vulkan = KVulkanSDL::create(screen);
#endif
    }
    return vulkan;
}

void KNativeSystem::changeScreenSize(U32 cx, U32 cy) {
    screen->setScreenSize(cx, cy);
}

void KNativeSystem::moveWindow(const XWindowPtr& wnd) {
    // Wine can resize an EGL drawable before its first swap makes it visible.
    // The backend checks whether this X window has an existing GL window.
    if (auto gl = getOpenGL(true)) {
        gl->glResizeWindow(wnd);
    }
    if (vulkan) vulkan->resizeWindow(wnd);
}

void KNativeSystem::showWindow(const XWindowPtr & wnd, bool bShow) {
    if (vulkan) vulkan->showWindow(wnd, bShow);
#if defined(__EMSCRIPTEN__)
    if (bShow && screen) {
        auto gl = getOpenGL(true);
        if (wnd && wnd->isOpenGL) {
#ifdef BOXEDWINE_MULTI_THREADED
            screen->showWindow(false);
#endif
            return;
        }
#if !defined(BOXEDWINE_MULTI_THREADED)
        // WineD3D can map the non-GL parent window after the GL drawable is
        // active. In the single-threaded build that software window shares the
        // browser canvas stack, so showing it can cover the real GL frame.
        if (gl && gl->isActive() && !screen->isVisible() && wnd) {
            return;
        }
#endif
        if (gl) {
            gl->hideCurrentWindow();
        }
        screen->showWindow(true);
    }
#endif
}

void KNativeSystem::focusVulkanWindow(U32 nativeId) {
    if (vulkan) vulkan->focusWindow(nativeId);
}

void KNativeSystem::closeVulkanWindow(U32 nativeId) {
    if (vulkan) vulkan->closeWindow(nativeId);
}

void KNativeSystem::shutdown() {
#ifdef __APPLE__
    macCursorReset();
#endif
    vulkan = nullptr;
    screen = nullptr;
    std::atomic_store(&opengl, KOpenGLPtr());
}

void KNativeSystem::scheduledNewThread(KThread* thread) {
    // glUpdateContextForThread(currentThread);
}

void KNativeSystem::exit(const char* msg, U32 code) {
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Error", msg, nullptr);
#if defined(__APPLE__) && defined(BOXEDWINE_NATIVE_RUNTIME)
    macLaunchReportExit(code);
#endif
    _exit(code);
}

void KNativeSystem::forceShutdown(U32 processId) {
    std::shared_ptr<KProcess> p = KSystem::getProcess(processId);
    if (!p) {
        return;
    }
    klog("Forcing Shutdown");
#if defined (BOXEDWINE_MULTI_THREADED) && !defined (__TEST)
    runInBackgroundThread([p]() {
        p->killAllThreads();
        KSystem::eraseProcess(p->id);
        });
#else
    KThread::setCurrentThread(nullptr);
    p->killAllThreads();
    KSystem::eraseProcess(p->id);
#endif
}

void KNativeSystem::cleanup() {
    sdlStatusBarConfigure(false);
    SDL_Quit();
}

void KNativeSystem::postQuit() {
    SDL_Event sdlevent;
    sdlevent.type = SDL_QUIT;
    SDL_PushEvent(&sdlevent);
}

void KNativeSystem::processMainThreadCallbacks() {
#ifdef BOXEDWINE_MULTI_THREADED
    extern U32 sdlCustomEvent;
    if (!sdlCustomEvent) return;
    SDL_Event event = {};
    while (SDL_PeepEvents(&event, 1, SDL_GETEVENT, sdlCustomEvent, sdlCustomEvent) == 1) {
        static_cast<SdlCallback*>(event.user.data1)->run();
    }
#endif
}

U32 KNativeSystem::getTicks() {
    return SDL_GetTicks();
}

bool KNativeSystem::getScreenDimensions(U32* width, U32* height) {
    SDL_DisplayMode mode;
    if (!SDL_GetCurrentDisplayMode(0, &mode)) {
        *width = mode.w;
        *height = mode.h;
        return true;
    }
    return false;
}

BString KNativeSystem::getAppDirectory() {
    char* s = SDL_GetBasePath();
    BString result;

    if (s) {
        result = BString::copy(s);
        SDL_free(s);
    }
    return result;
}

BString KNativeSystem::getLocalDirectory() {
    char* s = SDL_GetPrefPath("", "Boxedwine");
    BString result;

    if (s) {
        result = BString::copy(s);
        SDL_free(s);
    }
    return result;
}

bool KNativeSystem::clipboardHasText() {
    return SDL_HasClipboardText()?true:false;
}

BString KNativeSystem::clipboardGetText() {
    char* s = SDL_GetClipboardText();
    BString result;
    if (s) {
        result = BString::copy(s);
        SDL_free(s);
    }
    return result;
}

bool KNativeSystem::clipboardSetText(BString text) {
    return SDL_SetClipboardText(text.c_str()) ? true : false;
}

U32 KNativeSystem::getDpiScale() {
    const float defaultDPI =
#ifdef __APPLE__
        72.0f;
#else
        96.0f;
#endif
    float dpi = defaultDPI;

    if (SDL_GetDisplayDPI(0, nullptr, &dpi, nullptr) != 0) {
        return SCALE_DENOMINATOR;
    }
    return (U32)(dpi / defaultDPI * SCALE_DENOMINATOR);
}

void KNativeSystem::preReturnToUI() {
    // make sure if the user closed the SDL windows for the game/app, that it doesn't carry over into the UI
    SDL_PumpEvents();
    SDL_FlushEvent(SDL_QUIT);
}
