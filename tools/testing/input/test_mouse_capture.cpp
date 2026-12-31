/* Copyright (C) 2026 The BoxedWine Team. GPL-2.0-or-later. */
// Run with: make -C project/linux test-native-input
#include "boxedwine.h"
#include <SDL3/SDL.h>
#include "knativesystem.h"
#include "sdlEvents.h"
#define private public
#include "knativeinputSDL.h"
#include "knativescreenSDL.h"
#include "../../../source/x11/x11.h"
#undef private
#include "../../../source/server/screencapture.h"
#include <cassert>
#include <cstdio>
#include <thread>
#include <string>
#include <filesystem>
#include <fstream>
#include <chrono>

// Model host focus/grabs without capturing the developer's real desktop.
static SDL_Window* focused;
static SDL_Window* grabbed;
static std::string titles[4] = {"", "Alice", "OpenGL Window", "Alice Gameplay"};
static bool cursorShown = true;
static SDL_Cursor* currentCursor;
static std::vector<U32> cursorPixels;
static int cursorHotX, cursorHotY, colorCursorCount;
extern "C" SDL_Cursor* __wrap_SDL_CreateColorCursor(SDL_Surface* surface, int hotX, int hotY) {
    assert(surface && surface->format == SDL_PIXELFORMAT_ARGB8888);
    cursorPixels.clear();
    for (int y = 0; y < surface->h; ++y) {
        const U32* row = reinterpret_cast<const U32*>(static_cast<const U8*>(surface->pixels) + y * surface->pitch);
        cursorPixels.insert(cursorPixels.end(), row, row + surface->w);
    }
    cursorHotX = hotX; cursorHotY = hotY; ++colorCursorCount;
    return reinterpret_cast<SDL_Cursor*>(900);
}
static bool relativeMode = false;
static U32 physicalButtons;
static int warpCount;
static int rendererCreates;
extern "C" SDL_Renderer* __wrap_SDL_CreateRenderer(SDL_Window*, const char*) { ++rendererCreates; return nullptr; }
static int physicalX = 400, physicalY = 300, warpX, warpY;
extern "C" void __wrap_SDL_WarpMouseInWindow(SDL_Window*, float x, float y) { ++warpCount; warpX = x; warpY = y; }
extern "C" const char* __wrap_SDL_GetWindowTitle(SDL_Window* w) { return titles[uintptr_t(w)].c_str(); }
extern "C" bool __wrap_SDL_SetWindowTitle(SDL_Window* w, const char* title) { titles[uintptr_t(w)] = title; return true; }
extern "C" bool __wrap_SDL_ShowCursor() { cursorShown = true; return true; }
extern "C" bool __wrap_SDL_HideCursor() { cursorShown = false; return true; }
extern "C" bool __wrap_SDL_SetCursor(SDL_Cursor* cursor) { currentCursor = cursor; return true; }
extern "C" SDL_Cursor* __wrap_SDL_GetDefaultCursor() { return reinterpret_cast<SDL_Cursor*>(1); }
extern "C" SDL_Cursor* __wrap_SDL_CreateSystemCursor(SDL_SystemCursor) { return SDL_GetDefaultCursor(); }
extern "C" void __wrap_SDL_DestroyCursor(SDL_Cursor*) {}
extern "C" bool __wrap_SDL_SetWindowRelativeMouseMode(SDL_Window*, bool enabled) { relativeMode = enabled; return true; }
extern "C" bool __wrap_SDL_GetWindowRelativeMouseMode(SDL_Window*) { return relativeMode; }
extern "C" Uint32 __wrap_SDL_GetMouseState(float* x, float* y) { if (x) *x = physicalX; if (y) *y = physicalY; return physicalButtons; }
static bool alive[4] = {false, true, true, true};
static SDL_Window* window(U32 id) { return reinterpret_cast<SDL_Window*>(uintptr_t(id)); }
extern "C" SDL_Window* __wrap_SDL_GetKeyboardFocus() { return focused; }
extern "C" SDL_Window* __wrap_SDL_GetWindowFromID(Uint32 id) { return id < 4 && alive[id] ? window(id) : nullptr; }
extern "C" Uint32 __wrap_SDL_GetWindowID(SDL_Window* w) { return Uint32(reinterpret_cast<uintptr_t>(w)); }
extern "C" bool __wrap_SDL_GetWindowSize(SDL_Window*, int* w, int* h) { if (w) *w = 800; if (h) *h = 600; return true; }
#if SDL_VERSION_ATLEAST(2, 0, 18)
static SDL_Rect mouseRects[4]{};
extern "C" const SDL_Rect* __wrap_SDL_GetWindowMouseRect(SDL_Window* w) {
    auto& rect = mouseRects[uintptr_t(w)];
    return SDL_RectEmpty(&rect) ? nullptr : &rect;
}
extern "C" bool __wrap_SDL_SetWindowMouseRect(SDL_Window* w, const SDL_Rect* rect) {
    mouseRects[uintptr_t(w)] = rect ? *rect : SDL_Rect{};
    return true;
}
#endif
extern "C" bool __wrap_SDL_GetWindowMouseGrab(SDL_Window* w) { return grabbed == w ? true : false; }
extern "C" bool __wrap_SDL_SetWindowMouseGrab(SDL_Window* w, bool enabled) {
    if (enabled) grabbed = w;
    else if (grabbed == w) grabbed = nullptr;
    return true;
}
static void focus(KNativeInputSDL& input, U32 id, bool gained) {
    SDL_Event e = {};

    e.window.windowID = id;
    e.type = gained ? SDL_EVENT_WINDOW_FOCUS_GAINED : SDL_EVENT_WINDOW_FOCUS_LOST;
    assert(input.handlSdlEvent(&e));
}

static void testBrowserMouseEvents() {
    SDL_Event e = {};
    for (auto id : {SDL_MouseID(1), SDL_TOUCH_MOUSEID, SDL_PEN_MOUSEID}) {
        e.motion.type = SDL_EVENT_MOUSE_MOTION;
        e.motion.which = id;
        assert(handledByBrowserMouse(e) == (id == 1));
        e.button.which = id;
        for (auto type : {SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_BUTTON_UP}) {
            e.button.type = type;
            assert(handledByBrowserMouse(e) == (id == 1));
        }
    }
    e.wheel.type = SDL_EVENT_MOUSE_WHEEL;
    e.wheel.which = 1;
    assert(!handledByBrowserMouse(e));
}

