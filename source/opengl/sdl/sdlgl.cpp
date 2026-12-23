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
#include "../../../platform/sdl/sdlWindow.h"
#include "../../../platform/sdl/sdlStatusBar.h"

#ifdef BOXEDWINE_OPENGL_SDL
#include "sdlgl.h"
#include "sdlglInternal.h"
#include <SDL3/SDL_opengl.h>
#include "../glcommon.h"

#include <SDL3/SDL.h>
#include "knativesystem.h"
#include "../../platform/sdl/knativescreenSDL.h"
#include "../../x11/x11.h"
#include "../../source/ui/mainui.h"
#include "../../platform/sdl/sdlcallback.h"
#include "../../server/localserver.h"
#include "../../server/screencapture.h"
#ifdef __APPLE__
#include "../../../platform/mac/macOpenGL.h"
#endif
#if defined(BOXEDWINE_NATIVE_RUNTIME) && defined(__linux__)
#include "../../../project/linux/nativeAppIdentity.h"
#endif
#ifdef BOXEDWINE_MSVC
#include "../../../platform/windows/windowsOpenGL.h"
#include "../../../platform/windows/windowsAppIdentity.h"
#endif
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
#include "../../../platform/linux/linuxOpenGL.h"
#endif
#if defined(__APPLE__) || defined(BOXEDWINE_MSVC) || (defined(__linux__) && !defined(__EMSCRIPTEN__))
#include "../../sdl/startupArgs.h"
#endif

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#include <emscripten/html5.h>
#include "../emscriptenGLProcAddress.h"
#endif

#ifdef __EMSCRIPTEN__
#include <emscripten/html5_webgl.h>
#include <string>
#include <unordered_set>
#endif

#if defined(__EMSCRIPTEN__) && defined(BOXEDWINE_WEBGL_COUNTERS)
class ProfileWebGLBinding {
public:
    ProfileWebGLBinding() : before(emscripten_webgl_get_current_context()) {}
    ~ProfileWebGLBinding() {
        if (emscripten_webgl_get_current_context() != before) {
            glcommon_recordWebGLContextChange();
        }
    }
private:
    EMSCRIPTEN_WEBGL_CONTEXT_HANDLE before;
};

template <typename F> static auto profileWebGLBinding(F&& bind) {
    ProfileWebGLBinding profile;
    return bind();
}
#define BOXEDWINE_PROFILE_WEBGL_BINDING(call) profileWebGLBinding([&]() { return call; })
#else
#define BOXEDWINE_PROFILE_WEBGL_BINDING(call) call
#endif

static std::atomic_int shownGlWindows;

typedef void (GLAPIENTRY *pfnglFinish)();
typedef void (GLAPIENTRY *pfnglFlush)();

static pfnglFinish pglFinish;
static pfnglFlush pglFlush;

#ifdef __EMSCRIPTEN__
// With PROXY_TO_PTHREAD and OffscreenCanvas, SDL's Emscripten GL path still
// routes context creation through the browser main thread. Create the WebGL
// context directly on BoxedWine's SDL/main-loop pthread instead.
static EMSCRIPTEN_WEBGL_CONTEXT_HANDLE toWebGLContext(SDL_GLContext context) {
    return (EMSCRIPTEN_WEBGL_CONTEXT_HANDLE)(uintptr_t)context;
}

static SDL_GLContext toSDLGLContext(EMSCRIPTEN_WEBGL_CONTEXT_HANDLE context) {
    return (SDL_GLContext)(uintptr_t)context;
}

EM_JS(bool, boxedwineNeedsInitialVertexArrayReset, (), {
    var gl = GL.currentContext && GL.currentContext.GLctx;
    if (!gl) {
        return false;
    }
    if (!Module.__boxedwineInitializedGuestGLContexts) {
        Module.__boxedwineInitializedGuestGLContexts = new WeakSet();
    }
    var initialized = Module.__boxedwineInitializedGuestGLContexts;
    if (initialized.has(gl)) {
        return false;
    }
    initialized.add(gl);
    return true;
});

static bool useThreadWebGLCanvas() {
    const char* value = getenv("BOXEDWINE_WEBGL_THREAD_CANVAS");
    return !value || !value[0] || value[0] != '0';
}

EM_JS(bool, boxedwineRegisterThreadWebGLCanvas, (const char* selector, int width, int height), {
    var selectorString = UTF8ToString(selector);
    var id = selectorString[0] === '#' ? selectorString.slice(1) : selectorString;
    if (!id || typeof GL === 'undefined') {
        return false;
    }
    if (typeof OffscreenCanvas !== 'undefined') {
        if (!GL.offscreenCanvases[id]) {
            var canvas = new OffscreenCanvas(width || 1, height || 1);
            canvas.id = id;
            GL.offscreenCanvases[id] = {
                canvas: canvas,
                offscreenCanvas: canvas,
                canvasSharedPtr: 0,
                id: id
            };
        } else {
            var existing = GL.offscreenCanvases[id].canvas || GL.offscreenCanvases[id].offscreenCanvas;
            if (existing) {
                var nextWidth = width || existing.width || 1;
                var nextHeight = height || existing.height || 1;
                if (existing.width !== nextWidth) {
                    existing.width = nextWidth;
                }
                if (existing.height !== nextHeight) {
                    existing.height = nextHeight;
                }
            }
        }
        if (!Module.__boxedwineOffscreenCanvasLookup && typeof findCanvasEventTarget === 'function') {
            var previousFindCanvasEventTarget = findCanvasEventTarget;
            findCanvasEventTarget = function(target) {
                var targetString = target > 2 ? UTF8ToString(target) : target;
                if (typeof targetString === 'string') {
                    var canvasId = targetString[0] === '#' ? targetString.slice(1) : targetString;
                    var offscreen = GL.offscreenCanvases && GL.offscreenCanvases[canvasId];
                    if (offscreen) {
                        return offscreen.canvas || offscreen.offscreenCanvas;
                    }
                }
                return previousFindCanvasEventTarget(target);
            };
            Module.__boxedwineOffscreenCanvasLookup = true;
        }
        return true;
    } else if (typeof document !== 'undefined') {
        var domCanvas = document.getElementById(id);
        if (!domCanvas) {
            domCanvas = document.createElement('canvas');
            domCanvas.id = id;
            domCanvas.style.display = 'none';
            document.body.appendChild(domCanvas);
        }
        domCanvas.width = width || domCanvas.width || 1;
        domCanvas.height = height || domCanvas.height || 1;
        return true;
    }
    return false;
});

EM_JS(void, boxedwineUnregisterThreadWebGLCanvas, (const char* selector), {
    if (typeof GL === 'undefined' || !GL.offscreenCanvases) {
        return;
    }
    var selectorString = UTF8ToString(selector);
    var id = selectorString[0] === '#' ? selectorString.slice(1) : selectorString;
    if (id) {
        delete GL.offscreenCanvases[id];
    }
});

#ifdef __EMSCRIPTEN_PTHREADS__
// bwCallHandlerCmd comes from boxedwine-multithreaded-helper.js.
EM_JS_DEPS(boxedwine_present_webgl_frame_deps, "$bwCallHandlerCmd");
#endif

