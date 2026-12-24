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
#include "sdlStatusBar.h"
#include "../../source/ui/mainui.h"
#include "../../source/sdl/startupArgs.h"

#include <SDL.h>
#include "sdlcallback.h"
#include "knativeinputSDL.h"
#include "knativescreenSDL.h"
#include "knativesystem.h"
#include "kopengl.h"
#include "../../source/x11/x11.h"
#include "../../source/server/localserver.h"
#include "../../source/server/screencapture.h"
#if defined(BOXEDWINE_NATIVE_RUNTIME) && defined(__linux__)
#include "../../project/linux/nativeAppIdentity.h"
#endif
#ifdef BOXEDWINE_MSVC
#include "../windows/windowsAppIdentity.h"
#endif

#ifdef __APPLE__
#include "../mac/macCursor.h"
#endif

#if defined(__EMSCRIPTEN__)
#include <emscripten/html5.h>
#endif

#if defined(__EMSCRIPTEN__) && defined(BOXEDWINE_OPENGL_SDL)
#include <emscripten/emscripten.h>

#ifdef __EMSCRIPTEN_PTHREADS__
// bwCallHandlerCmd comes from boxedwine-multithreaded-helper.js.
EM_JS_DEPS(boxedwine_present_software_frame_deps, "$bwCallHandlerCmd");
#endif

// Sends a frame of canvas (RGBA) pixels to the page. Returns 0 without sending it if the
// page has not drawn the previous one yet.
EM_JS(int, boxedwinePresentSoftwareFrame, (const U32* pixels, int width, int height), {
    if (typeof document !== 'undefined') {
        // The page draws the frame before this returns, so it reads it in place. A new
        // frame sized buffer each time stalls the browser for a full garbage collection
        // every second or so, long enough to break up audio.
        Module.boxedwinePresentSoftwareFrame(width, height, HEAPU8.buffer, null, pixels);
        return 1;
    }
    var presentState = Module.__boxedwineSoftwarePresentState;
    if (!presentState) {
        presentState = Module.__boxedwineSoftwarePresentState = new Int32Array(new SharedArrayBuffer(4));
    }
    if (Atomics.compareExchange(presentState, 0, 0, 1) !== 0) {
        return 0;
    }
    var frame = HEAPU8.slice(pixels, pixels + width * height * 4).buffer; // transferred to the main thread
    postMessage({
        cmd: bwCallHandlerCmd,
        handler: 'boxedwinePresentSoftwareFrame',
        args: [width, height, frame, presentState, 0]
    }, [frame]);
    return 1;
});

// Canvas pixels are R, G, B, A bytes; guest pixels are 0x00RRGGBB.
static inline U32 toCanvasPixel(U32 pixel) {
    return 0xff000000 | ((pixel & 0xff) << 16) | (pixel & 0xff00) | ((pixel >> 16) & 0xff);
}

// These loops are simple enough for the compiler to vectorize in SIMD builds.
static void convertRow32(U32* __restrict dst, const U32* __restrict src, U32 count) {
    for (U32 i = 0; i < count; i++) {
        dst[i] = toCanvasPixel(src[i]);
    }
}

static void convertRow16(U32* __restrict dst, const U16* __restrict src, U32 count) {
    for (U32 i = 0; i < count; i++) {
        U32 pixel = src[i];
        // Exactly c * 255 / 31 for red and blue and c * 255 / 63 for green.
        U32 r = ((pixel >> 11) * 1053) >> 7;
        U32 g = (((pixel >> 5) & 0x3f) * 259 + 3) >> 6;
        U32 b = ((pixel & 0x1f) * 1053) >> 7;
        dst[i] = 0xff000000 | (b << 16) | (g << 8) | r;
    }
}

static void convertRow8(U32* __restrict dst, const U8* __restrict src, U32 count, const U32* __restrict colors) {
    for (U32 i = 0; i < count; i++) {
        dst[i] = colors[src[i]];
    }
}
#endif

#if defined(__EMSCRIPTEN__)
static void ensureEmscriptenCanvasSize(U32 width, U32 height) {
    int currentWidth = 0;
    int currentHeight = 0;
    if (emscripten_get_canvas_element_size("#canvas", &currentWidth, &currentHeight) != EMSCRIPTEN_RESULT_SUCCESS
            || currentWidth != (int)width || currentHeight != (int)height) {
        emscripten_set_canvas_element_size("#canvas", width, height);
    }
}
#endif

#if defined(__EMSCRIPTEN__) && defined(BOXEDWINE_OPENGL_SDL)
EM_JS(void, boxedwineSetWebGLPresentSize, (int width, int height), {
    Module.__boxedwineWebGLPresentWidth = width;
    Module.__boxedwineWebGLPresentHeight = height;
});
#endif

#if defined(__EMSCRIPTEN__) && defined(BOXEDWINE_OPENGL_SDL)
static bool useEmscriptenSoftwareRenderer(bool skipRenderer) {
    return KSystem::videoOption != VIDEO_NO_WINDOW && !skipRenderer;
}
#endif

static bool skipHiddenRenderer(bool visible, bool showOnDraw) {
#if !defined(__EMSCRIPTEN__)
    // Hidden desktop frames are captured from the software composite. Submitting
    // them to an unused SDL GL/Metal drawable adds driver work (and can crash in
    // Intel's GL clear during game shutdown). Guest GL keeps its own drawable.
    if (KSystem::videoOption == VIDEO_HIDE_WINDOW) {
        return true;
    }
#endif
#if defined(__EMSCRIPTEN__) && defined(BOXEDWINE_OPENGL_SDL)
    KOpenGLPtr openGL = KNativeSystem::getOpenGL();
    // Threaded GL shares the browser presentation canvas with software frames.
    // A focus repaint must not resize it to the desktop while GL is displayed.
    if (openGL && openGL->isActive()) {
        return true;
    }
    // A cached GL surface can outlive its final context and leave GDI hidden.
    // Allow the next software frame to bring the desktop back in that case.
    return false;
#elif defined(__APPLE__)
    // SDL's Metal renderer can wait for a drawable when its window is hidden
    // behind a GL window. Wine flushes X11 while processing mouse input, so
    // submitting that hidden desktop can stall both input and the game thread.
    // Still render the first frame, which makes a new desktop visible.
    return !visible && !showOnDraw;
#else
    return false;
#endif
}

