/* Copyright (C) 2012-2026 The BoxedWine Team. GPL-2.0-or-later. */
#define NOMINMAX
#include <Windows.h>
#include "../sdl/sdlWindow.h"
#include "../sdl/sdlNativeWindow.h"
#include <SDL3/SDL_opengl.h>
#include "windowsOpenGL.h"
#include <mutex>
#include <atomic>
#include <array>
#include "windowsOpenGLGamma.h"

namespace {
struct GammaState {
    std::array<Uint16, 768> ramp;
    Uint64 revision = 1;
    Uint32 owner = 0;
    bool identity = true;
    GammaState() { for (int c = 0; c < 3; ++c) for (int i = 0; i < 256; ++i) ramp[c * 256 + i] = i * 257; }
};
std::mutex gammaMutex;
GammaState gammaState;
GammaState gammaSnapshot() {
    std::lock_guard<std::mutex> lock(gammaMutex);
    return gammaState;
}
constexpr const char* presentationKey = "Boxedwine.OpenGL.Fullscreen";
constexpr int pbufferLost = 0x2036;
using CreatePbuffer = HANDLE (WINAPI*)(HDC, int, int, int, const int*);
using GetPbufferDC = HDC (WINAPI*)(HANDLE);
using ReleasePbufferDC = int (WINAPI*)(HANDLE, HDC);
using DestroyPbuffer = BOOL (WINAPI*)(HANDLE);
using QueryPbuffer = BOOL (WINAPI*)(HANDLE, int, int*);
using MakeContextCurrent = BOOL (WINAPI*)(HDC, HDC, HGLRC);
using GetDriverPixelFormat = int (WINAPI*)(HDC);

// A selected Mesa library can coexist with the system opengl32.dll. Never use
// statically imported GL/WGL functions with a context belonging to that library.
struct GLFunctions {
    GetDriverPixelFormat getPixelFormat = reinterpret_cast<GetDriverPixelFormat>(SDL_GL_GetProcAddress("wglGetPixelFormat"));
#define LOAD_GL(name) decltype(&::name) name = reinterpret_cast<decltype(&::name)>(SDL_GL_GetProcAddress(#name));
    LOAD_GL(glGetBooleanv)
    LOAD_GL(glGetIntegerv)
    LOAD_GL(glGetFloatv)
    LOAD_GL(glIsEnabled)
    LOAD_GL(glEnable)
    LOAD_GL(glDisable)
    LOAD_GL(glColorMask)
    LOAD_GL(glDrawBuffer)
    LOAD_GL(glReadBuffer)
    LOAD_GL(glClearColor)
    LOAD_GL(glClear)
    LOAD_GL(glFlush)
    LOAD_GL(wglGetCurrentDC)
    LOAD_GL(wglGetCurrentContext)
    LOAD_GL(wglSwapLayerBuffers)
#undef LOAD_GL
    bool available() const {
        return getPixelFormat && glGetBooleanv && glGetIntegerv && glGetFloatv && glIsEnabled &&
            glEnable && glDisable && glColorMask && glDrawBuffer && glReadBuffer &&
            glClearColor && glClear && glFlush && wglGetCurrentDC &&
            wglGetCurrentContext && wglSwapLayerBuffers;
    }
};

struct Presentation {
    GLFunctions gl;
    std::mutex mutex;
    std::atomic<int> width, height;
    int backingWidth = 0, backingHeight = 0;
    std::atomic<bool> aspect;
    std::atomic<bool> enabled{true};
    bool runtimeManaged = false;
    HDC windowDC = nullptr, backingDC = nullptr;
    HANDLE backing = nullptr;
    CreatePbuffer create = nullptr;
    GetPbufferDC getDC = nullptr;
    ReleasePbufferDC releaseDC = nullptr;
    DestroyPbuffer destroy = nullptr;
    QueryPbuffer query = nullptr;
    MakeContextCurrent makeCurrent = nullptr;
    PFNGLBINDFRAMEBUFFERPROC bindFramebuffer = nullptr;
    PFNGLBLITFRAMEBUFFERPROC blitFramebuffer = nullptr;
    PFNGLCOLORMASKIPROC colorMaskIndexed = nullptr;
    bool srgb = false;
    bool doubleBuffered = true;
    bool warned = false;
    WindowsGammaPresenter gamma;
    WindowsOpenGLDispatch dispatch;