EM_JS(void, boxedwinePresentCurrentWebGLFrame, (int requestedWidth, int requestedHeight), {
    if (typeof GL === 'undefined' || !GL.currentContext || !GL.currentContext.GLctx) {
        return;
    }
    var presentState = null;
    if (typeof SharedArrayBuffer !== 'undefined' && typeof Atomics !== 'undefined') {
        if (!Module.__boxedwinePresentState) {
            Module.__boxedwinePresentState = new Int32Array(new SharedArrayBuffer(4));
        }
        presentState = Module.__boxedwinePresentState;
        if (Atomics.compareExchange(presentState, 0, 0, 1) !== 0) {
            return;
        }
    }
    var source = GL.currentContext.GLctx.canvas;
    if (!source) {
        if (presentState) {
            Atomics.store(presentState, 0, 0);
        }
        return;
    }
    var sx = 0;
    var sy = 0;
    var sw = source.width;
    var sh = source.height;
    try {
        var requestedPresentWidth = requestedWidth | 0;
        var requestedPresentHeight = requestedHeight | 0;
        var screenPresentWidth = Module.__boxedwineWebGLPresentWidth | 0;
        var screenPresentHeight = Module.__boxedwineWebGLPresentHeight | 0;
        var presentWidth = 0;
        var presentHeight = 0;
        if (requestedPresentWidth > 0 && requestedPresentHeight > 0 && requestedPresentWidth <= source.width && requestedPresentHeight <= source.height) {
            presentWidth = requestedPresentWidth;
            presentHeight = requestedPresentHeight;
        }
        if (screenPresentWidth > 0 && screenPresentHeight > 0 && screenPresentWidth <= source.width && screenPresentHeight <= source.height
                && (presentWidth <= 0 || screenPresentWidth * screenPresentHeight < presentWidth * presentHeight)) {
            presentWidth = screenPresentWidth;
            presentHeight = screenPresentHeight;
        }
        if (presentWidth > 0 && presentHeight > 0 && presentWidth <= source.width && presentHeight <= source.height) {
            sw = presentWidth;
            sh = presentHeight;
            sy = Math.max(0, source.height - sh);
        } else {
            var gl = GL.currentContext.GLctx;
            var viewport = gl.getParameter(gl.VIEWPORT);
            if (viewport && viewport.length >= 4 && viewport[2] > 0 && viewport[3] > 0 && viewport[2] <= source.width && viewport[3] <= source.height) {
                sx = Math.max(0, viewport[0] | 0);
                sw = Math.min(source.width - sx, viewport[2] | 0);
                sh = Math.min(source.height, viewport[3] | 0);
                sy = Math.max(0, source.height - ((viewport[1] | 0) + sh));
            }
        }
    } catch (e) {
        sx = 0;
        sy = 0;
        sw = source.width;
        sh = source.height;
    }
    if (typeof document !== 'undefined') {
        var target = document.getElementById('boxedwine-webgl-canvas-0');
        if (target) {
            if (target.width !== sw) {
                target.width = sw;
            }
            if (target.height !== sh) {
                target.height = sh;
            }
            var canvasFrame = target.parentElement;
            if (canvasFrame) {
                canvasFrame.style.setProperty("--boxedwine-canvas-width", target.width || 800);
                canvasFrame.style.setProperty("--boxedwine-canvas-height", target.height || 600);
            }
            var context = target.getContext('2d');
            if (context) {
                context.drawImage(source, sx, sy, sw, sh, 0, 0, sw, sh);
            }
        }
        if (presentState) {
            Atomics.store(presentState, 0, 0);
        }
        return;
    }
    if (typeof source.transferToImageBitmap !== 'function') {
        if (presentState) {
            Atomics.store(presentState, 0, 0);
        }
        return;
    }
    try {
        // Transferring the render canvas itself replaces its drawing buffer
        // with a blank image, even with preserveDrawingBuffer enabled. Keep
        // that buffer available for guest readback after SwapBuffers.
        var presentation = Module.__boxedwinePresentationCopy;
        if (!presentation || presentation.width !== source.width || presentation.height !== source.height) {
            presentation = Module.__boxedwinePresentationCopy = new OffscreenCanvas(source.width, source.height);
        }
        var copyContext = presentation.getContext('2d', { alpha: false });
        copyContext.drawImage(source, 0, 0);
        var bitmap = presentation.transferToImageBitmap();
        postMessage({
            cmd: bwCallHandlerCmd,
            handler: 'boxedwinePresentFrame',
            args: [bitmap, presentState, sx, sy, sw, sh]
        }, [bitmap]);
    } catch (e) {
        if (presentState) {
            Atomics.store(presentState, 0, 0);
        }
        if (!Module.__boxedwinePresentErrorLogged) {
            Module.__boxedwinePresentErrorLogged = true;
            console.error('BOXEDWINE_WEBGL present failed: ' + e);
        }
    }
});

static EMSCRIPTEN_WEBGL_CONTEXT_HANDLE createWebGLContextForTarget(const char* target, U32 major, U32 minor) {
    EmscriptenWebGLContextAttributes attributes;
    emscripten_webgl_init_context_attributes(&attributes);
    (void)minor;
    attributes.majorVersion = major >= 2 ? 2 : 1;
    attributes.minorVersion = 0;
    attributes.stencil = true;
    attributes.antialias = false;
    attributes.alpha = false;
    attributes.premultipliedAlpha = false;
    // The shared render thread services individual GL calls between browser
    // turns. Keep the default framebuffer until the guest presents it.
    attributes.preserveDrawingBuffer = !useThreadWebGLCanvas();
    attributes.enableExtensionsByDefault = true;
#ifdef BOXEDWINE_MULTI_THREADED
    attributes.proxyContextToMainThread = EMSCRIPTEN_WEBGL_CONTEXT_PROXY_DISALLOW;
#endif
    return BOXEDWINE_PROFILE_WEBGL_BINDING(emscripten_webgl_create_context(target, &attributes));
}

static EMSCRIPTEN_WEBGL_CONTEXT_HANDLE createWebGLContext(U32 major, U32 minor) {
    return createWebGLContextForTarget("#canvas", major, minor);
}
#endif

#ifdef __EMSCRIPTEN__
static void resizeWebGLCanvas(SDL_Window* window, U32 cx, U32 cy) {
    if (!cx || !cy) {
        return;
    }
    int currentWidth = 0;
    int currentHeight = 0;
    bool canvasMatches = emscripten_get_canvas_element_size("#canvas", &currentWidth, &currentHeight) == EMSCRIPTEN_RESULT_SUCCESS
            && currentWidth == (int)cx && currentHeight == (int)cy;
    bool webglCanvasMatches = emscripten_get_canvas_element_size("#boxedwine-webgl-canvas-0", &currentWidth, &currentHeight) == EMSCRIPTEN_RESULT_SUCCESS
            && currentWidth == (int)cx && currentHeight == (int)cy;
    if (canvasMatches && webglCanvasMatches) {
        return;
    }
    SDL_SetWindowSize(window, cx, cy);
    if (!canvasMatches) {
        emscripten_set_canvas_element_size("#canvas", cx, cy);
    }
    if (!webglCanvasMatches) {
        emscripten_set_canvas_element_size("#boxedwine-webgl-canvas-0", cx, cy);
    }
}

static bool deferGlWindowShowUntilSwap() {
    // WineD3D also binds hidden resource/probe windows on its worker threads.
    // Binding or flushing those contexts must not redirect presentation/input
    // away from the window whose frame is actually visible in the browser.
    return true;
}

static bool useDirectEmscriptenWebGLContext(U32 width, U32 height, const XWindowPtr& wnd) {
#ifdef BOXEDWINE_MULTI_THREADED
    return true;
#else
    (void)wnd;
    (void)width;
    (void)height;
    return false;
#endif
}

static bool useSharedThreadWebGLCanvas(U32 width, U32 height, const XWindowPtr& wnd) {
#ifdef BOXEDWINE_MULTI_THREADED
    (void)wnd;
    (void)width;
    (void)height;
    return true;
#else
    (void)wnd;
    (void)width;
    (void)height;
    return false;
#endif
}

#endif

void SDLGlWindow::destroy() {
    if (XServer::getServer(true)) {
        XServer::getServer()->clearFakeFullScreenWindow(inputWindow.lock());
    }
    if (window) {
        DISPATCH_MAIN_THREAD_BLOCK_THIS_BEGIN
            if (window) {
                if (ownsWindow && visible) {
                    shownGlWindows--;
                    if (shownGlWindows == 0) {
                        KNativeSystem::showScreen(true);
                    }
                }
                if (ownsWindow) {
#ifdef BOXEDWINE_MSVC
                    windowsOpenGLDestroyWindow(window);
#elif defined(__linux__) && !defined(__EMSCRIPTEN__)
                    linuxOpenGLDestroyWindow(window);
#endif
                    sdlStatusBarWindowDestroyed(window);
                    SDL_DestroyWindow(window);
                }
                window = nullptr;
            }
        DISPATCH_MAIN_THREAD_BLOCK_END
    }
}

SDLGlWindowPtr SDLGlWindow::createWindow(const std::shared_ptr<GLPixelFormat>& pixelFormat, U32 major, U32 minor, U32 profile, U32 flags, U32 cx, U32 cy, XWindowPtr wnd) {
#ifdef __EMSCRIPTEN__
    bool useDirectContext = useDirectEmscriptenWebGLContext(cx, cy, wnd);
    if (useDirectContext) {
        KNativeScreenSDLPtr screen = std::dynamic_pointer_cast<KNativeScreenSDL>(KNativeSystem::getScreen());
        if (!screen || !screen->window) {
            kwarn("Couldn't get main SDL window for Emscripten WebGL");
            return nullptr;
        }
        screen->destroyTextureCache();
        if (screen->renderer) {
            SDL_DestroyRenderer(screen->renderer);
            screen->renderer = nullptr;
        }
        // The offscreen canvas can only have one browser-side owner. Reuse the
        // main SDL window record instead of creating another SDL GL window.
        resizeWebGLCanvas(screen->window, cx, cy);
        return std::make_shared<SDLGlWindow>(screen->window, pixelFormat, 3, 0, profile | BOXEDWINE_GL_PROFILE_ES, flags, false, wnd);
    }
#endif
#ifdef __EMSCRIPTEN__
    major = 3;
    minor = 0;
    profile |= BOXEDWINE_GL_PROFILE_ES;
#endif
    SDL_GL_ResetAttributes();

#ifdef __EMSCRIPTEN__
    SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
#else
    SDL_GL_SetAttribute(SDL_GL_RED_SIZE, pixelFormat->pf.cRedBits);
    SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, pixelFormat->pf.cGreenBits);
    SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, pixelFormat->pf.cBlueBits);
    SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, pixelFormat->pf.cAlphaBits);

    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, pixelFormat->pf.cDepthBits);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, pixelFormat->pf.cStencilBits);

    SDL_GL_SetAttribute(SDL_GL_ACCUM_RED_SIZE, pixelFormat->pf.cAccumRedBits);
    SDL_GL_SetAttribute(SDL_GL_ACCUM_GREEN_SIZE, pixelFormat->pf.cAccumGreenBits);
    SDL_GL_SetAttribute(SDL_GL_ACCUM_BLUE_SIZE, pixelFormat->pf.cAccumBlueBits);
    SDL_GL_SetAttribute(SDL_GL_ACCUM_ALPHA_SIZE, pixelFormat->pf.cAccumAlphaBits);
#endif

#ifdef _DEBUG
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_DEBUG_FLAG);
#endif
    if (major) {
        if (profile & BOXEDWINE_GL_PROFILE_ES) {
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
        } else if (major >= 3) {
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
        }
        //#ifdef BOXEDWINE_MSVC
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, major);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, minor);
        //#endif
    }
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, (pixelFormat->pf.dwFlags & K_PFD_DOUBLEBUFFER) ? 1 : 0);
#ifndef __EMSCRIPTEN__
    SDL_GL_SetAttribute(SDL_GL_ACCELERATED_VISUAL, (pixelFormat->pf.dwFlags & K_PFD_GENERIC_FORMAT) ? 0 : 1);