KNativeScreenSDL::KNativeScreenSDL(U32 cx, U32 cy, U32 bpp, int scaleX, int scaleY, const BString& scaleQuality, U32 fullScreen, U32 vsync) {
    input = std::make_shared<KNativeInputSDL>(cx, cy, scaleX, scaleY);
    this->bpp = bpp;
    this->scaleQuality = scaleQuality;
    this->fullScreen = fullScreen;
    windowedScaleX = scaleX;
    windowedScaleY = scaleY;
    this->vsync = vsync;

    this->defaultScreenWidth = cx;
    this->defaultScreenHeight = cy;
    this->defaultScreenBpp = bpp;

    recreateMainWindow();
}

KNativeScreenSDL::~KNativeScreenSDL() {
    destroyMainWindow();
#if defined(__EMSCRIPTEN__) && defined(BOXEDWINE_OPENGL_SDL)
    delete[] emscriptenSoftwareBuffer;
#endif
}

KNativeInputPtr KNativeScreenSDL::getInput() {
    return input;
}

void KNativeScreenSDL::windowedSize(SDL_Window* target, int& width, int& height) {
    if (target == window) {
        width = input->width * windowedScaleX / 100;
        height = input->height * windowedScaleY / 100;
    }
}

void KNativeScreenSDL::hostFullscreenChanged(SDL_Window* target, bool fullscreen) {
    if (target == window) {
        if (fullscreen && fullScreen == FULLSCREEN_NOTSET) {
            windowedScaleX = input->scaleX;
            windowedScaleY = input->scaleY;
        }
        input->scaleXOffset = input->scaleYOffset = 0;
        if (fullscreen) {
            int width, height;
            SDL_GetWindowSize(target, &width, &height);
            U32 scale = std::max(1u, std::min(width * 100 / input->width, height * 100 / input->height));
            input->scaleX = input->scaleY = scale;
            input->scaleXOffset = (width - input->width * scale / 100) / 2;
            input->scaleYOffset = (height - input->height * scale / 100) / 2;
        } else {
            input->scaleX = windowedScaleX;
            input->scaleY = windowedScaleY;
        }
    }
    fullScreen = fullscreen ? FULLSCREEN_ASPECT : FULLSCREEN_NOTSET;
    if (auto server = XServer::getServer(true)) {
        server->resetCapturedMouse();
        server->isDisplayDirty = true;
    }
}

void KNativeScreenSDL::setScreenSize(U32 cx, U32 cy) {
    if (!cx || !cy) {
        return;
    }
    input->setScreenSize(cx, cy);
#if defined(__EMSCRIPTEN__) && defined(BOXEDWINE_OPENGL_SDL)
    boxedwineSetWebGLPresentSize(cx, cy);
#endif

    // If full screen, then we just have to change the scale
    if (fullScreen != FULLSCREEN_NOTSET) {
        SDL_DisplayMode dm = {};
        if (SDL_GetDesktopDisplayMode(0, &dm) == 0 && dm.w > 0 && dm.h > 0) {
            input->scaleXOffset = 0;
            input->scaleYOffset = 0;
            if (fullScreen == FULLSCREEN_STRETCH) {
                input->scaleX = dm.w * 100 / cx;
                input->scaleY = dm.h * 100 / cy;
            } else if (fullScreen == FULLSCREEN_ASPECT) {
                input->scaleX = dm.w * 100 / cx;
                input->scaleY = dm.h * 100 / cy;
                if (input->scaleY > input->scaleX) {
                    input->scaleY = input->scaleX;
                    input->scaleYOffset = (dm.h - cy * input->scaleY / 100) / 2;
                } else if (input->scaleX > input->scaleY) {
                    input->scaleX = input->scaleY;
                    input->scaleXOffset = (dm.w - cx * input->scaleX / 100) / 2;
                }
            }
        }
    } else {
        if (input->scaleX != 100) {
            cx = cx * input->scaleX / 100;
            cy = cy * input->scaleY / 100;
        }
        if (window) {
            DISPATCH_MAIN_THREAD_BLOCK_THIS_BEGIN
                sdlStatusBarSetWindowSize(window, cx, cy);
            DISPATCH_MAIN_THREAD_BLOCK_END
        }
    }
}

U32 KNativeScreenSDL::screenWidth() {
    return input->width;
}

U32 KNativeScreenSDL::screenHeight() {
    return input->height;
}

U32 KNativeScreenSDL::screenBpp() {
    return this->bpp;
}

U32 KNativeScreenSDL::screenRate() {
    if (KSystem::videoOption == VIDEO_NO_WINDOW) {
        return 60;
    }
    SDL_DisplayMode DM;
    SDL_GetCurrentDisplayMode(0, &DM);
    return DM.refresh_rate;
}

void KNativeScreenSDL::setTitle(const BString& title) {
    if (window) {
        SDL_SetWindowTitle(window, title.c_str());
    }
}

void KNativeScreenSDL::getPos(S32& x, S32& y) {
    if (!window) {
        input->getLastMousePos(x, y);
    } else {
        SDL_GetWindowPosition(window, &x, &y);
    }
}

U32 KNativeScreenSDL::getLastUpdateTime() {
    return lastUpdateTime;
}

#ifdef __APPLE__
bool KNativeScreenSDL::confirmDesktopSwitch(U32 lastGL, U32 now) {
    // AppKit can stall the event loop while changing windows. Cinebench then
    // repaints its GDI window just before the next GL swap. Give that swap
    // time to arrive after the UI thread resumes, even after a long stall.
    if (!desktopSwitchPending || pendingGLTime != lastGL) {
        desktopSwitchPending = true;
        pendingGLTime = lastGL;
        desktopSwitchStart = now;
        return false;
    }
    // Further GDI repaints must not postpone a real switch indefinitely.
    return now - desktopSwitchStart >= 100;
}
#endif

