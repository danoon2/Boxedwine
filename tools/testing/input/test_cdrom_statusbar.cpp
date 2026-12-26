/* Copyright (C) 2026 The BoxedWine Team. GPL-2.0-or-later.
 * Run under Wayland or X11: make -C project/linux test-cdrom-statusbar
 * Also works with xvfb-run -a for the display/GL lifecycle checks.
 * STATUSBAR_TEST_ARGS=--native-fullscreen checks real X11 clicks and keys.
 * STATUSBAR_TEST_ARGS=--window-position checks GDI/GL mode-change placement. */
#include "boxedwine.h"
#include "../../../platform/sdl/sdlWindow.h"
#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>
#include "../../../platform/sdl/sdlNativeWindow.h"
#include "sdlStatusBar.h"
#include "devcdrom.h"
#define private public
#include "knativeinputSDL.h"
#include "knativescreenSDL.h"
#undef private
#include "knativesystem.h"
#include "../../../source/sdl/startupArgs.h"
#include <cassert>
#include <cstdio>
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
int testWaylandStatusBar(bool nativePicker);
#endif
#ifdef __APPLE__
#include "../../../platform/mac/macOpenGL.h"
void testCocoaFullscreenButton(SDL_Window* guest, SDL_Window* host);
void testCocoaStatusBar(SDL_Window* guest, SDL_Window* host, SDL_Window* popup);
void testCocoaVulkanStatusBar();
#endif

#if defined(__linux__) && !defined(__EMSCRIPTEN__)
#include <X11/keysym.h>
static SDL_SharedObject* nativeXtest;
// Real X11 pointer events cover WM/input routing that the synthetic SDL tests
// below cannot exercise. Run with --native-pointer, preferably under xvfb-run.
static void testNativePopupInput(SDL_Window* guest, SDL_Window* host, SDL_Window* popup) {
    NativeWindow info = {}, parent = {};
    assert(nativeWindow(popup, &info));
    assert(nativeWindow(host, &parent));
    auto* xlib = SDL_LoadObject("libX11.so.6");
    if (!nativeXtest) nativeXtest = SDL_LoadObject("libXtst.so.6");
    auto attributes = (Status (*)(Display*, Window, XWindowAttributes*))SDL_LoadFunction(xlib, "XGetWindowAttributes");
    auto transient = (Status (*)(Display*, Window, Window*))SDL_LoadFunction(xlib, "XGetTransientForHint");
    auto translate = (Bool (*)(Display*, Window, Window, int, int, int*, int*, Window*))SDL_LoadFunction(xlib, "XTranslateCoordinates");
    auto sync = (int (*)(Display*, Bool))SDL_LoadFunction(xlib, "XSync");
    auto motion = (int (*)(Display*, int, int, int, unsigned long))SDL_LoadFunction(nativeXtest, "XTestFakeMotionEvent");
    auto button = (int (*)(Display*, unsigned int, Bool, unsigned long))SDL_LoadFunction(nativeXtest, "XTestFakeButtonEvent");
    assert(attributes && transient && translate && sync && motion && button);
    Display* display = info.display;
    bool sawPopupMotion = false;
    auto pump = [&]() {
        U32 until = SDL_GetTicks() + 100;
        do {
            SDL_Event event;
            while (SDL_PollEvent(&event)) {
                if (event.type == SDL_EVENT_MOUSE_MOTION && event.motion.windowID == SDL_GetWindowID(popup)) sawPopupMotion = true;
                sdlStatusBarEvent(event);
            }
            sdlStatusBarTick();
            SDL_Delay(5);
        } while ((S32)(SDL_GetTicks() - until) < 0);
    };
    auto visible = [&]() { return !(SDL_GetWindowFlags(popup) & SDL_WINDOW_HIDDEN) != 0; };
    auto click = [&](SDL_Window* target, int x, int y) {
        NativeWindow targetInfo = {};
        assert(nativeWindow(target, &targetInfo));
        int screenX, screenY; Window child;
        assert(translate(display, targetInfo.window, DefaultRootWindow(display), x, y, &screenX, &screenY, &child));
        motion(display, -1, screenX, screenY, 0); sync(display, False); pump();
        button(display, SDL_BUTTON_LEFT, True, 0); sync(display, False); pump();
        button(display, SDL_BUTTON_LEFT, False, 0); sync(display, False); pump();
    };
    pump();
    assert(visible());
    XWindowAttributes actual = {}; Window actualParent;
    assert(attributes(display, info.window, &actual) && actual.override_redirect);
    assert(transient(display, info.window, &actualParent) && actualParent == parent.window);
    int expectedX, expectedY, actualX, actualY; Window child;
    SDL_GetWindowPosition(popup, &expectedX, &expectedY);
    assert(translate(display, info.window, DefaultRootWindow(display), 0, 0, &actualX, &actualY, &child));
    assert(actualX == expectedX && actualY == expectedY);
    assert(SDL_GetKeyboardFocus() == popup);
    // Eject exercises a complete click in the actual menu without a picker.
    click(popup, 100, 52); assert(!visible() && sawPopupMotion);
    click(host, 100, 495); assert(visible());
    click(guest, 200, 150); assert(!visible());
    assert(SDL_GetKeyboardFocus() == guest);
    click(host, 100, 495); assert(visible());
    SDL_Event escape = {}; escape.type = SDL_EVENT_KEY_DOWN;
    escape.key.windowID = SDL_GetWindowID(popup); escape.key.key = SDLK_ESCAPE;
    assert(sdlStatusBarEvent(escape)); pump(); assert(!visible());
    click(host, 100, 495); assert(visible()); // Leave the original test's initial state.
    // XTest registers Xlib display-close hooks. Keep it loaded until SDL_Quit.
    SDL_UnloadObject(xlib);
    puts("Native X11 popup pointer, ownership, focus, and dismissal checks passed");
}

