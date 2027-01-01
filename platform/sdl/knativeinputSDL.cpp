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
#include "sdlEvents.h"
#include "../../source/x11/x11.h"
#include "sdlcallback.h"
#include "devinput.h"
#include "devjoystick.h"
#include "sdlJoystick.h"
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
#else
    // SDL receives keyboard events on a worker, too late to cancel scrolling.
    // Cancel only the focused canvas's default action and let SDL handle input.
    canvas.addEventListener('keydown', function(event) {
        if (event.ctrlKey || event.metaKey || event.altKey) {
            return;
        }
        switch (event.code) {
            case 'ArrowUp': case 'ArrowDown': case 'ArrowLeft': case 'ArrowRight':
            case 'Space': case 'PageUp': case 'PageDown': case 'Home': case 'End':
                event.preventDefault();
                break;
        }
    });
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

static int getMouseButtonFromEvent(SDL_Event* e);

KNativeInputSDL::KNativeInputSDL(U32 cx, U32 cy, int scaleX, int scaleY) {
    if (!registerBoxedwineEvents()) {
        kpanic_fmt("Failed to register SDL events: %s", SDL_GetError());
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
    return mouseConfinementRequested || relativeMouseWindowId ||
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
        SDL_SetWindowMouseGrab(previous, false);
        SDL_SetWindowMouseRect(previous, nullptr);
    }
    confinedWindowId = target ? SDL_GetWindowID(target) : 0;
    mouseConfinementRect = {};
    if (target) {
        // Embedded guests share the host's top-left origin. Intersect with the
        // guest window so neither letterboxing nor the status strip is captured.
        SDL_Rect client = {};
        SDL_GetWindowSize(window, &client.w, &client.h);
        SDL_GetRectIntersection(&bounds, &client, &mouseConfinementRect);
        const SDL_Rect* rect = SDL_RectEmpty(&mouseConfinementRect) ? nullptr : &mouseConfinementRect;
        const SDL_Rect* current = SDL_GetWindowMouseRect(target);
        if ((rect && (!current || !SDL_RectsEqual(rect, current))) || (!rect && current)) {
            SDL_SetWindowMouseRect(target, rect);
        }
    }
    if (target && SDL_GetWindowMouseGrab(target) != true) {
        // Preserve absolute motion and the game's existing cursor warps.
        SDL_SetWindowMouseGrab(target, true);
    }
    bool captured = target && SDL_GetWindowMouseGrab(target) == true;
    sdlStatusBarSetMouseCapture(captured ? SdlMouseCaptureState::Captured :
        mouseCaptureReleased && !hostUiMouseReleased ? SdlMouseCaptureState::Released : SdlMouseCaptureState::Free);
    captureGuestWindowId = window && (captured || (mouseCaptureReleased && !hostUiMouseReleased)) ? SDL_GetWindowID(window) : 0;
#endif
}

void KNativeInputSDL::constrainMouseToViewport(SDL_Event& event) {
    if (!confinedWindowId || mouseCaptureReleased || SDL_RectEmpty(&mouseConfinementRect)) return;
    bool motion = event.type == SDL_EVENT_MOUSE_MOTION;
    bool button = event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_BUTTON_UP;
    if ((!motion && !button) || (event.window.windowID != confinedWindowId &&
            event.window.windowID != captureGuestWindowId)) return;
    float& x = motion ? event.motion.x : event.button.x;
    float& y = motion ? event.motion.y : event.button.y;
    float clippedX = std::clamp(x, (float)mouseConfinementRect.x, (float)(mouseConfinementRect.x + mouseConfinementRect.w - 1));
    float clippedY = std::clamp(y, (float)mouseConfinementRect.y, (float)(mouseConfinementRect.y + mouseConfinementRect.h - 1));
    if (x != clippedX || y != clippedY) {
        // Also cover queued events from before a resize and SDL backends without
        // mouse rectangles. Clamp the physical pointer, not only guest coordinates,
        // so moving back from an edge has no accumulated travel through black bars.
        x = clippedX; y = clippedY;
        if (SDL_Window* window = SDL_GetWindowFromID(confinedWindowId)) warpSdlMouse(window, x, y);
    }
}