#endif

    if (pixelFormat->pf.dwFlags & K_PFD_SWAP_COPY) {
        kwarn("Boxedwine: pixel format swap copy not supported");
    }

    const SDL_DisplayMode* dm = SDL_GetDesktopDisplayMode(SDL_GetPrimaryDisplay());
    SDL_WindowFlags sdlFlags = SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN;
#if defined(__APPLE__) || defined(BOXEDWINE_MSVC) || (defined(__linux__) && !defined(__EMSCRIPTEN__))
    KNativeScreenSDLPtr screen = std::dynamic_pointer_cast<KNativeScreenSDL>(KNativeSystem::getScreen());
    bool fullscreen = wnd && screen && screen->fullScreen != FULLSCREEN_NOTSET && KSystem::videoOption == VIDEO_NORMAL;
    if (fullscreen) sdlFlags |= SDL_WINDOW_FULLSCREEN;
#endif

    int windowWidth = cx, windowHeight = cy;
    if (dm) {
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
        // X11 can report the fullscreen desktop size before its native GL
        // drawable has resized. Start at the output size so the first frame
        // is not clipped to the guest's smaller dimensions.
        if (fullscreen) { windowWidth = dm->w; windowHeight = dm->h; }
#endif
        if (cx == (U32)dm->w && cy == (U32)dm->h) {
            sdlFlags |= SDL_WINDOW_BORDERLESS;
        }
    }
    S32 x = 0;
    S32 y = 0;
    KNativeSystem::getScreen()->getPos(x, y);
    const char* title = KSystem::title.length() ? KSystem::title.c_str() : "OpenGL Window";
    SDL_Window* window = createSdlWindow(title, x, y, windowWidth, windowHeight, sdlFlags);

    if (!window) {
        kwarn_fmt("Couldn't create OpenGL window: %s (format=%u rgba=%u/%u/%u/%u depth=%u stencil=%u flags=%x)",
            SDL_GetError(), pixelFormat->id, (U32)pixelFormat->pf.cRedBits, (U32)pixelFormat->pf.cGreenBits,
            (U32)pixelFormat->pf.cBlueBits, (U32)pixelFormat->pf.cAlphaBits, (U32)pixelFormat->pf.cDepthBits,
            (U32)pixelFormat->pf.cStencilBits, pixelFormat->pf.dwFlags);
        return nullptr;
    }
#ifdef __EMSCRIPTEN__
    resizeWebGLCanvas(window, cx, cy);
#elif defined(__APPLE__)
    if (fullscreen) macOpenGLConfigureFullscreen(window, cx, cy, screen->fullScreen == FULLSCREEN_ASPECT);
    else if (wnd) macOpenGLPrepareWindow(window, cx, cy);
#elif defined(BOXEDWINE_MSVC)
    windowsAppSetWindowIcon(window);
    auto dispatch = [](std::function<void()> callback) {
        DISPATCH_MAIN_THREAD_BLOCK_BEGIN
            callback();
        DISPATCH_MAIN_THREAD_BLOCK_END
    };
    if (fullscreen) windowsOpenGLConfigureFullscreen(window, cx, cy, screen->fullScreen == FULLSCREEN_ASPECT, dispatch);
    else windowsOpenGLPrepareWindow(window, cx, cy, dispatch);
#elif defined(__linux__)
    if (!(fullscreen ? linuxOpenGLConfigureFullscreen(window, cx, cy, screen->fullScreen == FULLSCREEN_ASPECT) :
            linuxOpenGLPrepareWindow(window, cx, cy))) {
        kwarn_fmt("Couldn't configure fullscreen OpenGL: %s", SDL_GetError());
        SDL_DestroyWindow(window);
        return nullptr;
    }
#endif
#if defined(BOXEDWINE_NATIVE_RUNTIME) && defined(__linux__)
    linuxAppSetWindowIcon(window);
#endif
    return std::make_shared<SDLGlWindow>(window, pixelFormat, major, minor, profile, flags, true, wnd);
}

class SDLGlContext {
public:
    SDLGlContext(U32 id, SDL_GLContext context, const std::shared_ptr<GLPixelFormat>& pixelFormat, U32 major, U32 minor, U32 profile, U32 flags) : id(id), context(context), pixelFormat(pixelFormat), major(major), minor(minor), profile(profile), flags(flags) {}
    void initializeDrawableState(const std::shared_ptr<XDrawable>& drawable) {
        if (hasBeenCurrent) return;
        // SDL makes a context current on our temporary bootstrap window during
        // creation. GLX/EGL initial state belongs to the first guest drawable,
        // not that host window. Later binds must preserve application state.
        GLsizei width = drawable->isEglSurfaceless ? 0 : drawable->width();
        GLsizei height = drawable->isEglSurfaceless ? 0 : drawable->height();
        pglViewport(0, 0, width, height);
        pglScissor(0, 0, width, height);
        hasBeenCurrent = true;
    }
    SDLGlWindowPtr currentWindow;
    SDLGlWindowPtr currentPbufferWindow;

    bool hasBeenCurrent = false;

    const U32 id;
    SDL_GLContext context;
    const std::shared_ptr<GLPixelFormat> pixelFormat;
    const U32 major;
    const U32 minor;
    const U32 profile;
    const U32 flags;
#ifdef __EMSCRIPTEN__
    std::string canvasSelector;
    bool threadCanvas = false;
    bool sharedThreadCanvas = false;
    bool webglContext = false;
    EMSCRIPTEN_WEBGL_CONTEXT_HANDLE sdlWebGLContext = 0;
#endif
};

U32 KOpenGLSdl::nextId = 1;

BOXEDWINE_MUTEX KOpenGLSdl::contextMutex;
BHashTable<U32, SDLGlContextPtr> KOpenGLSdl::contextsById;
#ifdef __EMSCRIPTEN__
std::atomic<bool> KOpenGLSdl::hasContexts(false);
#endif

BOXEDWINE_MUTEX KOpenGLSdl::windowMutex;
BHashTable<U32, SDLGlWindowPtr> KOpenGLSdl::sdlWindowById;

BOXEDWINE_MUTEX KOpenGLSdl::pbufferMutex;
BHashTable<U32, void*> KOpenGLSdl::pbuffersById;

KOpenGLSdl::~KOpenGLSdl() {
#ifdef BOXEDWINE_MSVC
    windowsOpenGLResetGammaRamp(0);
#endif
    {
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(contextMutex);
#ifdef __EMSCRIPTEN__
        std::unordered_set<SDL_GLContext> deletedContexts;
#endif
        for (auto& context : contextsById) {
#ifdef __APPLE__
            macOpenGLDestroyContext(context.value->context);
#elif defined(__EMSCRIPTEN__)
            // SDL's Emscripten EGL shim returns the same opaque handle for
            // multiple guest contexts. A second delete dereferences the
            // already-cleared WebGL record and aborts normal guest shutdown.
            if (deletedContexts.insert(context.value->context).second) {
                BOXEDWINE_PROFILE_WEBGL_BINDING(SDL_GL_DestroyContext(context.value->context));
            }
#else
            BOXEDWINE_PROFILE_WEBGL_BINDING(SDL_GL_DestroyContext(context.value->context));
#endif
        }
        contextsById.clear();
#ifdef __EMSCRIPTEN__
        hasContexts = false;
#endif
    }
    {
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(pbufferMutex);
#ifdef __APPLE__
        for (auto& pbuffer : pbuffersById) {
            macOpenGLDestroyPbuffer(pbuffer.value);
        }
#endif
        pbuffersById.clear();
    }
    BHashTable<U32, SDLGlWindowPtr> windows;
    {
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(windowMutex);
        swap(windows, sdlWindowById);
    }
    windows.clear();
    shownGlWindows = 0;
}

#ifdef BOXEDWINE_MSVC
bool KOpenGLSdl::getGammaRamp(U16* ramp) {
    windowsOpenGLGetGammaRamp(ramp);
    return true;
}

bool KOpenGLSdl::setGammaRamp(U32 owner, const U16* ramp) {
    windowsOpenGLSetGammaRamp(owner, ramp);
    return true;
}

void KOpenGLSdl::resetGammaRamp(U32 owner) {
    windowsOpenGLResetGammaRamp(owner);
}
#endif