void KNativeScreenSDL::showWindow(bool show) {
    // Headless runs have no SDL window or UI event loop to handle visibility.
    // X11 map/unmap must still update guest state without dispatching to it.
    if (KSystem::videoOption == VIDEO_NO_WINDOW) {
        return;
    }
    if (show && XServer::getServer(true)) {
        XServer::getServer()->setFakeFullScreenWindow(nullptr);
    }
    if (show == visible) {
        return;
    }
    if (!isMainthread()) {
        DISPATCH_MAIN_THREAD_BLOCK_THIS_BEGIN
            showWindow(show);
        DISPATCH_MAIN_THREAD_BLOCK_END
    } else {
        showOnDraw = false;
#ifdef __APPLE__
        desktopSwitchPending = false;
#endif
#if defined(__EMSCRIPTEN__) && !defined(BOXEDWINE_MULTI_THREADED) && defined(BOXEDWINE_OPENGL_SDL)
        // Single-threaded GL draws directly into #canvas. GDI uses a separate
        // 2D canvas so capability probes cannot corrupt SDL renderer state.
        EM_ASM({
            var canvas = document.getElementById('boxedwine-webgl-canvas-0');
            if (canvas) canvas.style.visibility = $0 ? 'visible' : 'hidden';
        }, show);
#endif
        if (!show) {
            sdlStatusBarShowWindow(window, false);
            visible = false;            
        } else {
#if defined(__EMSCRIPTEN__)
            ensureEmscriptenCanvasSize(screenWidth(), screenHeight());
#endif
            if (KSystem::videoOption == VIDEO_NORMAL) {
                sdlStatusBarShowWindow(window, true);
                sdlStatusBarRaiseWindow(window);
            }
            visible = true;
            if (KSystem::videoOption != VIDEO_NORMAL) {
                return;
            }
#if !defined(BOXEDWINE_DISABLE_UI) && !defined(__TEST) && defined(BOXEDWINE_UI_LAUNCH_IN_PROCESS)
            if (uiIsRunning()) {
                uiShutdown();
            }
#else
            if (!KSystem::showWindowTimestamp.isEmpty()) {
                BWriteFile file(KSystem::showWindowTimestamp);
                file.write("Showing Window");
            }
#ifdef __EMSCRIPTEN__
            // Emscripten buffers stdout until a newline. Wine can leave a cursor
            // escape pending, but the web player expects this marker on its own line.
            klog("\nShowing Window");
#else
            klog("Showing Window");
#endif
#endif
        }
    }
}

void KNativeScreenSDL::clear() {
#ifdef BOXEDWINE_SCREEN_CAPTURE
    ScreenCapture::beginComposite(screenWidth(), screenHeight());
#endif
#ifdef BOXEDWINE_RECORDER
    if (Recorder::instance) {
        BOXEDWINE_MUTEX_LOCK(drawingMutex);
    }
    if (Recorder::instance || Player::instance) {
        U32 size = screenWidth() * screenHeight() * 4;
        if (recordBufferSize < size) {
            delete[] recordBuffer;
            recordBuffer = new U8[size];
            recordBufferSize = size;
        }
        if (bpp == 32) {
            U32* pixel = (U32*)recordBuffer;
            U32 len = screenWidth() * screenHeight();
            for (U32 i = 0; i < len; i++, pixel++) {
                *pixel = 165 | (110 << 8) | (58 << 16) | (255 << 24);
            }
        } else {
            memset(recordBuffer, 0, recordBufferSize);
        }
    }
#endif
    if (KSystem::videoOption != VIDEO_NO_WINDOW && renderer && !skipHiddenRenderer(visible, showOnDraw)) {
        if (fullScreen == FULLSCREEN_ASPECT) {
            SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
            SDL_RenderClear(renderer);
            SDL_Rect desktop = {
                (int)input->scaleXOffset, (int)input->scaleYOffset,
                (int)(input->width * input->scaleX / 100),
                (int)(input->height * input->scaleY / 100)
            };
            SDL_SetRenderDrawColor(renderer, 58, 110, 165, 255);
            SDL_RenderFillRect(renderer, &desktop);
        } else {
            SDL_SetRenderDrawColor(renderer, 58, 110, 165, 255);
            SDL_RenderClear(renderer);
        }
    }
#if defined(__EMSCRIPTEN__) && defined(BOXEDWINE_OPENGL_SDL)
    const bool skipRenderer = skipHiddenRenderer(visible, showOnDraw);
    if (!renderer && !emscriptenSoftwareDisabled && useEmscriptenSoftwareRenderer(skipRenderer)) {
        // The guest can change the screen size from another thread, so the whole frame
        // uses the size read here.
        emscriptenSoftwareWidth = screenWidth();
        emscriptenSoftwareHeight = screenHeight();
        U32 count = emscriptenSoftwareWidth * emscriptenSoftwareHeight;
        if (emscriptenSoftwareBufferCount < count) {
            delete[] emscriptenSoftwareBuffer;
            emscriptenSoftwareBuffer = new U32[count];
            emscriptenSoftwareBufferCount = count;
        }
        std::fill_n(emscriptenSoftwareBuffer, count, toCanvasPixel((58 << 16) | (110 << 8) | 165));
        emscriptenSoftwareDirty = true;
    }
#endif
}

#if defined(__EMSCRIPTEN__) && defined(BOXEDWINE_OPENGL_SDL)
// Converts the visible part of the window straight into the canvas frame. This costs
// about as much as copying cached pixels, so there is no cached copy of the window.
void KNativeScreenSDL::composeSoftwareWindow(const U8* bits, U32 bitsPerPixel, U32 srcPitch, S32 dstX, S32 dstY, U32 width, U32 height, const U32* palette) {
    if (renderer || emscriptenSoftwareDisabled || !emscriptenSoftwareBuffer || !useEmscriptenSoftwareRenderer(skipHiddenRenderer(visible, showOnDraw))) {
        return;
    }
    ensureEmscriptenCanvasSize(emscriptenSoftwareWidth, emscriptenSoftwareHeight);
    lastUpdateTime = KSystem::getMilliesSinceStart();

    S32 left = std::max(dstX, 0);
    S32 top = std::max(dstY, 0);
    S32 right = std::min(dstX + (S32)width, (S32)emscriptenSoftwareWidth);
    S32 bottom = std::min(dstY + (S32)height, (S32)emscriptenSoftwareHeight);
    if (!bits || left >= right || top >= bottom) {
        return;
    }
    U32 colors[256];
    if (bitsPerPixel == 8) {
        if (!palette) {
            return;
        }
        convertRow32(colors, palette, 256);
    }
    U32 count = right - left;
    for (S32 y = top; y < bottom; y++) {
        U32* dst = emscriptenSoftwareBuffer + y * emscriptenSoftwareWidth + left;
        const U8* src = bits + (y - dstY) * srcPitch + (left - dstX) * (bitsPerPixel / 8);
        if (bitsPerPixel == 8) {
            convertRow8(dst, src, count, colors);
        } else if (bitsPerPixel == 16) {
            convertRow16(dst, (const U16*)src, count);
        } else if (bitsPerPixel == 32) {
            convertRow32(dst, (const U32*)src, count);
        }
    }
    emscriptenSoftwareDirty = true;
}
#endif