void KNativeInputSDL::setCursor(SDL_Cursor* cursor) {
    guestCursor = cursor;
    guestCursorVisible = cursor != nullptr;
    SDL_SetCursor(mouseCaptureReleased ? SDL_GetDefaultCursor() : cursor);
    if (mouseCaptureReleased || guestCursorVisible) SDL_ShowCursor(); else SDL_HideCursor();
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
        focusClickthroughBeforeRelease = SDL_GetHintBoolean(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, false);
        // Receive the click that focuses the window, so one click can recapture.
        SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");
        // Balance button presses already delivered to the guest, then swallow
        // their eventual physical releases as well as the recapture click.
        for (U32 button = 1; button <= SDL_BUTTON_X2; ++button) {
            if (pressedMouseButtons & SDL_BUTTON_MASK(button)) {
                SDL_Event event = {};
                event.type = SDL_EVENT_MOUSE_BUTTON_UP;
                event.button.button = button;
                U32 guestButton = getMouseButtonFromEvent(&event);
                BOXEDWINE_RECORDER_HANDLE_MOUSE_BUTTON_UP(guestButton, xToScreen(x), yToScreen(y));
                mouseButton(0, guestButton, xToScreen(x), yToScreen(y));
            }
        }
        swallowedMouseButtons.fetch_or(pressedMouseButtons);
        pressedMouseButtons = 0;
        mouseCaptureReleased = true;
        if (relativeMouseWindowId) {
            if (SDL_Window* previous = SDL_GetWindowFromID(relativeMouseWindowId)) SDL_SetWindowRelativeMouseMode(previous, false);
            relativeMouseWindowId = 0;
            if (XServer* server = XServer::getServer(true)) server->setRelativeMouseMode(false);
        }
        SDL_SetCursor(SDL_GetDefaultCursor());
        SDL_ShowCursor();
    } else {
        const bool restorePosition = !hostUiMouseReleased;
        hostUiMouseReleased = false;
        mouseCaptureReleased = false;
        SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, focusClickthroughBeforeRelease ? "1" : "0");
        SDL_SetCursor(guestCursor);
        if (guestCursorVisible) SDL_ShowCursor(); else SDL_HideCursor();
        // A released game returns to its virtual position. An ordinary desktop
        // app follows the pointer back from the host UI, without jumping it.
        if (restorePosition) {
            U64 position = releasedMousePosition;
            setMousePos((S32)(position >> 32), (S32)position);
            SDL_FlushEvent(SDL_EVENT_MOUSE_MOTION);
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
    bool guestPointerInput = event->type == SDL_EVENT_MOUSE_MOTION || event->type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
        event->type == SDL_EVENT_MOUSE_BUTTON_UP || event->type == SDL_EVENT_MOUSE_WHEEL;
    if (hostUiMouseReleased && guestPointerInput) {
        SDL_Window* window = SDL_GetWindowFromID(event->window.windowID);
        // Host UI events have already been consumed. A focused popup maps to
        // nullptr, so moving over the guest behind it must not resume input.
        if (window && window == sdlStatusBarInputWindow(SDL_GetKeyboardFocus())) setMouseCaptureReleased(false);
    }
    if (event->type == SDL_EVENT_KEY_DOWN && event->key.key == SDLK_G &&
            (captureShortcutDown || ((event->key.mod & SDL_KMOD_CTRL) &&
                (event->key.mod & SDL_KMOD_ALT) && !(event->key.mod & (SDL_KMOD_SHIFT | SDL_KMOD_GUI)))) &&
            (confinedWindowId || relativeMouseWindowId || (mouseCaptureReleased && !hostUiMouseReleased) || captureShortcutDown)) {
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
    if (event->type == SDL_EVENT_KEY_UP && event->key.key == SDLK_G && captureShortcutDown) {
        captureShortcutDown = false;
        return true;
    }
    if (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN || event->type == SDL_EVENT_MOUSE_BUTTON_UP) {
        U32 mask = SDL_BUTTON_MASK(event->button.button);
        if (mouseCaptureReleased) {
            if (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
                swallowedMouseButtons.fetch_or(mask);
                SDL_Window* window = SDL_GetWindowFromID(event->button.windowID);
                if (window && window == sdlStatusBarInputWindow(SDL_GetKeyboardFocus())) setMouseCaptureReleased(false);
            } else {
                swallowedMouseButtons.fetch_and(~mask);
            }
            return true;
        }
        if (swallowedMouseButtons & mask) {
            if (event->type == SDL_EVENT_MOUSE_BUTTON_UP) swallowedMouseButtons.fetch_and(~mask);
            return true;
        }
        if (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN) pressedMouseButtons |= mask;
        else pressedMouseButtons &= ~mask;
    }
    if (mouseCaptureReleased && (event->type == SDL_EVENT_MOUSE_MOTION || event->type == SDL_EVENT_MOUSE_WHEEL)) return true;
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
        event.type = mouseConfinementEvent();
        if (!SDL_PushEvent(&event)) {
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
        const U32 btn = amount > 0 ? 4 : 5;
        while (amount != 0) {
            server->mouseButton(btn, x, y, true, &host);
            server->mouseButton(btn, x, y, false, &host);
            amount += amount > 0 ? -1 : 1;
        }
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
        sdlMouseState(x, y);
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
    sdlMouseState(x, y);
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
        if (relativeMouseWindowId) return;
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
    unsigned int result = sdlMouseState(&x, &y);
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
    if (mods & SDL_KMOD_SHIFT) {
        modifiers |= NATIVE_SHIFT_MASK;
    }
    if (mods & SDL_KMOD_CAPS) {
        modifiers |= NATIVE_CAPS_MASK;
    }
    if (mods & SDL_KMOD_CTRL) {
        modifiers |= NATIVE_CONTROL_MASK;
    }
    if (mods & SDL_KMOD_ALT) {
        modifiers |= NATIVE_ALT_MASK;
    }
    if (mods & SDL_KMOD_NUM) {
        modifiers |= NATIVE_NUM_MASK;
    }
    if (mods & SDL_KMOD_SCROLL) {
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
        } else if (SDL_GetTicks() >= fullscreenCaptureAt) {
            updateMouseConfinement(window);
            setMouseCaptureReleased(false);
            return;
        }
    }
#endif
#ifndef __EMSCRIPTEN__
    // Browser pointer lock is controlled by a user gesture, not X11 grabs.
    XServer* server = XServer::getServer(true);
    // An embedded guest receives the events, but SDL activates relative mode
    // only on the window with keyboard focus (the outer host on Windows).
    SDL_Window* target = SDL_GetKeyboardFocus();
    bool wanted = !mouseCaptureReleased && server && server->wantsRelativeMouse() && sdlStatusBarInputWindow(target);
#ifdef BOXEDWINE_RECORDER
    if (Player::instance) wanted = false;
#endif
    if (wanted && relativeMouseWindowId && relativeMouseWindowId != SDL_GetWindowID(target)) {
        if (SDL_Window* previous = SDL_GetWindowFromID(relativeMouseWindowId)) SDL_SetWindowRelativeMouseMode(previous, false);
        relativeMouseWindowId = 0;
        server->setRelativeMouseMode(false);
    }
    if (wanted && !relativeMouseWindowId) {
        int x, y;
        getMousePos(&x, &y, false);
        if (SDL_SetWindowRelativeMouseMode(target, true)) {
            server->setRelativeMouseMode(true, x, y);
            relativeMouseWindowId = SDL_GetWindowID(target);
            relativeRemainder = {};
        }
    } else if (!wanted && relativeMouseWindowId) {
        int x = 0, y = 0;
        bool restorePosition = server && server->getRelativeMousePosition(x, y);
        if (SDL_Window* previous = SDL_GetWindowFromID(relativeMouseWindowId)) SDL_SetWindowRelativeMouseMode(previous, false);
        relativeMouseWindowId = 0;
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
        const Uint64 start = SDL_GetTicks();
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

#if defined(__EMSCRIPTEN__) && defined(BOXEDWINE_MULTI_THREADED)
bool sdlDispatchInputEvent(SDL_Event* event) {
    auto input = std::static_pointer_cast<KNativeInputSDL>(KNativeSystem::getCurrentInput());
    return input->handlSdlEvent(event);
}
#endif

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
    case SDLK_Q:
        return K_KEY_Q;
    case SDLK_W:
        return K_KEY_W;
    case SDLK_E:
        return K_KEY_E;
    case SDLK_R:
        return K_KEY_R;
    case SDLK_T:
        return K_KEY_T;
    case SDLK_Y:
        return K_KEY_Y;
    case SDLK_U:
        return K_KEY_U;
    case SDLK_I:
        return K_KEY_I;
    case SDLK_O:
        return K_KEY_O;
    case SDLK_P:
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
    case SDLK_A:
        return K_KEY_A;
    case SDLK_S:
        return K_KEY_S;
    case SDLK_D:
        return K_KEY_D;
    case SDLK_F:
        return K_KEY_F;
    case SDLK_G:
        return K_KEY_G;
    case SDLK_H:
        return K_KEY_H;
    case SDLK_J:
        return K_KEY_J;
    case SDLK_K:
        return K_KEY_K;
    case SDLK_L:
        return K_KEY_L;
    case SDLK_SEMICOLON:
        return K_KEY_SEMICOLON;
    case SDLK_APOSTROPHE:
        return K_KEY_APOSTROPHE;
    case SDLK_GRAVE:
        return K_KEY_GRAVE;
    case SDLK_LSHIFT:
        return K_KEY_LEFTSHIFT;
    case SDLK_RSHIFT:
        return K_KEY_RIGHTSHIFT;
    case SDLK_BACKSLASH:
        return K_KEY_BACKSLASH;
    case SDLK_Z:
        return K_KEY_Z;
    case SDLK_X:
        return K_KEY_X;
    case SDLK_C:
        return K_KEY_C;
    case SDLK_V:
        return K_KEY_V;
    case SDLK_B:
        return K_KEY_B;
    case SDLK_N:
        return K_KEY_N;
    case SDLK_M:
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
    case SDLK_NUMLOCKCLEAR:
        return K_KEY_NUMLOCK;
    case SDLK_SCROLLLOCK:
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
        if (e.type == SDL_EVENT_KEY_UP) {
            if (!onKey(false, e.key.key, e.key.key == SDLK_F11)) {
                return;
            }
        } else if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
            if (!onMouseButton(true, getMouseButtonFromEvent(&e), (int)e.button.x, (int)e.button.y)) {
                return;
            }
        } else if (e.type == SDL_EVENT_MOUSE_BUTTON_UP) {
            if (!onMouseButton(false, getMouseButtonFromEvent(&e), (int)e.button.x, (int)e.button.y)) {
                return;
            }
        } else if (e.type == SDL_EVENT_MOUSE_MOTION) {
            if (!onMouseMove((int)e.motion.x, (int)e.motion.y)) {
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
    return e->key.key == SDLK_F12 && (e->key.mod & SDL_KMOD_CTRL) && (e->key.mod & SDL_KMOD_SHIFT);
}

namespace SdlJoystick {
struct Controller {
    SDL_Joystick* joystick = nullptr;
    SDL_Gamepad* pad = nullptr;
    JoystickReport state = {};

    void button(int index, bool down) {
        if (pad) {
            // Wine HID gamepad order. D-pad has both button and POV usages.
            static constexpr U8 mapping[] = {0, 1, 2, 3, 6, 16, 7, 8, 9, 4, 5, 10, 12, 13, 11};
            if (index >= (int)SDL_arraysize(mapping)) return;
            index = mapping[index];
        }
        if (index >= state.buttonCount) return;
        if (down) state.buttons |= 1u << index;
        else state.buttons &= ~(1u << index);
        if (pad) state.hats[0] = (state.buttons >> 10) & 15;
    }

    void close() {
        if (!joystick) return;
        if (pad) SDL_CloseGamepad(pad);
        else SDL_CloseJoystick(joystick);
        state.instance = 0;
        publishJoystick(state);
        *this = {};
    }
};

static Controller controllers[joystickSlots];
static bool initialized;

static Controller* find(SDL_JoystickID id) {
    for (auto& c : controllers) {
        if (c.state.instance == id) return &c;
    }
    return nullptr;
}

#ifdef BOXEDWINE_RECORDER
// Exercise the normal SDL event path in a headless Wine probe.
static SDL_JoystickID testDevice;
static void SDLCALL updateTestDevice(void*) {
    SDL_Joystick* joy = SDL_GetJoystickFromID(testDevice);
    if (!joy) return;
    bool down = (SDL_GetTicks() / 500) % 2 != 0;
    SDL_SetJoystickVirtualAxis(joy, 0, down ? 24576 : -24576);
    SDL_SetJoystickVirtualButton(joy, 0, down);
    if (SDL_GetJoystickType(joy) == SDL_JOYSTICK_TYPE_GAMEPAD) {
        SDL_SetJoystickVirtualButton(joy, SDL_GAMEPAD_BUTTON_DPAD_RIGHT, down);
        SDL_SetJoystickVirtualAxis(joy, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, down ? 32767 : -32768);
    } else {
        SDL_SetJoystickVirtualHat(joy, 0, down ? SDL_HAT_RIGHT : SDL_HAT_CENTERED);
    }
}
#endif

static void add(SDL_JoystickID id) {
    if (!id || find(id)) return;
#ifdef BOXEDWINE_RECORDER
    if (testDevice && testDevice != id) return;
#endif
    Controller* c = find(0);
    if (!c) return;
#ifdef __EMSCRIPTEN__
    c->joystick = openBrowserJoystick(id, &c->pad);
#else
    SDL_JoystickType type = SDL_GetJoystickTypeForID(id);
    if (type != SDL_JOYSTICK_TYPE_WHEEL && type != SDL_JOYSTICK_TYPE_FLIGHT_STICK &&
        type != SDL_JOYSTICK_TYPE_THROTTLE && SDL_IsGamepad(id)) {
        c->pad = SDL_OpenGamepad(id);
    }
    c->joystick = c->pad ? SDL_GetGamepadJoystick(c->pad) : SDL_OpenJoystick(id);
#endif
    if (!c->joystick) return;
    auto& state = c->state;
    state.slot = (U8)(c - controllers);
    state.instance = id;
    state.gamepad = c->pad != nullptr;
    const char* name = SDL_GetJoystickName(c->joystick);
    SDL_utf8strlcpy(state.name, name ? name : "Boxedwine Joystick", sizeof(state.name));
    state.axisCount = c->pad ? 6 : (U8)SDL_clamp(SDL_GetNumJoystickAxes(c->joystick), 0, 8);
    state.buttonCount = c->pad ? 17 : (U8)SDL_clamp(SDL_GetNumJoystickButtons(c->joystick), 0, 32);
    state.hatCount = c->pad ? 1 : (U8)SDL_clamp(SDL_GetNumJoystickHats(c->joystick), 0, 4);
    for (int i = 0; i < state.axisCount; ++i) {
        state.axes[i] = c->pad ? SDL_GetGamepadAxis(c->pad, (SDL_GamepadAxis)i) : SDL_GetJoystickAxis(c->joystick, i);
    }
    if (c->pad) {
        for (int i = 0; i <= SDL_GAMEPAD_BUTTON_DPAD_RIGHT; ++i) c->button(i, SDL_GetGamepadButton(c->pad, (SDL_GamepadButton)i));
    } else {
        for (int i = 0; i < state.buttonCount; ++i) c->button(i, SDL_GetJoystickButton(c->joystick, i));
        for (int i = 0; i < state.hatCount; ++i) state.hats[i] = SDL_GetJoystickHat(c->joystick, i);
    }
    publishJoystick(state);
}

static void fillSlots() {
    SDL_JoystickID* ids = SDL_GetJoysticks(nullptr);
    if (!ids) return;
    for (int i = 0; ids[i] && find(0); ++i) add(ids[i]);
    SDL_free(ids);
}

void init() {
    if (initialized) return;
#ifdef BOXEDWINE_RECORDER
    if (Player::instance) return;
#endif
    if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) {
        klog_fmt("Joystick initialization failed: %s", SDL_GetError());
        return;
    }
    initialized = true;
#ifdef BOXEDWINE_RECORDER
    const char* test = SDL_getenv("BOXEDWINE_TEST_JOYSTICK");
    if (test && (!strcmp(test, "pad") || !strcmp(test, "stick"))) {
        bool pad = !strcmp(test, "pad");
        SDL_VirtualJoystickDesc desc;
        SDL_INIT_INTERFACE(&desc);
        desc.type = pad ? SDL_JOYSTICK_TYPE_GAMEPAD : SDL_JOYSTICK_TYPE_FLIGHT_STICK;
        desc.name = pad ? "Boxedwine Test Pad" : "Boxedwine Test Stick";
        desc.naxes = pad ? 6 : 4;
        desc.nbuttons = pad ? 15 : 8;
        desc.nhats = pad ? 0 : 1;
        desc.Update = updateTestDevice;
        testDevice = SDL_AttachVirtualJoystick(&desc);
    }
#endif
    fillSlots();
}

void shutdown() {
    if (!initialized) return;
    initialized = false;
    for (auto& c : controllers) c.close();
#ifdef BOXEDWINE_RECORDER
    if (testDevice) SDL_DetachVirtualJoystick(testDevice);
    testDevice = 0;
#endif
    SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
}

void handleEvent(const SDL_Event& e) {
    if (!initialized) return;
    Controller* c;
    switch (e.type) {
    case SDL_EVENT_JOYSTICK_ADDED:
        add(e.jdevice.which);
        return;
    case SDL_EVENT_JOYSTICK_REMOVED:
        if ((c = find(e.jdevice.which))) {
            c->close();
            // Devices added while all slots were full get no second add event.
            fillSlots();
        }
        return;
    case SDL_EVENT_JOYSTICK_AXIS_MOTION:
        c = find(e.jaxis.which);
        if (!c || c->pad || e.jaxis.axis >= c->state.axisCount) return;
        c->state.axes[e.jaxis.axis] = e.jaxis.value;
        break;
    case SDL_EVENT_JOYSTICK_HAT_MOTION:
        c = find(e.jhat.which);
        if (!c || c->pad || e.jhat.hat >= c->state.hatCount) return;
        c->state.hats[e.jhat.hat] = e.jhat.value;
        break;
    case SDL_EVENT_JOYSTICK_BUTTON_DOWN:
    case SDL_EVENT_JOYSTICK_BUTTON_UP:
        c = find(e.jbutton.which);
        if (!c || c->pad) return;
        c->button(e.jbutton.button, e.jbutton.down);
        break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        c = find(e.gaxis.which);
        if (!c || !c->pad || e.gaxis.axis >= c->state.axisCount) return;
        c->state.axes[e.gaxis.axis] = e.gaxis.value;
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
        c = find(e.gbutton.which);
        if (!c || !c->pad) return;
        c->button(e.gbutton.button, e.gbutton.down);
        break;
    default:
        return;
    }
    publishJoystick(c->state);
}
}

bool KNativeInputSDL::handlSdlEvent(SDL_Event* e) {
    SdlJoystick::handleEvent(*e);
#ifdef __EMSCRIPTEN__
    if (handledByBrowserMouse(*e)) return true;
#endif
    if (e->type == mouseConfinementEvent()) {
        updateMouseConfinement(sdlStatusBarInputWindow(SDL_GetKeyboardFocus()));
        return true;
    }
#ifdef BOXEDWINE_RECORDER
    if (Player::instance) {
#ifdef __EMSCRIPTEN__
        // The last guest thread posts QUIT before the next browser frame.
        // Let the player finish on that frame. SDL_Quit resets SDL3's clock
        // and makes the player's elapsed time wrap before it can report DONE.
        return true;
#else
        return e->type != SDL_EVENT_QUIT;
#endif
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
        if (e->type == SDL_EVENT_KEY_UP && (e->key.key == SDLK_LCTRL || e->key.key == SDLK_RCTRL ||
                e->key.key == SDLK_LSHIFT || e->key.key == SDLK_RSHIFT ||
                e->key.key == SDLK_LALT || e->key.key == SDLK_RALT ||
                e->key.key == SDLK_LGUI || e->key.key == SDLK_RGUI)) {
            key(e->key.scancode, e->key.key, 0);
        }
        if (e->type == SDL_EVENT_KEY_UP && e->key.key == SDLK_F11) cdromMenuHotkeyDown = false;
        return true;
    }
#ifndef __EMSCRIPTEN__
    if (e->type == SDL_EVENT_KEY_DOWN && e->key.key == SDLK_F11 &&
            (e->key.mod & SDL_KMOD_CTRL) && (e->key.mod & SDL_KMOD_SHIFT)) {
        if (!e->key.repeat) {
            cdromMenuHotkeyDown = true;
            releaseMouseForHostUi();
            sdlStatusBarOpen();
        }
        return true;
    }
    if (e->type == SDL_EVENT_KEY_UP && e->key.key == SDLK_F11 && cdromMenuHotkeyDown) {
        cdromMenuHotkeyDown = false;
        return true;
    }
#endif
    if (handleMouseCaptureEvent(e)) return true;
    if (e->type == SDL_EVENT_QUIT) {
        KThread::setCurrentThread(nullptr);
        KProcessPtr p = KSystem::getProcess(10);
        if (p && !KSystem::shutingDown) {
            p->killAllThreads();
            KSystem::eraseProcess(p->id);
            return true;
        }
        return false;
    } else if (e->type == SDL_EVENT_MOUSE_MOTION) {
        const int x = (int)e->motion.x, y = (int)e->motion.y;
        BOXEDWINE_RECORDER_HANDLE_MOUSE_MOVE(x, y);
        if (relativeMouseWindowId) {
            // SDL3 reports fractional movement. Carry subpixel deltas over
            // until the guest can consume a whole unit of raw motion.
            relativeRemainder.x += e->motion.xrel;
            relativeRemainder.y += e->motion.yrel;
            int dx = (int)relativeRemainder.x, dy = (int)relativeRemainder.y;
            relativeRemainder.x -= (float)dx;
            relativeRemainder.y -= (float)dy;
            if (dx || dy) mouseMove(dx, dy, true);
        } else if (!mouseMove(x, y, false)) {
            onMouseMove(x, y, false);
        }
    } else if (e->type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
        U32 button = getMouseButtonFromEvent(e);
        BOXEDWINE_RECORDER_HANDLE_MOUSE_BUTTON_DOWN(button, (int)e->button.x, (int)e->button.y);
        if (!mouseButton(1, button, (int)e->button.x, (int)e->button.y)) {
            onMouseButtonDown(button);
        }
    } else if (e->type == SDL_EVENT_MOUSE_BUTTON_UP) {
        U32 button = getMouseButtonFromEvent(e);
        BOXEDWINE_RECORDER_HANDLE_MOUSE_BUTTON_UP(button, (int)e->button.x, (int)e->button.y);
        if (!mouseButton(0, button, (int)e->button.x, (int)e->button.y)) {
            onMouseButtonUp(button);
        }
    } else if (e->type == SDL_EVENT_MOUSE_WHEEL) {
        const int ticks = sdlWheelTicks(e->wheel.y, wheelRemainder);
        if (ticks) {
            int x, y;
#ifdef __EMSCRIPTEN__
            getEmscriptenMousePosition(&x, &y);
#else
            sdlMouseState(&x, &y);
#endif
            if (!mouseWheel(ticks, x, y)) {
                onMouseWheel(ticks);
            }
        }
    } else if (e->type == SDL_EVENT_KEY_DOWN) {
        if (!BOXEDWINE_RECORDER_HANDLE_KEY_DOWN(e->key.scancode, e->key.key == SDLK_F11)) {
            if (e->key.key == SDLK_SCROLLLOCK) {
                KSystem::printStacks();
#ifndef __EMSCRIPTEN__
            } else if (isCDRomHotkey(e)) {
                cdromHotkeyDown = true;
                if (!e->key.repeat) cdromNextDisc();
#endif
            } else if (!key(e->key.scancode, e->key.key, 1)) {
                onKeyDown(translate(e->key.key));
            }
        }
    } else if (e->type == SDL_EVENT_KEY_UP) {
        if (!BOXEDWINE_RECORDER_HANDLE_KEY_UP(e->key.scancode, e->key.key == SDLK_F11)) {
            if (cdromHotkeyDown && e->key.key == SDLK_F12) {
                cdromHotkeyDown = false;
            } else if (!key(e->key.scancode, e->key.key, 0)) {
                onKeyUp(translate(e->key.key));
            }
        }
    } else if ((e->type >= SDL_EVENT_WINDOW_FIRST && e->type <= SDL_EVENT_WINDOW_LAST)) {
        if (e->type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
            KNativeSystem::closeVulkanWindow(e->window.windowID);
        } else if (e->type == SDL_EVENT_WINDOW_FOCUS_GAINED) {
            if (XServer* server = XServer::getServer(true)) server->setMouseFocused(true);
            KNativeSystem::focusVulkanWindow(e->window.windowID);
            SDL_Window* window = SDL_GetWindowFromID(e->window.windowID);
            if (window && window == sdlStatusBarInputWindow(SDL_GetKeyboardFocus())) {
                updateMouseConfinement(window);
            }
            for (auto& callback : onFocusGained) {
                callback();
            }
        } else if (e->type == SDL_EVENT_WINDOW_FOCUS_LOST) {
            captureShortcutDown = false; // Its key-up may go to another application.
            if (XServer* server = XServer::getServer(true)) server->setMouseFocused(false);
            if (e->window.windowID == confinedWindowId || e->window.windowID == captureGuestWindowId) {
                updateMouseConfinement(nullptr);
            }
            for (auto& callback : onFocusLost) {
                callback();
            }
        } else if (e->type == SDL_EVENT_WINDOW_RESIZED || e->type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) {
            if (XServer* server = XServer::getServer(true)) server->resetCapturedMouse();
            SDL_Window* window = SDL_GetWindowFromID(e->window.windowID);
            if (window && window == sdlStatusBarInputWindow(SDL_GetKeyboardFocus())) updateMouseConfinement(window);
        }
    }
    return true;
}