void SDLGlWindow::showWindow(bool show) {
    if (XServer::getServer(true)) {
        XWindowPtr inputWindow = this->inputWindow.lock();
#ifdef BOXEDWINE_SCREEN_CAPTURE
        if (!show && inputWindow) {
            ScreenCapture::clearGlFrame(inputWindow->id);
        }
#endif
        if (show) {
            XServer::getServer()->setFakeFullScreenWindow(inputWindow);
        } else {
            XServer::getServer()->clearFakeFullScreenWindow(inputWindow);
        }
    }
    U32 now = KSystem::getMilliesSinceStart();
    if (show) {
        KOpenGLSdlPtr gl = std::dynamic_pointer_cast<KOpenGLSdl>(KNativeSystem::getOpenGL());
        if (gl) {
            gl->currentWindow = shared_from_this();
            gl->lastUpdateTime = now;
        }
    }
#ifdef __EMSCRIPTEN__
    if (!ownsWindow) {
        visible = show;
        return;
    }
#endif
    if (show == visible) {
        if (show && KSystem::videoOption != VIDEO_NO_WINDOW && (KNativeSystem::getScreen()->isVisible() || now < forceForegroundUntil)) {
            KNativeSystem::getCurrentInput()->runOnUiThread([this]() {
                if (ownsWindow && KNativeSystem::getScreen()->isVisible()) {
                    KNativeSystem::showScreen(false);
                }
                sdlStatusBarRaiseWindow(window);
                });
        }
        return;
    }
    if (KSystem::videoOption != VIDEO_NO_WINDOW) {
        KNativeSystem::getCurrentInput()->runOnUiThread([this, show]() {
            if (!show) {
                shownGlWindows--;
                sdlStatusBarShowWindow(window, false);
                if (shownGlWindows == 0) {
                    KNativeSystem::showScreen(true);
                }
                forceForegroundUntil = 0;
            } else {
                // This is a hack
                //
                // When wine mixes GDI and DirectDraw while using OpenGL, it will create pixmaps to hold the opengl and then mix it somehow with the GDI code. 
                // This code below will show the OpenGL pixmap with some artifacts from the missing GDI stuff, for example, Age of Empires 1, when creating a
                // new player, the player entry box is a GDI text box
                shownGlWindows++;
                if (shownGlWindows > 1) {
                    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(KOpenGLSdl::windowMutex);
                    for (auto& w : KOpenGLSdl::sdlWindowById) {
                        if (w.value->visible) {
                            w.value->showWindow(false);
                        }
                    }
                }
                // Hide GDI before giving the replacement window focus.
                if (shownGlWindows == 1) {
                    KNativeSystem::showScreen(false);
                }
                if (KSystem::videoOption == VIDEO_NORMAL) {
                    sdlStatusBarShowWindow(window, true);
                    sdlStatusBarRaiseWindow(window);
                    forceForegroundUntil = KSystem::getMilliesSinceStart() + 2000;
                }
#if !defined(BOXEDWINE_DISABLE_UI) && !defined(__TEST) && defined(BOXEDWINE_UI_LAUNCH_IN_PROCESS)
                if (uiIsRunning()) {
                    uiShutdown();
                }
#endif
            }
            });
        visible = show;
    }
}

U32 KOpenGLSdl::glCreateContext(KThread* thread, const std::shared_ptr<GLPixelFormat>& pixelFormat, int major, int minor, int profile, int flags, U32 sharedContextId) {
#ifdef __EMSCRIPTEN__
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(contextMutex);
    U32 result = nextId++;
    SDLGlContextPtr sdlContext = std::make_shared<SDLGlContext>(result, nullptr, pixelFormat, major, minor, profile, flags);
    contextsById.set(result, sdlContext);
    hasContexts = true;
    return result;
#elif defined(__APPLE__)
    SDLGlContextPtr sharedContext;
    if (sharedContextId) {
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(contextMutex);
        sharedContext = contextsById.get(sharedContextId);
        if (!sharedContext) {
            return 0;
        }
    }
    void* nativeContext = macOpenGLCreateContext(pixelFormat->nativeId, major, minor, profile, flags,
                                                  sharedContext ? sharedContext->context : nullptr);
    if (!nativeContext) {
        return 0;
    }

    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(contextMutex);
    U32 result = nextId++;
    contextsById.set(result, std::make_shared<SDLGlContext>(result, (SDL_GLContext)nativeContext, pixelFormat, major, minor, profile, flags));
    return result;
#else
    SDLGlWindowPtr window;
#ifdef BOXEDWINE_MSVC
    SDL_Window* previousWindow = SDL_GL_GetCurrentWindow();
    SDL_GLContext previousContext = SDL_GL_GetCurrentContext();
#endif
    
    KNativeSystem::getCurrentInput()->runOnUiThread([&]() {
        window = SDLGlWindow::createWindow(pixelFormat, major, minor, profile, flags, 100, 100, nullptr);
        });

    SDLGlContextPtr restoreContext;
    bool needToRestore = false;

    if (sharedContextId) {
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(contextMutex);
        SDLGlContextPtr sharedContext = contextsById.get(sharedContextId);
        if (sharedContext && thread->currentContext != sharedContextId) {
            if (thread->currentContext) {
                restoreContext = contextsById.get(thread->currentContext);
            }
            needToRestore = true;
            BOXEDWINE_PROFILE_WEBGL_BINDING(SDL_GL_MakeCurrent(window->window, sharedContext->context));
            SDL_GL_SetAttribute(SDL_GL_SHARE_WITH_CURRENT_CONTEXT, 1);
        }
    }
    // Mac requires this on the main thread, but Windows make current will fail if its not on the same thread as create context    
#ifdef BOXEDWINE_MSVC
    SDL_GLContext context = BOXEDWINE_PROFILE_WEBGL_BINDING(SDL_GL_CreateContext(window->window));
#else
    SDL_GLContext context;
    KNativeSystem::getCurrentInput()->runOnUiThread([&context, &window]() {
        context = BOXEDWINE_PROFILE_WEBGL_BINDING(SDL_GL_CreateContext(window->window));
        });
#endif    

    if (needToRestore) {
        SDL_GL_SetAttribute(SDL_GL_SHARE_WITH_CURRENT_CONTEXT, 0);
#ifndef BOXEDWINE_MSVC
        if (restoreContext) {
            BOXEDWINE_PROFILE_WEBGL_BINDING(SDL_GL_MakeCurrent(window->window, restoreContext->context));
        } else {
            BOXEDWINE_PROFILE_WEBGL_BINDING(SDL_GL_MakeCurrent(window->window, nullptr));
        }
#endif
    }
#ifdef BOXEDWINE_MSVC
    // SDL_GL_CreateContext makes the temporary window current. Detach it before
    // destroying that window, otherwise SDL can retain a dangling current-window
    // pointer and skip binding the real drawable when its allocation is reused.
    if (previousContext) {
        windowsOpenGLMakeCurrent(previousWindow, previousContext);
    } else {
        BOXEDWINE_PROFILE_WEBGL_BINDING(SDL_GL_MakeCurrent(nullptr, nullptr));
    }
#endif
    window->destroy(); // will run on main thread (thus block this thread for a bit)

    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(contextMutex);
    U32 result = nextId++;
    SDLGlContextPtr sdlContext = std::make_shared<SDLGlContext>(result, context, pixelFormat, major, minor, profile, flags);

    contextsById.set(result, sdlContext);
    return result;
#endif
}

void KOpenGLSdl::glDestroyContext(KThread* thread, U32 contextId) {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(contextMutex);
    SDLGlContextPtr context = contextsById.get(contextId);

#ifdef __EMSCRIPTEN__
    if (context && context->webglContext) {
        if (thread && thread->currentContext == contextId) {
            BOXEDWINE_PROFILE_WEBGL_BINDING(emscripten_webgl_make_context_current(0));
        }
        if (!context->sharedThreadCanvas) {
            BOXEDWINE_PROFILE_WEBGL_BINDING(emscripten_webgl_destroy_context(toWebGLContext(context->context)));
        }
        if (context->threadCanvas && !context->sharedThreadCanvas && context->canvasSelector.length()) {
            boxedwineUnregisterThreadWebGLCanvas(context->canvasSelector.c_str());
        }
    }
    /* SDL's Emscripten backend, and our shared worker canvas path, may hand
     * multiple Wine GL context records the same underlying WebGL context.
     * Deleting one temporary Wine context can destroy the browser context
     * currently used by a later WineD3D caps context. Only destroy direct
     * WebGL contexts that own a private worker canvas. */
#else
    if (context) {
#ifdef __APPLE__
        macOpenGLDestroyContext(context->context);
#else
        BOXEDWINE_PROFILE_WEBGL_BINDING(SDL_GL_DestroyContext(context->context));
#endif
    }
#endif
    contextsById.remove(contextId);
#ifdef __EMSCRIPTEN__
    hasContexts = contextsById.size() != 0;
    if (context && !hasContexts) {
        // A threaded Wine command stream can release its final context after
        // the application's GDI upload was skipped while GL was still active.
        // Schedule that backing image again now that software can be shown.
        if (XServer* server = XServer::getServer(true)) {
            server->isDisplayDirty = true;
        }
    }
#endif
}

bool KOpenGLSdl::isActive() {
#ifdef __EMSCRIPTEN__
    // Wine retains an EGL surface on the HWND after releasing its D3D device.
    // Its last frame must not suppress GDI once every GL context is gone.
    if (!hasContexts) {
        return false;
    }
#endif
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(windowMutex);
    for (auto& w : sdlWindowById) {
        if (w.value->visible) {
            return true;
        }
    }
    return false;
}

bool KOpenGLSdl::presentedSinceLastCheck() {
    bool result = presented;
    presented = false;
    return result;
}