static void testNativeFullscreenShortcut(SDL_Window* guest, SDL_Window* host) {
    NativeWindow info = {};
    assert(nativeWindow(guest, &info));
    auto* xlib = SDL_LoadObject("libX11.so.6");
    if (!nativeXtest) nativeXtest = SDL_LoadObject("libXtst.so.6");
    auto keycode = (KeyCode (*)(Display*, KeySym))SDL_LoadFunction(xlib, "XKeysymToKeycode");
    auto key = (int (*)(Display*, unsigned int, Bool, unsigned long))SDL_LoadFunction(nativeXtest, "XTestFakeKeyEvent");
    auto sync = (int (*)(Display*, Bool))SDL_LoadFunction(xlib, "XSync");
    auto translate = (Bool (*)(Display*, Window, Window, int, int, int*, int*, Window*))SDL_LoadFunction(xlib, "XTranslateCoordinates");
    auto getFocus = (int (*)(Display*, Window*, int*))SDL_LoadFunction(xlib, "XGetInputFocus");
    auto motion = (int (*)(Display*, int, int, int, unsigned long))SDL_LoadFunction(nativeXtest, "XTestFakeMotionEvent");
    auto button = (int (*)(Display*, unsigned int, Bool, unsigned long))SDL_LoadFunction(nativeXtest, "XTestFakeButtonEvent");
    assert(keycode && key && sync && translate && motion && button && getFocus);
    Display* display = info.display;
    KeyCode alt = keycode(display, XK_Alt_L), enter = keycode(display, XK_Return);
    KNativeInputSDL input(640, 480, 100, 100);
    auto pump = [&]() {
        U32 until = SDL_GetTicks() + 350;
        do {
            SDL_Event event;
            while (SDL_PollEvent(&event)) {
                input.handlSdlEvent(&event);
            }
            sdlStatusBarTick();
            SDL_Delay(5);
        } while ((S32)(SDL_GetTicks() - until) < 0);
    };
    auto click = [&](SDL_Window* target, int x, int y) {
        NativeWindow targetInfo = {};
        assert(nativeWindow(target, &targetInfo));
        int screenX, screenY; Window child;
        assert(translate(display, targetInfo.window, DefaultRootWindow(display), x, y, &screenX, &screenY, &child));
        motion(display, -1, screenX, screenY, 0); sync(display, False); pump();
        button(display, SDL_BUTTON_LEFT, True, 0); sync(display, False); pump();
        button(display, SDL_BUTTON_LEFT, False, 0); sync(display, False); pump();
    };
    SDL_RaiseWindow(host);
    pump();
    click(host, 625, 495);
    assert(sdlStatusBarIsFullscreen());
    for (bool expected : {false, true, false, true, false}) {
        // Cinnamon focuses the host after a guest click, but SDL can lose its
        // cached focus and assign windowID 0 to the subsequent native keys.
        if (expected) click(guest, 200, 150);
        key(display, alt, True, 0); sync(display, False); pump();
        key(display, enter, True, 0); sync(display, False); pump();
        bool heldFullscreen = sdlStatusBarIsFullscreen();
        // Always release native keys before reporting a failed assertion.
        key(display, enter, False, 0); key(display, alt, False, 0); sync(display, False); pump();
        if (heldFullscreen != expected || sdlStatusBarIsFullscreen() != expected)
            fprintf(stderr, "Native Alt+Enter: expected=%d held=%d released=%d\n", expected, heldFullscreen, sdlStatusBarIsFullscreen());
        assert(heldFullscreen == expected && sdlStatusBarIsFullscreen() == expected);
    }

    // An unassigned key must not toggle the runtime when another window owns
    // native focus, even though the runtime's SDL window still exists.
    SDL_Window* other = createSdlWindow("Unrelated focus", 50, 50, 200, 100, 0);
    assert(other);
    pump();
    SDL_RaiseWindow(other);
    pump();
    NativeWindow otherInfo = {};
    assert(nativeWindow(other, &otherInfo));
    Window focus; int revert;
    getFocus(display, &focus, &revert);
    assert(focus == otherInfo.window);
    SDL_Event unassigned = {};
    unassigned.type = SDL_EVENT_KEY_DOWN;
    unassigned.key.key = SDLK_RETURN;
    unassigned.key.mod = SDL_KMOD_ALT;
    assert(!sdlStatusBarFullscreenShortcut(unassigned));
    assert(!sdlStatusBarIsFullscreen());
    SDL_DestroyWindow(other);
    SDL_UnloadObject(xlib);
    puts("Native X11 Alt+Enter survives guest clicks, toggles once per press, and respects unrelated focus");
}
#endif

static void testEmbeddedMouseCapture(SDL_Window* guest, SDL_Window* host) {
    // Exercise the real SDL focus/grab backend. A mocked SetWindowGrab cannot
    // catch the Windows child-view bug: SDL rejects grabs on unfocused windows.
    SDL_PumpEvents();
    SDL_Window* focused = SDL_GetKeyboardFocus();
    assert(focused && sdlStatusBarInputWindow(focused) == guest);
#ifdef BOXEDWINE_MSVC
    assert(focused == host);
#endif
    KNativeInputSDL input(640, 480, 100, 100);
    input.mouseConfinementRequested = true;
    auto focus = [&](bool gained) {
        SDL_Event event = {};

        event.window.windowID = SDL_GetWindowID(guest);
        event.type = gained ? SDL_EVENT_WINDOW_FOCUS_GAINED : SDL_EVENT_WINDOW_FOCUS_LOST;
        assert(input.handlSdlEvent(&event));
    };
    focus(true);
    assert(SDL_GetWindowMouseGrab(focused) == true);
    assert(input.confinedWindowId == SDL_GetWindowID(focused));
    assert(!strcmp(SDL_GetWindowTitle(guest), "Status bar harness"));
#ifdef BOXEDWINE_MSVC
    NativeWindow info = {};
    assert(nativeWindow(host, &info));
    RECT expected, actual;
    assert(GetClientRect(info.window, &expected));
    ClientToScreen(info.window, (POINT*)&expected.left);
    ClientToScreen(info.window, (POINT*)&expected.right);
#if SDL_VERSION_ATLEAST(2, 0, 18)
    expected.bottom = expected.top + 480; // Captured area excludes the status strip.
#endif
    assert(GetClipCursor(&actual) && EqualRect(&expected, &actual));
#endif
    // Reproduce leaving downward: motion in the outer window's status strip
    // used to call releaseMouseForHostUi(), allowing escape and pausing games.
    SDL_Event motion = {};
    motion.type = SDL_EVENT_MOUSE_MOTION;
    motion.motion.windowID = SDL_GetWindowID(host);
    motion.motion.x = 200;
    motion.motion.y = 510;
    assert(input.handlSdlEvent(&motion));
    assert(!input.isMouseCaptureReleased() && SDL_GetWindowMouseGrab(focused) == true);
    assert(motion.motion.windowID == SDL_GetWindowID(guest) && motion.motion.y == 479);
#ifdef BOXEDWINE_MSVC
    NativeWindow child = {};
    assert(nativeWindow(guest, &child));
    POINT cursor;
    assert(GetCursorPos(&cursor) && ScreenToClient(child.window, &cursor));
    assert(cursor.y >= 0 && cursor.y < 480);
#endif
    // Explicit release and focus loss must release the host without changing
    // the application's title or its guest input association.
    input.mouseCaptureReleased = true;
    focus(true);
    assert(SDL_GetWindowMouseGrab(focused) == false);
    assert(!strcmp(SDL_GetWindowTitle(guest), "Status bar harness"));
    input.mouseCaptureReleased = false;
    focus(true);
    assert(SDL_GetWindowMouseGrab(focused) == true);
    focus(false);
    assert(SDL_GetWindowMouseGrab(focused) == false);
    assert(!strcmp(SDL_GetWindowTitle(guest), "Status bar harness"));
    puts("Embedded mouse confinement, release, recapture, and caption checks passed");
}

static void settleStatusBar() {
    U32 until = SDL_GetTicks() + 250;
    do {
        SDL_Event event;
        while (SDL_PollEvent(&event)) sdlStatusBarEvent(event);
        sdlStatusBarTick();
        SDL_Delay(5);
    } while ((S32)(SDL_GetTicks() - until) < 0);
}

#if defined(__linux__) && !defined(__EMSCRIPTEN__)
static void testNativeEmbeddedResize(SDL_Window* guest, SDL_Window* host) {
    NativeWindow child = {}, parent = {};
    assert(nativeWindow(guest, &child));
    assert(nativeWindow(host, &parent));
    auto* xlib = SDL_LoadObject("libX11.so.6");
    auto translate = (Bool (*)(Display*, Window, Window, int, int, int*, int*, Window*))SDL_LoadFunction(xlib, "XTranslateCoordinates");
    assert(translate);
    // SDL caches desktop coordinates after mapping. A game changing its mode
    // must resize the native child without applying that position in the host.
    for (SDL_Point size : {SDL_Point{1024, 768}, SDL_Point{800, 600}, SDL_Point{640, 480}}) {
        sdlStatusBarSetWindowSize(guest, size.x, size.y);
        settleStatusBar();
        int x, y; Window ignored;
        assert(translate(child.display, child.window, parent.window,
            0, 0, &x, &y, &ignored));
        if (x || y) fprintf(stderr, "Embedded window offset after %dx%d resize: %d,%d\n", size.x, size.y, x, y);
        assert(x == 0 && y == 0);
        int w, h;
        SDL_GetWindowSize(guest, &w, &h);
        assert(w == size.x && h == size.y);
        SDL_GetWindowSize(host, &w, &h);
        assert(w == size.x && h == size.y + 32);
    }
    SDL_UnloadObject(xlib);
    puts("Native X11 guest mode changes preserve the embedded origin and status bar dimensions");
}
#endif

