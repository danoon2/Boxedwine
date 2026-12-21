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
#include <SDL.h>
#include "../../source/x11/x11.h"
#include "sdlcallback.h"
#include "devinput.h"
#include "knativeinputSDL.h"
#include "knativesystem.h"
#include "kdspaudio.h"
#include "devcdrom.h"
#include "sdlStatusBar.h"

#ifdef __APPLE__
#include "../mac/macCursor.h"
#include "../mac/macOpenGL.h"
#endif
#ifdef BOXEDWINE_MSVC
#include "../windows/windowsOpenGL.h"
#elif defined(__linux__) && !defined(__EMSCRIPTEN__)
#include "../linux/linuxOpenGL.h"
#endif

#if defined(__EMSCRIPTEN__) && defined(BOXEDWINE_MULTI_THREADED)
#include <thread>
#endif

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#include <emscripten/em_asm.h>

extern "C" EMSCRIPTEN_KEEPALIVE void boxedwineEmscriptenMouseMove(int x, int y, U32 relative) {
    KNativeScreenPtr screen = KNativeSystem::getScreen();
    KNativeInputSDLPtr input = screen ? std::static_pointer_cast<KNativeInputSDL>(screen->getInput()) : nullptr;
    if (input) {
        const int deltaX = x, deltaY = y;
        if (relative) {
            int previousX, previousY;
            input->getEmscriptenMousePosition(&previousX, &previousY);
            // Guest warps update this same host-pixel cursor. Keep polling,
            // motion and button events on that cursor even after SDL removes
            // its browser callbacks when a temporary GL window is destroyed.
            x = std::max(0, std::min(input->xToScreen(input->screenWidth()) - 1, previousX + x));
            y = std::max(0, std::min(input->yToScreen(input->screenHeight()) - 1, previousY + y));
        }
        input->setEmscriptenMousePosition(x, y);
        if (relative) {
            // DirectInput games maintain their own cursor from raw deltas.
            // Keep delivering motion at the virtual cursor's edges; sending
            // bounded absolute positions instead stops their relative input.
            XServer* server = XServer::getServer(true);
            if (server && server->sendRelativeMouseMotion(deltaX, deltaY)) {
                return;
            }
        }
        input->mouseMove(x, y, false);
    }
}

extern "C" EMSCRIPTEN_KEEPALIVE void boxedwineEmscriptenMouseButton(U32 down, U32 button, int x, int y, U32 relative) {
    KNativeScreenPtr screen = KNativeSystem::getScreen();
    KNativeInputSDLPtr input = screen ? std::static_pointer_cast<KNativeInputSDL>(screen->getInput()) : nullptr;
    if (input) {
        if (relative) {
            input->getEmscriptenMousePosition(&x, &y);
        } else {
            input->setEmscriptenMousePosition(x, y);
        }
        input->mouseButton(down, button, x, y);
    }
}

extern "C" EMSCRIPTEN_KEEPALIVE void boxedwineEmscriptenKey(U32 sdlScanCode, U32 key, U32 down) {
    KNativeScreenPtr screen = KNativeSystem::getScreen();
    KNativeInputPtr input = screen ? screen->getInput() : nullptr;
    if (input) {
        input->key(sdlScanCode, key, down);
    }
}