    Presentation(int width, int height, bool aspect, const WindowsOpenGLDispatch& dispatch) : width(width), height(height), aspect(aspect), dispatch(dispatch) {}
    void onWindowThread(std::function<void()> callback) {
        dispatch(std::move(callback));
    }
    void releaseBacking(HANDLE buffer, HDC dc) {
        if (!buffer && !dc) return;
        onWindowThread([&] {
            if (dc) releaseDC(buffer, dc);
            if (buffer) destroy(buffer);
        });
    }
    ~Presentation() { release(); }
    void release() {
        releaseBacking(backing, backingDC);
        backing = nullptr;
        backingDC = nullptr;
    }

    bool initialize(SDL_Window* window) {
        if (create) return true;
        if (!gl.available()) {
            SDL_SetError("The selected OpenGL library is missing fullscreen GL/WGL functions");
            return false;
        }
        auto createProc = (CreatePbuffer)SDL_GL_GetProcAddress("wglCreatePbufferARB");
        getDC = (GetPbufferDC)SDL_GL_GetProcAddress("wglGetPbufferDCARB");
        releaseDC = (ReleasePbufferDC)SDL_GL_GetProcAddress("wglReleasePbufferDCARB");
        destroy = (DestroyPbuffer)SDL_GL_GetProcAddress("wglDestroyPbufferARB");
        query = (QueryPbuffer)SDL_GL_GetProcAddress("wglQueryPbufferARB");
        makeCurrent = (MakeContextCurrent)SDL_GL_GetProcAddress("wglMakeContextCurrentARB");
        bindFramebuffer = (PFNGLBINDFRAMEBUFFERPROC)SDL_GL_GetProcAddress("glBindFramebuffer");
        blitFramebuffer = (PFNGLBLITFRAMEBUFFERPROC)SDL_GL_GetProcAddress("glBlitFramebuffer");
        if (!bindFramebuffer) bindFramebuffer = (PFNGLBINDFRAMEBUFFERPROC)SDL_GL_GetProcAddress("glBindFramebufferEXT");
        if (!blitFramebuffer) blitFramebuffer = (PFNGLBLITFRAMEBUFFERPROC)SDL_GL_GetProcAddress("glBlitFramebufferEXT");
        if (!createProc || !getDC || !releaseDC || !destroy || !query || !makeCurrent || !bindFramebuffer || !blitFramebuffer) {
            SDL_SetError("Fullscreen OpenGL requires WGL pbuffers, separate read/draw surfaces and framebuffer blits");
            return false;
        }
        NativeWindow info = {};
        if (!nativeWindow(window, &info)) return false;
        windowDC = info.dc;
        colorMaskIndexed = (PFNGLCOLORMASKIPROC)SDL_GL_GetProcAddress("glColorMaski");
        srgb = SDL_GL_ExtensionSupported("GL_ARB_framebuffer_sRGB") || SDL_GL_ExtensionSupported("GL_EXT_framebuffer_sRGB");
        // GL_DOUBLEBUFFER describes the bound draw framebuffer. Wine can
        // leave an FBO bound when fullscreen starts; query the window instead.
        GLint drawFbo = 0;
        gl.glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawFbo);
        bindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
        GLboolean doubleBuffer = GL_FALSE;
        gl.glGetBooleanv(GL_DOUBLEBUFFER, &doubleBuffer);
        bindFramebuffer(GL_DRAW_FRAMEBUFFER, drawFbo);
        doubleBuffered = doubleBuffer != GL_FALSE;
        create = createProc;
        return true;
    }