static void testViewportMouseCapture(KNativeInputSDL& input, SDL_Window* guest, SDL_Rect expected) {
    input.mouseConfinementRequested = true;
    input.updateMouseConfinement(guest);
    SDL_Window* focused = SDL_GetKeyboardFocus();
    assert(focused && SDL_GetWindowMouseGrab(focused));
#if SDL_VERSION_ATLEAST(2, 0, 18)
    const SDL_Rect* rect = SDL_GetWindowMouseRect(focused);
    assert(rect && SDL_RectsEqual(rect, &expected));
#endif
    const int left = expected.x, right = expected.x + expected.w - 1;
    const int top = expected.y, bottom = expected.y + expected.h - 1;
    for (auto point : {SDL_Point{left - 100, top - 100}, SDL_Point{right + 100, bottom + 100}}) {
        SDL_Event event = {};
        event.type = SDL_EVENT_MOUSE_MOTION;
        event.motion.windowID = SDL_GetWindowID(guest);
        event.motion.x = point.x; event.motion.y = point.y;
        event.motion.xrel = 7; event.motion.yrel = -9;
        assert(input.handlSdlEvent(&event));
        assert(event.motion.x == (point.x < left ? left : right));
        assert(event.motion.y == (point.y < top ? top : bottom));
        assert(event.motion.xrel == 7 && event.motion.yrel == -9); // Mouse-look deltas retain their scale.
        float globalX, globalY;
        int windowX, windowY;
        SDL_GetGlobalMouseState(&globalX, &globalY);
        SDL_GetWindowPosition(focused, &windowX, &windowY);
        if (std::abs(globalX - windowX - event.motion.x) > 1 || std::abs(globalY - windowY - event.motion.y) > 1)
            fprintf(stderr, "Pointer relative to window: %d,%d; expected %d,%d\n",
                (int)globalX - windowX, (int)globalY - windowY, (int)event.motion.x, (int)event.motion.y);
        assert(std::abs(globalX - windowX - event.motion.x) <= 1);
        assert(std::abs(globalY - windowY - event.motion.y) <= 1);
        // A small move back must immediately leave the edge, regardless of how
        // far the preceding event overshot into the black bars.
        event.motion.x += point.x < left ? 3 : -3;
        event.motion.y += point.y < top ? 3 : -3;
        int x = event.motion.x, y = event.motion.y;
        assert(input.handlSdlEvent(&event));
        assert(event.motion.x == x && event.motion.y == y);
        assert(x > left && x < right && y > top && y < bottom);
    }
    input.mouseCaptureReleased = true;
    input.updateMouseConfinement(guest);
    assert(!SDL_GetWindowMouseGrab(focused));
#if SDL_VERSION_ATLEAST(2, 0, 18)
    assert(!SDL_GetWindowMouseRect(focused));
#endif
    input.mouseCaptureReleased = false;
    input.updateMouseConfinement(guest);
    assert(SDL_GetWindowMouseGrab(focused));
    input.updateMouseConfinement(nullptr);
    assert(!SDL_GetWindowMouseGrab(focused));
#if SDL_VERSION_ATLEAST(2, 0, 18)
    assert(!SDL_GetWindowMouseRect(focused));
#endif
    input.mouseConfinementRequested = false;
}

void testSoftwareFullscreenScale() {
    sdlStatusBarConfigure(true);
    KNativeSystem::initWindow(640, 480, 32, 100, 100, B("0"), FULLSCREEN_NOTSET, VSYNC_DISABLED);
    auto screen = std::static_pointer_cast<KNativeScreenSDL>(KNativeSystem::getScreen());
    screen->showWindow(true); // Route engine pointer warps to this software window.
    settleStatusBar();
    auto& input = *screen->input;
    input.mouseConfinementRequested = true;
    input.updateMouseConfinement(screen->window);
    assert(SDL_GetWindowMouseGrab(SDL_GetKeyboardFocus()));
    // Alt+Enter must also refresh an already-captured pointer. A mouse-look
    // game repeatedly warps to its centre; an old native clip prevents that
    // warp and turns the resulting offset into continuous camera movement.
    SDL_Event key = {};
    key.key.windowID = SDL_GetWindowID(screen->window);
    key.key.key = SDLK_RETURN;
    key.key.mod = SDL_KMOD_ALT;
    auto toggleFullscreen = [&]() {
        key.type = SDL_EVENT_KEY_DOWN; assert(input.handlSdlEvent(&key));
        key.type = SDL_EVENT_KEY_UP; assert(input.handlSdlEvent(&key));
        U32 until = SDL_GetTicks() + 250;
        do {
            input.processEvents();
            SDL_Delay(5);
        } while ((S32)(SDL_GetTicks() - until) < 0);
    };
    input.setMousePos(320, 240);
    input.processEvents();
    toggleFullscreen();
    assert(sdlStatusBarIsFullscreen() && !input.isMouseCaptureReleased());
    auto assertCentered = [&]() {
        float globalX, globalY;
        int windowX, windowY;
        SDL_GetGlobalMouseState(&globalX, &globalY);
        SDL_GetWindowPosition(screen->window, &windowX, &windowY);
        if (std::abs(globalX - windowX - input.xToScreen(320)) > 1 ||
                std::abs(globalY - windowY - input.yToScreen(240)) > 1)
            fprintf(stderr, "Fullscreen mouse-look recenter: %d,%d; expected %d,%d\n",
                (int)globalX - windowX, (int)globalY - windowY, input.xToScreen(320), input.yToScreen(240));
        assert(std::abs(globalX - windowX - input.xToScreen(320)) <= 1);
        assert(std::abs(globalY - windowY - input.yToScreen(240)) <= 1);
    };
#ifdef __APPLE__
    assertCentered(); // Automatic recapture restores the saved virtual position.
#endif
    for (int warp = 0; warp < 3; ++warp) {
        input.setMousePos(320, 240);
        assertCentered();
    }
    toggleFullscreen();
    assert(!sdlStatusBarIsFullscreen() && !input.isMouseCaptureReleased());
    puts("Captured fullscreen shortcut preserves mouse-look recentering");
    // Capture in a window, release, then enter fullscreen from the status bar.
    // Cocoa used to retain the 640x480 physical limit after automatic recapture,
    // even though SDL reported the correct fullscreen confinement rectangle.
    // Restoring this position after scaling also exceeds the old window bounds.
    input.setMousePos(500, 400);
    input.processEvents();
    input.setMouseCaptureReleased(true);
    input.processEvents();
    SDL_Delay(100);
    input.processEvents();
    SDL_Window* host = nullptr;
    for (U32 id = 1; id < SDL_GetWindowID(screen->window) + 20; ++id) {
        SDL_Window* candidate = SDL_GetWindowFromID(id);
        if (candidate && sdlStatusBarOwns(candidate) && !(SDL_GetWindowFlags(candidate) & SDL_WINDOW_HIDDEN)) host = candidate;
    }
    assert(host);
    SDL_WarpMouseInWindow(host, 580, 495);
    input.processEvents();
    SDL_Event click = {};
    click.button.windowID = SDL_GetWindowID(host);
    click.button.button = SDL_BUTTON_LEFT;
    click.button.x = 580; click.button.y = 495;
    click.type = SDL_EVENT_MOUSE_BUTTON_DOWN; assert(input.handlSdlEvent(&click));
    click.type = SDL_EVENT_MOUSE_BUTTON_UP; assert(input.handlSdlEvent(&click));
    // Exercise normal event processing, without manually refreshing capture.
    U32 until = SDL_GetTicks() + 250;
    do {
        input.processEvents();
        SDL_Delay(5);
    } while ((S32)(SDL_GetTicks() - until) < 0);
    assert(!input.isMouseCaptureReleased());
    assert(SDL_GetWindowMouseGrab(screen->window));
    int width, height;
    SDL_GetWindowSize(screen->window, &width, &height);
    U32 expected = std::min(width * 100 / 640, height * 100 / 480);
    assert(screen->input->scaleX == expected && screen->input->scaleY == expected);
    assert(screen->screenWidth() == 640 && screen->screenHeight() == 480);
    assert(screen->input->scaleXOffset == (width - 640 * expected / 100) / 2);
    assert(screen->input->scaleYOffset == (height - 480 * expected / 100) / 2);
    SDL_Rect expectedRect = {(int)input.scaleXOffset, (int)input.scaleYOffset,
        (int)(640 * expected / 100), (int)(480 * expected / 100)};
#if SDL_VERSION_ATLEAST(2, 0, 18)
    const SDL_Rect* captured = SDL_GetWindowMouseRect(screen->window);
    assert(captured && SDL_RectsEqual(captured, &expectedRect));
#endif
    testViewportMouseCapture(input, screen->window, expectedRect);
    // A game can change its own mode while fullscreen. Return to a window
    // sized for that mode, retaining the original windowed scale.
    screen->setScreenSize(800, 600);
    assert(sdlStatusBarToggleFullscreen());
    settleStatusBar();
    SDL_GetWindowSize(screen->window, &width, &height);
    assert(width == 800 && height == 600);
    assert(screen->input->scaleX == 100 && screen->input->scaleY == 100);
    assert(screen->input->scaleXOffset == 0 && screen->input->scaleYOffset == 0);
    testViewportMouseCapture(*screen->input, screen->window, {0, 0, 800, 600});
    screen.reset();
    KNativeSystem::shutdown();
    puts("Software fullscreen scaling, guest mode preservation and mode-change restoration checks passed");
}