void KOpenGLSdl::glResizeWindow(const std::shared_ptr<XWindow>& wnd) {
    SDLGlWindowPtr window;
    {
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(windowMutex);
        window = sdlWindowById.get(wnd->id);
    }
    if (window) {
#ifdef __APPLE__
        std::vector<SDLGlContextPtr> contexts;
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(contextMutex);
        for (auto& context : contextsById) {
            if (context.value->currentWindow == window) {
                contexts.push_back(context.value);
            }
        }
        KNativeSystem::getCurrentInput()->runOnUiThread([&window, &wnd, &contexts]() {
            if (!macOpenGLResizeFullscreen(window->window, wnd->width(), wnd->height())) {
                SDL_SetWindowSize(window->window, wnd->width(), wnd->height());
            }
            for (auto& context : contexts) {
                macOpenGLUpdateContext(context->context);
            }
            });
#else
        KNativeSystem::getCurrentInput()->runOnUiThread([&window, &wnd]() {
#if defined(__EMSCRIPTEN__)
            resizeWebGLCanvas(window->window, wnd->width(), wnd->height());
#elif defined(BOXEDWINE_MSVC)
            if (!windowsOpenGLResizeFullscreen(window->window, wnd->width(), wnd->height())) {
                sdlStatusBarSetWindowSize(window->window, wnd->width(), wnd->height());
            }
#elif defined(__linux__)
            if (!linuxOpenGLResizeFullscreen(window->window, wnd->width(), wnd->height())) {
                SDL_SetWindowSize(window->window, wnd->width(), wnd->height());
            }
#else
            SDL_SetWindowSize(window->window, wnd->width(), wnd->height());
#endif
            });
#endif
    }
}

#ifndef __EMSCRIPTEN__
static U32 eglVsyncFps() {
    static U32 fps = []() -> U32 {
        const char* value = getenv("BOXEDWINE_EGL_VSYNC_FPS");
        if (value && *value) {
            char* end = nullptr;
            long parsed = strtol(value, &end, 10);
            if (!*end && parsed >= 0 && parsed <= 1000) {
                return (U32)parsed;
            }
            kwarn("Invalid BOXEDWINE_EGL_VSYNC_FPS; using 60");
        }
        // Old games can advance their simulation once per synchronized frame.
        // Host VSync alone would let them run at 240 FPS on a 240 Hz monitor.
        return 60;
    }();
    return fps;
}

void SDLGlWindow::paceSwap(S32 interval) {
    U32 fps = eglVsyncFps();
    U64 now = KSystem::getMicroCounter();
    if (interval > 0 && fps) {
        U64 period = (1000000 + fps - 1) / fps;
        if (nextSwapTime && now < nextSwapTime) {
            while (now < nextSwapTime) {
                // Include rendering and the host swap in the frame budget.
                // Sleep without spinning; carry small sleep overruns forward
                // so millisecond timer rounding doesn't reduce 60 FPS to 56.
                SDL_Delay((U32)((nextSwapTime - now + 999) / 1000));
                now = KSystem::getMicroCounter();
            }
            nextSwapTime = now - nextSwapTime < period ? nextSwapTime + period : now + period;
        } else {
            // A slow render or a paused debugger must not cause catch-up swaps.
            nextSwapTime = now + period;
        }
    } else {
        nextSwapTime = 0;
    }

    static bool logSwaps = getenv("BOXEDWINE_EGL_SWAP_LOG") != nullptr;
    if (logSwaps) {
        if (!swapLogStart) {
            swapLogStart = now;
        } else {
            ++swapLogFrames;
            if (now - swapLogStart >= 2000000) {
                klog_fmt("EGL swaps: drawable=%u interval=%d cap=%u fps=%.2f",
                    drawable ? drawable->id : 0, interval, fps,
                    swapLogFrames * 1000000.0 / (now - swapLogStart));
                swapLogStart = now;
                swapLogFrames = 0;
            }
        }
    }
}
#endif

#ifdef BOXEDWINE_SCREEN_CAPTURE
#ifndef GL_BGRA
#define GL_BGRA 0x80E1
#endif
#ifndef GL_READ_FRAMEBUFFER
#define GL_READ_FRAMEBUFFER 0x8CA8
#endif
#ifndef GL_READ_FRAMEBUFFER_BINDING
#define GL_READ_FRAMEBUFFER_BINDING 0x8CAA
#endif
#ifndef GL_PIXEL_PACK_BUFFER
#define GL_PIXEL_PACK_BUFFER 0x88EB
#endif
#ifndef GL_PIXEL_PACK_BUFFER_BINDING
#define GL_PIXEL_PACK_BUFFER_BINDING 0x88ED
#endif

// Reads the back buffer for local-server capture and automation, and restores
// every piece of state it changes so the game sees none.
static void captureGlFrame(const std::shared_ptr<XDrawable>& d) {
#ifdef BOXEDWINE_RECORDER
    if (Recorder::instance || Player::instance) {
        ScreenCapture::enabled = true;
        if (Recorder::instance) {
            ScreenCapture::noteDemand();
        }
    }
#endif
    U64 readSequence = 0;
    if (!ScreenCapture::onGlSwap(&readSequence) || !pglReadPixels || !pglGetIntegerv || !pglPixelStorei || !pglReadBuffer) {
        return;
    }
    U32 width = d->width();
    U32 height = d->height();
    if (!width || !height) {
        return;
    }
    S32 x = 0;
    S32 y = 0;
    if (XServer* server = XServer::getServer(true)) {
        XWindowPtr wnd = server->getWindow(d->id);
        if (wnd) {
            wnd->windowToScreen(x, y);
        }
    }

    GLint packAlignment = 4, packRowLength = 0, packSkipRows = 0, packSkipPixels = 0;
    GLint readBuffer = GL_BACK, doubleBuffer = 1, readFramebuffer = 0, packBuffer = 0;
    pglGetIntegerv(GL_PACK_ALIGNMENT, &packAlignment);
    pglGetIntegerv(GL_PACK_ROW_LENGTH, &packRowLength);
    pglGetIntegerv(GL_PACK_SKIP_ROWS, &packSkipRows);
    pglGetIntegerv(GL_PACK_SKIP_PIXELS, &packSkipPixels);
    pglGetIntegerv(GL_READ_BUFFER, &readBuffer);
#ifndef __EMSCRIPTEN__
    pglGetIntegerv(GL_DOUBLEBUFFER, &doubleBuffer);
#endif
    if (ext_glBindFramebuffer) {
        pglGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &readFramebuffer);
        if (readFramebuffer) {
            ext_glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
        }
    }
    if (ext_glBindBuffer) {
        pglGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &packBuffer);
        if (packBuffer) {
            ext_glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        }
    }
    pglReadBuffer(doubleBuffer ? GL_BACK : GL_FRONT);
    pglPixelStorei(GL_PACK_ALIGNMENT, 4);
    pglPixelStorei(GL_PACK_ROW_LENGTH, 0);
    pglPixelStorei(GL_PACK_SKIP_ROWS, 0);
    pglPixelStorei(GL_PACK_SKIP_PIXELS, 0);

    // Reused across swaps: this runs up to about 60 times a second.
    static thread_local std::vector<U8> pixels;
    pixels.resize((size_t)width * height * 4);
#ifdef __EMSCRIPTEN__
    // WebGL guarantees RGBA readback; GL_BGRA is a desktop extension.
    pglReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
#else
    pglReadPixels(0, 0, width, height, GL_BGRA, GL_UNSIGNED_BYTE, pixels.data());
#endif

    pglPixelStorei(GL_PACK_ALIGNMENT, packAlignment);
    pglPixelStorei(GL_PACK_ROW_LENGTH, packRowLength);
    pglPixelStorei(GL_PACK_SKIP_ROWS, packSkipRows);
    pglPixelStorei(GL_PACK_SKIP_PIXELS, packSkipPixels);
    if (packBuffer) {
        ext_glBindBuffer(GL_PIXEL_PACK_BUFFER, packBuffer);
    }
    if (readFramebuffer) {
        ext_glBindFramebuffer(GL_READ_FRAMEBUFFER, readFramebuffer);
    }
    pglReadBuffer(readBuffer);

    ScreenCapture::setGlFrame(d->id, x, y, width, height, pixels.data(),
#ifdef __EMSCRIPTEN__
        true, readSequence
#else
        false, readSequence
#endif
    );
}
#endif