void KNativeScreenSDL::putBitsOnWnd(U32 id, U8* bits, U32 bitsPerPixel, U32 srcPitch, S32 dstX, S32 dstY, U32 width, U32 height, U32* palette, bool isDirty) {
    if (!bitsPerPixel || !srcPitch) {
        return;
    }
#if defined(__EMSCRIPTEN__) && defined(BOXEDWINE_OPENGL_SDL)
    composeSoftwareWindow(bits, bitsPerPixel, srcPitch, dstX, dstY, width, height, palette);
#if !defined(BOXEDWINE_RECORDER) && !defined(BOXEDWINE_SCREEN_CAPTURE)
    return; // the rest is for SDL textures and captures
#endif
#endif
    U8* srcBits = bits;
    U32 originalSrcPitch = srcPitch;
    WndCachePtr wnd;
    
    {
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(wndCacheMutex);
        wnd = wndCache.get(id);
        if (!wnd) {
            wnd = std::make_shared<WndCache>();
            wndCache.set(id, wnd);
        }
    }

    U32 bpp = 32;
    U32 dstPitch = (width * ((bpp + 7) / 8) + 3) & ~3;

    const bool skipRenderer = skipHiddenRenderer(visible, showOnDraw);
    if (!skipRenderer && wnd->sdlTexture && (wnd->sdlTextureHeight != height || wnd->sdlTextureWidth != width)) {
        SDL_DestroyTexture(wnd->sdlTexture);
        wnd->sdlTexture = nullptr;
        isDirty = true;
    }
    // XWindow clears its dirty flag after drawing, including hidden frames.
    // Retain the pending upload until this renderer can display it again.
    if (isDirty) {
        wnd->sdlTextureDirty = true;
    }
#if defined(__EMSCRIPTEN__) && defined(BOXEDWINE_OPENGL_SDL)
    if (isDirty && !skipRenderer) {
#else
    // Native GDI updates still drive the switch back from GL, even while the
    // desktop is hidden. Only its renderer submissions are suppressed.
    if (isDirty) {
#endif
        lastUpdateTime = KSystem::getMilliesSinceStart();
    }
#if defined(__EMSCRIPTEN__)
    if (!skipRenderer) {
        ensureEmscriptenCanvasSize(screenWidth(), screenHeight());
    }
#endif
    if (!wnd->sdlTexture) {
        if (KSystem::videoOption != VIDEO_NO_WINDOW && !skipRenderer && ensureRenderer()) {
            wnd->sdlTexture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, width, height);
            wnd->sdlTextureDirty = true;
        }
        wnd->sdlTextureHeight = height;
        wnd->sdlTextureWidth = width;
    }
    if (bitsPerPixel == 8 && (isDirty || !wnd->bits)) {
        wnd->ensureSize(dstPitch * height);
        for (U32 y = 0; y < height; y++) {
            U8* srcLine = bits + srcPitch * y;
            U32* dstLine = (U32*)(wnd->bits + dstPitch * y);
            for (U32 x = 0; x < width; x++, dstLine++, srcLine++) {
                *dstLine = palette[*srcLine];
            }
        }
        bits = wnd->bits;
    } else if (bitsPerPixel == 8 && wnd->bits) {
        bits = wnd->bits;
    } else if (bitsPerPixel == 16 && (isDirty || !wnd->bits)) {
        wnd->ensureSize(dstPitch * height);
        for (U32 y = 0; y < height; y++) {
            U16* srcLine = (U16*)(bits + srcPitch * y);
            U32* dstLine = (U32*)(wnd->bits + dstPitch * y);
            for (U32 x = 0; x < width; x++, dstLine++, srcLine++) {
                U32 r = (*srcLine & 0xF800) >> 11;
                U32 g = (*srcLine & 0x07E0) >> 5;
                U32 b = *srcLine & 0x001F;

                r = (r * 255) / 31;
                g = (g * 255) / 63;
                b = (b * 255) / 31;
                *dstLine = (r << 16) | (g << 8) | b;
            }
        }
        bits = wnd->bits;
    } else if (bitsPerPixel == 16 && wnd->bits) {
        bits = wnd->bits;
    }
#ifdef BOXEDWINE_SCREEN_CAPTURE
    // 8 and 16 bit windows were converted to 32 bit above.
    ScreenCapture::blit(bits, (bitsPerPixel == 8 || bitsPerPixel == 16) ? dstPitch : originalSrcPitch, dstX, dstY, width, height);
#endif
#ifdef BOXEDWINE_RECORDER
    if ((Recorder::instance || Player::instance) && screenBpp() > 8) {
        int wndWidth = width;
        int wndHeight = height;
        S32 top = dstY;
        S32 left = dstX;
        S32 srcTopAdjust = 0;
        S32 srcLeftAdjust = 0;
        S32 bytesPerPixel = (this->bpp + 7) / 8;
        S32 recorderPitch = (screenWidth() * ((this->bpp + 7) / 8) + 3) & ~3;
        U8* recorderBits = bits;
        S32 sourcePitch = dstPitch;

        if (bitsPerPixel == this->bpp) {
            recorderBits = srcBits;
            sourcePitch = originalSrcPitch;
        }

        if (top < 0) {
            // Version 2 reference images include the old unclipped source rows.
            // New recordings and version 3 playback use the visible source rows.
            if (Recorder::instance || (Player::instance && Player::instance->version != "2")) {
                srcTopAdjust = -top;
            }
            wndHeight += top;
            top = 0;
        }
        if (top >= (S32)screenHeight()) {
            return;
        }
        if (left >= (S32)screenWidth()) {
            return;
        }
        if (left < 0) {
            srcLeftAdjust = -left;
            // Skip hidden pixels in both the source offset and copy width.
            // Otherwise the last row reads past the window's pixel buffer.
            wndWidth += left;
            left = 0;
        }
        if (top + wndHeight > (S32)screenHeight()) {
            wndHeight = screenHeight() - top;
        }

        if (left + wndWidth > (S32)screenWidth()) {
            wndWidth = screenWidth() - left;
        }
        if (wndWidth <= 0 || wndHeight <= 0) {
            return;
        }
        // Row strides include padding; a clipped rectangle's copy does not.
        int copyPitch = wndWidth * bytesPerPixel;
        for (int y = 0; y < wndHeight; y++) {
            S32 offset = recorderPitch * (y + top) + (left * bytesPerPixel);
            if (offset<0 || offset + copyPitch>(S32)recordBufferSize || copyPitch < 0) {
                kpanic("script recorder overwrote memory when copying screen");
            }
            memcpy(recordBuffer + offset, recorderBits + sourcePitch * (y + srcTopAdjust) + (srcLeftAdjust * bytesPerPixel), copyPitch);
        }
    }    
#endif     

    if (KSystem::videoOption != VIDEO_NO_WINDOW && renderer && wnd->sdlTexture && !skipRenderer) {
        if (wnd->sdlTextureDirty && SDL_UpdateTexture(wnd->sdlTexture, nullptr, bits, dstPitch) == 0) {
            wnd->sdlTextureDirty = false;
        }

        SDL_Rect dstrect;
        dstrect.x = dstX * (int)input->scaleX / 100 + input->scaleXOffset;
        dstrect.y = dstY * (int)input->scaleY / 100 + input->scaleYOffset;
        dstrect.w = wnd->sdlTextureWidth * (int)input->scaleX / 100;
        dstrect.h = wnd->sdlTextureHeight * (int)input->scaleY / 100;
        SDL_RenderCopy(renderer, wnd->sdlTexture, nullptr, &dstrect);
    }
}