static void testRuntimeFullscreen(SDL_Window* guest, SDL_Window* host) {
    int x, y;
    SDL_GetWindowPosition(host, &x, &y);
    KNativeInputSDL input(640, 480, 100, 100);
    input.mouseConfinementRequested = true;
    auto refreshInput = [&]() {
        input.processEvents();
        SDL_PumpEvents();
        SDL_Event event = {};
        event.window.windowID = SDL_GetWindowID(guest);
        event.type = SDL_EVENT_WINDOW_FOCUS_GAINED;
        assert(input.handlSdlEvent(&event));
    };
    refreshInput();
    // Entering fullscreen by shortcut recaptures a waiting game without a click.
    input.setMouseCaptureReleased(true);
    assert(input.isMouseCaptureReleased());
    SDL_Event key = {};
    key.type = SDL_EVENT_KEY_DOWN;
    key.key.windowID = SDL_GetWindowID(host);
    key.key.key = SDLK_RETURN;
    key.key.mod = SDL_KMOD_ALT;
    assert(input.handlSdlEvent(&key));
    settleStatusBar();
    refreshInput();
    assert(SDL_GetWindowFlags(guest) & SDL_WINDOW_FULLSCREEN);
    assert((SDL_GetWindowFlags(host) & SDL_WINDOW_HIDDEN));
    assert(!input.isMouseCaptureReleased());
    SDL_PumpEvents();
    refreshInput();
    assert(SDL_GetKeyboardFocus() == guest);
    assert(SDL_GetWindowMouseGrab(guest));
    // Fullscreen hides the outer host, but motion queued for it may arrive
    // after the guest has capture. These are not user requests to release it.
    for (U32 type : {SDL_EVENT_MOUSE_MOTION, SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_BUTTON_UP, SDL_EVENT_KEY_DOWN}) {
        SDL_Event stale = {};
        stale.type = type;
        stale.window.windowID = SDL_GetWindowID(host);
        if (type == SDL_EVENT_MOUSE_MOTION) { stale.motion.x = 200; stale.motion.y = 495; }
        if (type == SDL_EVENT_MOUSE_BUTTON_DOWN || type == SDL_EVENT_MOUSE_BUTTON_UP) {
            stale.button.button = SDL_BUTTON_LEFT; stale.button.x = 580; stale.button.y = 495;
        }
        if (type == SDL_EVENT_KEY_DOWN) stale.key.key = SDLK_SPACE;
        assert(input.handlSdlEvent(&stale));
        assert(!input.isMouseCaptureReleased() && SDL_GetWindowMouseGrab(guest));
        assert(SDL_GetWindowFlags(guest) & SDL_WINDOW_FULLSCREEN);
    }
    key.key.repeat = 1;
    assert(input.handlSdlEvent(&key));
    assert(SDL_GetWindowFlags(guest) & SDL_WINDOW_FULLSCREEN);
    key.type = SDL_EVENT_KEY_UP;
    key.key.mod = 0; // Alt may be released before Enter.
    assert(input.handlSdlEvent(&key));
    sdlStatusBarTick();
    SDL_Window* hint = nullptr;
    for (U32 id = 1; id < 64; ++id) {
        auto candidate = SDL_GetWindowFromID(id);
        if (candidate && !strcmp(SDL_GetWindowTitle(candidate), "Boxedwine fullscreen hint")) hint = candidate;
    }
    if (!hint) fprintf(stderr, "Missing fullscreen hint: guest flags=%llx, SDL: %s\n", (unsigned long long)SDL_GetWindowFlags(guest), SDL_GetError());
    assert(hint);
    // Simulate a window-system repaint losing the hint's original contents.
    // Exposure must restore the pixels even when the owner size is unchanged.
    SDL_Renderer* hintRenderer = SDL_GetRenderer(hint);
    assert(hintRenderer);
    SDL_SetRenderDrawColor(hintRenderer, 255, 0, 255, 255);
    SDL_RenderClear(hintRenderer);
    SDL_RenderPresent(hintRenderer);
    SDL_Event exposed = {};

    exposed.window.windowID = SDL_GetWindowID(hint);
    exposed.type = SDL_EVENT_WINDOW_EXPOSED;
    assert(input.handlSdlEvent(&exposed));
    sdlStatusBarTick();
    SDL_Rect corner = {0, 0, 1, 1};
    U8 hintPixel[4] = {};
    SDL_Surface* readback = SDL_RenderReadPixels(hintRenderer, &corner);
    assert(readback && SDL_ReadSurfacePixel(readback, 0, 0, &hintPixel[0], &hintPixel[1], &hintPixel[2], &hintPixel[3]));
    SDL_DestroySurface(readback);
    assert(hintPixel[0] == 34 && hintPixel[1] == 39 && hintPixel[2] == 48);
    SDL_Event passive = {}; passive.type = SDL_EVENT_MOUSE_MOTION;
    passive.motion.windowID = SDL_GetWindowID(hint);
    assert(input.handlSdlEvent(&passive));
    assert(!input.isMouseCaptureReleased() && SDL_GetWindowMouseGrab(guest));
#ifdef BOXEDWINE_MSVC
    assert!(SDL_GetWindowFlags(hint) & SDL_WINDOW_HIDDEN);
    NativeWindow info = {};
    assert(nativeWindow(hint, &info));
    LONG_PTR style = GetWindowLongPtr(info.window, GWL_EXSTYLE);
    assert((style & (WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_LAYERED)) ==
        (WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_LAYERED));
#endif
    SDL_Delay(4050);
    sdlStatusBarTick();
    assert((SDL_GetWindowFlags(hint) & SDL_WINDOW_HIDDEN));
    key.type = SDL_EVENT_KEY_DOWN;
    key.key.windowID = SDL_GetWindowID(guest);
    key.key.mod = SDL_KMOD_ALT;
    key.key.repeat = 0;
    assert(input.handlSdlEvent(&key));
    settleStatusBar();
    assert(!(SDL_GetWindowFlags(guest) & SDL_WINDOW_FULLSCREEN));
    key.type = SDL_EVENT_KEY_UP;
    assert(input.handlSdlEvent(&key));
    SDL_PumpEvents();
    refreshInput();
    SDL_Window* focused = SDL_GetKeyboardFocus();
    assert(focused && sdlStatusBarInputWindow(focused) == guest && SDL_GetWindowMouseGrab(focused));
    assert(!input.isMouseCaptureReleased());
    int w, h, restoredX, restoredY;
    SDL_GetWindowSize(guest, &w, &h);
    SDL_GetWindowPosition(host, &restoredX, &restoredY);
    printf("Restored %dx%d at %d,%d (expected 640x480 at %d,%d)\n", w, h, restoredX, restoredY, x, y);
    assert(w == 640 && h == 480 && restoredX == x && restoredY == y);
    assert(input.width == 640 && input.height == 480);
    input.mouseConfinementRequested = false;
    refreshInput();
    // Both halves of a button click are required. Neither may reach Wine.
    SDL_Event click = {}; click.type = SDL_EVENT_MOUSE_BUTTON_UP;
    click.button.windowID = SDL_GetWindowID(host);
    click.button.button = SDL_BUTTON_LEFT;
    click.button.x = 580; click.button.y = 495;
    assert(sdlStatusBarEvent(click));
    assert(!(SDL_GetWindowFlags(guest) & SDL_WINDOW_FULLSCREEN));
    click.type = SDL_EVENT_MOUSE_BUTTON_DOWN; assert(sdlStatusBarEvent(click));
    click.type = SDL_EVENT_MOUSE_BUTTON_UP; assert(sdlStatusBarEvent(click));
    settleStatusBar();
    assert(SDL_GetWindowFlags(guest) & SDL_WINDOW_FULLSCREEN);
    assert(sdlStatusBarToggleFullscreen());
    settleStatusBar();
    assert(!(SDL_GetWindowFlags(guest) & SDL_WINDOW_FULLSCREEN));
    // Exercise the status-bar button through the real input routing too. The
    // mouse-up that enters fullscreen must recapture a game, but not a desktop
    // app whose cursor was temporarily released over the host controls.
    for (bool game : {true, false}) {
        input.mouseConfinementRequested = game;
        refreshInput();
        input.releaseMouseForHostUi();
        assert(input.isMouseCaptureReleased());
        click.type = SDL_EVENT_MOUSE_BUTTON_DOWN; assert(input.handlSdlEvent(&click));
        click.type = SDL_EVENT_MOUSE_BUTTON_UP; assert(input.handlSdlEvent(&click));
        settleStatusBar();
        refreshInput();
        assert(SDL_GetWindowFlags(guest) & SDL_WINDOW_FULLSCREEN);
        assert(input.isMouseCaptureReleased() == !game);
        assert((SDL_GetWindowMouseGrab(guest) == true) == game);
        assert(input.pressedMouseButtons == 0); // Host clicks never reach Wine.
        if (game) {
            // The release shortcut remains effective while fullscreen.
            SDL_Event release = {}; release.type = SDL_EVENT_KEY_DOWN;
            release.key.windowID = SDL_GetWindowID(guest);
            release.key.key = SDLK_G;
            release.key.mod = SDL_KMOD_CTRL | SDL_KMOD_ALT;
            assert(input.handlSdlEvent(&release));
            release.type = SDL_EVENT_KEY_UP; assert(input.handlSdlEvent(&release));
            assert(input.isMouseCaptureReleased() && !SDL_GetWindowMouseGrab(guest));
        }
        key.type = SDL_EVENT_KEY_DOWN; assert(input.handlSdlEvent(&key));
        key.type = SDL_EVENT_KEY_UP; assert(input.handlSdlEvent(&key));
        settleStatusBar();
        refreshInput();
        assert(!(SDL_GetWindowFlags(guest) & SDL_WINDOW_FULLSCREEN));
        assert(input.isMouseCaptureReleased()); // Exiting never recaptures.
        input.setMouseCaptureReleased(false);
        input.mouseConfinementRequested = false;
        refreshInput();
    }
    puts("Fullscreen button and shortcut recapture waiting games; desktop input and explicit release are preserved");
#ifdef __APPLE__
    // A release during Cocoa's settling period must cancel automatic capture.
    input.mouseConfinementRequested = true;
    refreshInput();
    input.setMouseCaptureReleased(true);
    key.type = SDL_EVENT_KEY_DOWN; assert(input.handlSdlEvent(&key));
    key.type = SDL_EVENT_KEY_UP; assert(input.handlSdlEvent(&key));
    assert(input.fullscreenCaptureWindowId);
    SDL_Event release = {}; release.type = SDL_EVENT_KEY_DOWN;
    release.key.windowID = SDL_GetWindowID(guest);
    release.key.key = SDLK_G;
    release.key.mod = SDL_KMOD_CTRL | SDL_KMOD_ALT;
    assert(input.handlSdlEvent(&release));
    release.type = SDL_EVENT_KEY_UP; assert(input.handlSdlEvent(&release));
    settleStatusBar();
    refreshInput();
    assert(input.isMouseCaptureReleased() && !SDL_GetWindowMouseGrab(guest));
    assert(!input.fullscreenCaptureWindowId);
    key.type = SDL_EVENT_KEY_DOWN; assert(input.handlSdlEvent(&key));
    key.type = SDL_EVENT_KEY_UP; assert(input.handlSdlEvent(&key));
    settleStatusBar();
    input.mouseConfinementRequested = false;
    input.setMouseCaptureReleased(false);
    puts("Release cancels pending macOS fullscreen capture");
#endif
    puts("Runtime fullscreen, capture, hint timeout, button and window restoration checks passed");
}