void KOpenGLSdl::glSwapBuffers(KThread* thread, const std::shared_ptr<XDrawable>& d) {
    if (d->eglSwapInterval >= 0 && !d->isWindow) {
        if (pglFlush) pglFlush();
        return;
    }
    if (d->isPBuffer) {
        pglFlush();
        return;
    }
    SDLGlWindowPtr window;
    {
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(windowMutex);
        window = sdlWindowById.get(d->id);
    }
    if (window) {
        window->showWindow(true);
#ifdef BOXEDWINE_SCREEN_CAPTURE
        captureGlFrame(d);
#endif
#ifdef __EMSCRIPTEN__
        SDLGlContextPtr currentContext;
        if (thread && thread->currentContext) {
            BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(contextMutex);
            currentContext = contextsById.get(thread->currentContext);
        }
        bool useDirectWebGLContext = currentContext && currentContext->webglContext;
        bool usePrivateThreadCanvas = currentContext && currentContext->threadCanvas && useThreadWebGLCanvas();
#endif
#ifdef __EMSCRIPTEN__
        if (useDirectWebGLContext) {
            if (pglFlush) {
                pglFlush();
            }
            // Both worker-local and shared-thread contexts present into the
            // same layer as GDI; the transferred SDL canvas sits underneath it.
            if (usePrivateThreadCanvas || !useThreadWebGLCanvas()) {
                boxedwinePresentCurrentWebGLFrame(d->width(), d->height());
            }
        } else {
            if (pglFlush) {
                pglFlush();
            }
            SDL_GL_SwapWindow(window->window);
        }
        if (usePrivateThreadCanvas) {
            // Wine can resize its current drawable without binding it again.
            // Resize the worker-owned drawing buffer too, on its owning
            // thread, so the next frame uses the new drawable dimensions.
            boxedwineRegisterThreadWebGLCanvas(currentContext->canvasSelector.c_str(), d->width(), d->height());
        } else {
            resizeWebGLCanvas(window->window, d->width(), d->height());
        }
#elif defined(__APPLE__)
        SDLGlContextPtr context;
        {
            BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(contextMutex);
            context = contextsById.get(thread->currentContext);
        }
        if (context) {
            if (d->eglSwapInterval >= 0) {
                macOpenGLSetSwapInterval(context->context, d->eglSwapInterval);
            }
            macOpenGLSwapBuffers(context->context);
        }
#else
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
        if (d->eglSwapInterval >= 0 && !linuxOpenGLSetSwapInterval(window->window, d->eglSwapInterval) && !window->swapIntervalWarning) {
#else
        if (d->eglSwapInterval >= 0 && sdlSwapInterval() != d->eglSwapInterval &&
                !SDL_GL_SetSwapInterval(d->eglSwapInterval) && !window->swapIntervalWarning) {
#endif
            kwarn_fmt("EGL native swap interval unavailable: %s", SDL_GetError());
            window->swapIntervalWarning = true;
        }
        if (pglFlush) {
            pglFlush();
        }
#ifdef BOXEDWINE_MSVC
        if (!windowsOpenGLSwapBuffers(window->window))
#elif defined(__linux__)
        if (!linuxOpenGLSwapBuffers(window->window))
#endif
        SDL_GL_SwapWindow(window->window);
#endif
#ifndef __EMSCRIPTEN__
        if (d->eglSwapInterval >= 0) {
            window->paceSwap(d->eglSwapInterval);
        }
#endif
        presented = true;
#ifdef __EMSCRIPTEN__
        if (thread && thread->cpu) {
            thread->cpu->yield = true;
#ifdef BOXEDWINE_MULTI_THREADED
            platformRequestFrameYield();
#endif
        }
#endif
    }
}

void KOpenGLSdl::glCreateWindow(KThread* thread, const std::shared_ptr<XWindow>& wnd, const CLXFBConfigPtr& cfg) {
    SDLGlWindowPtr window;
    {
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(windowMutex);
        window = sdlWindowById.get(wnd->id);
    }
    if (!window) {
        KNativeSystem::getCurrentInput()->runOnUiThread([&]() {
            BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(windowMutex);
            // Another caller may have created the window while this callback
            // was queued. Keep creation and publication on the UI thread.
            window = sdlWindowById.get(wnd->id);
            if (window) {
                return;
            }
            window = SDLGlWindow::createWindow(cfg->glPixelFormat, 0, 0, 0, 0, wnd->width(), wnd->height(), wnd);
            if (window) {
                window->drawable = wnd;
                sdlWindowById.set(wnd->id, window);
            }
            });
        if (window) {
#ifdef __EMSCRIPTEN__
            if (!deferGlWindowShowUntilSwap()) {
                window->showWindow(true);
            }
#endif
        }
    }
}

void KOpenGLSdl::glDestroyWindow(KThread* thread, const std::shared_ptr<XWindow>& wnd) {
#ifdef BOXEDWINE_SCREEN_CAPTURE
    ScreenCapture::clearGlFrame(wnd->id);
#endif
    if (XServer::getServer(true)) {
        XServer::getServer()->clearFakeFullScreenWindow(wnd);
    }
    // The last reference dispatches destruction to the UI thread. That thread
    // can be inside a GDI draw waiting for windowMutex in isActive().
    SDLGlWindowPtr window;
    {
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(windowMutex);
        window = sdlWindowById.get(wnd->id);
#ifdef __APPLE__
        if (window) {
            BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(contextMutex);
            for (auto& context : contextsById) {
                if (context.value->currentWindow == window) {
                    macOpenGLDetachContext(context.value->context);
                    context.value->currentWindow = nullptr;
                }
            }
        }
#endif
        sdlWindowById.remove(wnd->id);
    }
}


bool KOpenGLSdl::glCreatePbuffer(KThread* thread, const std::shared_ptr<XDrawable>& pbuffer, const CLXFBConfigPtr& cfg) {
    (void)thread;
#ifdef __APPLE__
    void* nativePbuffer = macOpenGLCreatePbuffer(pbuffer->width(), pbuffer->height());
    if (nativePbuffer) {
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(pbufferMutex);
        pbuffersById.set(pbuffer->id, nativePbuffer);
        return true;
    }

    // CGL advertises pbuffer-capable formats on modern Apple Silicon, but
    // CGLCreatePBuffer returns kCGLBadDrawable. Apple recommends an off-screen
    // window (or FBO) as the replacement, and a hidden Cocoa view preserves the
    // default-framebuffer semantics expected by GLX clients.
    SDLGlWindowPtr window;
    KNativeSystem::getCurrentInput()->runOnUiThread([&]() {
        window = SDLGlWindow::createWindow(cfg->glPixelFormat, 0, 0, 0, 0, pbuffer->width(), pbuffer->height(), nullptr);
        });
    if (!window) {
        return false;
    }
    window->drawable = pbuffer;
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(windowMutex);
    sdlWindowById.set(pbuffer->id, window);
    return true;
#else
    (void)cfg;
    return false;
#endif
}

void KOpenGLSdl::glDestroyPbuffer(KThread* thread, const std::shared_ptr<XDrawable>& pbuffer) {
    (void)thread;
#ifdef __APPLE__
    void* nativePbuffer = nullptr;
    {
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(pbufferMutex);
        nativePbuffer = pbuffersById.get(pbuffer->id);
        pbuffersById.remove(pbuffer->id);
    }
    macOpenGLDestroyPbuffer(nativePbuffer);

    SDLGlWindowPtr window;
    {
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(windowMutex);
        window = sdlWindowById.get(pbuffer->id);
        if (window) {
            sdlWindowById.remove(pbuffer->id);
        }
    }
    if (window) {
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(contextMutex);
        for (auto& context : contextsById) {
            if (context.value->currentPbufferWindow == window) {
                macOpenGLDetachContext(context.value->context);
                context.value->currentPbufferWindow = nullptr;
            }
        }
    }
#else
    (void)pbuffer;
#endif
}

GLPixelFormatPtr KOpenGLSdl::getFormat(U32 pixelFormatId) {
    return PlatformOpenGL::getFormat(pixelFormatId);
}

void KOpenGLSdl::warpMouse(int x, int y) {
    DISPATCH_MAIN_THREAD_BLOCK_THIS_BEGIN
        SDLGlWindowPtr wnd = currentWindow.lock();
        if (wnd) {
            warpSdlMouse(wnd->window, x, y);
        }
    DISPATCH_MAIN_THREAD_BLOCK_END
}

U32 KOpenGLSdl::getLastUpdateTime() {
    return lastUpdateTime;
}

void KOpenGLSdl::hideCurrentWindow() {
    SDLGlWindowPtr wnd = currentWindow.lock();
    if (wnd) {
        currentWindow.reset();
        DISPATCH_MAIN_THREAD_BLOCK_BEGIN
        wnd->showWindow(false);
        DISPATCH_MAIN_THREAD_BLOCK_END
    }    
}

void SDLGL::iterateFormats(std::function<void(const GLPixelFormatPtr& format)> callback) {
    PlatformOpenGL::iterateFormats(callback);
}


static int sdlOpenExtensionsLoaded = false;

static void* getSdlOpenGLProcAddress(const char* name) {
#ifdef __EMSCRIPTEN__
    if (boxedwineIsUnsupportedEmscriptenGLProcAddress(name)) {
        return nullptr;
    }
#endif
    void* proc = reinterpret_cast<void*>(SDL_GL_GetProcAddress(name));
#ifdef __APPLE__
    if (!proc) proc = macOpenGLGetProcAddressFallback(name);
#endif
    return proc;
}

#ifdef BOXEDWINE_OPENGL_BOOTSTRAP_TEST_ONLY
void* SDLGL::testGetOpenGLProcAddress(const char* name) {
    return getSdlOpenGLProcAddress(name);
}
#endif

#undef GL_FUNCTION
#define GL_FUNCTION(func, RET, PARAMS, ARGS, PRE, POST, LOG)

#undef GL_FUNCTION_FMT
#define GL_FUNCTION_FMT(func, RET, PARAMS, ARGS, PRE, POST, LOG)

#undef GL_FUNCTION_CUSTOM
#define GL_FUNCTION_CUSTOM(func, RET, PARAMS)

#undef GL_EXT_FUNCTION
#define GL_EXT_FUNCTION(func, RET, PARAMS) ext_gl##func = (gl##func##_func)getSdlOpenGLProcAddress("gl" #func);

void glExtensionsLoaded();

static void loadSdlExtensions() {
    if (!sdlOpenExtensionsLoaded) {
        sdlOpenExtensionsLoaded = true;
        #include "../glfunctions.h"
        #include "../glfunctions_ext.h"
        glExtensionsLoaded();
    }
}

#ifdef _DEBUG
void enableDebug();
#endif

#ifdef __EMSCRIPTEN__
bool KOpenGLSdl::glRestoreCurrentContext(KThread* thread) {
    if (!thread->currentContext) {
        return true;
    }
    SDLGlContextPtr context;
    {
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(contextMutex);
        context = contextsById.get(thread->currentContext);
    }
    if (!context || !context->context) {
        return false;
    }
    EMSCRIPTEN_WEBGL_CONTEXT_HANDLE handle = context->webglContext
            ? toWebGLContext(context->context) : context->sdlWebGLContext;
    if (!handle) {
        return false;
    }
    if (emscripten_webgl_get_current_context() == handle) {
        return true;
    }
    // SDL's EGL handle is opaque and need not identify the WebGL context.
    // Select the saved WebGL handle without recreating a drawable or trusting
    // SDL's cached current-window/context pair after another guest thread ran.
    bool restored = BOXEDWINE_PROFILE_WEBGL_BINDING(emscripten_webgl_make_context_current(handle)) == EMSCRIPTEN_RESULT_SUCCESS
            && emscripten_webgl_get_current_context() == handle;
    if (!restored) {
        kwarn_fmt("Could not restore guest GL context %u", thread->currentContext);
    }
    return restored;
}
#endif

bool KOpenGLSdl::glMakeCurrent(KThread* thread, const std::shared_ptr<XDrawable>& d, U32 contextId) {
    SDLGlContextPtr context;
    {
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(contextMutex);
        context = contextsById.get(contextId);
    }
    if (contextId && !context) {
        return false;
    }
    if (!context) {
        {
            BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(contextMutex);
            context = contextsById.get(thread->currentContext);
        }
#ifdef __EMSCRIPTEN__
        if (context && context->webglContext) {
            BOXEDWINE_PROFILE_WEBGL_BINDING(emscripten_webgl_make_context_current(0));
        } else {
            KNativeSystem::getCurrentInput()->runOnUiThread([]() {
                BOXEDWINE_PROFILE_WEBGL_BINDING(SDL_GL_MakeCurrent(nullptr, 0));
                });
#ifndef BOXEDWINE_MULTI_THREADED
            // A cooperative restore selects WebGL directly. SDL may already
            // consider itself unbound, so ensure the actual binding is cleared.
            BOXEDWINE_PROFILE_WEBGL_BINDING(emscripten_webgl_make_context_current(0));
#endif
        }
#elif defined(__APPLE__)
        macOpenGLClearCurrent();
#else
        if (!BOXEDWINE_PROFILE_WEBGL_BINDING(SDL_GL_MakeCurrent(nullptr, 0))) {
            return false;
        }
#endif
        // Unbind before dropping the last reference to a native drawable.
        // Window destruction can dispatch to the UI thread, so release those
        // references outside the context lock as well.
        SDLGlWindowPtr window, pbufferWindow;
        if (context) {
            BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(contextMutex);
            window = std::move(context->currentWindow);
            pbufferWindow = std::move(context->currentPbufferWindow);
            if (window) window->drawable = nullptr;
        }
        return true;
    } else {
#ifdef __APPLE__
        if (d->isEglSurfaceless) {
            // Wine's service-desktop rendering uses FBOs with EGL_NO_SURFACE.
            // Attaching the shared placeholder to a hidden Cocoa window makes
            // glFinish try to present it and can crash Apple's GL renderer.
            KNativeSystem::getCurrentInput()->runOnUiThread([&]() {
                macOpenGLDetachContext(context->context);
                });
            if (!macOpenGLMakeCurrent(context->context)) return false;
            context->currentWindow = nullptr;
            context->currentPbufferWindow = nullptr;
            loadSdlExtensions();
            context->initializeDrawableState(d);
            return true;
        }
#endif
        if (d->isPBuffer) {
            void* nativePbuffer = nullptr;
            {
                BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(pbufferMutex);
                nativePbuffer = pbuffersById.get(d->id);
            }
#ifdef __APPLE__
            if (nativePbuffer && macOpenGLMakeCurrentPbuffer(context->context, nativePbuffer)) {
                context->currentWindow = nullptr;
                context->currentPbufferWindow = nullptr;
                loadSdlExtensions();
                context->initializeDrawableState(d);
#ifdef _DEBUG
                enableDebug();
#endif
                return true;
            }
            if (!nativePbuffer) {
                SDLGlWindowPtr pbufferWindow;
                {
                    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(windowMutex);
                    pbufferWindow = sdlWindowById.get(d->id);
                }
                bool attached = false;
                if (pbufferWindow) {
                    KNativeSystem::getCurrentInput()->runOnUiThread([&]() {
                        attached = macOpenGLSetWindow(context->context, pbufferWindow->window);
                        });
                }
                if (attached && macOpenGLMakeCurrent(context->context)) {
                    context->currentWindow = nullptr;
                    context->currentPbufferWindow = pbufferWindow;
                    loadSdlExtensions();
                    context->initializeDrawableState(d);
#ifdef _DEBUG
                    enableDebug();
#endif
                    return true;
                }
            }
#endif
            return false;
        }
        SDLGlWindowPtr window;

        {
            BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(windowMutex);
            window = sdlWindowById.get(d->id);
        }
        if (!window || context->pixelFormat->nativeId != window->pixelFormat->nativeId) {
            // Do not hold the map lock while waiting for the UI thread. Recheck
            // under the lock there so concurrent callers reuse a compatible
            // window that another caller just published.
            KNativeSystem::getCurrentInput()->runOnUiThread([&]() {
                BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(windowMutex);
                window = sdlWindowById.get(d->id);
                if (window && context->pixelFormat->nativeId != window->pixelFormat->nativeId) {
                    window->destroy();
                    sdlWindowById.remove(d->id);
                    window = nullptr;
                }
                if (!window) {
                    XWindowPtr drawableWindow;
                    if (d && d->isWindow) {
                        drawableWindow = std::dynamic_pointer_cast<XWindow>(d);
                    }
                    window = SDLGlWindow::createWindow(context->pixelFormat, context->major, context->minor, context->profile, context->flags, d->width(), d->height(), drawableWindow);
                    if (window && window->window) {
                        window->drawable = d;
                        sdlWindowById.set(d->id, window);
                    }
                }
                });
            if (!window || !window->window) {
                kwarn("KOpenGLSdl::glMakeCurrent failed to create an SDL GL window");
                return false;
            }
        }
#ifdef __EMSCRIPTEN__
        bool createdContext = !context->context;
#endif
        if (!context->context) {
#ifdef __EMSCRIPTEN__
            XWindowPtr drawableWindow;
            if (d && d->isWindow) {
                drawableWindow = std::dynamic_pointer_cast<XWindow>(d);
            }
            bool useDirectContext = useDirectEmscriptenWebGLContext(d->width(), d->height(), drawableWindow);
            if (useDirectContext) {
                if (useThreadWebGLCanvas()) {
                    context->sharedThreadCanvas = useSharedThreadWebGLCanvas(d->width(), d->height(), drawableWindow);
                    context->canvasSelector = context->sharedThreadCanvas
                            ? "#boxedwine-webgl-thread-shared"
                            : "#boxedwine-webgl-thread-" + std::to_string(context->id);
                    if (boxedwineRegisterThreadWebGLCanvas(context->canvasSelector.c_str(), d->width(), d->height())) {
                        context->context = toSDLGLContext(createWebGLContextForTarget(context->canvasSelector.c_str(), context->major, context->minor));
                        context->threadCanvas = context->context != nullptr;
                        context->webglContext = context->context != nullptr;
                    }
                }
                if (!context->context) {
                    KNativeSystem::getCurrentInput()->runOnUiThread([&]() {
                        context->context = toSDLGLContext(createWebGLContext(context->major, context->minor));
                        });
                    context->threadCanvas = context->context != nullptr;
                    context->webglContext = context->context != nullptr;
                }
            }
            if (!context->context) {
                KNativeSystem::getCurrentInput()->runOnUiThread([&]() {
                    context->context = BOXEDWINE_PROFILE_WEBGL_BINDING(SDL_GL_CreateContext(window->window));
                    });
                context->threadCanvas = false;
                context->webglContext = false;
            }
            if (!context->context) {
                kwarn("KOpenGLSdl::glMakeCurrent Emscripten GL context creation failed");
                return false;
            }
#else
            KNativeSystem::getCurrentInput()->runOnUiThread([&]() {
                context->context = BOXEDWINE_PROFILE_WEBGL_BINDING(SDL_GL_CreateContext(window->window));
#if defined(__EMSCRIPTEN__) && defined(BOXEDWINE_MULTI_THREADED)
                resizeWebGLCanvas(window->window, d->width(), d->height());
#endif
                });
            if (!context->context) {
                kwarn_fmt("KOpenGLSdl::glMakeCurrent SDL_GL_CreateContext failed: %s", SDL_GetError());
                return false;
            }
#endif
        }
        bool result = false;
#ifdef __EMSCRIPTEN__
        if (context->threadCanvas && useThreadWebGLCanvas() && context->canvasSelector.length()) {
            boxedwineRegisterThreadWebGLCanvas(context->canvasSelector.c_str(), d->width(), d->height());
        }
        if (context->webglContext) {
            result = BOXEDWINE_PROFILE_WEBGL_BINDING(emscripten_webgl_make_context_current(toWebGLContext(context->context))) == EMSCRIPTEN_RESULT_SUCCESS;
        } else {
            KNativeSystem::getCurrentInput()->runOnUiThread([&]() {
                result = BOXEDWINE_PROFILE_WEBGL_BINDING(SDL_GL_MakeCurrent(window->window, context->context));
                if (result) {
                    if (createdContext) {
                        context->sdlWebGLContext = emscripten_webgl_get_current_context();
                    }
                    // Emscripten's EGL shim retains only the most recently created
                    // WebGL handle. Rebinding an older SDL context must select its
                    // original WebGL handle, including its client-array metadata.
                    result = context->sdlWebGLContext &&
                            BOXEDWINE_PROFILE_WEBGL_BINDING(emscripten_webgl_make_context_current(context->sdlWebGLContext)) == EMSCRIPTEN_RESULT_SUCCESS;
                }
                });
        }
#elif defined(__APPLE__)
        bool attached = false;
        KNativeSystem::getCurrentInput()->runOnUiThread([&]() {
            attached = macOpenGLSetWindow(context->context, window->window);
            });
        result = attached && macOpenGLMakeCurrent(context->context);
#elif defined(BOXEDWINE_MSVC)
        result = windowsOpenGLMakeCurrent(window->window, context->context);
#elif defined(__linux__)
        result = linuxOpenGLMakeCurrent(window->window, context->context);
#else
        // Rebinding an already-current WGL context can force an expensive driver
        // synchronization. SDL can prove when both the context and drawable are
        // already current on this host thread, so avoid the redundant call.
        if (SDL_GL_GetCurrentContext() == context->context &&
            SDL_GL_GetCurrentWindow() == window->window) {
            result = true;
        } else {
            result = BOXEDWINE_PROFILE_WEBGL_BINDING(SDL_GL_MakeCurrent(window->window, context->context));
        }
#endif
        if (result) {
            loadSdlExtensions();
            context->initializeDrawableState(d);
#ifdef __EMSCRIPTEN__
            // Wine's masked shader variants require explicit per-context enabling.
            // A missing extension is handled by guest capability filtering.
            emscripten_webgl_enable_extension(emscripten_webgl_get_current_context(), "OES_sample_variables");
            if (createdContext && !context->webglContext && boxedwineNeedsInitialVertexArrayReset()) {
                // SDL's renderer can leave attributes enabled on the canvas's
                // default VAO before the first guest GL context is created.
                // SDL context handles on the same canvas reuse one WebGL
                // context. Reset it only on first guest use; resetting another
                // handle would disable an existing Wine context's arrays.
                GLint attributeCount = 0;
                pglGetIntegerv(GL_MAX_VERTEX_ATTRIBS, &attributeCount);
                for (GLint i = 0; i < attributeCount; ++i) {
                    ext_glDisableVertexAttribArray(i);
                }
            }
#endif
#ifdef _DEBUG
            enableDebug();
#endif
            context->currentWindow = window;
            context->currentPbufferWindow = nullptr;
#ifdef __EMSCRIPTEN__
            // Capability probes bind contexts without ever presenting a frame.
            // Keep GDI visible until the guest actually swaps the GL window.
            if (!deferGlWindowShowUntilSwap()) {
                window->showWindow(true);
            }
#endif
            return true;
        } else {
            kwarn_fmt("KOpenGLSdl::glMakeCurrent SDL_GL_MakeCurrent failed: %s", SDL_GetError());
        }
    }
    
    return false;
}

// GLAPI void APIENTRY glFinish( void ) {
static void sdl_glFinish(CPU* cpu) {	
    pglFinish();
}

// GLAPI void APIENTRY glFlush( void ) {
static void sdl_glFlush(CPU* cpu) {
    KThread* thread = cpu->thread;
    if (thread->currentContext) {
        SDLGlContextPtr context;
        {
            BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(KOpenGLSdl::contextMutex);
            context = KOpenGLSdl::contextsById.get(thread->currentContext);
        }
        if (context && context->currentWindow) {
#ifdef __EMSCRIPTEN__
            if (!deferGlWindowShowUntilSwap())
#endif
            context->currentWindow->showWindow(true);
#ifdef __APPLE__
            // Single-buffered clients may keep a context current and only flush.
            // Apply queued drawable updates here without swapping their buffers.
            macOpenGLFlush(context->context);
            return;
#elif defined(BOXEDWINE_MSVC)
            windowsOpenGLSwapBuffers(context->currentWindow->window, false);
#elif defined(__linux__) && !defined(__EMSCRIPTEN__)
            linuxOpenGLSwapBuffers(context->currentWindow->window, false);
#endif
        }
    }
    pglFlush();	
}

#undef GL_FUNCTION
#define GL_FUNCTION(func, RET, PARAMS, ARGS, PRE, POST, LOG) pgl##func = (gl##func##_func)getSdlOpenGLProcAddress("gl" #func);

#undef GL_FUNCTION_FMT
#define GL_FUNCTION_FMT(func, RET, PARAMS, ARGS, PRE, POST, LOG) pgl##func = (gl##func##_func)getSdlOpenGLProcAddress("gl" #func);

#undef GL_FUNCTION_CUSTOM
#define GL_FUNCTION_CUSTOM(func, RET, PARAMS) pgl##func = (gl##func##_func)getSdlOpenGLProcAddress("gl" #func);

#undef GL_EXT_FUNCTION
#define GL_EXT_FUNCTION(func, RET, PARAMS)

static void initSdlOpenGL() {
    const char* openGL = nullptr;
    if (KSystem::openglLib.length()) {
        openGL = KSystem::openglLib.c_str();
    }
    // -novideo starts SDL with events only. Wine 11 resolves its GL dispatch
    // table before creating a drawable, so SDL's later implicit video init in
    // SDL_CreateWindow is too late: it would leave every core pgl entry null.
    KNativeSystem::getCurrentInput()->runOnUiThread([openGL]() {
        if (!(SDL_WasInit(SDL_INIT_VIDEO) & SDL_INIT_VIDEO)) {
#ifdef __APPLE__
            if (KSystem::videoOption == VIDEO_NO_WINDOW) {
                SDL_SetHintWithPriority(SDL_HINT_MAC_BACKGROUND_APP, "1", SDL_HINT_OVERRIDE);
            }
#endif
            if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
                kpanic_fmt("Could not initialize SDL video for OpenGL: %s", SDL_GetError());
            }
        }
        if (!SDL_GL_LoadLibrary(openGL)) {
            kpanic_fmt("Could not load SDL OpenGL library: %s", SDL_GetError());
        }
        });
    
#include "../glfunctions.h"

    int99Callback[Finish] = sdl_glFinish;
    int99Callback[Flush] = sdl_glFlush;

    pglFinish = (pfnglFinish)getSdlOpenGLProcAddress("glFinish");
    pglFlush = (pfnglFlush)getSdlOpenGLProcAddress("glFlush");
#ifdef __APPLE__
    // Apple's framework lookup is context-independent. Wine resolves the DSA
    // functions for its internal offscreen surfaces before making a context
    // current, so publish extensions (including our fallbacks) at bootstrap.
    loadSdlExtensions();
#endif
}