void KNativeScreenSDL::present() {
#ifdef BOXEDWINE_SCREEN_CAPTURE
    ScreenCapture::endComposite();
#endif
    const bool skipRenderer = skipHiddenRenderer(visible, showOnDraw);
#if !defined(__EMSCRIPTEN__)
    if (KSystem::videoOption == VIDEO_HIDE_WINDOW) {
        // Keep logical visibility and frame notifications even without a host
        // presentation, so GDI/GL transitions behave as they do with a window.
        if (showOnDraw) {
            showWindow(true);
        }
        presented = true;
    }
#endif
    if (KSystem::videoOption != VIDEO_NO_WINDOW && renderer && !skipRenderer) {
        if (showOnDraw) {
            showWindow(true);
        }
        SDL_RenderPresent(renderer);
        presented = true;
    }
#if defined(__EMSCRIPTEN__) && defined(BOXEDWINE_OPENGL_SDL)
    if (!renderer && !emscriptenSoftwareDisabled && useEmscriptenSoftwareRenderer(skipRenderer) && emscriptenSoftwareBuffer) {
        if (showOnDraw || !visible) {
            KOpenGLPtr openGL = KNativeSystem::getOpenGL();
            if (openGL && !openGL->isActive()) {
                openGL->hideCurrentWindow();
            }
            showWindow(true);
        }
        if (emscriptenSoftwareDirty) {
            emscriptenSoftwareShown = boxedwinePresentSoftwareFrame(emscriptenSoftwareBuffer, emscriptenSoftwareWidth, emscriptenSoftwareHeight) != 0;
            if (!emscriptenSoftwareShown) {
                // Draw again soon, or the last frame of a burst might never be seen.
                if (XServer* server = XServer::getServer(true)) server->isDisplayDirty = true;
            }
            emscriptenSoftwareDirty = false;
            presented = true;
        }
    }
#endif
#ifdef BOXEDWINE_RECORDER
    if (Recorder::instance) {
        BOXEDWINE_MUTEX_UNLOCK(drawingMutex);
    }
#endif
}

bool KNativeScreenSDL::presentedSinceLastCheck() {
    bool result = presented;
    presented = false;
    return result;
}

void KNativeScreenSDL::clearTextureCache(U32 id) {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(wndCacheMutex);
    wndCache.clear();
}

bool KNativeScreenSDL::canBltToScreen() {
    return additionalSDLWindowFlags == 0;
}

void KNativeScreenSDL::warpMouse(int x, int y) {
    DISPATCH_MAIN_THREAD_BLOCK_THIS_BEGIN
        if (window && !input->isMouseCaptureReleased()) {
            SDL_WarpMouseInWindow(window, x, y);
        }
    DISPATCH_MAIN_THREAD_BLOCK_END
}

bool KNativeScreenSDL::canKeepFrame() {
    // With threads the guest can draw to a window while its dirty flag is being cleared,
    // and only asks for a redraw when something changed.
#if defined(__EMSCRIPTEN__) && defined(BOXEDWINE_OPENGL_SDL) && !defined(BOXEDWINE_MULTI_THREADED) && !defined(BOXEDWINE_RECORDER) && !defined(BOXEDWINE_SCREEN_CAPTURE)
    if (skipHiddenRenderer(visible, showOnDraw)) {
        emscriptenSoftwareShown = false; // GL draws to the same canvas
    }
    return emscriptenSoftwareShown && visible && !showOnDraw && emscriptenSoftwareWidth == screenWidth() && emscriptenSoftwareHeight == screenHeight();
#else
    return false;
#endif
}

bool KNativeScreenSDL::isVisible() {
    return visible;
}

bool KNativeScreenSDL::clipboardIsTextAvailable() {
    return SDL_HasClipboardText() != SDL_FALSE;
}

BString KNativeScreenSDL::clipboardGetText() {
    char* result = SDL_GetClipboardText();
    if (!result) {
        return BString::empty;
    }
    BString text = BString::copy(result);
    SDL_free(result);
    return text;
}

void KNativeScreenSDL::clipboardSetText(const char* text) {
    SDL_SetClipboardText(text);
}

#ifdef BOXEDWINE_RECORDER

void KNativeScreenSDL::startRecorderScreenShot() {
    BOXEDWINE_MUTEX_LOCK(drawingMutex);
    SDL_Surface* src = SDL_GetWindowSurface(window);
    SDL_Rect r = {};

    r.x = 0;
    r.y = 0;
    r.w = src->w;
    r.h = src->h;

    screenCopyTexture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, src->w, src->h);
    U32 len = src->w * src->h * src->format->BytesPerPixel;
    U8* pixels = new unsigned char[len];

    if (!SDL_RenderReadPixels(renderer, &src->clip_rect, src->format->format, pixels, src->w * src->format->BytesPerPixel)) {
        SDL_UpdateTexture(screenCopyTexture, nullptr, pixels, src->w * src->format->BytesPerPixel);
    }
    delete[] pixels;
}

void KNativeScreenSDL::finishRecorderScreenShot() {
    SDL_Surface* dst = SDL_GetWindowSurface(window);
    SDL_Rect rect;
    rect.x = 0;
    rect.y = 0;
    rect.w = dst->w;
    rect.h = dst->h;

    SDL_RenderCopy(renderer, screenCopyTexture, nullptr, &rect);
    SDL_RenderPresent(renderer);

    SDL_DestroyTexture(screenCopyTexture);
    screenCopyTexture = nullptr;
    BOXEDWINE_MUTEX_UNLOCK(drawingMutex);
}

void KNativeScreenSDL::drawRectOnPushedSurfaceAndDisplay(U32 x, U32 y, U32 w, U32 h, U8 r, U8 g, U8 b, U8 a) {
    SDL_Surface* dst = SDL_GetWindowSurface(window);
    SDL_Rect rect;
    rect.x = 0;
    rect.y = 0;
    rect.w = dst->w;
    rect.h = dst->h;

    SDL_RenderCopy(renderer, screenCopyTexture, nullptr, &rect);

    rect.x = x;
    rect.y = y;
    rect.w = w;
    rect.h = h;

    SDL_SetRenderDrawColor(renderer, r, g, b, a);
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    SDL_RenderFillRect(renderer, &rect);
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);

    SDL_RenderPresent(renderer);
}