static void testCaptureWindowReplacement() {
    sdlStatusBarConfigure(true);
    auto create = [] {
        SDL_Window* window = createSdlWindow("Capture handoff", 20, 20, 640, 480, SDL_WINDOW_HIDDEN);
        assert(window);
        sdlStatusBarShowWindow(window, true);
        return window;
    };
    SDL_Window* guest = create();
    assert(sdlStatusBarToggleFullscreen());
    settleStatusBar();
    KNativeInputSDL input(640, 480, 100, 100);
    input.mouseConfinementRequested = true;
    input.updateMouseConfinement(guest);
    assert(SDL_GetWindowMouseGrab(guest) && !input.isMouseCaptureReleased());
    for (bool explicitlyReleased : {false, true}) {
        if (explicitlyReleased) input.setMouseCaptureReleased(true);
        sdlStatusBarWindowDestroyed(guest);
        SDL_DestroyWindow(guest);
        guest = create();
        settleStatusBar();
        assert(SDL_GetWindowFlags(guest) & SDL_WINDOW_FULLSCREEN);
        input.updateMouseConfinement(guest);
        assert(input.isMouseCaptureReleased() == explicitlyReleased);
        assert((SDL_GetWindowMouseGrab(guest) == true) == !explicitlyReleased);
        SDL_Window* host = nullptr;
        for (U32 id = 1; id < 128; ++id) {
            SDL_Window* candidate = SDL_GetWindowFromID(id);
            if (candidate && sdlStatusBarOwns(candidate) && !strcmp(SDL_GetWindowTitle(candidate), "Capture handoff")) host = candidate;
        }
        assert(host && (SDL_GetWindowFlags(host) & SDL_WINDOW_HIDDEN));
        SDL_Event stale = {}; stale.type = SDL_EVENT_MOUSE_MOTION;
        stale.motion.windowID = SDL_GetWindowID(host);
        stale.motion.x = 100; stale.motion.y = 495;
        assert(input.handlSdlEvent(&stale));
        assert(input.isMouseCaptureReleased() == explicitlyReleased);
        assert((SDL_GetWindowMouseGrab(guest) == true) == !explicitlyReleased);
    }
    input.mouseConfinementRequested = false;
    input.updateMouseConfinement(nullptr);
    sdlStatusBarWindowDestroyed(guest);
    SDL_DestroyWindow(guest);
    sdlStatusBarConfigure(true);
    puts("Fullscreen window replacement preserves capture and explicit release; hidden host input is ignored");
}