static void boxedwineInstallEmscriptenInputHandlers() {
#if defined(BOXEDWINE_MULTI_THREADED)
    MAIN_THREAD_ASYNC_EM_ASM((function() {
#else
    EM_ASM((function() {
#endif
    if (typeof document === 'undefined' || typeof window === 'undefined') {
        return;
    }
    if (Module.__boxedwineInputHandlersInstalled) {
        return;
    }
    var canvas = Module.canvas || document.getElementById('canvas');
    if (!canvas) {
        return;
    }
    Module.__boxedwineInputHandlersInstalled = true;

    canvas.tabIndex = canvas.tabIndex >= 0 ? canvas.tabIndex : 0;

    var capturingMouse = 0;
    var lastMousePoint = {x: 0, y: 0};
    var pointerLocked = document.pointerLockElement === canvas;
    var residualX = 0, residualY = 0;

    function releaseCapturedMouseButtons() {
        var buttons = capturingMouse;
        capturingMouse = 0;
        for (var button = 0; button < 5; button++) {
            if (buttons & (1 << button)) {
                _boxedwineEmscriptenMouseButton(0, boxedwineButton(button), lastMousePoint.x, lastMousePoint.y, pointerLocked ? 1 : 0);
            }
        }
    }

    document.addEventListener('pointerlockchange', function() {
        releaseCapturedMouseButtons();
        pointerLocked = document.pointerLockElement === canvas;
        residualX = residualY = 0;
    }, false);

    window.addEventListener('blur', function() {
        releaseCapturedMouseButtons();
#if !defined(BOXEDWINE_MULTI_THREADED)
        releaseCapturedKeys();
#endif
    }, false);

    function activeCanvasRect() {
        var presentCanvas = document.getElementById('boxedwine-webgl-canvas-0');
        if (presentCanvas && presentCanvas.width && presentCanvas.height) {
            var style = window.getComputedStyle(presentCanvas);
            if (style.display !== 'none' && style.visibility !== 'hidden') {
                return presentCanvas;
            }
        }
        return canvas;
    }

    function canvasPoint(event, allowOutside) {
        // Locked button events use the virtual cursor in C++, not the frozen
        // browser clientX/Y coordinates or a stale pre-warp JS position.
        if (document.pointerLockElement === canvas) {
            return {x: 0, y: 0, relative: 1};
        }
        var rectCanvas = activeCanvasRect();
        var rect = rectCanvas.getBoundingClientRect();
        if (!rect.width || !rect.height || !rectCanvas.width || !rectCanvas.height) {
            return null;
        }
        if (!allowOutside && (event.clientX < rect.left || event.clientX >= rect.right || event.clientY < rect.top || event.clientY >= rect.bottom)) {
            return null;
        }
        return {
            // A worker's placeholder canvas can retain its initial 800x600
            // attributes. Use the pixels of the layer the user actually sees.
            x: Math.max(0, Math.min(rectCanvas.width - 1, Math.round((event.clientX - rect.left) * rectCanvas.width / rect.width))),
            y: Math.max(0, Math.min(rectCanvas.height - 1, Math.round((event.clientY - rect.top) * rectCanvas.height / rect.height)))
        };
    }

    function boxedwineButton(button) {
        if (button === 1) {
            return 2;
        }
        if (button === 2) {
            return 1;
        }
        return button;
    }

#if !defined(BOXEDWINE_MULTI_THREADED)
    var keyCodeToSDLScanCode = {
        Escape: 41,
        F1: 58, F2: 59, F3: 60, F4: 61, F5: 62, F6: 63, F7: 64, F8: 65, F9: 66, F10: 67, F11: 68, F12: 69,
        Backquote: 53,
        Digit1: 30, Digit2: 31, Digit3: 32, Digit4: 33, Digit5: 34, Digit6: 35, Digit7: 36, Digit8: 37, Digit9: 38, Digit0: 39,
        Minus: 45, Equal: 46, Backspace: 42, Tab: 43,
        KeyQ: 20, KeyW: 26, KeyE: 8, KeyR: 21, KeyT: 23, KeyY: 28, KeyU: 24, KeyI: 12, KeyO: 18, KeyP: 19,
        BracketLeft: 47, BracketRight: 48, Backslash: 49, CapsLock: 57,
        KeyA: 4, KeyS: 22, KeyD: 7, KeyF: 9, KeyG: 10, KeyH: 11, KeyJ: 13, KeyK: 14, KeyL: 15,
        Semicolon: 51, Quote: 52, Enter: 40,
        ShiftLeft: 225, KeyZ: 29, KeyX: 27, KeyC: 6, KeyV: 25, KeyB: 5, KeyN: 17, KeyM: 16,
        Comma: 54, Period: 55, Slash: 56, ShiftRight: 229,
        ControlLeft: 224, MetaLeft: 227, AltLeft: 226, Space: 44, AltRight: 230, MetaRight: 231, ControlRight: 228,
        PrintScreen: 70, ScrollLock: 71, Pause: 72,
        Insert: 73, Home: 74, PageUp: 75, Delete: 76, End: 77, PageDown: 78,
        ArrowRight: 79, ArrowLeft: 80, ArrowDown: 81, ArrowUp: 82,
        NumLock: 83, NumpadDivide: 84, NumpadMultiply: 85, NumpadSubtract: 86, NumpadAdd: 87, NumpadEnter: 88,
        Numpad1: 89, Numpad2: 90, Numpad3: 91, Numpad4: 92, Numpad5: 93, Numpad6: 94, Numpad7: 95, Numpad8: 96, Numpad9: 97,
        Numpad0: 98, NumpadDecimal: 99
    };

    function boxedwineKey(event) {
        var target = event.target;
        if (target && (target.isContentEditable || /^(INPUT|TEXTAREA|SELECT)$/.test(target.tagName || ""))) {
            return null;
        }
        if ((event.ctrlKey || event.metaKey) && !/^(Control|Shift|Alt|Meta)/.test(event.code)) {
            return null;
        }
        var scanCode = keyCodeToSDLScanCode[event.code];
        if (!scanCode) {
            return null;
        }
        return {
            scanCode: scanCode,
            key: event.key && event.key.length === 1 ? event.key.toLowerCase().charCodeAt(0) : (event.keyCode || 0)
        };
    }

    // Keep a physical key on the route that saw its first press. For example,
    // pressing Ctrl to fire after starting a turn must not send the arrow's
    // release to SDL, which never saw the press and will discard the release.
    var capturedKeys = new Map();

    function releaseCapturedKeys() {
        capturedKeys.forEach(function(key) {
            _boxedwineEmscriptenKey(key.scanCode, key.key, 0);
        });
        capturedKeys.clear();
    }

    window.addEventListener('keydown', function(event) {
        var key = capturedKeys.get(event.code);
        if (!key && !event.repeat) {
            key = boxedwineKey(event);
            if (key) {
                capturedKeys.set(event.code, key);
            }
        }
        if (!key) {
            return;
        }
        _boxedwineEmscriptenKey(key.scanCode, key.key, 1);
        event.preventDefault();
        event.stopImmediatePropagation();
    }, true);

    window.addEventListener('keyup', function(event) {
        var key = capturedKeys.get(event.code);
        if (!key) {
            return;
        }
        capturedKeys.delete(event.code);
        _boxedwineEmscriptenKey(key.scanCode, key.key, 0);
        event.preventDefault();
        event.stopImmediatePropagation();
    }, true);
#endif

    window.addEventListener('mousemove', function(event) {
        if (document.pointerLockElement === canvas) {
            var rectCanvas = activeCanvasRect();
            var rect = rectCanvas.getBoundingClientRect();
            if (rect.width && rect.height && rectCanvas.width && rectCanvas.height) {
                // Preserve slow movement when CSS scaling makes each browser
                // delta smaller than one pixel of the displayed game.
                residualX += event.movementX * rectCanvas.width / rect.width;
                residualY += event.movementY * rectCanvas.height / rect.height;
                var dx = Math.trunc(residualX), dy = Math.trunc(residualY);
                residualX -= dx;
                residualY -= dy;
                if (dx || dy) {
                    _boxedwineEmscriptenMouseMove(dx, dy, 1);
                }
            }
            event.preventDefault();
            event.stopImmediatePropagation();
            return;
        }
        var point = canvasPoint(event, capturingMouse);
        if (!point) {
            return;
        }
        lastMousePoint = point;
        _boxedwineEmscriptenMouseMove(point.x, point.y, 0);
        event.preventDefault();
        event.stopImmediatePropagation();
    }, true);

    window.addEventListener('mousedown', function(event) {
        if (event.button < 0 || event.button >= 5) {
            return;
        }
        var point = canvasPoint(event, false);
        if (!point) {
            return;
        }
        capturingMouse |= 1 << event.button;
        lastMousePoint = point;
        canvas.focus();
        _boxedwineEmscriptenMouseButton(1, boxedwineButton(event.button), point.x, point.y, point.relative || 0);
        event.preventDefault();
        event.stopImmediatePropagation();
    }, true);

    window.addEventListener('mouseup', function(event) {
        if (event.button < 0 || event.button >= 5 || !(capturingMouse & (1 << event.button))) {
            return;
        }
        var point = canvasPoint(event, true);
        if (!point) {
            return;
        }
        capturingMouse &= ~(1 << event.button);
        lastMousePoint = point;
        _boxedwineEmscriptenMouseButton(0, boxedwineButton(event.button), point.x, point.y, point.relative || 0);
        event.preventDefault();
        event.stopImmediatePropagation();
    }, true);

    canvas.addEventListener('contextmenu', function(event) {
        event.preventDefault();
        event.stopImmediatePropagation();
    }, true);
    })());
}
#endif

U32 sdlCustomEvent;
static U32 sdlMouseConfinementEvent;
static int getMouseButtonFromEvent(SDL_Event* e);

KNativeInputSDL::KNativeInputSDL(U32 cx, U32 cy, int scaleX, int scaleY) {
    if (!sdlCustomEvent) {
        sdlCustomEvent = SDL_RegisterEvents(2);
        sdlMouseConfinementEvent = sdlCustomEvent + 1;
    }
    
    this->width = cx;
    this->height = cy;
    this->scaleX = scaleX;
    this->scaleY = scaleY;
    this->scaleXOffset = 0;
    this->scaleYOffset = 0;    
#ifdef __EMSCRIPTEN__
    boxedwineInstallEmscriptenInputHandlers();
#endif
}

void KNativeInputSDL::runOnUiThread(std::function<void()> callback) {
    DISPATCH_MAIN_THREAD_BLOCK_BEGIN
        callback();
    DISPATCH_MAIN_THREAD_BLOCK_END
}

bool KNativeInputSDL::wantsMouseCapture() {
    XServer* server = XServer::getServer(true);
    return mouseConfinementRequested || ownsRelativeMouseMode ||
        (server && (server->wantsMouseConfinement() || server->wantsRelativeMouse()));
}

void KNativeInputSDL::updateMouseConfinement(SDL_Window* window) {
#ifndef __EMSCRIPTEN__
    SDL_Rect bounds = {(int)scaleXOffset, (int)scaleYOffset,
        (int)((U64)width * scaleX / 100), (int)((U64)height * scaleY / 100)};
#if defined(__APPLE__) || defined(BOXEDWINE_MSVC) || defined(__linux__)
    // Refresh mapping and confinement together after fullscreen, resize, and
    // guest mode changes. Retain the last mapping while focus is elsewhere.
    if (window) {
#ifdef __APPLE__
        OpenGLViewport viewport = macOpenGLGetViewport(window);
#elif defined(BOXEDWINE_MSVC)
        OpenGLViewport viewport = windowsOpenGLGetViewport(window);
#else
        OpenGLViewport viewport = linuxOpenGLGetViewport(window);
#endif
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(openGLViewportMutex);
        openGLViewport = viewport;
        if (viewport.valid()) bounds = {viewport.x, viewport.y, viewport.width, viewport.height};
    }
#endif
    // Browser pointer lock and its UI are controlled by the web page.
    // Store an ID rather than a pointer: rendering can destroy/recreate windows.
    SDL_Window* previous = SDL_GetWindowFromID(confinedWindowId);
    bool wanted = wantsMouseCapture();
    // Input is mapped to the embedded guest, but SDL's grab must belong to
    // the actual keyboard-focus window (the outer status-bar host on Windows).
    // Grabbing its unfocused child only sets a flag; it never clips the cursor.
    SDL_Window* focused = SDL_GetKeyboardFocus();
    SDL_Window* target = wanted && !mouseCaptureReleased && window &&
        sdlStatusBarInputWindow(focused) == window ? focused : nullptr;
    if (previous && previous != target) {
        SDL_SetWindowGrab(previous, SDL_FALSE);
#if SDL_VERSION_ATLEAST(2, 0, 18)
        SDL_SetWindowMouseRect(previous, nullptr);
#endif
    }
    confinedWindowId = target ? SDL_GetWindowID(target) : 0;
    mouseConfinementRect = {};
    if (target) {
        // Embedded guests share the host's top-left origin. Intersect with the
        // guest window so neither letterboxing nor the status strip is captured.
        SDL_Rect client = {};
        SDL_GetWindowSize(window, &client.w, &client.h);
        SDL_IntersectRect(&bounds, &client, &mouseConfinementRect);
#if SDL_VERSION_ATLEAST(2, 0, 18)
        const SDL_Rect* rect = SDL_RectEmpty(&mouseConfinementRect) ? nullptr : &mouseConfinementRect;
        const SDL_Rect* current = SDL_GetWindowMouseRect(target);
        if ((rect && (!current || !SDL_RectEquals(rect, current))) || (!rect && current)) {
            SDL_SetWindowMouseRect(target, rect);
        }
#endif
    }
    if (target && SDL_GetWindowGrab(target) != SDL_TRUE) {
        // Preserve absolute motion and the game's existing cursor warps.
        SDL_SetWindowGrab(target, SDL_TRUE);
    }
    bool captured = target && SDL_GetWindowGrab(target) == SDL_TRUE;
    sdlStatusBarSetMouseCapture(captured ? SdlMouseCaptureState::Captured :
        mouseCaptureReleased && !hostUiMouseReleased ? SdlMouseCaptureState::Released : SdlMouseCaptureState::Free);
    captureGuestWindowId = window && (captured || (mouseCaptureReleased && !hostUiMouseReleased)) ? SDL_GetWindowID(window) : 0;
#endif
}

void KNativeInputSDL::constrainMouseToViewport(SDL_Event& event) {
    if (!confinedWindowId || mouseCaptureReleased || SDL_RectEmpty(&mouseConfinementRect)) return;
    bool motion = event.type == SDL_MOUSEMOTION;
    bool button = event.type == SDL_MOUSEBUTTONDOWN || event.type == SDL_MOUSEBUTTONUP;
    if ((!motion && !button) || (event.window.windowID != confinedWindowId &&
            event.window.windowID != captureGuestWindowId)) return;
    int& x = motion ? event.motion.x : event.button.x;
    int& y = motion ? event.motion.y : event.button.y;
    int clippedX = std::clamp(x, mouseConfinementRect.x, mouseConfinementRect.x + mouseConfinementRect.w - 1);
    int clippedY = std::clamp(y, mouseConfinementRect.y, mouseConfinementRect.y + mouseConfinementRect.h - 1);
    if (x != clippedX || y != clippedY) {
        // Also cover queued events from before a resize and SDL backends without
        // mouse rectangles. Clamp the physical pointer, not only guest coordinates,
        // so moving back from an edge has no accumulated travel through black bars.
        x = clippedX; y = clippedY;
        if (SDL_Window* window = SDL_GetWindowFromID(confinedWindowId)) SDL_WarpMouseInWindow(window, x, y);
    }
}

void KNativeInputSDL::setCursor(SDL_Cursor* cursor) {
    guestCursor = cursor;
    guestCursorVisible = cursor != nullptr;
    SDL_SetCursor(mouseCaptureReleased ? SDL_GetDefaultCursor() : cursor);
    SDL_ShowCursor(mouseCaptureReleased || guestCursorVisible ? SDL_ENABLE : SDL_DISABLE);
}

void KNativeInputSDL::setMouseCaptureReleased(bool released) {
#ifdef __APPLE__
    fullscreenCaptureWindowId = 0;
#endif
    if (released == mouseCaptureReleased) return;
    if (released) {
        int x, y;
        getMousePos(&x, &y, false);
        releasedMousePosition = ((U64)(U32)x << 32) | (U32)y;
        focusClickthroughBeforeRelease = SDL_GetHintBoolean(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, SDL_FALSE);
        // Receive the click that focuses the window, so one click can recapture.
        SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");
        // Balance button presses already delivered to the guest, then swallow
        // their eventual physical releases as well as the recapture click.
        for (U32 button = 1; button <= SDL_BUTTON_X2; ++button) {
            if (pressedMouseButtons & SDL_BUTTON(button)) {
                SDL_Event event = {};
                event.type = SDL_MOUSEBUTTONUP;
                event.button.button = button;
                U32 guestButton = getMouseButtonFromEvent(&event);
                BOXEDWINE_RECORDER_HANDLE_MOUSE_BUTTON_UP(guestButton, xToScreen(x), yToScreen(y));
                mouseButton(0, guestButton, xToScreen(x), yToScreen(y));
            }
        }
        swallowedMouseButtons.fetch_or(pressedMouseButtons);
        pressedMouseButtons = 0;
        mouseCaptureReleased = true;
        if (ownsRelativeMouseMode) {
            SDL_SetRelativeMouseMode(SDL_FALSE);
            ownsRelativeMouseMode = false;
            if (XServer* server = XServer::getServer(true)) server->setRelativeMouseMode(false);
        }
        SDL_SetCursor(SDL_GetDefaultCursor());
        SDL_ShowCursor(SDL_ENABLE);
    } else {
        const bool restorePosition = !hostUiMouseReleased;
        hostUiMouseReleased = false;
        mouseCaptureReleased = false;
        SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, focusClickthroughBeforeRelease ? "1" : "0");
        SDL_SetCursor(guestCursor);
        SDL_ShowCursor(guestCursorVisible ? SDL_ENABLE : SDL_DISABLE);
        // A released game returns to its virtual position. An ordinary desktop
        // app follows the pointer back from the host UI, without jumping it.
        if (restorePosition) {
            U64 position = releasedMousePosition;
            setMousePos((S32)(position >> 32), (S32)position);
            SDL_FlushEvent(SDL_MOUSEMOTION);
        }
    }
    updateRelativeMouseMode();
}

void KNativeInputSDL::releaseMouseForHostUi() {
    if (mouseCaptureReleased) return; // Preserve an explicit game capture release.
    // Suspend guest cursor updates/warps over host controls, but don't require
    // an app such as AbiWord to recapture a mouse it never locked.
    hostUiMouseReleased = !wantsMouseCapture();
    setMouseCaptureReleased(true);
}

bool KNativeInputSDL::handleMouseCaptureEvent(SDL_Event* event) {
#ifndef __EMSCRIPTEN__
    bool guestPointerInput = event->type == SDL_MOUSEMOTION || event->type == SDL_MOUSEBUTTONDOWN ||
        event->type == SDL_MOUSEBUTTONUP || event->type == SDL_MOUSEWHEEL;
    if (hostUiMouseReleased && guestPointerInput) {
        SDL_Window* window = SDL_GetWindowFromID(event->window.windowID);
        // Host UI events have already been consumed. A focused popup maps to
        // nullptr, so moving over the guest behind it must not resume input.
        if (window && window == sdlStatusBarInputWindow(SDL_GetKeyboardFocus())) setMouseCaptureReleased(false);
    }
    if (event->type == SDL_KEYDOWN && event->key.keysym.sym == SDLK_g &&
            (captureShortcutDown || ((event->key.keysym.mod & KMOD_CTRL) &&
                (event->key.keysym.mod & KMOD_ALT) && !(event->key.keysym.mod & (KMOD_SHIFT | KMOD_GUI)))) &&
            (confinedWindowId || ownsRelativeMouseMode || (mouseCaptureReleased && !hostUiMouseReleased) || captureShortcutDown)) {
        if (!event->key.repeat && !captureShortcutDown) {
            captureShortcutDown = true;
#ifdef __APPLE__
            if (fullscreenCaptureWindowId) {
                fullscreenCaptureWindowId = 0;
                return true;
            }
#endif
            setMouseCaptureReleased(!mouseCaptureReleased);
        }
        return true;
    }
    if (event->type == SDL_KEYUP && event->key.keysym.sym == SDLK_g && captureShortcutDown) {
        captureShortcutDown = false;
        return true;
    }
    if (event->type == SDL_MOUSEBUTTONDOWN || event->type == SDL_MOUSEBUTTONUP) {
        U32 mask = SDL_BUTTON(event->button.button);
        if (mouseCaptureReleased) {
            if (event->type == SDL_MOUSEBUTTONDOWN) {
                swallowedMouseButtons.fetch_or(mask);
                SDL_Window* window = SDL_GetWindowFromID(event->button.windowID);
                if (window && window == sdlStatusBarInputWindow(SDL_GetKeyboardFocus())) setMouseCaptureReleased(false);
            } else {
                swallowedMouseButtons.fetch_and(~mask);
            }
            return true;
        }
        if (swallowedMouseButtons & mask) {
            if (event->type == SDL_MOUSEBUTTONUP) swallowedMouseButtons.fetch_and(~mask);
            return true;
        }
        if (event->type == SDL_MOUSEBUTTONDOWN) pressedMouseButtons |= mask;
        else pressedMouseButtons &= ~mask;
    }
    if (mouseCaptureReleased && (event->type == SDL_MOUSEMOTION || event->type == SDL_MOUSEWHEEL)) return true;
#endif
    return false;
}

void KNativeInputSDL::setMouseConfinement(bool confined) {
#ifndef __EMSCRIPTEN__
    mouseConfinementRequested = confined;
    if (isMainthread()) {
        updateMouseConfinement(sdlStatusBarInputWindow(SDL_GetKeyboardFocus()));
    } else {
        // Do not wait for SDL while the guest may hold X server locks.
        SDL_Event event = {};
        event.type = sdlMouseConfinementEvent;
        if (SDL_PushEvent(&event) < 0) {
            klog_fmt("Failed to queue mouse confinement: %s", SDL_GetError());
        }
    }
#endif
}


void KNativeInputSDL::setScreenSize(U32 cx, U32 cy) {
    width = cx;
    height = cy;
}

U32 KNativeInputSDL::screenWidth() {
    return width;
}

U32 KNativeInputSDL::screenHeight() {
    return height;
}

bool KNativeInputSDL::mouseMove(int x, int y, bool relative) {
    XServer* server = XServer::getServer(true);
    const CapturedMouse::HostPosition host = {x, y};
    // Relative motion describes physical movement, independent of the size
    // of the displayed game. Only absolute cursor positions use that scale.
    if (!relative) {
        x = xFromScreen(x);
        y = yFromScreen(y);
    }

#ifdef BOXEDWINE_RECORDER
    if (Player::instance) {
        lastMousePosition.store(((U64)(U32)x << 32) | (U32)y);
    }
#endif

    if (server) {
        server->mouseMove(x, y, relative, relative ? nullptr : &host);
        return true;
    }
    return false;
}

bool KNativeInputSDL::mouseWheel(int amount, int x, int y) {
    const CapturedMouse::HostPosition host = {x, y};
    x = xFromScreen(x);
    y = yFromScreen(y);

    checkMousePos(x, y, true);

    XServer* server = XServer::getServer(true);
    if (server) {
        U32 btn = amount > 0 ? 4 : 5;
        server->mouseButton(btn, x, y, true, &host);
        server->mouseButton(btn, x, y, false, &host);
        return true;
    }
    return false;
}

bool KNativeInputSDL::mouseButton(U32 down, U32 button, int x, int y) {
    const CapturedMouse::HostPosition host = {x, y};
#ifdef __EMSCRIPTEN__
    // Browser events bypass SDL, including while the pointer is locked.
    static const U32 masks[] = {SDL_BUTTON_LMASK, SDL_BUTTON_RMASK, SDL_BUTTON_MMASK, SDL_BUTTON_X1MASK, SDL_BUTTON_X2MASK};
    if (button < sizeof(masks) / sizeof(masks[0])) {
        if (down) {
            emscriptenMouseButtons.fetch_or(masks[button]);
        } else {
            emscriptenMouseButtons.fetch_and(~masks[button]);
        }
    }
#endif
    if (KSystem::enableSoundAfterMouseClick) {
        KSystem::enableSoundAfterMouseClick = false;
        KSystem::soundEnabled = true;
        KDspAudio::iterateOpenAudio([](KDspAudioPtr& audio) {
            audio->soundEnabled();
            });
    }
    x = xFromScreen(x);
    y = yFromScreen(y);

    checkMousePos(x, y, true);

    XServer* server = XServer::getServer(true);
    if (server) {
        U32 btn = button + 1;
        if (btn == 2) {
            btn = 3;
        } else if (btn == 3) {
            btn = 2;
        } else if (btn == 4) {
            btn = 8;
        } else if (btn == 5) {
            btn = 9;
        }
        server->mouseButton(btn, x, y, down ? true : false, &host);
        return true;
    }
    return false;
}

#ifdef __EMSCRIPTEN__
void KNativeInputSDL::setEmscriptenMousePosition(int x, int y) {
    // Keep both coordinates together when the browser and guest use different
    // threads. Store host pixels; getMousePos applies the usual guest mapping.
    emscriptenMousePosition.store(((U64)(U32)x << 32) | (U32)y);
}

void KNativeInputSDL::getEmscriptenMousePosition(int* x, int* y) {
    U64 position = emscriptenMousePosition.load();
    if (position != ~(U64)0) {
        *x = (S32)(position >> 32);
        *y = (S32)(U32)position;
    } else {
        SDL_GetMouseState(x, y);
    }
}
#endif

void KNativeInputSDL::getLastMousePos(int& x, int& y) const {
    U64 position = lastMousePosition.load();
    x = (S32)(position >> 32);
    y = (S32)(U32)position;
}

bool KNativeInputSDL::getMousePos(int* x, int* y, bool allowWarp) {
    if (mouseCaptureReleased) {
        U64 position = releasedMousePosition;
        *x = (S32)(position >> 32);
        *y = (S32)position;
        return true;
    }
#ifdef BOXEDWINE_RECORDER
    if (Player::instance) {
        getLastMousePos(*x, *y);
        if (XServer* server = XServer::getServer(true)) {
            server->mapCapturedMouse(*x, *y);
            server->clampPointerToGrab(*x, *y);
        }
        return checkMousePos(*x, *y, false);
    }
#endif
#ifdef __EMSCRIPTEN__
    // Use the same virtual cursor for browser motion, clicks and guest warps.
    getEmscriptenMousePosition(x, y);
#else
    SDL_GetMouseState(x, y);
#endif

    const CapturedMouse::HostPosition host = {*x, *y};
    *x = xFromScreen(*x);
    *y = yFromScreen(*y);

    XWindowPtr presentedWindow = XServer::getServer(true) ? XServer::getServer()->getFakeFullScreenWindow() : nullptr;
    if (presentedWindow) {
        presentedWindow->windowToScreen(*x, *y);
    }
    if (XServer* server = XServer::getServer(true)) {
        server->mapCapturedMouse(*x, *y, &host);
        server->clampPointerToGrab(*x, *y);
    }
    return checkMousePos(*x, *y, false);
}

void KNativeInputSDL::setMousePos(int x, int y) {
    if (mouseCaptureReleased) {
        releasedMousePosition = ((U64)(U32)x << 32) | (U32)y;
        return;
    }
    const int guestX = x, guestY = y;
#ifdef BOXEDWINE_RECORDER
    if (Player::instance) {
        if (XServer* server = XServer::getServer(true)) server->warpCapturedMouse(x, y);
        lastMousePosition.store(((U64)(U32)x << 32) | (U32)y);
        return;
    }
#endif

    XWindowPtr presentedWindow = XServer::getServer(true) ? XServer::getServer()->getFakeFullScreenWindow() : nullptr;
    if (presentedWindow) {
        presentedWindow->screenToWindow(x, y);
    }
    x = xToScreen(x);
    y = yToScreen(y);

    // Update the anchor on the SDL thread together with the physical warp, so
    // earlier queued movement is processed against the previous anchor.
    runOnUiThread([this, x, y, guestX, guestY]() {
        if (mouseCaptureReleased) {
            releasedMousePosition = ((U64)(U32)guestX << 32) | (U32)guestY;
            return;
        }
        const CapturedMouse::HostPosition host = {x, y};
        if (XServer* server = XServer::getServer(true)) server->warpCapturedMouse(guestX, guestY, &host);
        // Relative input has a guest cursor independent of SDL's absolute
        // position. A guest recenter must not move the physical host pointer.
        if (ownsRelativeMouseMode) return;
        KNativeSystem::warpMouse(x, y);
    });
}

int KNativeInputSDL::xToScreen(int x) {
#if defined(__APPLE__) || defined(BOXEDWINE_MSVC) || (defined(__linux__) && !defined(__EMSCRIPTEN__))
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(openGLViewportMutex);
    if (openGLViewport.valid()) return openGLViewport.toHostX(x);
#endif
    return x * (int)scaleX / 100 + (int)scaleXOffset;
}

int KNativeInputSDL::xFromScreen(int x) {
#if defined(__APPLE__) || defined(BOXEDWINE_MSVC) || (defined(__linux__) && !defined(__EMSCRIPTEN__))
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(openGLViewportMutex);
    if (openGLViewport.valid()) return openGLViewport.toGuestX(x);
#endif
    return (x - (int)scaleXOffset) * 100 / (int)scaleX;
}

int KNativeInputSDL::yToScreen(int y) {
#if defined(__APPLE__) || defined(BOXEDWINE_MSVC) || (defined(__linux__) && !defined(__EMSCRIPTEN__))
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(openGLViewportMutex);
    if (openGLViewport.valid()) return openGLViewport.toHostY(y);
#endif
    return y * (int)scaleY / 100 + (int)scaleYOffset;
}

int KNativeInputSDL::yFromScreen(int y) {
#if defined(__APPLE__) || defined(BOXEDWINE_MSVC) || (defined(__linux__) && !defined(__EMSCRIPTEN__))
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(openGLViewportMutex);
    if (openGLViewport.valid()) return openGLViewport.toGuestY(y);
#endif
    return (y - (int)scaleYOffset) * 100 / (int)scaleY;
}

bool KNativeInputSDL::checkMousePos(int& x, int& y, bool allowWarp) {
    bool warp = false;
    if (x < 0) {
        x = 0;
        warp = true;
    }
    if (x >= (int)width) {
        x = (int)width - 1;
        warp = true;
    }
    if (y < 0) {
        y = 0;
        warp = true;
    }
    if (y >= (int)height) {
        y = (int)height - 1;
        warp = true;
    }
    if (allowWarp && warp) {
        int scaledX = xToScreen(x);
        int scaledY = yToScreen(y);
        KNativeSystem::warpMouse(scaledX, scaledY);
    }
    return allowWarp || !warp;
}

#ifndef KMOD_SCROLL
#define KMOD_SCROLL KMOD_RESERVED
#endif

U32 KNativeInputSDL::getInputModifiers() {
#ifdef BOXEDWINE_RECORDER
    if (Player::instance) {
        return Player::instance->currentInputModifiers;
    }
#endif
#ifdef __EMSCRIPTEN__
    U32 result = emscriptenMouseButtons.load();
#else
    int x, y;
    unsigned int result = SDL_GetMouseState(&x, &y);
#endif
    result = mouseCaptureReleased ? 0 : result & ~swallowedMouseButtons.load();
    U32 modifiers = 0;
    if (result & SDL_BUTTON_LMASK) {
        modifiers |= NATIVE_LEFT_BUTTON_MASK;
    }
    if (result & SDL_BUTTON_RMASK) {
        modifiers |= NATIVE_RIGHT_BUTTON_MASK;
    }
    if (result & SDL_BUTTON_MMASK) {
        modifiers |= NATIVE_MIDDLE_BUTTON_MASK;
    }
    if (result & SDL_BUTTON_X1MASK) {
        modifiers |= NATIVE_BUTTON_4_MASK;
    }
    if (result & SDL_BUTTON_X2MASK) {
        modifiers |= NATIVE_BUTTON_5_MASK;
    }
    SDL_Keymod mods = SDL_GetModState();
    if (mods & KMOD_SHIFT) {
        modifiers |= NATIVE_SHIFT_MASK;
    }
    if (mods & KMOD_CAPS) {
        modifiers |= NATIVE_CAPS_MASK;
    }
    if (mods & KMOD_CTRL) {
        modifiers |= NATIVE_CONTROL_MASK;
    }
    if (mods & KMOD_ALT) {
        modifiers |= NATIVE_ALT_MASK;
    }
    if (mods & KMOD_NUM) {
        modifiers |= NATIVE_NUM_MASK;
    }
    if (mods & KMOD_SCROLL) {
        modifiers |= NATIVE_SCROLL_MASK;
    }
    return modifiers;
}

bool KNativeInputSDL::key(U32 sdlScanCode, U32 key, U32 down) {
    XServer* server = XServer::getServer(true);
    if (server) {
        U32 x11Key = XKeyboard::sdl2x11(sdlScanCode);
        if (x11Key) {
            server->key(x11Key, down ? true : false);
        }
        return true;
    }
    return false;
}

void KNativeInputSDL::updateRelativeMouseMode() {
#ifdef __APPLE__
    if (fullscreenCaptureWindowId) {
        SDL_Window* window = SDL_GetWindowFromID(fullscreenCaptureWindowId);
        if (!window || !mouseCaptureReleased || !wantsMouseCapture() ||
                !(SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) ||
                window != sdlStatusBarInputWindow(SDL_GetKeyboardFocus())) {
            fullscreenCaptureWindowId = 0;
        } else if (SDL_TICKS_PASSED(SDL_GetTicks(), fullscreenCaptureAt)) {
            updateMouseConfinement(window);
            setMouseCaptureReleased(false);
            return;
        }
    }
#endif
#ifndef __EMSCRIPTEN__
    // Browser pointer lock is controlled by a user gesture, not X11 grabs.
    XServer* server = XServer::getServer(true);
    bool wanted = !mouseCaptureReleased && server && server->wantsRelativeMouse() && sdlStatusBarInputWindow(SDL_GetKeyboardFocus());
#ifdef BOXEDWINE_RECORDER
    if (Player::instance) wanted = false;
#endif
    if (wanted && !ownsRelativeMouseMode) {
        int x, y;
        getMousePos(&x, &y, false);
        if (SDL_SetRelativeMouseMode(SDL_TRUE) == 0) {
            server->setRelativeMouseMode(true, x, y);
            ownsRelativeMouseMode = true;
        }
    } else if (!wanted && ownsRelativeMouseMode) {
        int x = 0, y = 0;
        bool restorePosition = server && server->getRelativeMousePosition(x, y);
        SDL_SetRelativeMouseMode(SDL_FALSE);
        ownsRelativeMouseMode = false;
        if (server) server->setRelativeMouseMode(false);
        if (restorePosition && sdlStatusBarInputWindow(SDL_GetKeyboardFocus())) setMousePos(x, y);
    }
    // SDL relative mode and hidden-cursor mouse look both require a host grab,
    // even when the guest did not specify an X11 confinement window.
    updateMouseConfinement(sdlStatusBarInputWindow(SDL_GetKeyboardFocus()));
#ifdef __APPLE__
    macCursorUpdate();
#endif
#endif
}

static int waitForSdlEvent(SDL_Event* event, int timeout) {
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
    const char* driver = SDL_GetCurrentVideoDriver();
    if (driver && SDL_strcmp(driver, "x11") == 0) {
        // SDL 2 wakes X11 waits by sending to a game window on a separate
        // X connection. The window can be destroyed before that asynchronous
        // request reaches the server, even when PushEvent/DestroyWindow are
        // serialized. BadWindow then exits from the posting guest thread.
        // Use SDL's polling fallback, which never arms that native wake-up.
        // Sleep between polls so idle waits do not spin.
        const Uint32 start = SDL_GetTicks();
        for (;;) {
            if (SDL_PollEvent(event)) return 1;
            if (timeout >= 0 && SDL_GetTicks() - start >= (Uint32)timeout) return 0;
            SDL_Delay(1);
        }
    }
#endif
    return SDL_WaitEventTimeout(event, timeout);
}

bool KNativeInputSDL::waitForEvent(U32 ms) {
    sdlStatusBarTick();
    updateRelativeMouseMode();
#ifdef __APPLE__
    if (fullscreenCaptureWindowId) ms = std::min(ms, (U32)std::max(1, (S32)(fullscreenCaptureAt - SDL_GetTicks())));
#endif
    SDL_Event e = { 0 };
    if (waitForSdlEvent(&e, ms) == 1) {
#ifdef BOXEDWINE_MULTI_THREADED
        if (e.type == sdlCustomEvent) {
            SdlCallback* callback = (SdlCallback*)e.user.data1;
            callback->run();
            return true;
        }
#endif
        handlSdlEvent(&e);
        return true;
    }
    return false;
}

bool KNativeInputSDL::processEvents() {
    sdlStatusBarTick();
    updateRelativeMouseMode();
    SDL_Event e = {};
#if defined(__EMSCRIPTEN__) && defined(BOXEDWINE_MULTI_THREADED)
    U64 customStart = 0;
    U32 customCount = 0;
#endif

    while (true) {
        if (SDL_PollEvent(&e) != 1) {
#if defined(__EMSCRIPTEN__) && defined(BOXEDWINE_MULTI_THREADED)
            if (customCount && KSystem::getMicroCounter() - customStart < 8000) {
                // Give threads unblocked by a custom callback a brief chance to
                // enqueue follow-up work before returning to the browser frame.
                std::this_thread::yield();
                continue;
            } else
#endif
            {
                break;
            }
        }
#ifdef BOXEDWINE_MULTI_THREADED
        if (e.type == sdlCustomEvent) {
#if defined(__EMSCRIPTEN__) && defined(BOXEDWINE_MULTI_THREADED)
            if (!customCount) {
                customStart = KSystem::getMicroCounter();
            }
            customCount++;
#endif
            SdlCallback* callback = (SdlCallback*)e.user.data1;
            callback->run();
        } else
#endif
            if (!handlSdlEvent(&e)) {
                return false;
            }
    }
    return true;
}

#ifndef SDLK_NUMLOCK
#define SDLK_NUMLOCK SDL_SCANCODE_NUMLOCKCLEAR
#endif
#ifndef SDLK_SCROLLOCK
#define SDLK_SCROLLOCK SDLK_SCROLLLOCK
#endif

static U32 translate(U32 key) {
    switch (key) {
    case SDLK_ESCAPE:
        return K_KEY_ESC;
    case SDLK_1:
        return K_KEY_1;
    case SDLK_2:
        return K_KEY_2;
    case SDLK_3:
        return K_KEY_3;
    case SDLK_4:
        return K_KEY_4;
    case SDLK_5:
        return K_KEY_5;
    case SDLK_6:
        return K_KEY_6;
    case SDLK_7:
        return K_KEY_7;
    case SDLK_8:
        return K_KEY_8;
    case SDLK_9:
        return K_KEY_9;
    case SDLK_0:
        return K_KEY_0;
    case SDLK_MINUS:
        return K_KEY_MINUS;
    case SDLK_EQUALS:
        return K_KEY_EQUAL;
    case SDLK_BACKSPACE:
        return K_KEY_BACKSPACE;
    case SDLK_TAB:
        return K_KEY_TAB;
    case SDLK_q:
        return K_KEY_Q;
    case SDLK_w:
        return K_KEY_W;
    case SDLK_e:
        return K_KEY_E;
    case SDLK_r:
        return K_KEY_R;
    case SDLK_t:
        return K_KEY_T;
    case SDLK_y:
        return K_KEY_Y;
    case SDLK_u:
        return K_KEY_U;
    case SDLK_i:
        return K_KEY_I;
    case SDLK_o:
        return K_KEY_O;
    case SDLK_p:
        return K_KEY_P;
    case SDLK_LEFTBRACKET:
        return K_KEY_LEFTBRACE;
    case SDLK_RIGHTBRACKET:
        return K_KEY_RIGHTBRACE;
    case SDLK_RETURN:
        return K_KEY_ENTER;
    case SDLK_LCTRL:
        return K_KEY_LEFTCTRL;
    case SDLK_RCTRL:
        return K_KEY_RIGHTCTRL;
    case SDLK_a:
        return K_KEY_A;
    case SDLK_s:
        return K_KEY_S;
    case SDLK_d:
        return K_KEY_D;
    case SDLK_f:
        return K_KEY_F;
    case SDLK_g:
        return K_KEY_G;
    case SDLK_h:
        return K_KEY_H;
    case SDLK_j:
        return K_KEY_J;
    case SDLK_k:
        return K_KEY_K;
    case SDLK_l:
        return K_KEY_L;
    case SDLK_SEMICOLON:
        return K_KEY_SEMICOLON;
    case SDLK_QUOTE:
        return K_KEY_APOSTROPHE;
    case SDLK_BACKQUOTE:
        return K_KEY_GRAVE;
    case SDLK_LSHIFT:
        return K_KEY_LEFTSHIFT;
    case SDLK_RSHIFT:
        return K_KEY_RIGHTSHIFT;
    case SDLK_BACKSLASH:
        return K_KEY_BACKSLASH;
    case SDLK_z:
        return K_KEY_Z;
    case SDLK_x:
        return K_KEY_X;
    case SDLK_c:
        return K_KEY_C;
    case SDLK_v:
        return K_KEY_V;
    case SDLK_b:
        return K_KEY_B;
    case SDLK_n:
        return K_KEY_N;
    case SDLK_m:
        return K_KEY_M;
    case SDLK_COMMA:
        return K_KEY_COMMA;
    case SDLK_PERIOD:
        return K_KEY_DOT;
    case SDLK_SLASH:
        return K_KEY_SLASH;
    case SDLK_LALT:
        return K_KEY_LEFTALT;
    case SDLK_RALT:
        return K_KEY_RIGHTALT;
    case SDLK_SPACE:
        return K_KEY_SPACE;
    case SDLK_CAPSLOCK:
        return K_KEY_CAPSLOCK;
    case SDLK_F1:
        return K_KEY_F1;
    case SDLK_F2:
        return K_KEY_F2;
    case SDLK_F3:
        return K_KEY_F3;
    case SDLK_F4:
        return K_KEY_F4;
    case SDLK_F5:
        return K_KEY_F5;
    case SDLK_F6:
        return K_KEY_F6;
    case SDLK_F7:
        return K_KEY_F7;
    case SDLK_F8:
        return K_KEY_F8;
    case SDLK_F9:
        return K_KEY_F9;
    case SDLK_F10:
        return K_KEY_F10;
    case SDLK_NUMLOCK:
        return K_KEY_NUMLOCK;
    case SDLK_SCROLLOCK:
        return K_KEY_SCROLLLOCK;
    case SDLK_F11:
        return K_KEY_F11;
    case SDLK_F12:
        return K_KEY_F12;
    case SDLK_HOME:
        return K_KEY_HOME;
    case SDLK_UP:
        return K_KEY_UP;
    case SDLK_PAGEUP:
        return K_KEY_PAGEUP;
    case SDLK_LEFT:
        return K_KEY_LEFT;
    case SDLK_RIGHT:
        return K_KEY_RIGHT;
    case SDLK_END:
        return K_KEY_END;
    case SDLK_DOWN:
        return K_KEY_DOWN;
    case SDLK_PAGEDOWN:
        return K_KEY_PAGEDOWN;
    case SDLK_INSERT:
        return K_KEY_INSERT;
    case SDLK_DELETE:
        return K_KEY_DELETE;
    case SDLK_PAUSE:
        return K_KEY_PAUSE;
    default:
        kdebug("Unhandled key: %d", key);
        return 0;
    }
}

static int getMouseButtonFromEvent(SDL_Event* e) {
    if (e->button.button == SDL_BUTTON_LEFT) {
        return 0;
    } else if (e->button.button == SDL_BUTTON_MIDDLE) {
        return 2;
    } else if (e->button.button == SDL_BUTTON_RIGHT) {
        return 1;
    }
    return 0;
}

// return true to continue processing for custom handlers
//
// should only call on main thread
void KNativeInputSDL::processCustomEvents(std::function<bool(bool isKeyDown, int key, bool isF11)> onKey, std::function<bool(bool isButtonDown, int button, int x, int y)> onMouseButton, std::function<bool(int x, int y)> onMouseMove) {
    SDL_Event e = {};

#ifdef _DEBUG
    if (!isMainthread()) {
        kpanic("KNativeInputSDL::processCustomEvents should only be called on main thread");
    }
#endif
    while (waitForSdlEvent(&e, -1)) {
        if (e.type == SDL_KEYUP) {
            if (!onKey(false, e.key.keysym.sym, e.key.keysym.sym == SDLK_F11)) {
                return;
            }
        } else if (e.type == SDL_MOUSEBUTTONDOWN) {
            if (!onMouseButton(true, getMouseButtonFromEvent(&e), e.motion.x, e.motion.y)) {
                return;
            }
        } else if (e.type == SDL_MOUSEBUTTONUP) {
            if (!onMouseButton(false, getMouseButtonFromEvent(&e), e.motion.x, e.motion.y)) {
                return;
            }
        } else if (e.type == SDL_MOUSEMOTION) {
            if (!onMouseMove(e.motion.x, e.motion.y)) {
                return;
            }
        }
#ifdef BOXEDWINE_MULTI_THREADED
        else if (e.type == sdlCustomEvent) {
            SdlCallback* callback = (SdlCallback*)e.user.data1;
            callback->run();
        }
#endif
    }
}

// Ctrl+Shift+F12 puts the next disc in the CD-ROM drive (see -cdrom). DOSBox's Ctrl+F4
// would close the document in Windows apps. The browser has no hotkey: the page's
// Eject button and disc list change discs.
static bool cdromHotkeyDown;
static bool cdromMenuHotkeyDown;

[[maybe_unused]] static bool isCDRomHotkey(SDL_Event* e) {
    return e->key.keysym.sym == SDLK_F12 && (e->key.keysym.mod & KMOD_CTRL) && (e->key.keysym.mod & KMOD_SHIFT);
}

bool KNativeInputSDL::handlSdlEvent(SDL_Event* e) {
    if (e->type == sdlMouseConfinementEvent) {
        updateMouseConfinement(sdlStatusBarInputWindow(SDL_GetKeyboardFocus()));
        return true;
    }
#ifdef BOXEDWINE_RECORDER
    if (Player::instance) {
        if (e->type == SDL_QUIT) {
            return false;
        }
        return true;
    }
#endif    
    const bool wasFullscreen = sdlStatusBarIsFullscreen();
    auto restoreFullscreenCapture = [&]() {
        // Entering fullscreen returns to a game waiting for capture. Do this
        // only for the input that enters fullscreen, so an explicit release
        // still survives later focus changes and guest-window replacement.
        if (!wasFullscreen && sdlStatusBarIsFullscreen() && mouseCaptureReleased && wantsMouseCapture()) {
#ifdef __APPLE__
            // SDL 2 can permanently clip to the old window size if capture is
            // installed during Cocoa's asynchronous fullscreen transition.
            // Keep the event loop running before restoring capture.
            SDL_Window* window = sdlStatusBarInputWindow(SDL_GetKeyboardFocus());
            fullscreenCaptureWindowId = window ? SDL_GetWindowID(window) : 0;
            fullscreenCaptureAt = SDL_GetTicks() + 100;
#else
            // Restore the virtual pointer using the new fullscreen viewport.
            updateMouseConfinement(sdlStatusBarInputWindow(SDL_GetKeyboardFocus()));
            setMouseCaptureReleased(false);
#endif
        }
    };
    // Consume both halves and repeats without making the user click to resume.
    bool suspendedFullscreenCapture = false;
    if (sdlStatusBarFullscreenShortcut(*e, [&]() {
#ifdef __APPLE__
        if (!sdlStatusBarIsFullscreen() && !mouseCaptureReleased && wantsMouseCapture()) {
            // An active Cocoa grab can retain the old window bounds as well.
            // Suspend it before resizing, while the virtual pointer still uses
            // the windowed viewport. The deferred restore below also reanchors
            // mouse look and discards motion generated by the transition.
            setMouseCaptureReleased(true);
            suspendedFullscreenCapture = true;
        }
#endif
    })) {
        // A failed fullscreen request must not leave the game awaiting a click.
        if (suspendedFullscreenCapture && !sdlStatusBarIsFullscreen()) setMouseCaptureReleased(false);
        restoreFullscreenCapture();
        updateRelativeMouseMode();
        return true;
    }
    // A captured game cannot enter host controls merely by moving down. SDL's
    // outer-window grab includes the bar, so constrain those events first.
    if (confinedWindowId && !mouseCaptureReleased) sdlStatusBarConstrainPointer(*e);
    constrainMouseToViewport(*e);
    // Host controls must be handled before capture/guest input. Their pixels
    // and mouse positions do not belong to the emulated desktop.
    bool releaseCapture = false;
    if (sdlStatusBarEvent(*e, &releaseCapture)) {
        if (releaseCapture) releaseMouseForHostUi();
        restoreFullscreenCapture();
        // A menu may acquire focus while modifiers are still down in the guest.
        if (e->type == SDL_KEYUP && (e->key.keysym.sym == SDLK_LCTRL || e->key.keysym.sym == SDLK_RCTRL ||
                e->key.keysym.sym == SDLK_LSHIFT || e->key.keysym.sym == SDLK_RSHIFT ||
                e->key.keysym.sym == SDLK_LALT || e->key.keysym.sym == SDLK_RALT ||
                e->key.keysym.sym == SDLK_LGUI || e->key.keysym.sym == SDLK_RGUI)) {
            key(e->key.keysym.scancode, e->key.keysym.sym, 0);
        }
        if (e->type == SDL_KEYUP && e->key.keysym.sym == SDLK_F11) cdromMenuHotkeyDown = false;
        return true;
    }
#ifndef __EMSCRIPTEN__
    if (e->type == SDL_KEYDOWN && e->key.keysym.sym == SDLK_F11 &&
            (e->key.keysym.mod & KMOD_CTRL) && (e->key.keysym.mod & KMOD_SHIFT)) {
        if (!e->key.repeat) {
            cdromMenuHotkeyDown = true;
            releaseMouseForHostUi();
            sdlStatusBarOpen();
        }
        return true;
    }
    if (e->type == SDL_KEYUP && e->key.keysym.sym == SDLK_F11 && cdromMenuHotkeyDown) {
        cdromMenuHotkeyDown = false;
        return true;
    }
#endif
    if (handleMouseCaptureEvent(e)) return true;
    if (e->type == SDL_QUIT) {
        KThread::setCurrentThread(nullptr);
        KProcessPtr p = KSystem::getProcess(10);
        if (p && !KSystem::shutingDown) {
            p->killAllThreads();
            KSystem::eraseProcess(p->id);
            return true;
        }
        return false;
    } else if (e->type == SDL_MOUSEMOTION) {
        BOXEDWINE_RECORDER_HANDLE_MOUSE_MOVE(e->motion.x, e->motion.y);
        if (ownsRelativeMouseMode) {
            mouseMove(e->motion.xrel, e->motion.yrel, true);
        } else if (!mouseMove(e->motion.x, e->motion.y, false)) {
            onMouseMove(e->motion.x, e->motion.y, false);
        }
    } else if (e->type == SDL_MOUSEBUTTONDOWN) {    
        U32 button = getMouseButtonFromEvent(e);
        BOXEDWINE_RECORDER_HANDLE_MOUSE_BUTTON_DOWN(button, e->motion.x, e->motion.y);
        if (!mouseButton(1, button, e->motion.x, e->motion.y)) {
            onMouseButtonDown(button);
        }
    } else if (e->type == SDL_MOUSEBUTTONUP) {      
        U32 button = getMouseButtonFromEvent(e);
        BOXEDWINE_RECORDER_HANDLE_MOUSE_BUTTON_UP(button, e->motion.x, e->motion.y);
        if (!mouseButton(0, button, e->motion.x, e->motion.y)) {
            onMouseButtonUp(button);
        }
    } else if (e->type == SDL_MOUSEWHEEL) {
        // Handle up/down mouse wheel movements
        int x, y;
        SDL_GetMouseState(&x, &y);
        if (!mouseWheel(e->wheel.y * 80, x, y)) {
            onMouseWheel(e->wheel.y);
        }
    } else if (e->type == SDL_KEYDOWN) {       
        if (!BOXEDWINE_RECORDER_HANDLE_KEY_DOWN(e->key.keysym.scancode, e->key.keysym.sym == SDLK_F11)) {
            if (e->key.keysym.sym == SDLK_SCROLLOCK) {
                KSystem::printStacks();
#ifndef __EMSCRIPTEN__
            } else if (isCDRomHotkey(e)) {
                cdromHotkeyDown = true;
                if (!e->key.repeat) cdromNextDisc();
#endif
            } else if (!key(e->key.keysym.scancode, e->key.keysym.sym, 1)) {
                onKeyDown(translate(e->key.keysym.sym));
            }
        }
    } else if (e->type == SDL_KEYUP) {
        if (!BOXEDWINE_RECORDER_HANDLE_KEY_UP(e->key.keysym.scancode, e->key.keysym.sym == SDLK_F11)) {
            if (cdromHotkeyDown && e->key.keysym.sym == SDLK_F12) {
                cdromHotkeyDown = false;
            } else if (!key(e->key.keysym.scancode, e->key.keysym.sym, 0)) {
                onKeyUp(translate(e->key.keysym.sym));
            }
        }
    } else if (e->type == SDL_WINDOWEVENT) {
        if (e->window.event == SDL_WINDOWEVENT_CLOSE) {
            KNativeSystem::closeVulkanWindow(e->window.windowID);
        } else if (e->window.event == SDL_WINDOWEVENT_FOCUS_GAINED) {
            if (XServer* server = XServer::getServer(true)) server->setMouseFocused(true);
            KNativeSystem::focusVulkanWindow(e->window.windowID);
            SDL_Window* window = SDL_GetWindowFromID(e->window.windowID);
            if (window && window == sdlStatusBarInputWindow(SDL_GetKeyboardFocus())) {
                updateMouseConfinement(window);
            }
            for (auto& callback : onFocusGained) {
                callback();
            }
        } else if (e->window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
            captureShortcutDown = false; // Its key-up may go to another application.
            if (XServer* server = XServer::getServer(true)) server->setMouseFocused(false);
            if (e->window.windowID == confinedWindowId || e->window.windowID == captureGuestWindowId) {
                updateMouseConfinement(nullptr);
            }
            for (auto& callback : onFocusLost) {
                callback();
            }
        } else if (e->window.event == SDL_WINDOWEVENT_SIZE_CHANGED) {
            if (XServer* server = XServer::getServer(true)) server->resetCapturedMouse();
            SDL_Window* window = SDL_GetWindowFromID(e->window.windowID);
            if (window && window == sdlStatusBarInputWindow(SDL_GetKeyboardFocus())) updateMouseConfinement(window);
        }
    }
    return true;
}