#endif

bool KNativeScreenSDL::internalScreenShot(const BString& filepath, SDL_Rect* rect, U8* buffer, U32 bufferlen) {
#ifdef BOXEDWINE_RECORDER
    if (ScreenCapture::enabled) {
        ScreenCapture::Frame frame;
        // The player also runs on single-threaded browser builds. Request the
        // next GL readback and yield to the guest instead of blocking its swap.
        bool freshPlayback = Player::instance && buffer && !filepath.length();
        if (ScreenCapture::getFrameOnce(frame, freshPlayback) && frame.hasGl) {
            U32 x = rect ? rect->x : 0, y = rect ? rect->y : 0;
            U32 w = rect ? rect->w : frame.width, h = rect ? rect->h : frame.height;
            if (x >= frame.width || y >= frame.height || !w || !h ||
                    w > frame.width - x || h > frame.height - y ||
                    (buffer && (U64)w * h * 4 > bufferlen)) {
                return false;
            }
            std::vector<U32> pixels((size_t)w * h);
            for (U32 row = 0; row < h; ++row) {
                const U32* src = (const U32*)frame.pixels.data() + (size_t)(y + row) * frame.width + x;
                for (U32 col = 0; col < w; ++col) {
                    pixels[(size_t)row * w + col] = src[col] | 0xFF000000;
                }
            }
            if (buffer) {
                memcpy(buffer, pixels.data(), pixels.size() * 4);
            }
            return !filepath.length() || saveBmp(filepath, (U8*)pixels.data(), 32, w, h);
        }
        if (frame.hasGl || ScreenCapture::glPresenting()) {
            return false; // Never match the GDI desktop while awaiting a GL frame.
        }
    }
    if (!recordBuffer) {
        if (renderer && bpp == 32) {
            int rendererWidth = 0, rendererHeight = 0;
            // Before the first guest draw, SDL may still have the launcher's
            // dimensions or a scaled host window. ReadPixels(NULL) copies that
            // entire surface, which can overrun a guest-sized capture buffer.
            // Wait for the guest frame unless the readback dimensions agree.
            if (SDL_GetRendererOutputSize(renderer, &rendererWidth, &rendererHeight) != 0 ||
                    rendererWidth != (int)screenWidth() || rendererHeight != (int)screenHeight()) {
                return false;
            }
            U32 pitch = screenWidth() * 4;
            U32 size = pitch * screenHeight();
            std::unique_ptr<U8[]> captured(new U8[size]);
            if (SDL_RenderReadPixels(renderer, nullptr, SDL_PIXELFORMAT_ARGB8888, captured.get(), pitch)) {
                if (filepath.length()) {
                    klog_fmt("failed to save screenshot, %s, SDL_RenderReadPixels failed: %s", filepath.c_str(), SDL_GetError());
                }
                return false;
            }
            recordBuffer = captured.release();
            recordBufferSize = size;
        } else {
            if (filepath.length()) {
                klog_fmt("failed to save screenshot, %s, because recorderBuffer was NULL", filepath.c_str());
            }
            return false;
        }
    }
    if (bpp == 8) {
        klog("KNativeScreenSDL::internalScreenShot 8 bit screen shots not supported");
        return false;
    }
    U64 requiredBytes = (U64)((screenWidth() * ((bpp + 7) / 8) + 3) & ~3) * screenHeight();
    if (requiredBytes > recordBufferSize || (rect &&
            (rect->x < 0 || rect->y < 0 || rect->w <= 0 || rect->h <= 0 ||
             (U32)rect->x > screenWidth() || (U32)rect->y > screenHeight() ||
             (U32)rect->w > screenWidth() - rect->x || (U32)rect->h > screenHeight() - rect->y))) {
        return false;
    }
    U8* pixels = nullptr;
    SDL_Surface* s = nullptr;
    U32 rMask = 0;
    U32 gMask = 0;
    U32 bMask = 0;

    if (bpp == 32) {
        rMask = 0x00FF0000;
        gMask = 0x0000FF00;
        bMask = 0x000000FF;
    } else if (bpp == 16) {
        rMask = 0xF800;
        gMask = 0x07E0;
        bMask = 0x001F;
    } else {
        kpanic_fmt("Unhandled bpp for screen shot: %d", bpp);
    }
    if (rect) {
        int inPitch = (screenWidth() * ((bpp + 7) / 8) + 3) & ~3;
        int outPitch = (rect->w * ((bpp + 7) / 8) + 3) & ~3;
        U32 bytesPerPixel = (bpp + 7) / 8;
        U32 len = outPitch * rect->h;

        if (!buffer) {
            pixels = new unsigned char[len];
            buffer = pixels;
        } else if (bufferlen < len) {
            return false;
        }

        for (int y = 0; y < rect->h; y++) {
            memcpy(buffer + y * outPitch, recordBuffer + (y + rect->y) * inPitch + (rect->x * bytesPerPixel), outPitch);
        }
        s = SDL_CreateRGBSurfaceFrom(buffer, rect->w, rect->h, bpp, outPitch, rMask, gMask, bMask, 0);
        if (!pixels && bpp <= 16) { // buffer was passed in and needs to be filled
            SDL_PixelFormat* format = SDL_AllocFormat(SDL_PIXELFORMAT_ARGB8888);

            SDL_Surface* tmp = SDL_ConvertSurface(s, format, 0);
            SDL_FreeFormat(format);

            outPitch = (rect->w * ((32 + 7) / 8) + 3) & ~3;
            int outLen = outPitch * rect->h;
            memcpy(buffer, tmp->pixels, outLen);
            SDL_FreeSurface(tmp);
        }
    } else {
        int pitch = (screenWidth() * ((bpp + 7) / 8) + 3) & ~3;

        s = SDL_CreateRGBSurfaceFrom(recordBuffer, screenWidth(), screenHeight(), bpp, pitch, rMask, gMask, bMask, 0);
        if (buffer) {
            int outPitch = (screenWidth() * ((32 + 7) / 8) + 3) & ~3;
            U32 outLen = outPitch * screenHeight();

            if (bufferlen < outLen) {
                return false;
            }
            if (bpp > 16) {
                memcpy(buffer, recordBuffer, outLen);
            } else {
                SDL_PixelFormat* format = SDL_AllocFormat(SDL_PIXELFORMAT_ARGB8888);                

                SDL_Surface* tmp = SDL_ConvertSurface(s, format, 0);
                SDL_FreeFormat(format);
                memcpy(buffer, tmp->pixels, outLen);
                SDL_FreeSurface(tmp);
            }
        }
    }

    if (!s) {
        klog_fmt("sdlScreenshot: %s", SDL_GetError());
        if (pixels) {
            delete[] pixels;
        }
        return false;
    }
    if (filepath.length()) {
        SDL_SaveBMP(s, filepath.c_str());
    }
    if (s) {
        SDL_FreeSurface(s);
    }
    if (pixels) {
        delete[] pixels;
    }
    return true;
#else
    return false;
#endif
}