#ifdef __APPLE__
static void testDesktopSwitchAfterStall() {
    auto screen = std::static_pointer_cast<KNativeScreenSDL>(KNativeSystem::getScreen());
    // Cinebench repaints GDI after AppKit stalls for several hundred ms.
    // The next swap arrives before the switch can be confirmed.
    assert(!screen->confirmDesktopSwitch(1000, 1350));
    assert(!screen->confirmDesktopSwitch(1000, 1400));
    // Another stall follows a new GL frame. Even if no tick ran between
    // stalls, the old deadline must not hide the new frame.
    assert(!screen->confirmDesktopSwitch(1420, 1800));
    assert(!screen->confirmDesktopSwitch(1420, 1899));
    assert(screen->confirmDesktopSwitch(1420, 1900));

    // A single desktop repaint is enough once GL stops, even across wrap.
    assert(!screen->confirmDesktopSwitch(2000, 0xffffffce));
    assert(!screen->confirmDesktopSwitch(2000, 49));
    assert(screen->confirmDesktopSwitch(2000, 50));
}
#endif

static void testWindowPositionHandoff() {
    sdlStatusBarConfigure(true);
    SDL_Window* desktop = createSdlWindow("Position handoff", 180, 140, 640, 480, SDL_WINDOW_HIDDEN);
    SDL_Window* game = createSdlWindow("Position handoff game", 0, 0, 800, 600, SDL_WINDOW_HIDDEN | SDL_WINDOW_OPENGL);
    assert(desktop && game);
    sdlStatusBarShowWindow(desktop, true);
    settleStatusBar();
    SDL_Window* host = nullptr;
    for (U32 id = 1; id < 256; ++id) {
        SDL_Window* candidate = SDL_GetWindowFromID(id);
        if (candidate && sdlStatusBarOwns(candidate) && !strcmp(SDL_GetWindowTitle(candidate), "Position handoff")) host = candidate;
    }
    assert(host && host != desktop);
    SDL_SetWindowPosition(host, 180, 140);
    settleStatusBar();
    int expectedX, expectedY;
    SDL_GetWindowPosition(host, &expectedX, &expectedY);
    auto assertPosition = [&]() {
        settleStatusBar();
        int x, y;
        SDL_GetWindowPosition(host, &x, &y);
        if (x != expectedX || y != expectedY)
            fprintf(stderr, "Window handoff moved host: expected %d,%d; got %d,%d\n", expectedX, expectedY, x, y);
        assert(x == expectedX && y == expectedY);
    };
    for (int pass = 0; pass < 2; ++pass) {
        sdlStatusBarShowWindow(desktop, false);
        sdlStatusBarShowWindow(game, true);
        assertPosition();
        sdlStatusBarSetWindowSize(game, 1024, 768);
        assertPosition();
        // A user move while playing must also survive the return to GDI.
        SDL_SetWindowPosition(host, 240, 160);
        settleStatusBar();
        SDL_GetWindowPosition(host, &expectedX, &expectedY);
        sdlStatusBarShowWindow(game, false);
        sdlStatusBarShowWindow(desktop, true);
        assertPosition();
    }
    // Destroying the displayed drawable before creating its replacement is
    // another common mode-change path. It must retain the same host position.
    sdlStatusBarWindowDestroyed(desktop);
    SDL_DestroyWindow(desktop);
    desktop = createSdlWindow("Position replacement", 0, 0, 640, 480, SDL_WINDOW_HIDDEN);
    assert(desktop);
    sdlStatusBarShowWindow(desktop, true);
    assertPosition();
    assert(sdlStatusBarToggleFullscreen());
    settleStatusBar();
    sdlStatusBarWindowDestroyed(desktop);
    SDL_DestroyWindow(desktop);
    desktop = createSdlWindow("Fullscreen position replacement", 0, 0, 640, 480, SDL_WINDOW_HIDDEN);
    assert(desktop);
    sdlStatusBarShowWindow(desktop, true);
    settleStatusBar();
    assert(SDL_GetWindowFlags(desktop) & SDL_WINDOW_FULLSCREEN);
    assert(sdlStatusBarToggleFullscreen());
    assertPosition();
    sdlStatusBarWindowDestroyed(desktop);
    SDL_DestroyWindow(desktop);
    sdlStatusBarWindowDestroyed(game);
    SDL_DestroyWindow(game);
    sdlStatusBarConfigure(true);
    puts("GDI/GL handoff, resizing, user moves and fullscreen replacement preserve host position");
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    extern bool doMainLoop();
    doMainLoop(); // Register this thread as SDL's owner; there are no guest threads.
    assert(KNativeSystem::init(VIDEO_NORMAL, false));
    // Recapture restores the virtual pointer through the native screen. Keep
    // an offscreen runtime screen while the harness owns its test windows.
    auto videoOption = KSystem::videoOption;
    KSystem::videoOption = VIDEO_NO_WINDOW;
    KNativeSystem::initWindow(640, 480, 32, 100, 100, B("0"), FULLSCREEN_NOTSET, VSYNC_DISABLED);
    KSystem::videoOption = videoOption;
#ifdef __APPLE__
    testDesktopSwitchAfterStall();
#endif
    const BString root = B("../../tmp/statusbar-native-test-root");
    std::filesystem::create_directories(root.c_str());
    assert(Fs::initFileSystem(root));
    Fs::makeLocalDirs(B("/mnt"));
    cdromInit({}, B("/mnt/cdrom"), B(""));
    sdlStatusBarConfigure(true);
    if (argc > 1 && !strcmp(argv[1], "--window-position")) {
        testWindowPositionHandoff();
        sdlStatusBarConfigure(false);
        Fs::shutDown();
        SDL_Quit();
        return 0;
    }
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
    if (!strcmp(SDL_GetCurrentVideoDriver(), "wayland")) return testWaylandStatusBar(argc > 1 && !strcmp(argv[1], "--native-picker"));
#endif
    for (bool useGl : {false, true}) {
        U32 flags = SDL_WINDOW_HIDDEN | (useGl ? SDL_WINDOW_OPENGL : 0);
#ifdef __APPLE__
        flags |= SDL_WINDOW_HIGH_PIXEL_DENSITY;
#endif
        SDL_Window* guest = createSdlWindow("Status bar harness", 20, 20, 640, 480, flags);
        assert(guest && !SDL_TextInputActive(guest));
        SDL_GLContext context = useGl ? SDL_GL_CreateContext(guest) : nullptr;
        if (useGl) assert(context);
        int drawableWidth = 0, drawableHeight = 0;
        if (useGl) SDL_GetWindowSizeInPixels(guest, &drawableWidth, &drawableHeight);
        sdlStatusBarShowWindow(guest, true);
        sdlStatusBarTick();
        SDL_Window* host = nullptr;
        for (U32 id = 1; id < 32; ++id) {
            SDL_Window* candidate = SDL_GetWindowFromID(id);
            if (candidate && sdlStatusBarOwns(candidate) &&
                    !strcmp(SDL_GetWindowTitle(candidate), "Status bar harness")) host = candidate;
        }
        assert(host && host != guest);
        int w, h;
        SDL_GetWindowSize(host, &w, &h);
        assert(w == 640 && h == 512);
        SDL_SetWindowPosition(host, 80, 90);
        sdlStatusBarTick();
        SDL_GetWindowSize(guest, &w, &h);
        assert(w == 640 && h == 480);
        assert(sdlStatusBarInputWindow(host) == guest);
        settleStatusBar();
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
        // Wait for the WM's initial map/activation before requesting guest
        // focus, as a user click would before starting a capture gesture.
        SDL_RaiseWindow(guest);
        settleStatusBar();
        if (argc > 1 && (!strcmp(argv[1], "--native-fullscreen") || !strcmp(argv[1], "--native-resize"))) {
            if (!strcmp(argv[1], "--native-resize")) testNativeEmbeddedResize(guest, host);
            else testNativeFullscreenShortcut(guest, host);
            sdlStatusBarConfigure(false);
            SDL_DestroyWindow(guest);
            Fs::shutDown();
            SDL_Quit();
            if (nativeXtest) SDL_UnloadObject(nativeXtest);
            return 0;
        }
#endif
#ifdef __APPLE__
        testCocoaFullscreenButton(guest, host);
#endif
        testEmbeddedMouseCapture(guest, host);
        testRuntimeFullscreen(guest, host);
        SDL_Event key = {};
        key.type = SDL_EVENT_KEY_DOWN;
        key.key.windowID = SDL_GetWindowID(host);
        key.key.key = SDLK_F1;
        assert(!sdlStatusBarEvent(key) && key.key.windowID == SDL_GetWindowID(guest));
        SDL_Event motion = {};
        motion.type = SDL_EVENT_MOUSE_MOTION;
        motion.motion.windowID = SDL_GetWindowID(host);
        motion.motion.y = 200;
        assert(!sdlStatusBarEvent(motion) && motion.motion.windowID == SDL_GetWindowID(guest));
        motion.motion.windowID = SDL_GetWindowID(host);
        motion.motion.y = 490;
        assert(sdlStatusBarEvent(motion));
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
        NativeWindow child = {}, parent = {};
        assert(nativeWindow(guest, &child) && nativeWindow(host, &parent));
        auto* library = SDL_LoadObject("libX11.so.6");
        auto query = (Status (*)(Display*, Window, Window*, Window*, Window**, unsigned int*))SDL_LoadFunction(library, "XQueryTree");
        auto freeData = (int (*)(void*))SDL_LoadFunction(library, "XFree");
        Window rootWindow, actualParent, *children;
        unsigned int count;
        assert(query && freeData && query(child.display, child.window,
            &rootWindow, &actualParent, &children, &count));
        assert(actualParent == parent.window); // one native hierarchy, not a companion window
        if (children) freeData(children);
        SDL_UnloadObject(library);
#endif
        if (useGl) {
            assert(SDL_GL_GetCurrentContext() == context);
            SDL_GetWindowSizeInPixels(guest, &w, &h);
            assert(w == drawableWidth && h == drawableHeight);
            glClearColor(.25f, .5f, .75f, 1);
            glClear(GL_COLOR_BUFFER_BIT);
        }
        sdlStatusBarOpen();
        sdlStatusBarTick();
        if (useGl) {
            unsigned char pixel[4];
            assert(SDL_GL_GetCurrentContext() == context);
            glReadPixels(320, 240, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
            assert(pixel[0] >= 63 && pixel[0] <= 65 && pixel[1] >= 127 && pixel[1] <= 129);
            assert(glGetError() == GL_NO_ERROR);
        }
        SDL_Window* popup = nullptr;
        for (U32 id = 1; id < 32; ++id) {
            SDL_Window* candidate = SDL_GetWindowFromID(id);
            if (candidate && !strcmp(SDL_GetWindowTitle(candidate), "Boxedwine CD-ROM menu")) popup = candidate;
        }
        assert(popup);
#ifdef __APPLE__
        // Exercise AppKit event dispatch, ownership, and movement as well as
        // the platform-independent synthetic routing assertions below.
        testCocoaStatusBar(guest, host, popup);
#endif
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
        if (argc > 1 && !strcmp(argv[1], "--native-pointer")) {
            // The synthetic lifecycle checks queue focus events without an
            // event loop. Begin the real-input checks from the current state.
            SDL_PumpEvents();
            SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
            testNativePopupInput(guest, host, popup);
        }
#endif
        auto popupVisible = [&]() { return !(SDL_GetWindowFlags(popup) & SDL_WINDOW_HIDDEN) != 0; };
        auto mouseButton = [&](SDL_Window* window, U32 type, int x, int y) {
            SDL_Event event = {};
            event.type = type;
            event.button.windowID = SDL_GetWindowID(window);
            event.button.button = SDL_BUTTON_LEFT;
            event.button.x = x;
            event.button.y = y;
            return sdlStatusBarEvent(event);
        };
        auto openFromBar = [&]() {
            assert(mouseButton(host, SDL_EVENT_MOUSE_BUTTON_DOWN, 100, 495));
            assert(mouseButton(host, SDL_EVENT_MOUSE_BUTTON_UP, 100, 495));
            assert(popupVisible());
        };
        // Dismiss through either the embedded child or the host's guest area.
        // A queued release retaining the bar's coordinates must not reopen it.
        struct OutsideClick { SDL_Window* window; int x, y; };
        for (const OutsideClick& outside : {OutsideClick{host, 200, 150}, OutsideClick{guest, 200, 150},
                OutsideClick{popup, 500, 50}, OutsideClick{popup, 100, -100}}) {
            assert(popupVisible());
            assert(mouseButton(outside.window, SDL_EVENT_MOUSE_BUTTON_DOWN, outside.x, outside.y));
            assert(!popupVisible());
            assert(mouseButton(host, SDL_EVENT_MOUSE_BUTTON_UP, 100, 495));
            assert(!popupVisible());
            assert(!mouseButton(host, SDL_EVENT_MOUSE_BUTTON_DOWN, 200, 150));
            assert(!mouseButton(host, SDL_EVENT_MOUSE_BUTTON_UP, 200, 150));
            assert(!popupVisible());
            openFromBar();
        }
        // Escape/focus loss can arrive before the rest of a mouse gesture.
        SDL_Event lost = {};

        lost.window.windowID = SDL_GetWindowID(popup);
        lost.type = SDL_EVENT_WINDOW_FOCUS_LOST;
        assert(sdlStatusBarEvent(lost) && !popupVisible());
        assert(mouseButton(host, SDL_EVENT_MOUSE_BUTTON_UP, 100, 495));
        assert(!popupVisible());
        // Releasing outside a control cancels a press, including a drag out of
        // the bar and SDL-captured events below/right of the host window.
        assert(mouseButton(host, SDL_EVENT_MOUSE_BUTTON_DOWN, 100, 495));
        assert(!mouseButton(host, SDL_EVENT_MOUSE_BUTTON_UP, 200, 150));
        assert(mouseButton(host, SDL_EVENT_MOUSE_BUTTON_UP, 100, 495));
        assert(mouseButton(host, SDL_EVENT_MOUSE_BUTTON_DOWN, 100, 550));
        assert(mouseButton(host, SDL_EVENT_MOUSE_BUTTON_UP, 100, 550));
        assert(mouseButton(host, SDL_EVENT_MOUSE_BUTTON_DOWN, 500, 495));
        assert(mouseButton(host, SDL_EVENT_MOUSE_BUTTON_UP, 500, 495));
        assert(!popupVisible());
        openFromBar();
        // Two half-ticks should scroll by one row. Remove the top visible
        // entry to verify the actual selection, not just event consumption.
        std::vector<BString> discs;
        for (int i = 0; i < 10; ++i) discs.push_back(root + "/disc" + BString::valueOf(i) + ".iso");
        cdromInit(discs, B("/mnt/cdrom"), B(""));
        SDL_Delay(110); sdlStatusBarTick();
        SDL_Event wheel = {};
        wheel.type = SDL_EVENT_MOUSE_WHEEL;
        wheel.wheel.windowID = SDL_GetWindowID(popup);
        wheel.wheel.y = -0.5f;
        assert(sdlStatusBarEvent(wheel));
        assert(sdlStatusBarEvent(wheel));
        assert(mouseButton(popup, SDL_EVENT_MOUSE_BUTTON_DOWN, 420, 52));
        assert(mouseButton(popup, SDL_EVENT_MOUSE_BUTTON_UP, 420, 52));
        discs.erase(discs.begin() + 1);
        assert(cdromGetState().discs == discs);
        wheel.wheel.y = 1.0f;
        assert(sdlStatusBarEvent(wheel));
        // Removal is available immediately, keeps the menu open, and requires
        // pressing and releasing the same control, not just the same row.
        const BString unused = root + "/unused.iso";
        FILE* image = fopen(unused.c_str(), "wb");
        assert(image); fclose(image);
        cdromInit({unused, root + "/missing.iso"}, B("/mnt/cdrom"), B(""));
        SDL_Delay(110); sdlStatusBarTick();
        SDL_GetWindowSize(popup, &w, &h);
        assert(h == 4 * 32 + 8); // Choose, two discs, Eject; no Manage row.
        assert(mouseButton(popup, SDL_EVENT_MOUSE_BUTTON_UP, 420, 52));
        assert(mouseButton(popup, SDL_EVENT_MOUSE_BUTTON_DOWN, 100, 52));
        assert(mouseButton(popup, SDL_EVENT_MOUSE_BUTTON_UP, 420, 52));
        assert(mouseButton(popup, SDL_EVENT_MOUSE_BUTTON_DOWN, 420, 52));
        assert(mouseButton(popup, SDL_EVENT_MOUSE_BUTTON_UP, 100, 52));
        assert(cdromGetState().discs.size() == 2 && popupVisible());
        assert(mouseButton(popup, SDL_EVENT_MOUSE_BUTTON_DOWN, 420, 52));
        assert(mouseButton(popup, SDL_EVENT_MOUSE_BUTTON_UP, 420, 52));
        assert(cdromGetState().discs.size() == 1 && popupVisible());
        assert(std::filesystem::exists(unused.c_str())); // Reference only.
        SDL_Event hoverDisc = {}; hoverDisc.type = SDL_EVENT_MOUSE_MOTION;
        hoverDisc.motion.windowID = SDL_GetWindowID(popup); hoverDisc.motion.y = 52;
        assert(sdlStatusBarEvent(hoverDisc));
        SDL_Event remove = {}; remove.type = SDL_EVENT_KEY_DOWN;
        remove.key.windowID = SDL_GetWindowID(popup); remove.key.key = SDLK_DELETE;
        assert(sdlStatusBarEvent(remove));
        assert(cdromGetState().discs.empty() && popupVisible());
        SDL_GetWindowSize(popup, &w, &h);
        assert(h == 2 * 32 + 8);
        assert(mouseButton(popup, SDL_EVENT_MOUSE_BUTTON_DOWN, 100, 52));
        assert(mouseButton(popup, SDL_EVENT_MOUSE_BUTTON_UP, 100, 52));
        assert(!popupVisible());
        SDL_FlushEvent(SDL_EVENT_QUIT);
        SDL_Event close = {};

        close.window.windowID = SDL_GetWindowID(guest);
        close.type = SDL_EVENT_WINDOW_CLOSE_REQUESTED;
        assert(sdlStatusBarEvent(close));
        SDL_Event quit = {};
        assert(SDL_PeepEvents(&quit, 1, SDL_GETEVENT, SDL_EVENT_QUIT, SDL_EVENT_QUIT) == 1);
        sdlStatusBarWindowDestroyed(guest);
        if (context) SDL_GL_DestroyContext(context);
        SDL_DestroyWindow(guest);
    }
#ifdef __APPLE__
    testCocoaVulkanStatusBar();
    // Model a fresh launch, without the earlier runtime windowed preference.
    sdlStatusBarConfigure(true);
    // Fullscreen uses the original guest window; the menu must still be
    // available without exposing the windowed status-bar host.
    SDL_Window* full = createSdlWindow("Fullscreen status bar harness", 0, 0, 640, 480,
        SDL_WINDOW_HIDDEN | SDL_WINDOW_FULLSCREEN);
    assert(full);
    sdlStatusBarShowWindow(full, true);
    sdlStatusBarTick();
    assert(SDL_GetWindowFlags(full) & SDL_WINDOW_FULLSCREEN);
    assert(sdlStatusBarInputWindow(full) == full);
    settleStatusBar();
    int hostWidth, hostHeight;
    SDL_GetWindowSize(full, &hostWidth, &hostHeight);
    macOpenGLConfigureFullscreen(full, 640, 480, true);
    KNativeInputSDL capturedInput(640, 480, 100, 100);
    for (auto size : {SDL_Point{640, 480}, SDL_Point{1280, 480}}) {
        assert(macOpenGLResizeFullscreen(full, size.x, size.y));
        auto viewport = OpenGLViewport::fit(hostWidth, hostHeight, size.x, size.y, true);
        testViewportMouseCapture(capturedInput, full, {viewport.x, viewport.y, viewport.width, viewport.height});
        assert(capturedInput.openGLViewport.guestWidth == size.x && capturedInput.openGLViewport.guestHeight == size.y);
    }
    puts("GL pillarbox/letterbox capture, immediate edge reversal, release and focus-loss checks passed");
    for (U32 id = 1; id < 32; ++id) {
        SDL_Window* candidate = SDL_GetWindowFromID(id);
        if (sdlStatusBarOwns(candidate) && strcmp(SDL_GetWindowTitle(candidate), "Boxedwine fullscreen hint"))
            assert((SDL_GetWindowFlags(candidate) & SDL_WINDOW_HIDDEN));
    }
    sdlStatusBarOpen();
    SDL_Window* fullscreenMenu = nullptr;
    for (U32 id = 1; id < 32; ++id) {
        SDL_Window* candidate = SDL_GetWindowFromID(id);
        if (candidate && !strcmp(SDL_GetWindowTitle(candidate), "Boxedwine CD-ROM menu")) fullscreenMenu = candidate;
    }
    assert(fullscreenMenu && !(SDL_GetWindowFlags(fullscreenMenu) & SDL_WINDOW_HIDDEN));
    SDL_Event escape = {}; escape.type = SDL_EVENT_KEY_DOWN;
    escape.key.windowID = SDL_GetWindowID(fullscreenMenu); escape.key.key = SDLK_ESCAPE;
    assert(sdlStatusBarEvent(escape));
    assert((SDL_GetWindowFlags(fullscreenMenu) & SDL_WINDOW_HIDDEN));
    sdlStatusBarWindowDestroyed(full);
    SDL_DestroyWindow(full);
    puts("Cocoa fullscreen menu lifecycle checks passed");
#endif
    testCaptureWindowReplacement();
    testSoftwareFullscreenScale();
    testWindowPositionHandoff();
    sdlStatusBarConfigure(false);
    Fs::shutDown();
    SDL_Quit();
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
    if (nativeXtest) SDL_UnloadObject(nativeXtest);
#endif
    puts("CD-ROM popup dismissal, click routing, host hierarchy, drawable size, and GL state checks passed");
}