    bool bind(SDL_GLContext context) {
        const int width = this->width.load(), height = this->height.load();
        int lost = 0;
        if (backing) query(backing, pbufferLost, &lost);
        if (!backing || backingWidth != width || backingHeight != height || lost) {
            const int attributes[] = {0};
            HANDLE next = nullptr;
            HDC nextDC = nullptr;
            DWORD allocationError = 0;
            int format = gl.getPixelFormat(windowDC);
            // Some WGL drivers invalidate the pbuffer DC when its creating
            // thread exits, even if another guest thread needs the drawable.
            // Keep its lifetime tied to the persistent UI thread instead.
            onWindowThread([&] {
                next = create(windowDC, format, width, height, attributes);
                nextDC = next ? getDC(next) : nullptr;
                if (!nextDC) allocationError = GetLastError();
            });
            if (!nextDC || !makeCurrent(nextDC, nextDC, (HGLRC)context)) {
                DWORD error = nextDC ? GetLastError() : allocationError;
                releaseBacking(next, nextDC);
                SDL_SetError("Could not allocate/bind the %dx%d OpenGL fullscreen backing buffer (Windows error %lu)", width, height, error);
                return false;
            }
            release();
            backing = next;
            backingDC = nextDC;
            backingWidth = width;
            backingHeight = height;
        }
        return gl.wglGetCurrentDC() == backingDC || makeCurrent(backingDC, backingDC, (HGLRC)context);
    }

    bool present(SDL_Window* window, bool swap) {
        if (!backing || gl.wglGetCurrentDC() != backingDC) return false;
        if (!swap) {
            GLint drawBuffer = 0, drawFbo = 0;
            gl.glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawFbo);
            gl.glGetIntegerv(GL_DRAW_BUFFER, &drawBuffer);
            // Flushing an FBO or an unfinished back buffer must not present it.
            if (drawFbo || (doubleBuffered && drawBuffer != GL_FRONT && drawBuffer != GL_FRONT_LEFT && drawBuffer != GL_FRONT_AND_BACK)) return true;
        }
        HGLRC context = gl.wglGetCurrentContext();
        int interval = sdlSwapInterval();
        int hostWidth = 0, hostHeight = 0;
        SDL_GetWindowSizeInPixels(window, &hostWidth, &hostHeight);
        auto viewport = OpenGLViewport::fit(hostWidth, hostHeight, backingWidth, backingHeight, aspect);
        if (!viewport.valid()) return false;

        auto ramp = gammaSnapshot();
        if (!ramp.identity) {
            // Flush the producer before another context reads its drawable.
            // The private context owns all LUT/shader/texture state.
            gl.glFlush();
            bool displayed = gamma.create(windowDC) && makeCurrent(windowDC, backingDC, gamma.context);
            if (displayed) {
                if (sdlSwapInterval() != interval) SDL_GL_SetSwapInterval(interval);
                displayed = gamma.draw(backingWidth, backingHeight, hostWidth, hostHeight, viewport,
                    doubleBuffered && swap ? GL_BACK : GL_FRONT, doubleBuffered ? GL_BACK : GL_FRONT,
                    ramp.ramp.data(), ramp.revision);
                if (displayed) {
                    if (doubleBuffered) displayed = gl.wglSwapLayerBuffers(windowDC, WGL_SWAP_MAIN_PLANE) != FALSE;
                    else gl.glFlush();
                }
            }
            bool restored = makeCurrent(backingDC, backingDC, context) != FALSE;
            if (restored && doubleBuffered && swap) displayed = gl.wglSwapLayerBuffers(backingDC, WGL_SWAP_MAIN_PLANE) != FALSE && displayed;
            return restored && bind(reinterpret_cast<SDL_GLContext>(context)) && displayed;
        }