bool KNativeScreenSDL::partialScreenShot(const BString& filepath, U32 x, U32 y, U32 w, U32 h, U8* buffer, U32 bufferlen) {
    SDL_Rect r;
    r.x = x;
    r.y = y;
    r.w = w;
    r.h = h;
    return internalScreenShot(filepath, &r, buffer, bufferlen);
}

bool KNativeScreenSDL::screenShot(const BString& filepath, U8* buffer, U32 bufferlen) {
    return internalScreenShot(filepath, nullptr, buffer, bufferlen);
}

bool KNativeScreenSDL::saveBmp(const BString& filepath, U8* buffer, U32 bpp, U32 w, U32 h) {
    U32 rMask = 0;
    U32 gMask = 0;
    U32 bMask = 0;

    if (bpp == 32) {
        rMask = 0x00FF0000;
        gMask = 0x0000FF00;
        bMask = 0x000000FF;
    } else if (bpp == 16) {
        rMask = 0xF800;
        gMask = 0x07E0;
        bMask = 0x001F;
    } else {
        kpanic_fmt("Unhandled bpp for screen shot: %d", bpp);
    }

    SDL_Surface* s = SDL_CreateRGBSurfaceFrom(buffer, w, h, bpp, w * 4, rMask, gMask, bMask, 0);
    if (!s) {
        return false;
    }
    if (filepath.length()) {
        SDL_SaveBMP(s, filepath.c_str());
    }
    SDL_FreeSurface(s);
    return true;
}

void KNativeScreenSDL::buildCursor(KThread* thread, const std::shared_ptr<XCursor>& cursor, U32 pixelsAddress, U32 width, U32 height, S32 xHot, S32 yHot) {
    if (KSystem::videoOption == VIDEO_NO_WINDOW) {
        return;
    }
    U8* buffer = thread->memory->lockReadOnlyMemory(pixelsAddress, width * height * 4);
    SDL_Surface* surface = SDL_CreateRGBSurfaceFrom(buffer, width, height, 32, width * 4, 0xff0000, 0xff00, 0xff, 0xff000000);
    SDL_Cursor* sdlCursor = SDL_CreateColorCursor(surface, xHot, yHot);

    thread->memory->unlockMemory(buffer);
    SDL_FreeSurface(surface);

    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(cursorsMutex);
    SDL_Cursor* prev = cursors.get(cursor->id);
    if (prev) {
        SDL_FreeCursor(prev);
    }
    cursors.set(cursor->id, sdlCursor);
}

static SDL_Cursor* createPixmapCursor(const XCursor& cursor) {
    const auto& source = cursor.pixmap;
    const auto& mask = cursor.mask;
    const U32 width = source->width(), height = source->height();
    if (source->getDepth() != 1 || !width || !height || cursor.x >= width || cursor.y >= height ||
        (mask && (mask->getDepth() != 1 || mask->width() != width || mask->height() != height))) return nullptr;

    std::vector<U32> pixels(width * height);
    bool visible = false;
    source->lockData();
    if (mask && mask != source) mask->lockData();
    for (U32 y = 0; y < height; ++y) {
        for (U32 x = 0; x < width; ++x) {
            if (mask && !(mask->getData()[y * mask->getBytesPerLine() + x / 8] & (1 << (x % 8)))) continue;
            const XColor& color = (source->getData()[y * source->getBytesPerLine() + x / 8] & (1 << (x % 8))) ? cursor.fg : cursor.bg;
            pixels[y * width + x] = 0xff000000 | ((color.red >> 8) << 16) | ((color.green >> 8) << 8) | (color.blue >> 8);
            visible = true;
        }
    }
    if (mask && mask != source) mask->unlockData();
    source->unlockData();
    // Visibility comes from the mask, not the colors: an all-black cursor
    // can still be visible. A missing mask makes every source pixel opaque.
    if (!visible) return KSystem::disableHideCursor ? SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_ARROW) : nullptr;
    SDL_Surface* surface = SDL_CreateRGBSurfaceFrom(pixels.data(), width, height, 32, width * 4,
        0xff0000, 0xff00, 0xff, 0xff000000);
    SDL_Cursor* result = SDL_CreateColorCursor(surface, cursor.x, cursor.y);
    SDL_FreeSurface(surface);
    return result;
}

void KNativeScreenSDL::setCursor(const std::shared_ptr<XCursor>& cursor) {
    if (KSystem::videoOption == VIDEO_NO_WINDOW) {
        return;
    }
    SDL_Cursor* sdlCursor;
    bool cached;

    {
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(cursorsMutex);
        sdlCursor = cursors.get(cursor->id);
        cached = cursors.contains(cursor->id);
    }
    if (!cached) {
        switch (cursor->shape) {
        case 0:
            if (cursor->pixmap) {
                sdlCursor = createPixmapCursor(*cursor);
            } else if (!KSystem::disableHideCursor && cursor->fg.red == 0 && cursor->fg.blue == 0 && cursor->fg.green == 0 && cursor->bg.red == 0 && cursor->bg.green == 0 && cursor->bg.blue == 0) {
                sdlCursor = nullptr;
            } else {
                sdlCursor = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_ARROW);
            }
            break;
        case 22: // XC_center_ptr
            // :TODO:
            sdlCursor = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_ARROW);
            break;
        case 52: // XC_fleur
            sdlCursor = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_SIZEALL);
            break;
        case 60: // XC_hand2
            sdlCursor = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_HAND);
            break;
        case 64: // XC_icon
            // :TODO:
            sdlCursor = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_WAIT);
            break;
        case 68: // XC_left_ptr
            sdlCursor = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_ARROW);
            break;
        case 88: // XC_pirate
            sdlCursor = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_NO);
            break;
        case 108: // XC_sb_h_double_arrow
            sdlCursor = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_SIZEWE);
            break;
        case 116: // XC_sb_v_double_arrow
            sdlCursor = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_SIZENS);
            break;
        case 130: // XC_tcross
            sdlCursor = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_CROSSHAIR);
            break;
        case 132: // XC_top_left_arrow
            sdlCursor = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_ARROW);
            break;
        case 134: // XC_top_left_corner
        case 136: // XC_top_right_corner
            sdlCursor = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_SIZEALL);
            break;
        case 150: // XC_watch
            sdlCursor = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_WAITARROW);
            break;
        case 152: // XC_xterm
            sdlCursor = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_IBEAM);
            break;    
        case 1000: // left_ptr_watch
            sdlCursor = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_WAITARROW);
            break;
        case 92: // XC_question_arrow
            // :TODO:
            sdlCursor = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_ARROW);
            break;
        default:
            klog_fmt("KNativeScreenSDL::setCursor cursor shape not defined for %d", cursor->shape);
            sdlCursor = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_ARROW);
            break;
        }
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(cursorsMutex);
        cursors.set(cursor->id, sdlCursor);
    }
    if (XServer* server = XServer::getServer(true)) server->setMouseCursorVisible(sdlCursor != nullptr);
    DISPATCH_MAIN_THREAD_BLOCK_THIS_BEGIN
        input->setCursor(sdlCursor);