KOpenGLPtr SDLGL::create() {
    initSdlOpenGL();
    return std::make_shared<KOpenGLSdl>();
}

#ifdef _DEBUG
void APIENTRY glDebugOutput(GLenum source, GLenum type, unsigned int id, GLenum severity, GLsizei length, const char* message, const void* userParam)
{
    // ignore non-significant error/warning codes
    if (id == 131169 || id == 131185 || id == 131218 || id == 131204) return;

    std::cout << "---------------" << std::endl;
    std::cout << "Debug message (" << id << "): " << message << std::endl;

    switch (source)
    {
    case GL_DEBUG_SOURCE_API:             std::cout << "Source: API"; break;
    case GL_DEBUG_SOURCE_WINDOW_SYSTEM:   std::cout << "Source: Window System"; break;
    case GL_DEBUG_SOURCE_SHADER_COMPILER: std::cout << "Source: Shader Compiler"; break;
    case GL_DEBUG_SOURCE_THIRD_PARTY:     std::cout << "Source: Third Party"; break;
    case GL_DEBUG_SOURCE_APPLICATION:     std::cout << "Source: Application"; break;
    case GL_DEBUG_SOURCE_OTHER:           std::cout << "Source: Other"; break;
    } std::cout << std::endl;

    switch (type)
    {
    case GL_DEBUG_TYPE_ERROR:               std::cout << "Type: Error"; break;
    case GL_DEBUG_TYPE_DEPRECATED_BEHAVIOR: std::cout << "Type: Deprecated Behaviour"; break;
    case GL_DEBUG_TYPE_UNDEFINED_BEHAVIOR:  std::cout << "Type: Undefined Behaviour"; break;
    case GL_DEBUG_TYPE_PORTABILITY:         std::cout << "Type: Portability"; break;
    case GL_DEBUG_TYPE_PERFORMANCE:         std::cout << "Type: Performance"; break;
    case GL_DEBUG_TYPE_MARKER:              std::cout << "Type: Marker"; break;
    case GL_DEBUG_TYPE_PUSH_GROUP:          std::cout << "Type: Push Group"; break;
    case GL_DEBUG_TYPE_POP_GROUP:           std::cout << "Type: Pop Group"; break;
    case GL_DEBUG_TYPE_OTHER:               std::cout << "Type: Other"; break;
    } std::cout << std::endl;

    switch (severity)
    {
    case GL_DEBUG_SEVERITY_HIGH:         std::cout << "Severity: high"; break;
    case GL_DEBUG_SEVERITY_MEDIUM:       std::cout << "Severity: medium"; break;
    case GL_DEBUG_SEVERITY_LOW:          std::cout << "Severity: low"; break;
    case GL_DEBUG_SEVERITY_NOTIFICATION: std::cout << "Severity: notification"; break;
    } std::cout << std::endl;
    std::cout << std::endl;
}

void enableDebug() {
    int glFlags;
    pglGetIntegerv(GL_CONTEXT_FLAGS, &glFlags);
    if (glFlags & GL_CONTEXT_FLAG_DEBUG_BIT)
    {
        pglEnable(GL_DEBUG_OUTPUT);
        pglEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS);
        ext_glDebugMessageCallback(glDebugOutput, nullptr);
        ext_glDebugMessageControl(GL_DONT_CARE, GL_DONT_CARE, GL_DONT_CARE, 0, nullptr, GL_TRUE);
    }
}

#endif

#endif