        // The game keeps a real, guest-sized default framebuffer (including
        // front/back, depth, stencil and readback). WGL lets the same context
        // read that surface while drawing to the fullscreen window. No guest
        // GL calls, framebuffer names, textures or shaders need translating.
        if (!makeCurrent(windowDC, backingDC, context)) return false;
        // WGL's swap interval belongs to the drawable, not the guest context.
        if (sdlSwapInterval() != interval) SDL_GL_SetSwapInterval(interval);
        GLint readFbo = 0, drawFbo = 0, readBuffer = 0, drawBuffer = 0;
        gl.glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &readFbo);
        gl.glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawFbo);
        bindFramebuffer(GL_READ_FRAMEBUFFER, 0);
        bindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
        gl.glGetIntegerv(GL_READ_BUFFER, &readBuffer);
        gl.glGetIntegerv(GL_DRAW_BUFFER, &drawBuffer);
        GLboolean scissor = gl.glIsEnabled(GL_SCISSOR_TEST);
        GLboolean oldSrgb = srgb ? gl.glIsEnabled(GL_FRAMEBUFFER_SRGB) : GL_FALSE;
        GLboolean mask[4];
        GLfloat clear[4];
        gl.glGetBooleanv(GL_COLOR_WRITEMASK, mask);
        gl.glGetFloatv(GL_COLOR_CLEAR_VALUE, clear);
        gl.glDisable(GL_SCISSOR_TEST);
        if (srgb) gl.glDisable(GL_FRAMEBUFFER_SRGB);
        if (colorMaskIndexed) colorMaskIndexed(0, GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        else gl.glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        gl.glDrawBuffer(doubleBuffered ? GL_BACK : GL_FRONT);
        gl.glReadBuffer(doubleBuffered && swap ? GL_BACK : GL_FRONT);
        gl.glClearColor(0, 0, 0, 1);
        gl.glClear(GL_COLOR_BUFFER_BIT);
        // Input has a top-left origin; OpenGL framebuffer rectangles do not.
        int bottom = hostHeight - viewport.y - viewport.height;
        blitFramebuffer(0, 0, backingWidth, backingHeight,
            viewport.x, bottom, viewport.x + viewport.width, bottom + viewport.height,
            GL_COLOR_BUFFER_BIT, GL_LINEAR);
        bool displayed = true;
        if (doubleBuffered) displayed = gl.wglSwapLayerBuffers(windowDC, WGL_SWAP_MAIN_PLANE) != FALSE;
        else gl.glFlush();

        gl.glReadBuffer(readBuffer);
        gl.glDrawBuffer(drawBuffer);
        gl.glClearColor(clear[0], clear[1], clear[2], clear[3]);
        if (colorMaskIndexed) colorMaskIndexed(0, mask[0], mask[1], mask[2], mask[3]);
        else gl.glColorMask(mask[0], mask[1], mask[2], mask[3]);
        if (scissor) gl.glEnable(GL_SCISSOR_TEST);
        if (oldSrgb) gl.glEnable(GL_FRAMEBUFFER_SRGB);
        bindFramebuffer(GL_READ_FRAMEBUFFER, readFbo);
        bindFramebuffer(GL_DRAW_FRAMEBUFFER, drawFbo);
        bool restored = makeCurrent(backingDC, backingDC, context) != FALSE;
        if (restored && doubleBuffered && swap) displayed = gl.wglSwapLayerBuffers(backingDC, WGL_SWAP_MAIN_PLANE) != FALSE && displayed;
        // Some clients resize without another MakeCurrent. Adopt the new
        // backing after presenting the old frame so the next one has its size.
        return restored && bind(reinterpret_cast<SDL_GLContext>(context)) && displayed;
    }
};

Presentation* presentation(SDL_Window* window) {
    return (Presentation*)SDL_GetPointerProperty(SDL_GetWindowProperties(window), presentationKey, nullptr);
}
}

void windowsOpenGLConfigureFullscreen(SDL_Window* window, int width, int height, bool aspect, const WindowsOpenGLDispatch& dispatch) {
    SDL_SetPointerProperty(SDL_GetWindowProperties(window), presentationKey, new Presentation(width, height, aspect, dispatch));
}

void windowsOpenGLPrepareWindow(SDL_Window* window, int width, int height, const WindowsOpenGLDispatch& dispatch) {
    // Publish once, before a guest GL thread can use the window. Windowed GL
    // continues directly until the user first requests scaled fullscreen.
    auto p = new Presentation(width, height, true, dispatch);
    p->enabled = false;
    p->runtimeManaged = true;
    SDL_SetPointerProperty(SDL_GetWindowProperties(window), presentationKey, p);
}

void windowsOpenGLEnableFullscreen(SDL_Window* window) {
    if (auto p = presentation(window)) {
        p->runtimeManaged = true;
        p->aspect = true;
        p->enabled = true;
    }
}

bool windowsOpenGLResizeFullscreen(SDL_Window* window, int width, int height) {
    auto p = presentation(window);
    if (!p) return false;
    if (width > 0 && height > 0) { p->width = width; p->height = height; }
    return p->enabled && (!p->runtimeManaged || (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN));
}

OpenGLViewport windowsOpenGLGetViewport(SDL_Window* window) {
    int width = 0, height = 0;
    SDL_GetWindowSize(window, &width, &height);
    if (auto p = presentation(window)) {
        if (!p->enabled) return {};
        // Never wait on rendering from the UI thread: a Windows GL driver can
        // synchronously send window messages while binding/swapping surfaces.
        return OpenGLViewport::fit(width, height, p->width, p->height, p->aspect);
    }
    return {};
}