#ifdef __APPLE__
        macCursorUpdate();
#endif
    DISPATCH_MAIN_THREAD_BLOCK_END
}

void KNativeScreenSDL::destroyTextureCache() {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(wndCacheMutex);
    wndCache.clear();
}

void KNativeScreenSDL::destroyMainWindow() {
    destroyTextureCache();

    if (renderer) {
        SDL_DestroyRenderer(renderer);
        renderer = nullptr;
    }
    if (window) {
        sdlStatusBarWindowDestroyed(window);
        SDL_DestroyWindow(window);
        window = nullptr;
    }
}

bool KNativeScreenSDL::ensureRenderer() {
#if defined(__EMSCRIPTEN__) && defined(BOXEDWINE_OPENGL_SDL)
    // SDL GL contexts on #canvas share the guest's WebGL state. Present GDI
    // through the independent software canvas in both browser threading modes.
    return false;
#endif
    if (renderer || !window) {
        return renderer != nullptr;
    }

    U32 flags;
#if defined(__EMSCRIPTEN__) && defined(BOXEDWINE_OPENGL_SDL)
    flags = SDL_RENDERER_ACCELERATED;
#elif defined(BOXEDWINE_LINUX) || defined(__EMSCRIPTEN__)
    // NVidia drivers need this
    flags = SDL_RENDERER_SOFTWARE;
#else
    flags = SDL_RENDERER_ACCELERATED;
#endif
    if (this->vsync != VSYNC_DISABLED) {
        flags |= SDL_RENDERER_PRESENTVSYNC;
    }
    renderer = SDL_CreateRenderer(window, -1, flags);
    if (!renderer) {
        klog("Failed to create SDL accelerated renderer, will try software");
        flags &= ~SDL_RENDERER_ACCELERATED;
        flags |= SDL_RENDERER_SOFTWARE;
        renderer = SDL_CreateRenderer(window, -1, flags);
    }
    return renderer != nullptr;
}

void KNativeScreenSDL::recreateMainWindow() {
    if (KSystem::videoOption != VIDEO_NO_WINDOW) {
        destroyMainWindow();
        SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, scaleQuality.c_str());

        int cx = input->width * input->scaleX / 100;
        int cy = input->height * input->scaleY / 100;
        int flags = SDL_WINDOW_HIDDEN | additionalSDLWindowFlags;
#if defined(__EMSCRIPTEN__) && defined(BOXEDWINE_OPENGL_SDL)
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
        flags |= SDL_WINDOW_OPENGL;
#endif
        
        visible = false;
#if defined(__EMSCRIPTEN__) && defined(BOXEDWINE_OPENGL_SDL)
        emscriptenSoftwareDisabled = false;
#endif

        SDL_DisplayMode dm;

        if (SDL_GetDesktopDisplayMode(0, &dm) != 0) {
            SDL_Log("SDL_GetDesktopDisplayMode failed: %s", SDL_GetError());
            fullScreen = FULLSCREEN_NOTSET;
        } else if (dm.w <= 0 || dm.h <= 0) {
            SDL_Log("SDL_GetDesktopDisplayMode returned an invalid size: %dx%d", dm.w, dm.h);
            fullScreen = FULLSCREEN_NOTSET;
        } else {
            if (fullScreen == FULLSCREEN_STRETCH) {
                cx = dm.w;
                cy = dm.h;
                flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
                input->scaleX = dm.w * 100 / input->width;
                input->scaleY = dm.h * 100 / input->height;
            } else if (fullScreen == FULLSCREEN_ASPECT) {
                cx = dm.w;
                cy = dm.h;
                flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
                input->scaleX = dm.w * 100 / input->width;
                input->scaleY = dm.h * 100 / input->height;
                input->scaleXOffset = 0;
                input->scaleYOffset = 0;
                if (input->scaleY > input->scaleX) {
                    input->scaleY = input->scaleX;
                    input->scaleYOffset = (dm.h - input->height * input->scaleY / 100) / 2;
                } else if (input->scaleX > input->scaleY) {
                    input->scaleX = input->scaleY;
                    input->scaleXOffset = (dm.w - input->width * input->scaleX / 100) / 2;
                }
            } else if (input->width == (U32)dm.w && input->height == (U32)dm.h) {
                flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
            }
#ifndef __EMSCRIPTEN__
            // Browser layout scales the canvas with CSS. SDL's reported desktop
            // can still be the initial 800x600 canvas, so fitting to it would
            // leave a second scale in the guest mouse-coordinate conversion.
            // Hidden automation windows do not need to fit the host desktop.
            // Shrinking them also scales recorded mouse coordinates, so a
            // headless worker with a smaller desktop clicks the wrong controls.
            if (KSystem::videoOption != VIDEO_HIDE_WINDOW && (cx > dm.w || cy > dm.h)) {
                cx = dm.w;
                cy = dm.h;
                input->scaleX = dm.w * 100 / input->width;
                input->scaleY = dm.h * 100 / input->height;
                flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
            }
#endif
        }

        if (KSystem::videoOption == VIDEO_HIDE_WINDOW) {
            flags &= ~SDL_WINDOW_FULLSCREEN_DESKTOP;
        }
        window = SDL_CreateWindow("BoxedWine", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, cx, cy, flags);
        if (!window) {
            klog_fmt("SDL_CreateWindow failed: %s", SDL_GetError());
        }
#ifdef BOXEDWINE_MSVC
        windowsAppSetWindowIcon(window);
#endif
#if defined(BOXEDWINE_NATIVE_RUNTIME) && defined(__linux__)
        linuxAppSetWindowIcon(window);
#endif
        if (!(flags & SDL_WINDOW_VULKAN)) {
            ensureRenderer();
        }
    }
}