static void testClippedRecording(KNativeScreenSDL& screen) {
    const auto folder = std::filesystem::temp_directory_path() /
        ("boxedwine-recorder-clip-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    assert(!Recorder::instance && std::filesystem::create_directory(folder));
    // This harness doesn't initialize a guest filesystem.
    const BString separator = Fs::nativePathSeperator;
    Fs::nativePathSeperator = (char)std::filesystem::path::preferred_separator;
    Recorder::start(BString::copy(folder.string().c_str()));
    screen.clear();
    screen.present();

    SDL_Event e = {};
    e.button.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    e.button.button = SDL_BUTTON_LEFT;
    e.button.x = -3;
    e.button.y = -2;
    assert(SDL_PushEvent(&e));
    e.button.type = SDL_EVENT_MOUSE_BUTTON_UP;
    e.button.x = 4;
    e.button.y = 5;
    assert(SDL_PushEvent(&e));
    e.key.type = SDL_EVENT_KEY_UP;
    e.key.key = SDLK_F11;
    assert(SDL_PushEvent(&e));
    Recorder::instance->takeScreenShot();
    Recorder::instance->close();
    delete Recorder::instance;
    Recorder::instance = nullptr;
    Fs::nativePathSeperator = separator;

    std::ifstream script(folder / RECORDER_SCRIPT);
    std::string line;
    assert(std::getline(script, line) && std::getline(script, line));
    assert(line.starts_with("SCREENSHOT=0,0,4,5,screenshot1.bmp"));
    script.close();
    SDL_Surface* saved = SDL_LoadBMP((folder / "screenshot1.bmp").string().c_str());
    assert(saved && saved->w == 4 && saved->h == 5);
    SDL_DestroySurface(saved);
    std::filesystem::remove_all(folder);
}

static void testHiddenDesktopCapture(KNativeScreenSDL& screen) {
    const auto video = KSystem::videoOption;
    KSystem::videoOption = VIDEO_HIDE_WINDOW;
    screen.visible = false;
    screen.showOnDraw = true;
    assert(!screen.renderer);
    // A real SDL renderer already exists in production. Leave its offscreen
    // surface untouched while guest pixels continue to reach capture consumers.
    SDL_Surface* host = SDL_CreateSurface(32, 32, SDL_PIXELFORMAT_ARGB8888);
    assert(host && SDL_FillSurfaceRect(host, nullptr, 0xff765432));
    screen.renderer = SDL_CreateSoftwareRenderer(host);
    assert(screen.renderer);
    const int createsBefore = rendererCreates;
    ScreenCapture::reset();
    ScreenCapture::enabled = true;
    const U32 pixels[] = {0x00123456, 0x00abcdef, 0x00010203, 0x00405060};
    screen.clear();
    screen.putBitsOnWnd(900, (U8*)pixels, 32, 8, 7, 9, 2, 2, nullptr, true);
    screen.present();
    assert(screen.isVisible() && !screen.showOnDraw);
    assert(screen.presentedSinceLastCheck() && !screen.presentedSinceLastCheck());
    assert(!screen.wndCache.get(900)->sdlTexture);
    assert(rendererCreates == createsBefore);
    for (int y = 0; y < host->h; ++y) for (int x = 0; x < host->w; ++x) {
        assert(((const U32*)((const U8*)host->pixels + y * host->pitch))[x] == 0xff765432);
    }
    ScreenCapture::Frame frame;
    assert(ScreenCapture::getFrame(frame, false) && !frame.hasGl);
    assert(frame.width == screen.screenWidth() && frame.height == screen.screenHeight());
    auto result = (const U32*)frame.pixels.data();
    for (int y = 0; y < 2; ++y) for (int x = 0; x < 2; ++x) {
        assert((result[(9 + y) * frame.width + 7 + x] & 0xffffff) == pixels[y * 2 + x]);
    }
    // Check the actual SDL destination, not just the recorder's source buffer.
    // RGB565 conversion and guest XRGB both leave the high byte zero.
    KSystem::videoOption = VIDEO_NORMAL;
    U16 rgb565[] = {0xf800, 0x07e0, 0x001f, 0xffff};
    screen.clear();
    screen.putBitsOnWnd(900, (U8*)pixels, 32, 8, 7, 9, 2, 2, nullptr, true);
    screen.putBitsOnWnd(901, (U8*)rgb565, 16, 4, 10, 9, 4, 1, nullptr, true);
    // Wine positions maximized window borders outside the desktop.
    screen.putBitsOnWnd(902, (U8*)pixels, 32, 8, -1, -1, 2, 2, nullptr, true);
    screen.present();
    auto rgb = [&](int x, int y) {
        return ((const U32*)((const U8*)host->pixels + y * host->pitch))[x] & 0xffffff;
    };
    assert(rgb(0, 0) == pixels[3]);
    assert(rgb(7, 9) == pixels[0] && rgb(8, 10) == pixels[3]);
    assert(rgb(10, 9) == 0xff0000 && rgb(11, 9) == 0x00ff00 && rgb(12, 9) == 0x0000ff);

    // Moving the recorder selection must restore the previous rectangle,
    // even when the saved frame has zero alpha in the guest image.
    screen.startRecorderScreenShot();
    assert(screen.screenCopyTexture);
    // A captured drag can start outside the window. Only (0,0) overlaps.
    screen.drawRectOnPushedSurfaceAndDisplay(-1, -1, 2, 2, 255, 255, 255, 255);
    assert(rgb(0, 0) == 0xffffff && rgb(1, 0) != 0xffffff && rgb(0, 1) != 0xffffff);
    screen.drawRectOnPushedSurfaceAndDisplay(7, 9, 2, 2, 255, 255, 255, 128);
    assert(rgb(0, 0) == pixels[3]);
    assert(rgb(7, 9) != pixels[0]);
    screen.drawRectOnPushedSurfaceAndDisplay(10, 9, 4, 1, 255, 255, 255, 128);
    assert(rgb(7, 9) == pixels[0] && rgb(10, 9) != 0xff0000);
    screen.finishRecorderScreenShot();
    assert(rgb(10, 9) == 0xff0000);
    testClippedRecording(screen);
    screen.destroyTextureCache();
    SDL_DestroyRenderer(screen.renderer);
    screen.renderer = nullptr;
    SDL_DestroySurface(host);
    ScreenCapture::enabled = false;
    ScreenCapture::reset();
    KSystem::videoOption = video;
}

static void testMouseLookScaling(KNativeInputSDL& input) {
    auto server = XServer::getServer();
    auto root = server->getRoot();
    auto game = server->createNewWindow(43, root, 800, 600, 32, 70, 30, InputOutput, 0, server->visual);
    U32 serial = 0;
    auto display = std::make_shared<DisplayData>();
    display->displayId = 43;
    display->displayAddress = 123;
    display->pCurrentRequest = &serial;
    server->displays.set(43, display);
    display->setInput2Mask(root->id, XI_RawMotionMask);
    server->grabbedId = game->id;
    server->grabbedDisplayId = 43;
    server->grabbedConfinedId = 0;
    server->grabbedMask = PointerMotionMask | ButtonPressMask | ButtonReleaseMask;
    server->isGrabbed = true;
    server->setFakeFullScreenWindow(game);
    server->setMouseFocused(true);
    server->setMouseCursorVisible(false);
    auto wheel = [&](float dy, int ticks) {
        SDL_Event event = {};
        event.type = SDL_EVENT_MOUSE_WHEEL;
        event.wheel.windowID = 3;
        event.wheel.x = 1.0f; // Horizontal motion alone must never click button 5.
        event.wheel.y = dy;
        display->eventQueue.clear();
        assert(input.handlSdlEvent(&event));
        assert(display->eventQueue.size() == 2u * std::abs(ticks));
        bool press = true;
        for (const auto& click : display->eventQueue) {
            assert(click.type == (press ? ButtonPress : ButtonRelease));
            assert(click.xbutton.button == (ticks > 0 ? 4 : 5));
            press = !press;
        }
    };
    wheel(0, 0);
    wheel(0.25f, 0);
    wheel(0.75f, 1);
    wheel(-0.5f, 0);
    wheel(-1.75f, -2);
    wheel(0.25f, 0);
    wheel(2.0f, 2);
    const U32 sensitivity = KSystem::relativeMouseSensitivity;
    const bool forceRelative = KSystem::forceRelativeMouse;
    for (int mode = 0; mode < 5; ++mode) {
        input.scaleX = input.scaleY = mode == 0 ? 100 : 200;
        input.scaleXOffset = 13; input.scaleYOffset = 21;
        input.openGLViewport = mode < 2 ? OpenGLViewport{} :
            OpenGLViewport::fit(mode == 2 ? 2000 : mode == 3 ? 1920 : 400,
                mode == 2 ? 1200 : mode == 3 ? 1080 : 300, 800, 600, true);
        KSystem::forceRelativeMouse = false;
        for (U32 percent : {100u, 200u}) {
            KSystem::relativeMouseSensitivity = percent;
            input.setMousePos(400, 300);
            // One physical pixel must survive even a fractional enlargement.
            for (int delta : {10, 1, -1, -10}) {
                physicalX = warpX + delta; physicalY = warpY - delta;
                int x, y;
                int expectedX = 400 + delta * (int)percent / 100;
                int expectedY = 300 - delta * (int)percent / 100;
                for (int repeat = 0; repeat < 2; ++repeat) {
                    assert(input.getMousePos(&x, &y));
                    assert(x == expectedX && y == expectedY);
                }
                display->eventQueue.clear();
                assert(input.mouseMove(physicalX, physicalY, false));
                assert(display->eventQueue.size() == 1);
                auto event = display->eventQueue.back();
                assert(event.type == MotionNotify && event.xmotion.x_root == expectedX && event.xmotion.y_root == expectedY);
                assert(input.mouseButton(1, 0, physicalX, physicalY));
                event = display->eventQueue.back();
                assert(event.type == ButtonPress && event.xbutton.x_root == expectedX && event.xbutton.y_root == expectedY);
                input.mouseWheel(1, physicalX, physicalY);
                event = display->eventQueue.back();
                assert(event.type == ButtonRelease && event.xbutton.x_root == expectedX && event.xbutton.y_root == expectedY);
            }
        }
        // Fractional sensitivity accumulates across warps, not across repeated
        // queries/events for the same physical position.
        KSystem::relativeMouseSensitivity = 50;
        input.setMousePos(400, 300);
        for (int i = 0; i < 6; ++i) {
            physicalX = warpX + 1; physicalY = warpY - 1;
            int x, y;
            input.getMousePos(&x, &y);
            assert(x == 400 + i % 2 && y == 300 - i % 2);
            input.getMousePos(&x, &y);
            assert(x == 400 + i % 2 && y == 300 - i % 2);
            input.setMousePos(400, 300);
            physicalX = warpX; physicalY = warpY;
            input.getMousePos(&x, &y);
            assert(x == 400 && y == 300);
        }
        KSystem::forceRelativeMouse = true;
        for (int delta : {10, 1, -1, -10}) {
            display->eventQueue.clear();
            input.mouseMove(delta, -delta, true);
            assert(display->eventQueue.size() == 1);
            auto event = display->eventQueue.back();
            assert(event.type == GenericEvent && event.xcookie.evtype == XI_RawMotion);
            // The serialized XIRawEvent stores deltas in its two valuator
            // address slots; x11_GetEventData expands these for the guest.
            assert((S32)event.pad[8 + 12] == delta && (S32)event.pad[8 + 13] == -delta);
        }
    }
    // A visible menu retains absolute coordinate scaling and the game offset.
    KSystem::forceRelativeMouse = false;
    input.openGLViewport = {};
    input.scaleX = input.scaleY = 200;
    server->setMouseCursorVisible(true);
    input.setMousePos(400, 300);
    physicalX = warpX + 10; physicalY = warpY - 6;
    int x, y;
    input.getMousePos(&x, &y);
    assert(x == 405 && y == 297);
    display->eventQueue.clear();
    input.mouseMove(physicalX, physicalY, false);
    auto event = display->eventQueue.back();
    assert(event.xmotion.x_root == 405 && event.xmotion.y_root == 297);
    server->isGrabbed = false;
    server->clearFakeFullScreenWindow(game);
    server->displays.remove(43);
    input.scaleX = input.scaleY = 100;
    input.scaleXOffset = input.scaleYOffset = 0;
    KSystem::relativeMouseSensitivity = sensitivity;
    KSystem::forceRelativeMouse = forceRelative;
    puts("Mouse look is independent of software/GL scale; recentering, polling, buttons, sensitivity and absolute menus passed");
}

static void testBrowserRelativeMotion() {
    auto server = XServer::getServer();
    auto root = server->getRoot();
    auto game = server->createNewWindow(47, root, 640, 480, 32, 0, 0, InputOutput, 0, server->visual);
    U32 serial = 0;
    auto display = std::make_shared<DisplayData>();
    display->displayId = 47;
    display->displayAddress = 123;
    display->pCurrentRequest = &serial;
    server->displays.set(47, display);
    display->setInput2Mask(root->id, XI_RawMotionMask);
    server->grabbedId = game->id;
    server->grabbedDisplayId = 47;
    server->grabbedConfinedId = game->id;
    server->grabbedMask = 0; // Raw selection does not require core MotionNotify.
    server->isGrabbed = true;
    const bool forceRelative = KSystem::forceRelativeMouse;
    KSystem::forceRelativeMouse = false;

    // Pointer lock supplies real deltas without the desktop's force-relative
    // option. Motion must continue beyond both the guest and desktop edges.
    for (int delta : {400, 400, 400, -400, -400, -400, 1, -1}) {
        display->eventQueue.clear();
        assert(server->sendRelativeMouseMotion(delta, -delta));
        assert(display->eventQueue.size() == 1);
        const auto& event = display->eventQueue.back();
        assert(event.type == GenericEvent && event.xcookie.evtype == XI_RawMotion);
        assert((S32)event.pad[8 + 12] == delta && (S32)event.pad[8 + 13] == -delta);
    }
    display->eventQueue.clear();
    assert(server->sendRelativeMouseMotion(0, 0));
    assert(display->eventQueue.empty());
    display->setInput2Mask(root->id, 0);
    assert(!server->sendRelativeMouseMotion(10, 20));
    assert(display->eventQueue.empty());
    display->setInput2Mask(root->id, XI_RawMotionMask);
    server->isGrabbed = false;
    assert(!server->sendRelativeMouseMotion(10, 20));
    assert(display->eventQueue.empty());
    server->isGrabbed = true;
    server->displays.remove(47);
    assert(!server->sendRelativeMouseMotion(10, 20));
    server->isGrabbed = false;
    server->grabbedConfinedId = 0;
    KSystem::forceRelativeMouse = forceRelative;
    puts("Browser raw motion remains unbounded; missing raw selection and released grabs retain absolute fallback");
}

static void testNativeRelativeMotion(KNativeInputSDL& input) {
    auto server = XServer::getServer();
    auto root = server->getRoot();
    auto game = server->createNewWindow(48, root, 800, 600, 32, 0, 0, InputOutput, 0, server->visual);
    U32 serial = 0;
    auto display = std::make_shared<DisplayData>();
    display->displayId = 48;
    display->displayAddress = 123;
    display->pCurrentRequest = &serial;
    display->setInput2Mask(root->id, XI_RawMotionMask);
    server->displays.set(48, display);
    server->grabbedId = server->grabbedConfinedId = game->id;
    server->grabbedDisplayId = 48;
    server->grabbedMask = 0;
    server->isGrabbed = true;
    const bool forceRelative = KSystem::forceRelativeMouse;
    const bool visible = server->mouseCursorVisible;
    const bool wasFocused = server->mouseFocused;
    KSystem::forceRelativeMouse = false;
    server->setMouseFocused(true);
    server->setMouseCursorVisible(false);
    focused = window(3);
    input.updateRelativeMouseMode();
    assert(input.relativeMouseWindowId && relativeMode == true);

    // The host pointer is already at an edge. SDL still supplies deltas after
    // the game changes resolution, allowing its software cursor to continue.
    const int width = input.screenWidth(), height = input.screenHeight();
    for (int size : {800, 640, 1024}) {
        input.setScreenSize(size, size * 3 / 4);
        game->moveResize(0, 0, size, size * 3 / 4);
        server->resetCapturedMouse();
        input.updateRelativeMouseMode();
        assert(input.relativeMouseWindowId);
        for (int delta : {400, 400, 400, -400, -400, -400, 1, -1}) {
            display->eventQueue.clear();
            SDL_Event motion = {};
            motion.type = SDL_EVENT_MOUSE_MOTION;
            motion.motion.windowID = 3;
            motion.motion.x = size - 1;
            motion.motion.y = size * 3 / 4 - 1;
            motion.motion.xrel = delta;
            motion.motion.yrel = -delta;
            assert(input.handlSdlEvent(&motion));
            assert(display->eventQueue.size() == 1);
            const auto& event = display->eventQueue.back();
            assert(event.type == GenericEvent && event.xcookie.evtype == XI_RawMotion);
            assert((S32)event.pad[8 + 12] == delta && (S32)event.pad[8 + 13] == -delta);
        }
    }
    // Slow movement on high DPI devices can arrive in subpixel steps.
    SDL_Event fractional = {};
    fractional.type = SDL_EVENT_MOUSE_MOTION;
    fractional.motion.windowID = 3;
    fractional.motion.xrel = 0.5f;
    fractional.motion.yrel = -0.5f;
    display->eventQueue.clear();
    assert(input.handlSdlEvent(&fractional));
    assert(display->eventQueue.empty());
    assert(input.handlSdlEvent(&fractional));
    assert(display->eventQueue.size() == 1);
    assert((S32)display->eventQueue.back().pad[8 + 12] == 1);
    assert((S32)display->eventQueue.back().pad[8 + 13] == -1);
    input.setScreenSize(width, height);
    input.setMouseCaptureReleased(true);
    assert(!input.relativeMouseWindowId && relativeMode == false);
    input.setMouseCaptureReleased(false);
    assert(input.relativeMouseWindowId && relativeMode == true);

    // Every transition away from hidden, focused raw confinement must stop
    // relative mode and discard queued deltas, rather than move a menu cursor.
    for (int reason = 0; reason < 5; ++reason) {
        if (reason == 0) server->setMouseCursorVisible(true);
        if (reason == 1) server->setMouseFocused(false);
        if (reason == 2) server->grabbedConfinedId = 0;
        if (reason == 3) display->setInput2Mask(root->id, 0);
        if (reason == 4) server->isGrabbed = false;
        input.updateRelativeMouseMode();
        assert(!input.relativeMouseWindowId && relativeMode == false);
        display->eventQueue.clear();
        input.mouseMove(50, -50, true);
        assert(display->eventQueue.empty());
        server->setMouseCursorVisible(false);
        server->setMouseFocused(true);
        server->grabbedConfinedId = game->id;
        display->setInput2Mask(root->id, XI_RawMotionMask);
        server->isGrabbed = true;
        input.updateRelativeMouseMode();
        assert(input.relativeMouseWindowId);
    }
    // Explicit forced-relative mode retains its existing visible-cursor use.
    server->setMouseCursorVisible(true);
    KSystem::forceRelativeMouse = true;
    input.updateRelativeMouseMode();
    assert(input.relativeMouseWindowId);
    server->displays.remove(48);
    input.updateRelativeMouseMode();
    assert(!input.relativeMouseWindowId && relativeMode == false);
    display->eventQueue.clear();
    input.mouseMove(50, -50, true);
    assert(display->eventQueue.empty());
    server->isGrabbed = false;
    server->grabbedConfinedId = 0;
    server->setMouseCursorVisible(visible);
    server->setMouseFocused(wasFocused);
    KSystem::forceRelativeMouse = forceRelative;
    puts("Native hidden raw capture remains unbounded across resolutions; menus, focus and release restore absolute input");
}

static void testUngrabbedMouseLook(KNativeInputSDL& input) {
    auto server = XServer::getServer();
    auto root = server->getRoot();
    auto game = server->createNewWindow(44, root, 800, 600, 32, 0, 0, InputOutput, 0, server->visual);
    auto menu = server->createNewWindow(44, root, 800, 600, 32, 0, 0, InputOutput, 0, server->visual);
    U32 serial = 0;
    for (U32 id : {44u, 45u, 46u}) {
        auto display = std::make_shared<DisplayData>();
        display->displayId = id;
        display->processId = id == 45 ? 2 : 1;
        display->pCurrentRequest = &serial;
        server->displays.set(id, display);
    }
    game->isMapped = menu->isMapped = true;
    assert(server->setInputFocus(nullptr, game->id, RevertToParent, 0) == Success);
    server->isGrabbed = false;
    server->setMouseFocused(true);
    auto warp = [&](U32 display = 44) {
        server->noteMouseWarp(display, 400, 300);
        input.setMousePos(400, 300);
        input.processEvents();
    };
    // Visible cursor movement and warps from another client cannot capture.
    server->setMouseCursorVisible(true);
    warp(); warp();
    assert(!grabbed);
    server->setMouseCursorVisible(false);
    input.setCursor(nullptr);
    warp(45); warp(45);
    assert(!grabbed);
    // Host-generated cursor positioning is not evidence of guest mouse look.
    input.setMousePos(400, 300); input.setMousePos(400, 300);
    input.processEvents();
    assert(!grabbed);
    warp();
    assert(!grabbed);
    warp();
    assert(grabbed == focused && !server->isGrabbed && relativeMode == false);
    // Preserve the existing release shortcut even while the game recenters.
    SDL_Event shortcut = {};
    shortcut.type = SDL_EVENT_KEY_DOWN;
    shortcut.key.key = SDLK_G;
    shortcut.key.mod = SDL_KMOD_LCTRL | SDL_KMOD_LALT;
    assert(input.handleMouseCaptureEvent(&shortcut));
    shortcut.type = SDL_EVENT_KEY_UP;
    assert(input.handleMouseCaptureEvent(&shortcut));
    warp(); warp();
    assert(!grabbed && input.isMouseCaptureReleased());
    SDL_Event click = {};
    click.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    click.button.windowID = SDL_GetWindowID(focused);
    click.button.button = SDL_BUTTON_LEFT;
    assert(input.handleMouseCaptureEvent(&click));
    assert(grabbed == focused && !input.isMouseCaptureReleased());
    click.type = SDL_EVENT_MOUSE_BUTTON_UP;
    assert(input.handleMouseCaptureEvent(&click));
    // Menus release immediately, and a new gameplay interval needs new evidence.
    server->setMouseCursorVisible(true);
    input.processEvents();
    assert(!grabbed);
    server->setMouseCursorVisible(false);
    warp(); assert(!grabbed);
    warp(); assert(grabbed == focused);
    // A different guest window must not inherit capture, even in the same client.
    assert(server->setInputFocus(nullptr, menu->id, RevertToParent, 0) == Success);
    input.processEvents(); assert(!grabbed);
    assert(server->setInputFocus(nullptr, game->id, RevertToParent, 0) == Success);
    warp(); assert(!grabbed);
    warp(); assert(grabbed == focused);
    // A background game can keep recentering even though there is no SDL
    // grab. It must not pull the host pointer back while the bar says free.
    SDL_Window* previousFocus = focused;
    focused = nullptr;
    focus(input, SDL_GetWindowID(previousFocus), false);
    const int beforeBackground = warpCount;
    warp(); warp(); assert(!grabbed);
    assert(warpCount == beforeBackground);
    focused = window(2); // A different drawable now owns focus.
    input.setMousePos(400, 300);
    assert(warpCount == beforeBackground);
    focused = previousFocus;
    focus(input, SDL_GetWindowID(focused), true);
    assert(!grabbed);
    warp(); assert(!grabbed);
    assert(warpCount == beforeBackground + 1);
    warp(); assert(grabbed == focused);
    server->resetCapturedMouse(); // Resize or replacement of the presented window.
    input.processEvents(); assert(!grabbed);
    warp(); assert(!grabbed);
    warp(); assert(grabbed == focused);
    // Closing/unmapping the game's focused window releases inferred capture.
    game->isMapped = false;
    server->revertInputFocus(game);
    input.processEvents(); assert(!grabbed);
    // Portal 2 leaves focus on PointerRoot: the window under the cursor is
    // eligible even though no client called XSetInputFocus or XGrabPointer.
    game->isMapped = true;
    menu->isMapped = false;
    physicalX = 400; physicalY = 300;
    assert(server->setInputFocus(nullptr, PointerRoot, RevertToPointerRoot, 0) == Success);
    warp(45); warp(45); assert(!grabbed);
    warp(); assert(!grabbed);
    warp(); assert(grabbed == focused);
    game->isMapped = false;
    input.processEvents(); assert(!grabbed);
    game->isMapped = true;
    warp(); assert(!grabbed);
    warp(); assert(grabbed == focused);
    server->pointerMoved(game, root, 400, 300, NotifyNormal);
    input.processEvents(); assert(!grabbed);
    // Wine SetCursorPos uses a temporary root grab on the thread's display.
    // Preserve the game's hidden cursor and repeated-warp evidence across it.
    KSystem::videoOption = VIDEO_NORMAL; // Exercise native cursor visibility with fake SDL cursors.
    game->cursor = std::make_shared<XCursor>(0);
    server->pointerWindow = game;
    auto wineWarp = [&]() {
        assert(server->grabPointer(server->getDisplayDataById(46), root, nullptr,
            PointerMotionMask | ButtonPressMask | ButtonReleaseMask, 0) == GrabSuccess);
        assert(!server->mouseCursorVisible);
        server->noteMouseWarp(46, 400, 300);
        input.setMousePos(400, 300);
        assert(server->ungrabPointer(0) == GrabSuccess);
        input.processEvents();
    };
    wineWarp(); assert(!grabbed);
    wineWarp(); assert(grabbed == focused && !server->isGrabbed);
    wineWarp(); assert(grabbed == focused);
    game->cursor = root->cursor;
    KNativeSystem::getScreen()->setCursor(game->getCursor());
    input.processEvents(); assert(!grabbed);
    KSystem::videoOption = VIDEO_NO_WINDOW;
    server->displays.remove(44);
    server->displays.remove(45);
    server->displays.remove(46);
    server->setMouseCursorVisible(true);
    input.setCursor(SDL_GetDefaultCursor());
    menu->isMapped = false;
    puts("Ungrabbed mouse look capture, menus, focus, release/recapture and window lifetime passed");
}

static void testInheritedCursorVisibility(KNativeInputSDL& input) {
    auto server = XServer::getServer();
    auto root = server->getRoot();
    auto parent = server->createNewWindow(47, root, 800, 600, 32, 0, 0, InputOutput, 0, server->visual);
    auto surface = server->createNewWindow(47, parent, 800, 600, 32, 0, 0, InputOutput, 0, server->visual);
    auto child = server->createNewWindow(47, surface, 800, 600, 32, 0, 0, InputOutput, 0, server->visual);
    auto sibling = server->createNewWindow(47, parent, 50, 50, 32, 0, 0, InputOutput, 0, server->visual);
    parent->isMapped = surface->isMapped = child->isMapped = true;
    server->pointerWindow = child;
    server->isGrabbed = false;
    server->setMouseFocused(true);
    assert(server->setInputFocus(nullptr, child->id, RevertToParent, 0) == Success);
    KSystem::videoOption = VIDEO_NORMAL;
    auto hidden = std::make_shared<XCursor>(0);
    auto visible = std::make_shared<XCursor>(68);
    parent->cursor = hidden;
    KNativeSystem::getScreen()->setCursor(child->getCursor());
    auto checkVisibility = [&](bool shown) {
        assert(server->mouseCursorVisible == shown);
        assert(input.guestCursorVisible == shown);
        assert(cursorShown == (shown ? true : false));
    };
    auto capture = [&]() {
        server->noteMouseWarp(47, 400, 300);
        server->noteMouseWarp(47, 400, 300);
        input.processEvents();
        assert(grabbed == focused);
    };
    checkVisibility(false);
    capture();
    // The pointer stays over Wine's rendering child while its parent switches
    // to the menu arrow. Show it and release capture without any mouse motion.
    parent->cursor = visible;
    server->updateCursor(parent);
    checkVisibility(true);
    input.processEvents(); assert(!grabbed);
    parent->cursor = hidden;
    server->updateCursor(parent);
    checkVisibility(false);
    capture();
    // Explicit descendant cursors override ancestors, including hidden cursors.
    surface->cursor = hidden;
    server->updateCursor(surface);
    parent->cursor = visible;
    server->updateCursor(parent);
    checkVisibility(false);
    surface->cursor = visible;
    server->updateCursor(surface);
    parent->cursor = hidden;
    server->updateCursor(parent);
    checkVisibility(true);
    sibling->cursor = hidden;
    server->updateCursor(sibling);
    checkVisibility(true);
    // Undefining the override restores inheritance immediately.
    surface->cursor.reset();
    server->updateCursor(surface);
    checkVisibility(false);
    parent->cursor = visible;
    server->updateCursor(parent);
    checkVisibility(true);
    input.processEvents(); assert(!grabbed);
    parent->isMapped = false;
    server->pointerWindow = root;
    KSystem::videoOption = VIDEO_NO_WINDOW;
    puts("Inherited menu/gameplay cursor visibility, capture release and descendant overrides passed");
}

static void testMappedWindowFocus() {
    XServer* server = XServer::getServer();
    auto root = server->getRoot();
    auto makeWindow = [&](const XWindowPtr& parent) {
        auto wnd = server->createNewWindow(42, parent, 640, 480, 32, 0, 0, InputOutput, 0, server->visual);
        return wnd;
    };
    auto splash = makeWindow(root);
    auto game = makeWindow(root);
    auto edit = makeWindow(game);
    splash->isMapped = true;
    U32 serial = 0;
    auto display = std::make_shared<DisplayData>();
    display->displayId = 42;
    display->displayAddress = 123;
    display->pCurrentRequest = &serial;
    server->displays.set(42, display);
    U32 protocols = server->internAtom(B("WM_PROTOCOLS"), false);
    U32 takeFocus = server->internAtom(B("WM_TAKE_FOCUS"), false);
    game->setProperty(protocols, XA_ATOM, 32, sizeof(takeFocus), (U8*)&takeFocus, false);
    display->setEventMask(game->id, PropertyChangeMask | StructureNotifyMask);

    // Alice's splash refreshes focus after the timestamp of the game's request.
    // Keep rejecting that stale request, just as a real X server does.
    U32 oldTime = server->getEventTime();
    SDL_Delay(2);
    assert(server->setInputFocus(nullptr, splash->id, RevertToParent, 0) == Success);
    SDL_Delay(2);
    game->mapWindow();
    assert(display->eventQueue.size() == 3);
    assert(display->eventQueue[0].type == PropertyNotify);
    assert(display->eventQueue[0].xproperty.atom == WM_STATE);
    assert(display->eventQueue[1].type == MapNotify);
    assert(server->getInputFocusWindow() == splash);
    assert(server->setInputFocus(nullptr, game->id, RevertToParent, oldTime) == Success);
    assert(server->getInputFocusWindow() == splash);
    splash->isMapped = false;
    server->revertInputFocus(splash);
    assert(server->getInputFocusWindow() == root);

    auto event = display->eventQueue.back();
    display->eventQueue.clear();
    display->setEventMask(game->id, 0);
    assert(event.type == ClientMessage && event.xclient.window == game->id);
    assert(event.xclient.message_type == protocols && event.xclient.format == 32);
    assert(event.xclient.data.l[0] == (S32)takeFocus && event.xclient.send_event);
    assert((S32)((U32)event.xclient.data.l[1] - oldTime) > 0);
    // WM_TAKE_FOCUS lets the client choose focus; the server must not force it.
    assert(server->getInputFocusWindow() == root);
    assert(server->setInputFocus(nullptr, game->id, RevertToParent, event.xclient.data.l[1]) == Success);
    assert(server->getInputFocusWindow() == game);

    // Repeated activation must preserve an already-focused guest child.
    edit->mapWindow();
    assert(display->eventQueue.empty()); // Mapping a drawable/control is not activation.
    assert(server->setInputFocus(nullptr, edit->id, RevertToParent, 0) == Success);
    server->requestFocusWindow(game);
    assert(server->getInputFocusWindow() == edit && display->eventQueue.empty());
    server->setInputFocus(nullptr, root->id, RevertToNone, 0);
    game->isMapped = false;
    server->requestFocusWindow(game);
    assert(server->getInputFocusWindow() == root && display->eventQueue.empty());
    game->deleteProperty(protocols);
    game->mapWindow(); // Clients must explicitly offer the protocol.
    assert(server->getInputFocusWindow() == root && display->eventQueue.empty());
    server->displays.remove(42);
}

static void testPixmapCursors(KNativeScreenSDL& screen) {
    KSystem::videoOption = VIDEO_NORMAL;
    auto server = XServer::getServer();
    auto visual = std::make_shared<Visual>(*server->visual);
    visual->bits_per_rgb = 1;
    auto source = server->createNewPixmap(9, 2, 1, visual);
    auto mask = server->createNewPixmap(9, 2, 1, visual);
    assert(source->getBytesPerLine() == 4);
    source->getData()[0] = 0x81; source->getData()[1] = 0x01;
    source->getData()[4] = 0x02;
    mask->getData()[0] = 0x83; mask->getData()[1] = 0x01;
    mask->getData()[4] = 0x02;
    XColor fg{}, bg{};
    fg.red = 0xffff; fg.green = 0x8080;
    bg.blue = 0xffff;
    auto cursor = std::make_shared<XCursor>(source, mask, fg, bg, 8, 1);
    // Freeing the client's pixmap IDs must not discard the cursor image.
    server->removePixmap(source->id); server->removePixmap(mask->id);
    screen.setCursor(cursor);
    assert(cursorShown && currentCursor == reinterpret_cast<SDL_Cursor*>(900));
    assert(cursorHotX == 8 && cursorHotY == 1 && cursorPixels.size() == 18);
    for (unsigned i = 0; i < 18; ++i) {
        U32 expected = i == 1 ? 0xff0000ff : (i == 0 || i == 7 || i == 8 || i == 10) ? 0xffff8000 : 0;
        assert(cursorPixels[i] == expected);
    }
    int created = colorCursorCount;
    screen.setCursor(cursor);
    assert(colorCursorCount == created); // cached, including the hotspot
    fg = {}; bg = {};
    screen.setCursor(std::make_shared<XCursor>(source, nullptr, fg, bg, 0, 0));
    for (U32 pixel : cursorPixels) assert(pixel == 0xff000000); // black is visible, None mask is opaque
    assert(cursorShown);
    screen.setCursor(std::make_shared<XCursor>(source, source, fg, bg, 0, 0)); // no double lock
    assert(cursorPixels[0] == 0xff000000 && cursorPixels[1] == 0);
    memset(mask->getData(), 0, mask->getDataSize());
    auto empty = std::make_shared<XCursor>(source, mask, fg, bg, 0, 0);
    screen.setCursor(empty);
    assert(!cursorShown);
    screen.setCursor(empty);
    assert(!cursorShown);
    KSystem::disableHideCursor = true;
    screen.setCursor(std::make_shared<XCursor>(source, mask, fg, bg, 0, 0));
    assert(cursorShown && currentCursor == SDL_GetDefaultCursor());
    KSystem::disableHideCursor = false;
    KSystem::videoOption = VIDEO_NO_WINDOW;
    puts("Monochrome cursor colors, transparency, hotspot, padding and caching passed");
}

static void testFreshPlaybackFrame(KNativeScreenSDL& screen) {
    // A menu can close between checkpoints while readback has no demand.
    // Playback must yield for a new GL frame instead of matching that old menu.
    assert(!Player::instance);
    Player player;
    player.version = B("3");
    Player::instance = &player;
    ScreenCapture::reset();
    ScreenCapture::enabled = true;
    U32 oldPixels[4] = {0x00ff0000, 0x00ff0000, 0x00ff0000, 0x00ff0000};
    U32 newPixels[4] = {0x0000ff00, 0x0000ff00, 0x0000ff00, 0x0000ff00};
    U32 captured[4] = {};
    ScreenCapture::setGlFrame(901, 0, 0, 2, 2, (U8*)oldPixels);
    auto capture = [&] {
        return screen.partialScreenShot(B(""), 0, 0, 2, 2, (U8*)captured, sizeof(captured));
    };
    // A game can leave a static menu on screen until the next input. If no
    // swap has superseded its readback, that frame is still current.
    assert(capture());
    assert(!ScreenCapture::onGlSwap()); // A later present was not read back.
    assert(!capture());
    assert(!capture()); // Polling alone cannot make the cached frame fresh.
    SDL_Delay(20);
    assert(ScreenCapture::onGlSwap());
    ScreenCapture::setGlFrame(901, 0, 0, 2, 2, (U8*)newPixels);
    assert(capture());
    for (U32 pixel : captured) assert(pixel == 0xff00ff00);
    assert(capture()); // No extra swap is needed to inspect a static frame.
    // Keep drawing after satisfying a readback request. A delayed consumer
    // must be able to consume that completed request instead of perpetually
    // chasing the most recent swap of a continuously rendering game.
    assert(!ScreenCapture::onGlSwap());
    assert(!capture());
    SDL_Delay(20);
    U64 readSequence = 0;
    assert(ScreenCapture::onGlSwap(&readSequence));
    ScreenCapture::setGlFrame(901, 0, 0, 2, 2, (U8*)newPixels, false, readSequence);
    assert(!ScreenCapture::onGlSwap());
    assert(capture());
    // An identical newly read frame is fresh too; changed pixels are not required.
    assert(!ScreenCapture::onGlSwap());
    assert(!capture());
    SDL_Delay(20);
    assert(ScreenCapture::onGlSwap());
    ScreenCapture::setGlFrame(901, 0, 0, 2, 2, (U8*)newPixels);
    assert(capture());
    // Snapshot consumers can still obtain the latest completed frame immediately.
    Player::instance = nullptr;
    assert(capture());
    ScreenCapture::enabled = false;
    ScreenCapture::reset();
    puts("Playback waits for fresh GL readback; unchanged frames and snapshots passed");
}

static void testScreenshotRecovery(KNativeScreenSDL& screen) {
    // An overdue recovery click must not invalidate a screenshot that matches.
    // Use the real recorder, comparison worker and software desktop pixels.
    auto folder = std::filesystem::temp_directory_path() /
        ("boxedwine-recorder-recovery-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    assert(std::filesystem::create_directory(folder));
    assert(!Player::instance);
    Player referencePlayer;
    referencePlayer.version = B("3");
    Player::instance = &referencePlayer;
    auto draw = [&](U32 color) {
        U32 pixels[4] = {color, color, color, color};
        screen.clear();
        screen.putBitsOnWnd(901, (U8*)pixels, 32, 8, 7, 9, 2, 2, nullptr, true);
    };
    draw(0x00123456);
    assert(screen.partialScreenShot(BString::copy((folder / "matched.bmp").string().c_str()), 7, 9, 2, 2, nullptr, 0));
    draw(0x00fedcba);
    assert(screen.partialScreenShot(BString::copy((folder / "recovered.bmp").string().c_str()), 7, 9, 2, 2, nullptr, 0));
    draw(0x00123456);
    Player::instance = nullptr;
    {
        std::ofstream script(folder / "script.txt");
        script << "VERSION=3\nPRESSDURATION=1\nWHILEWAITING=1,LBUTTON,20,20\n"
               << "SCREENSHOT=7,9,2,2,matched.bmp\nWAIT=1\n"
               << "WHILEWAITING=1,LBUTTON,20,20\n"
               << "SCREENSHOT=7,9,2,2,recovered.bmp\nWAIT=1\n"
               << "WHILEWAITING=1,LBUTTON,20,20\n"
               << "SCREENSHOT=7,9,2,2,recovered.bmp\nWAIT=1\n"
               << "WHILEWAITING=1,LBUTTON,20,20\n"
               << "SCREENSHOT=7,9,2,2,matched.bmp\nWHILEWAITING=0\n"
               << "TIMEOUT=60\nPRESSDURATION=1\nMODIFIERS=0\nMOVETO=73,79\nWAIT=99\n";
    }
    assert(Player::start(BString::copy(folder.string().c_str())));
    auto& player = *Player::instance;
    auto step = [&] {
        player.lastCommandTime = 0; // Avoid unrelated pacing between commands.
        player.lastScreenRead = 0;
        player.runSlice();
        SDL_Delay(2);
    };
    auto until = [&](auto predicate) {
        U32 deadline = SDL_GetTicks() + 5000;
        while (!predicate() && SDL_GetTicks() < deadline) step();
        assert(predicate());
    };
    until([&] { return player.nextCommand == "SCREENSHOT"; });
    SDL_Delay(1100); // Make the recovery timer due before the matching capture.
    step();
    assert(!(player.currentInputModifiers & NATIVE_LEFT_BUTTON_MASK));
    until([&] { return player.nextCommand == "WAIT"; });
    assert(!(player.currentInputModifiers & NATIVE_LEFT_BUTTON_MASK));
    until([&] { return player.nextCommand == "SCREENSHOT"; });
    SDL_Delay(1100);
    until([&] { return (player.currentInputModifiers & NATIVE_LEFT_BUTTON_MASK) != 0; });
    // Failed comparisons must still permit recovery, including its release.
    draw(0x00fedcba);
    until([&] { return player.nextCommand == "WAIT"; });
    assert(!(player.currentInputModifiers & NATIVE_LEFT_BUTTON_MASK));
    until([&] { return player.nextCommand == "SCREENSHOT"; });
    // A missing first frame must still allow startup/menu recovery input.
    U8* savedBuffer = screen.recordBuffer;
    screen.recordBuffer = nullptr;
    assert(!screen.renderer);
    SDL_Delay(1100);
    until([&] { return (player.currentInputModifiers & NATIVE_LEFT_BUTTON_MASK) != 0; });
    screen.recordBuffer = savedBuffer;
    until([&] { return player.nextCommand == "WAIT"; });
    assert(!(player.currentInputModifiers & NATIVE_LEFT_BUTTON_MASK));
    // A GL readback in flight is not a failed comparison. Even overdue
    // recovery must wait for its result before changing the guest's menu.
    ScreenCapture::reset();
    ScreenCapture::enabled = true;
    ScreenCapture::beginComposite(16, 16);
    ScreenCapture::endComposite();
    U32 oldGl[4] = {0x00fedcba, 0x00fedcba, 0x00fedcba, 0x00fedcba};
    U32 newGl[4] = {0x00123456, 0x00123456, 0x00123456, 0x00123456};
    ScreenCapture::setGlFrame(901, 7, 9, 2, 2, (U8*)oldGl);
    until([&] { return player.nextCommand == "SCREENSHOT"; });
    SDL_Delay(1100);
    assert(!ScreenCapture::onGlSwap());
    for (unsigned poll = 0; poll < 10; ++poll) {
        step();
        assert(!(player.currentInputModifiers & NATIVE_LEFT_BUTTON_MASK));
    }
    // A renderer that goes idle cannot complete another swap until input.
    // Still refuse its stale pixels, but let bounded recovery resume it.
    SDL_Delay(1100);
    step();
    step();
    assert(player.currentInputModifiers & NATIVE_LEFT_BUTTON_MASK);
    ScreenCapture::setGlFrame(901, 7, 9, 2, 2, (U8*)newGl);
    until([&] { return player.nextCommand == "WHILEWAITING"; });
    assert(!(player.currentInputModifiers & NATIVE_LEFT_BUTTON_MASK));
    ScreenCapture::enabled = false;
    ScreenCapture::reset();
    // Settings after a successful image must not cancel its input settling
    // delay. Exercise the real capture-to-input path without skipping pacing.
    auto input = KNativeSystem::getCurrentInput();
    int beforeX, beforeY, afterX, afterY;
    input->getMousePos(&beforeX, &beforeY);
    U32 settleCheckUntil = SDL_GetTicks() + 250;
    while (SDL_GetTicks() < settleCheckUntil) {
        player.runSlice();
        SDL_Delay(2);
    }
    input->getMousePos(&afterX, &afterY);
    assert(beforeX == afterX && beforeY == afterY);
    // Once pacing is explicitly advanced, the recorded move still executes.
    until([&] { return player.nextCommand == "WAIT"; });
    input->getMousePos(&afterX, &afterY);
    assert(beforeX != afterX || beforeY != afterY);
    player.quit();
    delete Player::instance;
    Player::instance = nullptr;
    for (const char* name : {"script.txt", "matched.bmp", "recovered.bmp"}) std::filesystem::remove(folder / name);
    std::filesystem::remove(folder);
    puts("Screenshot matching, overdue recovery and balanced release passed");
}

int main() {
    assert(SDL_Init(SDL_INIT_EVENTS));
#if defined(__linux__) && defined(BOXEDWINE_NATIVE_RUNTIME)
    assert(KNativeSystem::init(VIDEO_NO_WINDOW, false));
#endif
    KSystem::videoOption = VIDEO_NO_WINDOW;
    KNativeSystem::initWindow(800, 600, 32, 100, 100, B("nearest"), 0, 0);
    auto& input = *std::static_pointer_cast<KNativeInputSDL>(KNativeSystem::getCurrentInput());
    extern bool doMainLoop();
    doMainLoop(); // Mark this thread as SDL's owner; no guest threads are running.
    focused = window(1);
    // Requests from a guest worker must return before the SDL thread runs.
    std::thread worker([&] { input.setMouseConfinement(true); });
    worker.join();
    assert(!grabbed);
    assert(input.processEvents());
    assert(grabbed == window(1));
    focused = nullptr;
    focus(input, 1, false);
    assert(!grabbed);
    focused = window(1);
    focus(input, 1, true);
    assert(grabbed == window(1));
    // Switching from the screen window to a GL window transfers the grab.
    focused = window(2);
    focus(input, 2, true);
    assert(grabbed == window(2));
    focus(input, 1, false); // A late event for the old window must not release it.
    assert(grabbed == window(2));
    input.setMouseConfinement(false);
    input.processEvents();
    assert(!grabbed);
    focus(input, 2, true);
    assert(!grabbed);
    // A grab requested while unfocused only applies when focus returns.
    focused = nullptr;
    input.setMouseConfinement(true);
    input.processEvents();
    assert(!grabbed);
    focused = window(2);
    focus(input, 2, true);
    assert(grabbed == window(2));
    // Destruction of an old host window must not leave a dangling pointer.
    alive[2] = false;
    grabbed = nullptr;
    focused = window(3);
    focus(input, 3, true);
    assert(grabbed == window(3));
    // An ungrab queued before focus returns prevents re-confinement.
    focused = nullptr;
    focus(input, 3, false);
    input.setMouseConfinement(false);
    focused = window(3);
    focus(input, 3, true);
    input.processEvents();
    assert(!grabbed);
    // Gameplay: the guest captures a hidden cursor with no confine_to.
    XServer* server = XServer::getServer();
    server->grabbedConfinedId = 0;
    server->isGrabbed = true;
    server->setMouseCursorVisible(true);
    input.processEvents();
    assert(!grabbed);
    server->setMouseCursorVisible(false);
    input.processEvents();
    assert(grabbed == window(3));
    focused = nullptr;
    focus(input, 3, false);
    input.processEvents();
    assert(!grabbed);
    focused = window(3);
    focus(input, 3, true);
    assert(grabbed == window(3));
    server->setMouseCursorVisible(true);
    input.processEvents();
    assert(!grabbed);
    server->isGrabbed = false;
    // SDL relative mode must grab even without any guest confinement request.
    input.relativeMouseWindowId = true;
    input.updateMouseConfinement(focused);
    assert(grabbed == window(3));
    focused = nullptr;
    focus(input, 3, false);
    assert(!grabbed);
    focused = window(3);
    focus(input, 3, true);
    assert(grabbed == window(3));
    input.relativeMouseWindowId = false;
    input.updateMouseConfinement(focused);
    assert(!grabbed);
    auto& screen = *std::static_pointer_cast<KNativeScreenSDL>(KNativeSystem::getScreen());
    screen.window = window(3);
    // Ctrl+Alt+G releases both relative mode and the grab, preserving the app title.
    server->isGrabbed = true;
    server->grabbedConfinedId = 0;
    server->setMouseCursorVisible(false);
    input.setCursor(nullptr);
    input.updateMouseConfinement(focused);
    assert(titles[3] == "Alice Gameplay");
    input.relativeMouseWindowId = true;
    relativeMode = true;
    SDL_Event shortcut = {};
    shortcut.type = SDL_EVENT_KEY_DOWN;
    shortcut.key.key = SDLK_G;
    // Ordinary game keys and other shortcuts must still reach the guest.
    const int otherModifiers[] = {SDL_KMOD_NONE, SDL_KMOD_LCTRL, SDL_KMOD_LALT,
        SDL_KMOD_LCTRL | SDL_KMOD_LALT | SDL_KMOD_LSHIFT, SDL_KMOD_LCTRL | SDL_KMOD_LALT | SDL_KMOD_LGUI};
    for (int modifiers : otherModifiers) {
        shortcut.key.mod = modifiers;
        assert(!input.handleMouseCaptureEvent(&shortcut));
        assert(!input.isMouseCaptureReleased() && grabbed == window(3));
    }
    shortcut.key.key = SDLK_F10;
    shortcut.key.mod = SDL_KMOD_LCTRL;
    assert(!input.handleMouseCaptureEvent(&shortcut));
    shortcut.key.key = SDLK_G;
    shortcut.key.mod = SDL_KMOD_LCTRL | SDL_KMOD_LALT;
    // Queue a guest warp before releasing; it must be suppressed even if its
    // SDL callback runs after the shortcut. The caller waits for completion.
    std::thread pendingWarp([&] { input.setMousePos(100, 200); });
    extern U32 sdlCustomEvent;
    for (int i = 0; i < 1000 && !SDL_HasEvent(sdlCustomEvent); ++i) SDL_Delay(1);
    assert(SDL_HasEvent(sdlCustomEvent));
    assert(input.handleMouseCaptureEvent(&shortcut));
    input.processEvents();
    pendingWarp.join();
    assert(warpCount == 0);
    assert(SDL_GetHintBoolean(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, false));
    assert(input.isMouseCaptureReleased() && !grabbed && relativeMode == false);
    assert(cursorShown == true);
    assert(titles[3] == "Alice Gameplay");
    shortcut.key.repeat = 1;
    shortcut.key.mod = SDL_KMOD_NONE; // Modifiers may be released before G.
    assert(input.handleMouseCaptureEvent(&shortcut));
    assert(input.isMouseCaptureReleased());
    shortcut.type = SDL_EVENT_KEY_UP;
    shortcut.key.mod = SDL_KMOD_NONE;
    assert(input.handleMouseCaptureEvent(&shortcut));
    // Repeated game grabs/warps and focus changes cannot undo a manual release.
    input.setMouseConfinement(true);
    input.setMousePos(123, 234);
    input.processEvents();
    int x, y;
    input.getMousePos(&x, &y);
    assert(x == 123 && y == 234 && !grabbed);
    KNativeSystem::warpMouse(10, 20);
    screen.warpMouse(30, 40);
    assert(warpCount == 0);
    focused = nullptr;
    focus(input, 3, false);
    assert(titles[3] == "Alice Gameplay");
    focused = window(3);
    focus(input, 3, true);
    input.processEvents();
    assert(!grabbed && titles[3] == "Alice Gameplay");
    input.setCursor(nullptr); // The guest cannot hide the released desktop cursor.
    assert(cursorShown == true);
    SDL_Event motion = {};
    motion.type = SDL_EVENT_MOUSE_MOTION;
    assert(input.handleMouseCaptureEvent(&motion));
    motion.type = SDL_EVENT_MOUSE_WHEEL;
    assert(input.handleMouseCaptureEvent(&motion));
    // Consume both halves of the recapture click, including polled button state.
    SDL_Event click = {};
    click.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    click.button.windowID = 3;
    click.button.button = SDL_BUTTON_LEFT;
    physicalButtons = SDL_BUTTON_LMASK;
    assert(input.handleMouseCaptureEvent(&click));
    assert(!input.isMouseCaptureReleased() && grabbed == window(3));
    assert(warpCount == 1);
    assert(!SDL_GetHintBoolean(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, false));
    assert(cursorShown == false);
    assert(!(input.getInputModifiers() & NATIVE_LEFT_BUTTON_MASK));
    click.type = SDL_EVENT_MOUSE_BUTTON_UP;
    physicalButtons = 0;
    assert(input.handleMouseCaptureEvent(&click));
    assert(input.swallowedMouseButtons == 0);
    // App/FPS title changes remain untouched while captured.
    titles[3] = "Alice - 60 FPS";
    input.processEvents();
    input.processEvents();
    assert(titles[3] == "Alice - 60 FPS");
    // Shortcut works with either side's modifiers and does not leak its G key-up.
    shortcut.type = SDL_EVENT_KEY_DOWN;
    shortcut.key.repeat = 0;
    shortcut.key.mod = SDL_KMOD_RCTRL | SDL_KMOD_RALT | SDL_KMOD_CAPS | SDL_KMOD_NUM;
    assert(input.handleMouseCaptureEvent(&shortcut));
    shortcut.type = SDL_EVENT_KEY_UP;
    assert(input.handleMouseCaptureEvent(&shortcut));
    shortcut.type = SDL_EVENT_KEY_DOWN;
    assert(input.handleMouseCaptureEvent(&shortcut));
    assert(!input.isMouseCaptureReleased() && grabbed);
    shortcut.type = SDL_EVENT_KEY_UP;
    assert(input.handleMouseCaptureEvent(&shortcut));
    server->isGrabbed = false;
    input.setMouseConfinement(false);
    input.processEvents();
    assert(!grabbed && titles[3] == "Alice - 60 FPS");
    shortcut.type = SDL_EVENT_KEY_DOWN;
    assert(!input.handleMouseCaptureEvent(&shortcut)); // No capture to toggle.
    // Entering the status bar releases capture with SDL's position below the
    // guest. Recapture must warp inside the guest, or the bar immediately
    // releases capture again and every subsequent guest click repeats the loop.
    physicalY = 615;
    input.setMouseCaptureReleased(true);
    input.getMousePos(&x, &y);
    assert(x == 400 && y == 599);
    click.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    assert(input.handleMouseCaptureEvent(&click));
    assert(!input.isMouseCaptureReleased() && warpX == 400 && warpY == 599);
    click.type = SDL_EVENT_MOUSE_BUTTON_UP;
    assert(input.handleMouseCaptureEvent(&click));
    assert(!input.isMouseCaptureReleased() && input.swallowedMouseButtons == 0);
    physicalY = 300;
    // Normal desktop apps only suspend input over host UI. Moving back resumes
    // at the actual pointer position: no capture hint, extra click, or warp.
    input.setCursor(reinterpret_cast<SDL_Cursor*>(2));
    int previousWarps = warpCount;
    for (U32 eventType : {SDL_EVENT_MOUSE_MOTION, SDL_EVENT_MOUSE_BUTTON_DOWN}) {
        input.releaseMouseForHostUi();
        assert(input.isMouseCaptureReleased() && input.hostUiMouseReleased && !grabbed);
        assert(titles[3] == "Alice - 60 FPS" && currentCursor == SDL_GetDefaultCursor());
        // Typing while the pointer is over the bar must not move the pointer
        // or intercept the desktop app's Ctrl+Alt+G shortcut.
        assert(!input.handleMouseCaptureEvent(&shortcut));
        assert(input.isMouseCaptureReleased() && input.hostUiMouseReleased && !input.captureShortcutDown);
        focused = nullptr;
        SDL_Event enter = {};
        enter.type = SDL_EVENT_MOUSE_MOTION;
        enter.window.windowID = 3;
        assert(input.handleMouseCaptureEvent(&enter)); // A popup still owns focus.
        assert(input.isMouseCaptureReleased());
        focused = window(3);
        physicalX = 210; physicalY = 180;
        enter.type = eventType;
        if (eventType == SDL_EVENT_MOUSE_BUTTON_DOWN) enter.button.button = SDL_BUTTON_LEFT;
        assert(!input.handleMouseCaptureEvent(&enter));
        assert(!input.isMouseCaptureReleased() && !input.hostUiMouseReleased && !grabbed);
        assert(warpCount == previousWarps && currentCursor == reinterpret_cast<SDL_Cursor*>(2));
        input.getMousePos(&x, &y);
        assert(x == 210 && y == 180 && titles[3] == "Alice - 60 FPS");
        if (eventType == SDL_EVENT_MOUSE_BUTTON_DOWN) {
            enter.type = SDL_EVENT_MOUSE_BUTTON_UP;
            assert(!input.handleMouseCaptureEvent(&enter));
        }
    }
    // Games that really lock the pointer still require an explicit recapture.
    input.setMouseConfinement(true);
    input.releaseMouseForHostUi();
    assert(input.isMouseCaptureReleased() && !input.hostUiMouseReleased && !grabbed);
    motion.type = SDL_EVENT_MOUSE_MOTION;
    motion.motion.windowID = 3;
    assert(input.handleMouseCaptureEvent(&motion));
    assert(input.isMouseCaptureReleased() && titles[3] == "Alice - 60 FPS");
    input.releaseMouseForHostUi(); // Repeated host events cannot change that policy.
    click.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    assert(input.handleMouseCaptureEvent(&click));
    assert(!input.isMouseCaptureReleased() && grabbed == window(3) && warpCount == previousWarps + 1);
    click.type = SDL_EVENT_MOUSE_BUTTON_UP;
    assert(input.handleMouseCaptureEvent(&click));
    input.setMouseConfinement(false);
    physicalX = 400; physicalY = 300;
    testMappedWindowFocus();
    testMouseLookScaling(input);
    testBrowserRelativeMotion();
    testNativeRelativeMotion(input);
    testUngrabbedMouseLook(input);
    testInheritedCursorVisibility(input);
    testPixmapCursors(screen);
    testBrowserMouseEvents();
    testHiddenDesktopCapture(screen);
    testFreshPlaybackFrame(screen);
    testScreenshotRecovery(screen);
    screen.window = nullptr; // Do not destroy the fake host window.
    SDL_Quit();
    puts("Mouse confinement lifecycle checks passed");
}