bool windowsOpenGLMakeCurrent(SDL_Window* window, SDL_GLContext context) {
    if (SDL_GL_GetCurrentWindow() != window || SDL_GL_GetCurrentContext() != context) {
        if (!SDL_GL_MakeCurrent(window, context)) return false;
    }
    auto p = presentation(window);
    if (p && !gammaSnapshot().identity) p->enabled = true;
    if (!p || !p->enabled) return true;
    std::lock_guard<std::mutex> lock(p->mutex);
    return p->initialize(window) && p->bind(context);
}

bool windowsOpenGLSwapBuffers(SDL_Window* window, bool swap) {
    auto p = presentation(window);
    if (p && !gammaSnapshot().identity) p->enabled = true;
    if (!p || !p->enabled) {
        if (!swap) return false;
        // SDL's Windows backend calls GDI SwapBuffers, which dispatches through
        // the system OpenGL library even when SDL loaded a different one. Mesa
        // can render/read back correctly while that call leaves a white window.
        auto swapLayers = reinterpret_cast<decltype(&::wglSwapLayerBuffers)>(SDL_GL_GetProcAddress("wglSwapLayerBuffers"));
        NativeWindow info = {};
        if (!swapLayers || !nativeWindow(window, &info)) return false;
        if (!swapLayers(info.dc, WGL_SWAP_MAIN_PLANE)) {
            SDL_LogError(SDL_LOG_CATEGORY_VIDEO, "Could not swap the selected OpenGL driver's buffers (Windows error %lu)", GetLastError());
        }
        return true;
    }
    std::lock_guard<std::mutex> lock(p->mutex);
    // A running context may not call MakeCurrent again after Alt+Enter, or
    // after another thread replaces the backing during a resolution change.
    // Rebind on the rendering thread, but never steal another drawable's
    // current context. The old frame is unavailable; the next uses the new size.
    auto context = SDL_GL_GetCurrentContext();
    if (context && SDL_GL_GetCurrentWindow() == window &&
            (!p->backing || p->gl.wglGetCurrentDC() != p->backingDC)) {
        if (p->initialize(window) && p->bind(context)) return true;
    }
    if (!p->present(window, swap) && !p->warned) {
        SDL_LogError(SDL_LOG_CATEGORY_VIDEO, "Could not present the fullscreen OpenGL buffer: %s (Windows error %lu)", SDL_GetError(), GetLastError());
        p->warned = true;
    }
    return true;
}

void windowsOpenGLDestroyWindow(SDL_Window* window) {
    delete (Presentation*)SDL_GetPointerProperty(SDL_GetWindowProperties(window), presentationKey, nullptr);
    SDL_SetPointerProperty(SDL_GetWindowProperties(window), presentationKey, nullptr);
}

void windowsOpenGLGetGammaRamp(Uint16* ramp) {
    auto state = gammaSnapshot();
    std::copy(state.ramp.begin(), state.ramp.end(), ramp);
}

void windowsOpenGLSetGammaRamp(Uint32 owner, const Uint16* ramp) {
    std::lock_guard<std::mutex> lock(gammaMutex);
    std::copy(ramp, ramp + 768, gammaState.ramp.begin());
    gammaState.identity = true;
    for (int c = 0; c < 3; ++c) for (int i = 0; i < 256; ++i)
        if (ramp[c * 256 + i] != i * 257) gammaState.identity = false;
    gammaState.owner = owner;
    ++gammaState.revision;
    if (SDL_getenv("BOXEDWINE_TRACE_GAMMA")) SDL_Log("Gamma ramp pid=%u red=[%u,%u,%u,%u,%u] identity=%d",
        owner, ramp[0], ramp[64], ramp[128], ramp[192], ramp[255], gammaState.identity);
}

void windowsOpenGLResetGammaRamp(Uint32 owner) {
    std::lock_guard<std::mutex> lock(gammaMutex);
    if (!owner || gammaState.owner == owner) {
        Uint64 revision = gammaState.revision + 1;
        gammaState = GammaState();
        gammaState.revision = revision;
    }
}
