/* Copyright (C) 2026 The BoxedWine Team
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "boxedwine.h"
#include "sdlWindow.h"
#include "sdlStatusBar.h"
#if !defined(__EMSCRIPTEN__) && !defined(__TEST) && !defined(__ANDROID__)
#include "devcdrom.h"
#undef ID // x86 EFLAGS bit name conflicts with ImGui's public structures.
#include "imgui.h"
#include "imgui_internal.h"
#include "addon/imguitinyfiledialogs.h"
#include "sdlNativeWindow.h"
#include <algorithm>
#include <array>
#include <cmath>
#include "knativesystem.h"
#include "knativescreenSDL.h"
#include "../linux/waylandStatusSurface.h"
#ifdef __linux__
#include "../linux/linuxImagePicker.h"
#include "../linux/linuxOpenGL.h"
#endif
#ifdef __APPLE__
#include "../mac/macStatusBar.h"
#include "../mac/macOpenGL.h"
#endif
#ifdef BOXEDWINE_MSVC
#include <commdlg.h>
#include "../windows/windowsAppIdentity.h"
#include "../windows/windowsOpenGL.h"
#endif
#if defined(BOXEDWINE_NATIVE_RUNTIME) && defined(__linux__)
#include "../../project/linux/nativeAppIdentity.h"
#endif

namespace {
constexpr int barHeight = 32, rowHeight = 32, menuWidth = 460, maxDiscs = 8;
struct Surface {
    SDL_Window* window = nullptr;
    SDL_Renderer* renderer = nullptr;
    SDL_Texture* fontTexture = nullptr;
    SDL_Surface* pixels = nullptr;
    std::unique_ptr<WaylandStatusSurface> subsurface;
    void destroy() {
        subsurface.reset();
        SDL_DestroyTexture(fontTexture);
        SDL_DestroyRenderer(renderer);
        SDL_DestroySurface(pixels);
        SDL_DestroyWindow(window);
        window = nullptr;
        renderer = nullptr;
        fontTexture = nullptr;
        pixels = nullptr;
    }
    void hide() { if (subsurface) subsurface->hide(); else if (window) SDL_HideWindow(window); }
    bool present() {
        SDL_RenderPresent(renderer);
        return !subsurface || subsurface->present(pixels);
    }
};
Surface bar, menu, hint;
std::unique_ptr<ImFontAtlas> atlas;
ImFont* font = nullptr;
int atlasWidth = 0, atlasHeight = 0;
U32 ownerId = 0;
Uint64 nextRefresh = 0;
bool opened = false, dirty = true;
bool barPressed = false;
bool fullscreenPressed = false, fullscreenKeyDown = false;
int barHover = 0;
SdlMouseCaptureState captureState = SdlMouseCaptureState::Free;
Uint64 hintUntil = 0;
bool hintPresented = false;
int hintOwnerWidth = 0;
int runtimeFullscreen = -1;
SDL_Rect windowedBounds = {};
bool haveWindowedBounds = false;
SDL_Point hiddenHostPosition = {};
bool haveHiddenHostPosition = false;
int pressedMenuRow = -1;
bool pressedMenuRemove = false;
U32 dismissedButtons = 0;
bool enabled = false;
int hover = -1, firstDisc = 0;
float menuWheelRemainder = 0;
int guestHeight = 0;
bool embedded = false;
bool wayland = false, waylandBarShown = false;
#ifdef BOXEDWINE_MSVC
LONG_PTR guestStyle = 0, guestExStyle = 0;
#endif
CdromState state;
#ifdef __linux__
LinuxImagePicker imagePicker;
#endif

SDL_Window* owner() { return SDL_GetWindowFromID(ownerId); }
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
struct X11Embedding {
    SDL_SharedObject* library = SDL_LoadObject("libX11.so.6");
    int (*reparent)(Display*, Window, Window, int, int) = library ?
        (decltype(reparent))SDL_LoadFunction(library, "XReparentWindow") : nullptr;
    int (*move)(Display*, Window, int, int) = library ?
        (decltype(move))SDL_LoadFunction(library, "XMoveWindow") : nullptr;
    int (*focus)(Display*, Window, int, Time) = library ?
        (decltype(focus))SDL_LoadFunction(library, "XSetInputFocus") : nullptr;
    int (*getFocus)(Display*, Window*, int*) = library ?
        (decltype(getFocus))SDL_LoadFunction(library, "XGetInputFocus") : nullptr;
    int (*transient)(Display*, Window, Window) = library ?
        (decltype(transient))SDL_LoadFunction(library, "XSetTransientForHint") : nullptr;
    int (*attributes)(Display*, Window, unsigned long, XSetWindowAttributes*) = library ?
        (decltype(attributes))SDL_LoadFunction(library, "XChangeWindowAttributes") : nullptr;
    int (*flush)(Display*) = library ? (decltype(flush))SDL_LoadFunction(library, "XFlush") : nullptr;
    Atom (*atom)(Display*, const char*, Bool) = library ? (decltype(atom))SDL_LoadFunction(library, "XInternAtom") : nullptr;
    int (*property)(Display*, Window, Atom, long, long, Bool, Atom, Atom*, int*, unsigned long*, unsigned long*, unsigned char**) = library ?
        (decltype(property))SDL_LoadFunction(library, "XGetWindowProperty") : nullptr;
    int (*freeData)(void*) = library ? (decltype(freeData))SDL_LoadFunction(library, "XFree") : nullptr;
    SDL_SharedObject* shapeLibrary = SDL_LoadObject("libXext.so.6");
    void (*shapeRectangles)(Display*, Window, int, int, int, XRectangle*, int, int, int) = shapeLibrary ?
        (decltype(shapeRectangles))SDL_LoadFunction(shapeLibrary, "XShapeCombineRectangles") : nullptr;
};
X11Embedding& x11() { static X11Embedding api; return api; }
#endif
bool fullscreen(SDL_Window* window) {
    return window && (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN);
}

int fullscreenButtonWidth(int width = 0) {
    return width > 0 && width < 480 ? 36 : 118;
}

int discButtonWidth(int width) {
    return state.configured ? std::max(90, std::min(285, width - fullscreenButtonWidth(width) - 185)) : 0;
}

int barControlAt(float x, int width) {
    if (x < 0 || x >= width) return 0;
    if (fullscreenButtonWidth(width) && x >= width - fullscreenButtonWidth(width)) return 2;
    return x < discButtonWidth(width) ? 1 : 0;
}

// Owned windows stay with the game in the Windows task switcher and minimize
// with it. X11 popups also need an explicit transient parent.
void setOwner(SDL_Window* child, SDL_Window* parent, bool passive) {
#ifdef __APPLE__
    macStatusBarSetOwner(child, parent);
#elif defined(BOXEDWINE_MSVC)
    NativeWindow c = {}, p = {};
    if (nativeWindow(child, &c) && nativeWindow(parent, &p)) {
        SetWindowLongPtr(c.window, GWLP_HWNDPARENT, (LONG_PTR)p.window);
        LONG_PTR style = GetWindowLongPtr(c.window, GWL_EXSTYLE);
        style = (style | WS_EX_TOOLWINDOW) & ~WS_EX_APPWINDOW;
        if (passive) style |= WS_EX_NOACTIVATE;
        SetWindowLongPtr(c.window, GWL_EXSTYLE, style);
    }
#elif defined(__linux__) && !defined(__EMSCRIPTEN__)
    NativeWindow c = {}, p = {};
    if (nativeWindow(child, &c) && nativeWindow(parent, &p) &&
            x11().transient && x11().flush) {
        x11().transient(c.display, c.window, p.window);
        if (!passive && x11().attributes) {
            // Keep the popup's pixels and input region together under WMs
            // such as WSLg without creating a separate SDL popup hierarchy.
            XSetWindowAttributes attributes = {};
            attributes.override_redirect = True;
            x11().attributes(c.display, c.window, CWOverrideRedirect, &attributes);
        }
        x11().flush(c.display);
    }
#endif
}

void focusGuest() {
#ifdef __APPLE__
    macStatusBarFocus(owner());
#elif defined(BOXEDWINE_MSVC)
    NativeWindow info = {};
    if (owner() && nativeWindow(owner(), &info)) SetFocus(info.window);
#elif defined(__linux__) && !defined(__EMSCRIPTEN__)
    NativeWindow info = {};
    if (owner() && nativeWindow(owner(), &info) && x11().focus && x11().flush) {
        // Showing a reparented window can restore its old desktop position.
        // X11 cannot grab a child completely outside its parent.
        if (embedded && x11().move) x11().move(info.display, info.window, 0, 0);
        x11().focus(info.display, info.window, RevertToParent, CurrentTime);
        x11().flush(info.display);
    }
#endif
}

bool embedGuest(SDL_Window* child, SDL_Window* parent, bool attach) {
#ifdef __APPLE__
    return macStatusBarEmbedGuest(child, parent, attach);
#elif defined(BOXEDWINE_MSVC)
    NativeWindow c = {}, p = {};
    if (!nativeWindow(child, &c) || !nativeWindow(parent, &p)) return false;
    HWND hwnd = c.window;
    // Both directions change the non-client frame and can synchronously
    // update SDL's cached size. Keep the guest client area across the change.
    int w, h;
    SDL_GetWindowSize(child, &w, &h);
    if (attach) {
        // Reparenting a previously visible top-level window sends WM_SIZE
        // while its frame is being removed. Preserve the guest client size
        // before that transient native size reaches SDL's window cache.
        guestStyle = GetWindowLongPtr(hwnd, GWL_STYLE);
        guestExStyle = GetWindowLongPtr(hwnd, GWL_EXSTYLE);
        SetWindowLongPtr(hwnd, GWL_STYLE, (guestStyle & ~(WS_POPUP | WS_CAPTION | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX)) | WS_CHILD | WS_CLIPSIBLINGS);
        SetWindowLongPtr(hwnd, GWL_EXSTYLE, guestExStyle & ~(WS_EX_APPWINDOW | WS_EX_WINDOWEDGE));
        SetWindowLongPtr(p.window, GWL_STYLE, GetWindowLongPtr(p.window, GWL_STYLE) | WS_CLIPCHILDREN);
        SetParent(hwnd, p.window);
        SetWindowPos(hwnd, nullptr, 0, 0, w, h, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    } else {
        SDL_HideWindow(child);
        SetParent(hwnd, nullptr);
        SetWindowLongPtr(hwnd, GWL_STYLE, guestStyle);
        SetWindowLongPtr(hwnd, GWL_EXSTYLE, guestExStyle);
        // Restoring the top-level frame at the child window's outer size
        // would consume part of its client area on every GDI/GL handoff.
        RECT bounds = {0, 0, w, h};
        AdjustWindowRectEx(&bounds, (DWORD)guestStyle, GetMenu(hwnd) != nullptr, (DWORD)guestExStyle);
        SetWindowPos(hwnd, nullptr, 0, 0, bounds.right - bounds.left, bounds.bottom - bounds.top,
            SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }
    return true;
#elif defined(__linux__) && !defined(__EMSCRIPTEN__)
    NativeWindow c = {}, p = {};
    if (!nativeWindow(child, &c) || !nativeWindow(parent, &p) ||
            !x11().reparent || !x11().flush) return false;
    // SDL3 restores a grab on ShowWindow. An embedded child may still be
    // unmapped at that point, which makes X11 disable grabs for the session.
    // The input backend reapplies confinement to the new focus window.
    SDL_SetWindowMouseGrab(child, false);
    SDL_SetWindowMouseRect(child, nullptr);
    SDL_HideWindow(child);
    if (attach && x11().atom && x11().property && x11().freeData) {
        // The WM withdraws a former fullscreen toplevel asynchronously and
        // reparents it back to the root. Wait for that withdrawal before
        // embedding, or its late reparent can pull the game out of our host.
        Atom stateAtom = x11().atom(c.display, "WM_STATE", False);
        Uint64 until = SDL_GetTicks() + 500;
        do {
            Atom type; int format; unsigned long count, remaining;
            unsigned char* data = nullptr;
            int result = x11().property(c.display, c.window, stateAtom,
                0, 2, False, AnyPropertyType, &type, &format, &count, &remaining, &data);
            bool withdrawn = result != Success || !count || (format == 32 && *(long*)data == 0); // WithdrawnState
            if (data) x11().freeData(data);
            if (withdrawn) break;
            SDL_Delay(5);
        } while (SDL_GetTicks() < until);
    }
    x11().reparent(c.display, c.window,
        attach ? p.window : DefaultRootWindow(c.display), 0, 0);
    x11().flush(c.display);
    // SDL may apply a pending top-level position when the child is shown.
    // Keep its cached position at the origin too.
    if (attach) SDL_SetWindowPosition(child, 0, 0);
    return true;
#else
    return false;
#endif
}

bool createSurface(Surface& surface, const char* title, int width, int height, bool passive) {
    if (surface.window) {
        if (!surface.pixels || (surface.pixels->w == width && surface.pixels->h == height)) return true;
        SDL_SetWindowSize(surface.window, width, height);
        SDL_DestroyTexture(surface.fontTexture);
        SDL_DestroyRenderer(surface.renderer);
        SDL_DestroySurface(surface.pixels);
        surface.fontTexture = nullptr;
        surface.renderer = nullptr;
        surface.pixels = nullptr;
        dirty = true;
    } else {
        SDL_WindowFlags flags = SDL_WINDOW_HIDDEN;
        if (!passive || wayland) flags |= SDL_WINDOW_BORDERLESS | SDL_WINDOW_UTILITY;
        if (&surface == &hint) flags |= SDL_WINDOW_NOT_FOCUSABLE;
        surface.window = createSdlWindow(title, 0, 0, width, height, flags, wayland);
        if (!surface.window) return false;
        if (wayland) {
            surface.subsurface = std::make_unique<WaylandStatusSurface>();
            if (!surface.subsurface->attach(surface.window, owner())) { surface.destroy(); return false; }
        }
    }
#ifdef BOXEDWINE_MSVC
    windowsAppSetWindowIcon(surface.window);
#endif
#if defined(BOXEDWINE_NATIVE_RUNTIME) && defined(__linux__)
    linuxAppSetWindowIcon(surface.window);
#endif
    // Never select a GL renderer here: the guest may have a context current on
    // this thread. In particular, do not change its read/draw framebuffer.
    if (surface.subsurface) {
        surface.pixels = SDL_CreateSurface(width, height, SDL_PIXELFORMAT_ARGB8888);
        if (surface.pixels) surface.renderer = SDL_CreateSoftwareRenderer(surface.pixels);
    } else {
#ifdef __linux__
        // A software renderer can still get a GL-backed window surface on Linux.
        // Use the native framebuffer for these controls.
        const char* acceleration = SDL_GetHint(SDL_HINT_FRAMEBUFFER_ACCELERATION);
        bool hadAcceleration = acceleration != nullptr;
        BString previousAcceleration = acceleration ? BString::copy(acceleration) : BString::empty;
        SDL_SetHintWithPriority(SDL_HINT_FRAMEBUFFER_ACCELERATION, "0", SDL_HINT_OVERRIDE);
#endif
        surface.renderer = SDL_CreateRenderer(surface.window, "software");
#ifdef __linux__
        SDL_SetHintWithPriority(SDL_HINT_FRAMEBUFFER_ACCELERATION,
            hadAcceleration ? previousAcceleration.c_str() : nullptr, SDL_HINT_OVERRIDE);
#endif
    }
    if (!surface.renderer) { surface.destroy(); return false; }
    if (!atlas) {
        atlas = std::make_unique<ImFontAtlas>();
        const char* paths[] = {
#ifdef BOXEDWINE_MSVC
            "C:/Windows/Fonts/segoeui.ttf",
#elif defined(__APPLE__)
            "/System/Library/Fonts/Supplemental/Arial.ttf",
#else
            "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
#endif
        };
        for (const char* path : paths) {
            if (Fs::doesNativePathExist(BString::copy(path))) {
                font = atlas->AddFontFromFileTTF(path, 15);
                if (font) break;
            }
        }
        if (!font) font = atlas->AddFontDefault();
    }
    unsigned char* pixels;
    atlas->GetTexDataAsRGBA32(&pixels, &atlasWidth, &atlasHeight);
    surface.fontTexture = SDL_CreateTexture(surface.renderer, SDL_PIXELFORMAT_ABGR8888,
        SDL_TEXTUREACCESS_STATIC, atlasWidth, atlasHeight);
    if (!surface.fontTexture) { surface.destroy(); return false; }
    SDL_UpdateTexture(surface.fontTexture, nullptr, pixels, atlasWidth * 4);
    SDL_SetTextureBlendMode(surface.fontTexture, SDL_BLENDMODE_BLEND);
    if (!passive && !wayland && owner()) setOwner(surface.window, embedded ? bar.window : owner(), false);
    return true;
}

void fill(Surface& surface, int x, int y, int w, int h, U8 r, U8 g, U8 b) {
    SDL_FRect rect = {(float)x, (float)y, (float)w, (float)h};
    SDL_SetRenderDrawColor(surface.renderer, r, g, b, 255);
    SDL_RenderFillRect(surface.renderer, &rect);
}

void drawMouseIcon(Surface& surface, int x, int y, bool captured) {
    // A fixed white outline on a square badge: capture changes the background,
    // keeping the mouse recognizable in either state. Cache subpixel coverage.
    static const auto coverage = [] {
        std::array<U8, 28 * 28> pixels = {};
        for (int row = 0; row < 28; ++row) for (int col = 0; col < 28; ++col) {
            int covered = 0;
            for (int sy = 0; sy < 4; ++sy) for (int sx = 0; sx < 4; ++sx) {
                float px = col + (sx + .5f) / 4, py = row + (sy + .5f) / 4;
                auto body = [&](float inset) {
                    float radius = (py < 14 ? 5.f : 8.f) - inset;
                    float dx = std::max(std::abs(px - 14) - (8 - inset - radius), 0.f);
                    float dy = std::max(std::abs(py - 14) - (11 - inset - radius), 0.f);
                    return dx * dx + dy * dy <= radius * radius;
                };
                float dx = px - 14;
                float dy = std::max(std::abs(py - 7.5f) - 3.5f, 0.f);
                bool wheel = dx * dx + dy * dy <= 1.21f;
                if ((body(0) && !body(2)) || wheel) ++covered;
            }
            pixels[row * 28 + col] = (U8)((covered * 255 + 8) / 16);
        }
        return pixels;
    }();
    fill(surface, x, y, 28, 28, captured ? 34 : 94, captured ? 129 : 102, captured ? 88 : 112);
    SDL_BlendMode previous;
    SDL_GetRenderDrawBlendMode(surface.renderer, &previous);
    SDL_SetRenderDrawBlendMode(surface.renderer, SDL_BLENDMODE_BLEND);
    for (int row = 0; row < 28; ++row) for (int col = 0; col < 28; ++col) {
        U8 alpha = coverage[row * 28 + col];
        if (!alpha) continue;
        SDL_SetRenderDrawColor(surface.renderer, 255, 255, 255, alpha);
        SDL_RenderPoint(surface.renderer, (float)(x + col), (float)(y + row));
    }
    SDL_SetRenderDrawBlendMode(surface.renderer, previous);
}

void text(Surface& surface, const BString& value, int x, int y, int maxWidth, U8 gray = 40) {
    SDL_Rect clip = {x, y, std::max(0, maxWidth), rowHeight};
    SDL_SetRenderClipRect(surface.renderer, &clip);
    SDL_SetTextureColorMod(surface.fontTexture, gray, gray, gray);
    const char* current = value.c_str();
    float pen = (float)x;
    while (*current && pen < clip.x + clip.w) {
        unsigned int codepoint;
        int length = ImTextCharFromUtf8(&codepoint, current, nullptr);
        if (!length) break;
        current += length;
        const ImFontGlyph* glyph = font->FindGlyph((ImWchar)codepoint);
        if (!glyph) continue;
        SDL_FRect src = {std::round(glyph->U0 * atlasWidth), std::round(glyph->V0 * atlasHeight),
            std::round((glyph->U1 - glyph->U0) * atlasWidth), std::round((glyph->V1 - glyph->V0) * atlasHeight)};
        // Atlas glyphs are horizontally oversampled; their UV rectangle is
        // wider than their display rectangle. Use font metrics for the latter.
        SDL_FRect dst = {std::round(pen + glyph->X0), y + std::round(glyph->Y0),
            std::round(glyph->X1 - glyph->X0), std::round(glyph->Y1 - glyph->Y0)};
        if (src.w && src.h) SDL_RenderTexture(surface.renderer, surface.fontTexture, &src, &dst);
        pen += glyph->AdvanceX;
    }
    SDL_SetRenderClipRect(surface.renderer, nullptr);
}

int visibleDiscs() { return std::min(maxDiscs, std::max(0, (int)state.discs.size() - firstDisc)); }
int rows() { return visibleDiscs() + 2; }
bool removeControl(int row, float x) {
    return row > 0 && row <= visibleDiscs() && firstDisc + row - 1 != state.index && x >= menuWidth - 80;
}
BString discName(int index) {
    return B("Disc ") + BString::valueOf(index + 1) + " - " + Fs::getFileNameFromNativePath(state.discs[index]);
}

void closeMenu(bool restoreFocus) {
    opened = false;
    barPressed = false;
    fullscreenPressed = false;
    pressedMenuRow = -1;
    hover = -1;
    if (menu.window) {
        menu.hide();
#ifdef __APPLE__
        // AppKit restores child windows when showing their parent. A closed
        // popup must stay detached across owner recreation and fullscreen.
        macStatusBarSetOwner(menu.window, nullptr);
#endif
    }
    if (restoreFocus && owner() && !wayland) { SDL_RaiseWindow(embedded ? bar.window : owner()); focusGuest(); }
    dirty = true;
}

void releaseWayland() {
    if (!wayland) return;
    menu.destroy();
    bar.destroy();
    wayland = waylandBarShown = false;
}

void positionSurfaces() {
    SDL_Window* parent = owner();
    if (!parent) return;
    int x, y, w, h;
    SDL_GetWindowPosition(embedded ? bar.window : parent, &x, &y);
    SDL_GetWindowSize(parent, &w, &h);
    guestHeight = h;
    if (wayland) {
        int surfaceW = w, surfaceH = h;
        WaylandStatusSurface::toSurfaceCoordinates(parent, surfaceW, surfaceH);
        bool showBar = !fullscreen(parent) && !(SDL_GetWindowFlags(parent) & SDL_WINDOW_HIDDEN);
        if (showBar) {
            showBar = createSurface(bar, SDL_GetWindowTitle(parent), w, barHeight, true);
            if (showBar) {
                bar.subsurface->position(0, surfaceH);
            }
        }
        if (!showBar) bar.hide();
        if (showBar != waylandBarShown) dirty = true;
        waylandBarShown = showBar;
        if (opened) {
            int height = rows() * rowHeight + 8;
            if (createSurface(menu, "Boxedwine CD-ROM menu", std::min(menuWidth, w), height, false)) {
                int menuW = 0;
                WaylandStatusSurface::toSurfaceCoordinates(menu.window, menuW, height);
                menu.subsurface->position(0, std::max(0, surfaceH - height));
            } else closeMenu(false);
        }
        return;
    }
    if (embedded) {
        int oldW, oldH;
        SDL_GetWindowSize(bar.window, &oldW, &oldH);
        if (oldW != w || oldH != h + barHeight) {
            SDL_SetWindowSize(bar.window, w, h + barHeight);
            dirty = true;
        }
        // Native child coordinates are independent of the outer window's move.
        const char* title = SDL_GetWindowTitle(parent);
        if (strcmp(SDL_GetWindowTitle(bar.window), title)) SDL_SetWindowTitle(bar.window, title);
#ifdef __APPLE__
        macStatusBarPositionGuest(parent, bar.window);
#endif
    }
    if (opened && menu.window) {
        int height = rows() * rowHeight + 8;
        int width = menuWidth;
        int mx = x, my = y + h - height;
        SDL_Rect bounds = {};
        if (SDL_GetDisplayUsableBounds(SDL_GetDisplayForWindow(parent), &bounds)) {
            width = std::min(width, bounds.w);
            mx = std::max(bounds.x, std::min(mx, bounds.x + bounds.w - width));
            my = std::max(bounds.y, std::min(my, bounds.y + bounds.h - height));
        }
        int oldW, oldH, oldX, oldY;
        SDL_GetWindowSize(menu.window, &oldW, &oldH);
        SDL_GetWindowPosition(menu.window, &oldX, &oldY);
        if (oldW != width || oldH != height) {
            SDL_SetWindowSize(menu.window, width, height);
            SDL_SyncWindow(menu.window);
        }
        if (oldX != mx || oldY != my) SDL_SetWindowPosition(menu.window, mx, my);
    }
}

void draw() {
    bool presented = true;
    if (bar.window && (embedded || waylandBarShown)) {
        int width, height;
        SDL_GetWindowSize(bar.window, &width, &height);
        SDL_SetRenderDrawColor(bar.renderer, 0, 0, 0, 255);
        SDL_RenderClear(bar.renderer);
        SDL_Rect viewport = {0, wayland ? 0 : guestHeight, width, barHeight};
        SDL_SetRenderViewport(bar.renderer, &viewport);
        height = barHeight;
        fill(bar, 0, 0, width, height, 242, 243, 245);
        fill(bar, 0, 0, width, 1, 190, 194, 200);
        int discWidth = discButtonWidth(width);
        if (opened) fill(bar, 1, 1, discWidth - 2, height - 2, 218, 233, 250);
        // Optical disc icon, drawn without any font/icon dependency.
        if (state.configured) {
        SDL_SetRenderDrawColor(bar.renderer, 92, 105, 122, 255);
        for (int radius : {8, 2}) {
            for (int angle = 0; angle < 64; ++angle) {
                double a = angle * 6.28318530718 / 64;
                SDL_RenderPoint(bar.renderer, 18 + (float)std::round(std::cos(a) * radius),
                    16 + (float)std::round(std::sin(a) * radius));
            }
        }
        BString label = B("CD-ROM");
        if (!state.drive.isEmpty()) label += " (" + state.drive + ")";
        label += state.index >= 0 ? B("  -  Disc ") + BString::valueOf(state.index + 1) : B("  -  Empty");
        text(bar, label, 36, 7, discWidth - 58);
        for (int i = 0; i < 4; ++i) fill(bar, discWidth - 18 + i, 14 + i, 7 - i * 2, 1, 80, 86, 96);
        }
        int fullWidth = fullscreenButtonWidth(width);
        int mouseWidth = std::min(240, std::max(30, width - discWidth - fullWidth));
        int mouseX = width - fullWidth - mouseWidth + 6;
        bool captured = captureState == SdlMouseCaptureState::Captured;
        drawMouseIcon(bar, mouseX, 2, captured);
        BString mouseLabel = captured ? B("Captured") : captureState == SdlMouseCaptureState::Released ? B("Click game to capture") : B("Mouse free");
        if (captured && mouseWidth >= 220) {
#ifdef __APPLE__
            mouseLabel = B("Captured - Ctrl+Option+G");
#else
            mouseLabel = B("Captured - Ctrl+Alt+G");
#endif
        }
        text(bar, mouseLabel, mouseX + 36, 7, mouseWidth - 48, captured ? 45 : 100);
        if (state.configured && mouseX - discWidth > 198) text(bar, B("Ctrl+Shift+F12: Next disc"), discWidth + 8, 8, 185, 110);
        if (fullWidth) {
            int left = width - fullWidth;
            if (barHover == 2) fill(bar, left + 2, 3, fullWidth - 5, barHeight - 6, 218, 233, 250);
            fill(bar, left, 7, 1, 18, 210, 214, 220);
            SDL_SetRenderDrawColor(bar.renderer, 70, 81, 98, 255);
            for (int corner = 0; corner < 4; ++corner) {
                float x = (float)(left + 11 + (corner & 1) * 14), y = (float)(9 + (corner >> 1) * 14);
                SDL_RenderLine(bar.renderer, x, y, x + ((corner & 1) ? -5 : 5), y);
                SDL_RenderLine(bar.renderer, x, y, x, y + ((corner & 2) ? -5 : 5));
            }
            if (fullWidth > 36) text(bar, B("Full screen"), left + 34, 7, fullWidth - 40);
        }
        SDL_SetRenderViewport(bar.renderer, nullptr);
        presented &= bar.present();
    }
    if (opened && menu.window) {
        int width, height;
        SDL_GetWindowSize(menu.window, &width, &height);
        fill(menu, 0, 0, width, height, 180, 186, 195);
        fill(menu, 1, 1, width - 2, height - 2, 252, 252, 253);
        for (int row = 0; row < rows(); ++row) {
            int y = 4 + row * rowHeight;
            if (row == hover) fill(menu, 4, y, width - 8, rowHeight, 222, 237, 253);
            BString label;
            if (!row) label = B("Choose disc image...");
            else if (row <= visibleDiscs()) {
                int index = firstDisc + row - 1;
                label = discName(index);
                if (index == state.index) {
                    SDL_SetRenderDrawColor(menu.renderer, 48, 109, 177, 255);
                    SDL_RenderLine(menu.renderer, 12, (float)y + 16, 16, (float)y + 20);
                    SDL_RenderLine(menu.renderer, 16, (float)y + 20, 23, (float)y + 12);
                }
                if (index != state.index) text(menu, B("Remove"), width - 68, y + 7, 60, 110);
            } else label = B("Eject disc");
            text(menu, label, 34, y + 7, width - (removeControl(row, (float)width) ? 110 : 46),
                row == visibleDiscs() + 1 && state.index < 0 ? 160 : 40);
            if (row == 0 || row == visibleDiscs()) fill(menu, 8, y + rowHeight - 1, width - 16, 1, 224, 226, 230);
        }
        if (state.discs.size() > maxDiscs) {
            text(menu, B("Scroll for more"), width - 115, 11, 107, 120);
        }
        presented &= menu.present();
    }
    dirty = !presented;
}

void hideHint() {
    hintUntil = 0;
    hintPresented = false;
    hintOwnerWidth = 0;
#ifdef __APPLE__
    if (hint.window) macStatusBarHideHint(hint.window);
#endif
    hint.hide();
}

void updateHint() {
    if (!hintUntil) return;
    if (!owner() || !fullscreen(owner()) || SDL_GetTicks() >= hintUntil ||
            (SDL_GetWindowFlags(owner()) & SDL_WINDOW_HIDDEN) || (SDL_GetWindowFlags(owner()) & SDL_WINDOW_MINIMIZED)) {
        hideHint();
        return;
    }
    constexpr int width = 326, height = 44;
    int x, y, w;
    SDL_GetWindowPosition(owner(), &x, &y);
    SDL_GetWindowSize(owner(), &w, nullptr);
    if (hintPresented && hintOwnerWidth == w) return;
    if (!createSurface(hint, "Boxedwine fullscreen hint", width, height, false)) { hideHint(); return; }
    if (!wayland) setOwner(hint.window, owner(), true);
#ifdef BOXEDWINE_MSVC
    NativeWindow info = {};
    if (nativeWindow(hint.window, &info)) {
        HWND hwnd = info.window;
        SetWindowLongPtr(hwnd, GWL_EXSTYLE, GetWindowLongPtr(hwnd, GWL_EXSTYLE) |
            WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_LAYERED);
        SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA);
    }
#elif defined(__linux__) && !defined(__EMSCRIPTEN__)
    if (!wayland) {
        NativeWindow info = {};
        if (nativeWindow(hint.window, &info) && x11().shapeRectangles) {
            // Empty ShapeInput region: clicks and motion go to the game below.
            x11().shapeRectangles(info.display, info.window, 2, 0, 0, nullptr, 0, 0, 0);
            x11().flush(info.display);
        }
    }
#endif
    if (wayland) {
        int hx = (w - width) / 2, hy = 24;
        WaylandStatusSurface::toSurfaceCoordinates(owner(), hx, hy);
        hint.subsurface->setInputTransparent();
        hint.subsurface->position(hx, hy);
    } else SDL_SetWindowPosition(hint.window, x + (w - width) / 2, y + 24);
    fill(hint, 0, 0, width, height, 34, 39, 48);
#ifdef __APPLE__
    text(hint, B("Press Option+Return to exit full screen"), 18, 14, width - 36, 245);
#else
    text(hint, B("Press Alt+Enter to exit full screen"), 18, 14, width - 36, 245);
#endif
    hintPresented = hint.present();
    hintOwnerWidth = w;
#ifdef __APPLE__
    macStatusBarShowHint(hint.window, owner());
#else
    // A Wayland subsurface stays SDL-hidden to avoid a second shell role.
    // Windows respects WS_EX_NOACTIVATE; X11 tooltips do not acquire focus.
    if (!wayland) SDL_ShowWindow(hint.window);
#endif
}

void hideHost() {
    // Unmapping an X11 window can change its reported decoration offset.
    // Preserve the last visible client position across drawable replacement.
    if (!haveHiddenHostPosition) {
        haveHiddenHostPosition = SDL_GetWindowPosition(bar.window, &hiddenHostPosition.x, &hiddenHostPosition.y);
    }
    bar.hide();
}

void showHost(int x, int y) {
    haveHiddenHostPosition = false;
    positionSurfaces();
    SDL_ShowWindow(bar.window);
#ifdef __linux__
    // X11 can add the decoration offset on remapping a hidden window.
    SDL_SyncWindow(bar.window);
#endif
    SDL_SetWindowPosition(bar.window, x, y);
}

bool setFullscreen(bool value, bool announce) {
    SDL_Window* window = owner();
    if (!window) return false;
    closeMenu(false);
    barHover = 0;
    hideHint();
    if (wayland) { bar.hide(); waylandBarShown = false; }
    auto screen = std::dynamic_pointer_cast<KNativeScreenSDL>(KNativeSystem::getScreen());
    if (value) {
        if (!fullscreen(window)) {
            if (embedded && haveHiddenHostPosition) {
                windowedBounds.x = hiddenHostPosition.x;
                windowedBounds.y = hiddenHostPosition.y;
            } else SDL_GetWindowPosition(embedded ? bar.window : window, &windowedBounds.x, &windowedBounds.y);
            SDL_GetWindowSize(window, &windowedBounds.w, &windowedBounds.h);
            haveWindowedBounds = true;
        }
        if (embedded) {
            embedGuest(window, bar.window, false);
            embedded = false;
            hideHost();
            SDL_SetWindowPosition(window, windowedBounds.x, windowedBounds.y);
        }
    }
    if (!SDL_SetWindowFullscreen(window, value)) {
        kwarn_fmt("Could not change fullscreen mode: %s", SDL_GetError());
        // Leave a usable window on failure, with the same host controls.
        value = fullscreen(window);
    }
    // Keep the guest-sized GL buffer after returning to a window. Resizing
    // that window can then proceed normally without changing guest GL state.
#ifdef BOXEDWINE_MSVC
    windowsOpenGLEnableFullscreen(window);
#elif defined(__APPLE__)
    macOpenGLEnableFullscreen(window);
#elif defined(__linux__)
    linuxOpenGLEnableFullscreen(window);
#endif
    if (!value) {
        // Complete the asynchronous fullscreen exit before reparenting on X11.
        SDL_SyncWindow(window);
        int w, h;
        SDL_GetWindowSize(window, &w, &h);
        if (haveWindowedBounds) { w = windowedBounds.w; h = windowedBounds.h; }
#ifdef BOXEDWINE_MSVC
        auto viewport = windowsOpenGLGetViewport(window);
#elif defined(__APPLE__)
        auto viewport = macOpenGLGetViewport(window);
#else
        auto viewport = linuxOpenGLGetViewport(window);
#endif
        if (viewport.valid()) { w = viewport.guestWidth; h = viewport.guestHeight; }
        if (screen) screen->windowedSize(window, w, h);
        SDL_SetWindowSize(window, w, h);
        bool hadWindowedHost = bar.window != nullptr;
        if (wayland) {
            positionSurfaces();
        } else if (createSurface(bar, SDL_GetWindowTitle(window), w, h + barHeight, true)) {
            if (!haveWindowedBounds && !hadWindowedHost) SDL_SetWindowPosition(bar.window, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
            embedded = embedGuest(window, bar.window, true);
        }
    }
#ifndef __APPLE__
    if (!wayland && menu.window) setOwner(menu.window, embedded ? bar.window : window, false);
#endif
    if (embedded) {
        int x, y;
        SDL_GetWindowPosition(bar.window, &x, &y);
        if (haveWindowedBounds) { x = windowedBounds.x; y = windowedBounds.y; }
        showHost(x, y);
    }
    SDL_ShowWindow(window);
    SDL_SyncWindow(window);
    // SDL defers the desktop-size transition while the detached guest is
    // hidden. Calculate software scaling only after ShowWindow applies it.
    if (screen) screen->hostFullscreenChanged(window, value);
    SDL_RaiseWindow(embedded ? bar.window : window);
    focusGuest();
    dirty = true;
    if (value && announce) { hintUntil = SDL_GetTicks() + 4000; updateHint(); }
    return true;
}

#ifndef __linux__
BString chooseImage() {
#ifdef __APPLE__
    const char* selected = macStatusBarChooseImage();
    return selected ? BString::copy(selected) : BString::empty;
#elif defined(BOXEDWINE_MSVC)
    // Use the Unicode common dialog; the older bundled tinyfiledialogs uses
    // ANSI paths on Windows. SDL/filesystem paths are UTF-8.
    wchar_t path[32768] = {};
    OPENFILENAMEW dialog = {};
    dialog.lStructSize = sizeof(dialog);
    NativeWindow info = {};
    if (owner() && nativeWindow(embedded ? bar.window : owner(), &info)) dialog.hwndOwner = info.window;
    dialog.lpstrTitle = L"Choose CD-ROM disc image";
    dialog.lpstrFilter = L"Disc images (*.iso;*.cue)\0*.iso;*.cue\0All files\0*.*\0";
    dialog.lpstrFile = path;
    dialog.nMaxFile = 32768;
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&dialog)) return BString::empty;
    int size = WideCharToMultiByte(CP_UTF8, 0, path, -1, nullptr, 0, nullptr, nullptr);
    std::vector<char> utf8(size);
    WideCharToMultiByte(CP_UTF8, 0, path, -1, utf8.data(), size, nullptr, nullptr);
    return BString::copy(utf8.data());
#else
    const char* filters[] = {"*.iso", "*.cue", "*.ISO", "*.CUE"};
    const char* selected = tfd::openFileDialog("Choose CD-ROM disc image", "", 4, filters, "Disc images", 0);
    return selected ? BString::copy(selected) : BString::empty;
#endif
}
#endif

void refreshDiscState(bool success) {
    if (!success) SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Could not insert disc",
        "The image could not be opened as an ISO or CUE disc.\nThe current disc has been kept in the drive.", owner());
    state = cdromGetState();
    firstDisc = std::min(firstDisc, std::max(0, (int)state.discs.size() - maxDiscs));
    dirty = true;
    positionSurfaces();
}

void finishImageSelection(const BString& path) {
    bool success = path.isEmpty() || cdromInsertPath(path);
    if (owner()) { SDL_RaiseWindow(embedded ? bar.window : owner()); focusGuest(); }
    refreshDiscState(success);
}

#ifdef __linux__
void pickerError() {
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Could not open image picker",
        "The file picker could not be opened. Install zenity or kdialog and try again.\nThe current disc has been kept in the drive.", owner());
}
#endif

void activate(int row, int x) {
    if (row < 0 || row >= rows()) return;
    bool success = true;
    if (row == 0) {
        closeMenu(false);
#ifdef __linux__
        if (!imagePicker.open(wayland)) pickerError();
#else
        finishImageSelection(chooseImage());
#endif
        return;
    } else if (row <= visibleDiscs()) {
        int index = firstDisc + row - 1;
        if (removeControl(row, (float)x)) {
            cdromRemoveDisc(index);
        } else {
            success = cdromInsert(index);
            closeMenu(true);
        }
    } else if (row == visibleDiscs() + 1) {
        cdromEject();
        closeMenu(true);
    }
    refreshDiscState(success);
}
} // namespace

bool sdlStatusBarOwns(SDL_Window* window) {
    return window && (window == bar.window || window == menu.window || window == hint.window);
}

void sdlStatusBarSetMouseCapture(SdlMouseCaptureState value) {
    if (captureState != value) { captureState = value; dirty = true; }
}

bool sdlStatusBarToggleFullscreen() {
    if (!enabled || !owner()) return false;
    bool result = setFullscreen(!fullscreen(owner()), true);
    if (result) runtimeFullscreen = fullscreen(owner()) ? 1 : 0;
    return result;
}

bool sdlStatusBarIsFullscreen() {
    return enabled && fullscreen(owner());
}

bool sdlStatusBarFullscreenShortcut(SDL_Event& event, const std::function<void()>& beforeToggle) {
    if (!enabled || !owner() || (event.type != SDL_EVENT_KEY_DOWN && event.type != SDL_EVENT_KEY_UP) ||
            event.key.key != SDLK_RETURN) return false;
    if (event.type == SDL_EVENT_KEY_UP && fullscreenKeyDown) { fullscreenKeyDown = false; return true; }
    SDL_Window* target = SDL_GetWindowFromID(event.key.windowID);
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
    // Clicking the embedded guest can move native focus to its host while SDL
    // loses its cached keyboard focus. Those keys arrive with windowID == 0.
    // Accept them only if X11 still focuses one of our runtime windows.
    if (!target && !event.key.windowID && x11().getFocus) {
        NativeWindow info = {};
        if (nativeWindow(owner(), &info)) {
            Window focused; int revert;
            x11().getFocus(info.display, &focused, &revert);
            for (SDL_Window* candidate : {owner(), bar.window, menu.window}) {
                if (candidate && nativeWindow(candidate, &info) &&
                        info.window == focused) {
                    target = candidate;
                    break;
                }
            }
        }
    }
#endif
    bool altOnly = (event.key.mod & SDL_KMOD_ALT) && !(event.key.mod & (SDL_KMOD_CTRL | SDL_KMOD_SHIFT | SDL_KMOD_GUI));
    if (event.type == SDL_EVENT_KEY_DOWN && (target == owner() || sdlStatusBarOwns(target)) &&
            (altOnly || (fullscreenKeyDown && event.key.repeat))) {
        if (!event.key.repeat) {
            fullscreenKeyDown = true;
            if (beforeToggle) beforeToggle();
            sdlStatusBarToggleFullscreen();
        }
        return true;
    }
    return false;
}

void sdlStatusBarTick() {
    if (!enabled || !owner()) return;
#ifdef __linux__
    std::string path;
    bool failed;
    if (imagePicker.poll(path, failed)) {
        if (failed) pickerError();
        else finishImageSelection(BString::copy(path.c_str()));
    }
#endif
    if (SDL_GetTicks() >= nextRefresh) {
        CdromState latest = cdromGetState();
        if (state.index != latest.index || state.drive != latest.drive || state.discs != latest.discs) dirty = true;
        state = std::move(latest);
        nextRefresh = SDL_GetTicks() + 100;
    }
    positionSurfaces();
    updateHint();
    if (dirty) draw();
}

void sdlStatusBarShowWindow(SDL_Window* window, bool show) {
    if (!enabled) {
        if (show) SDL_ShowWindow(window); else SDL_HideWindow(window);
        return;
    }
    if (!show) {
        if (owner() == window) {
            hideHint();
            closeMenu(false);
            if (embedded) hideHost();
            else if (wayland) bar.hide();
            waylandBarShown = false;
        }
        SDL_HideWindow(window);
        return;
    }
    int x, y;
    if (haveHiddenHostPosition) { x = hiddenHostPosition.x; y = hiddenHostPosition.y; }
    else SDL_GetWindowPosition(bar.window && !wayland ? bar.window : window, &x, &y);
    if (owner() != window) {
        barHover = 0;
        hideHint();
        hint.destroy();
        haveWindowedBounds = false;
#ifdef __linux__
        imagePicker.cancel();
#endif
        closeMenu(false);
        releaseWayland();
        if (embedded && owner()) embedGuest(owner(), bar.window, false);
        embedded = false;
        if (bar.window && !wayland) hideHost();
        ownerId = SDL_GetWindowID(window);
        wayland = WaylandStatusSurface::supported(window);
        state = cdromGetState();
        int w, h;
        SDL_GetWindowSize(window, &w, &h);
        // GDI and GL drawables share one outer window. Embedded guests have
        // child-relative coordinates (often 0,0), even after detaching them.
        // Keep the host's desktop position across drawable replacement.
        if (!wayland && !fullscreen(window) && createSurface(bar, SDL_GetWindowTitle(window), w, h + barHeight, true)) {
            embedded = embedGuest(window, bar.window, true);
        }
#ifndef __APPLE__
        if (!wayland && menu.window) setOwner(menu.window, embedded ? bar.window : window, false);
#endif
        if (runtimeFullscreen >= 0 && fullscreenButtonWidth() && fullscreen(window) != (runtimeFullscreen != 0)) {
            setFullscreen(runtimeFullscreen != 0, false);
        } else if (fullscreenButtonWidth() && fullscreen(window)) {
            hintUntil = SDL_GetTicks() + 4000;
        }
    }
    if (embedded) {
        showHost(x, y);
        // X11 cannot focus a mapped child until its parent is viewable.
        SDL_ShowWindow(window);
        SDL_RaiseWindow(bar.window);
        focusGuest();
    } else SDL_ShowWindow(window);
    if (wayland) positionSurfaces();
    dirty = true;
}

void sdlStatusBarSetWindowSize(SDL_Window* window, int width, int height) {
    SDL_SetWindowSize(window, width, height);
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
    if (embedded && window == owner() && !fullscreen(window) && x11().move && x11().flush) {
        // SDL's X11 backend moves non-resizable windows when resizing them,
        // using its cached desktop position. Our guest is a native child, so
        // that position would offset both the picture and input inside the host.
        NativeWindow info = {};
        if (nativeWindow(window, &info)) {
            x11().move(info.display, info.window, 0, 0);
            x11().flush(info.display);
        }
    }
#elif defined(BOXEDWINE_MSVC)
    if (embedded && window == owner() && !fullscreen(window)) {
        // SDL's Windows backend uses a top-level z-order band when resizing.
        // We reparented this window, so apply its size without changing z-order
        // before event pumping can replace SDL's size with the old native size.
        NativeWindow info = {};
        if (nativeWindow(window, &info)) {
            SDL_GetWindowSize(window, &width, &height);
            RECT rect = {};
            HWND hwnd = info.window;
            if (GetClientRect(hwnd, &rect) && (rect.right != width || rect.bottom != height)) {
                if (!SetWindowPos(hwnd, nullptr, 0, 0, width, height,
                        SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE)) {
                    kwarn_fmt("Could not resize embedded guest window: %lu", GetLastError());
                }
            }
        }
    }
#endif
}

void sdlStatusBarRaiseWindow(SDL_Window* window) {
    if (embedded && window == owner()) {
        SDL_RaiseWindow(bar.window);
        focusGuest();
    } else SDL_RaiseWindow(window);
}

void sdlStatusBarOpen() {
    sdlStatusBarTick();
#ifdef __linux__
    if (imagePicker.isOpen()) return;
#endif
    if (!owner() || !state.configured) return;
    if (opened) { closeMenu(true); return; }
    if (!createSurface(menu, "Boxedwine CD-ROM menu", menuWidth, 200, false)) return;
#ifdef __APPLE__
    macStatusBarSetOwner(menu.window, embedded ? bar.window : owner());
#endif
    firstDisc = std::max(0, state.index - maxDiscs + 1);
    menuWheelRemainder = 0;
    opened = true;
    hover = 0;
    positionSurfaces();
    if (!wayland) {
        SDL_ShowWindow(menu.window);
        SDL_RaiseWindow(menu.window);
    }
#ifdef __APPLE__
    macStatusBarFocus(menu.window);
#endif
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
    // Override-redirect menus do not get keyboard focus from the WM.
    NativeWindow info = {};
    if (nativeWindow(menu.window, &info) && x11().focus && x11().flush) {
        x11().focus(info.display, info.window, RevertToParent, CurrentTime);
        x11().flush(info.display);
    }
#endif
    dirty = true;
    draw();
}

SDL_Window* sdlStatusBarInputWindow(SDL_Window* window) {
    if (window && (window == menu.window || window == hint.window)) return nullptr;
    return (embedded || wayland) && window == bar.window ? owner() : window;
}

void sdlStatusBarConstrainPointer(SDL_Event& event) {
    if (!embedded || opened || !owner() || guestHeight <= 0) return;
    bool motion = event.type == SDL_EVENT_MOUSE_MOTION;
    bool button = event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_BUTTON_UP;
    if (!motion && !button && event.type != SDL_EVENT_MOUSE_WHEEL) return;
    SDL_Window* target = SDL_GetWindowFromID(event.window.windowID);
    if (target != bar.window && target != owner()) return;
    // SDL confines the focused outer window, including its status bar. While
    // a game captures the pointer, that strip must not activate host controls
    // or release capture. Return it to the guest before routing the event.
    if (motion || button) {
        float& x = motion ? event.motion.x : event.button.x;
        float& y = motion ? event.motion.y : event.button.y;
        int width;
        SDL_GetWindowSize(owner(), &width, nullptr);
        if (width <= 0) return;
        float clippedX = std::clamp(x, 0.0f, (float)(width - 1));
        float clippedY = std::clamp(y, 0.0f, (float)(guestHeight - 1));
        if (x != clippedX || y != clippedY) {
            x = clippedX; y = clippedY;
            warpSdlMouse(owner(), x, y);
        }
    }
    event.window.windowID = ownerId;
}

bool sdlStatusBarEvent(SDL_Event& event, bool* releaseCapture) {
    if (releaseCapture) *releaseCapture = false;
    // These SDL event types all place windowID after timestamp. Do not inspect
    // that union field for user events, controller events, or SDL_EVENT_QUIT.
    bool windowEvent = (event.type >= SDL_EVENT_WINDOW_FIRST && event.type <= SDL_EVENT_WINDOW_LAST) || event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP ||
        event.type == SDL_EVENT_TEXT_INPUT || event.type == SDL_EVENT_TEXT_EDITING || event.type == SDL_EVENT_MOUSE_MOTION ||
        event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_BUTTON_UP || event.type == SDL_EVENT_MOUSE_WHEEL ||
        event.type == SDL_EVENT_DROP_FILE || event.type == SDL_EVENT_DROP_TEXT || event.type == SDL_EVENT_DROP_BEGIN || event.type == SDL_EVENT_DROP_COMPLETE;
    if (!windowEvent) return false;
    U32 id = (event.type >= SDL_EVENT_DROP_FILE && event.type <= SDL_EVENT_DROP_COMPLETE) ? event.drop.windowID : event.window.windowID;
    SDL_Window* target = SDL_GetWindowFromID(id);
    if (target && target == hint.window) {
        // Mapping or uncovering the native window can discard its first frame.
        // Handle repaint requests before consuming the hint's passive events.
        if ((event.type == SDL_EVENT_WINDOW_EXPOSED ||
                event.type == SDL_EVENT_WINDOW_SHOWN || event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED)) {
            hintPresented = false;
        }
        return true;
    }
    // Fullscreen and guest-window replacement can leave queued motion/keys
    // for a hidden status bar. Consume them without releasing capture or
    // activating controls. Wayland subsurfaces are intentionally SDL-hidden.
    if (target && target == bar.window && !(event.type >= SDL_EVENT_WINDOW_FIRST && event.type <= SDL_EVENT_WINDOW_LAST) &&
            !(wayland ? waylandBarShown : !(SDL_GetWindowFlags(target) & SDL_WINDOW_HIDDEN))) {
        return true;
    }
    // Update hover before guest input is routed away from the status bar.
    // Hiding a host or moving into its embedded guest may not send a leave.
    int nextBarHover = barHover;
    if (event.type == SDL_EVENT_MOUSE_MOTION) {
        nextBarHover = 0;
        int top = wayland ? 0 : guestHeight;
        if (target && target == bar.window && event.motion.y >= top && event.motion.y < top + barHeight) {
            int width;
            SDL_GetWindowSize(bar.window, &width, nullptr);
            nextBarHover = barControlAt(event.motion.x, width);
        }
    } else if (target && target == bar.window && (event.type == SDL_EVENT_WINDOW_MOUSE_LEAVE || event.type == SDL_EVENT_WINDOW_HIDDEN ||
                event.type == SDL_EVENT_WINDOW_FOCUS_LOST)) {
        nextBarHover = 0;
    }
    if (barHover != nextBarHover) { barHover = nextBarHover; dirty = true; }
    if (wayland && opened) {
        // A subsurface shares the toplevel's keyboard focus. Route its menu
        // keys here without changing the guest's drawable or native focus.
        if ((target == owner() || target == bar.window) &&
            (event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP || event.type == SDL_EVENT_TEXT_INPUT || event.type == SDL_EVENT_TEXT_EDITING)) {
            target = menu.window;
        } else if (target == owner() && event.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
            closeMenu(false);
        }
    }
    const bool wasBarPressed = barPressed;
    const bool wasFullscreenPressed = fullscreenPressed;
    const int wasMenuRow = pressedMenuRow;
    const bool wasMenuRemove = pressedMenuRemove;
    if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_BUTTON_UP) {
        U32 button = SDL_BUTTON_MASK(event.button.button);
        if (event.button.button == SDL_BUTTON_LEFT) {
            barPressed = false;
            fullscreenPressed = false;
            pressedMenuRow = -1;
        }
        if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
            // A new press supersedes any release lost when another app took focus.
            dismissedButtons &= ~button;
            int menuW = 0, menuH = 0;
            if (opened && target == menu.window) SDL_GetWindowSize(menu.window, &menuW, &menuH);
            bool outside = target != menu.window || event.button.x < 0 || event.button.y < 0 ||
                event.button.x >= menuW || event.button.y >= menuH;
            if (opened && outside) {
                closeMenu(target == owner() || target == bar.window);
                dismissedButtons |= button;
                if (releaseCapture) *releaseCapture = true;
                return true;
            }
        } else if (dismissedButtons & button) {
            // The click that dismisses the menu belongs entirely to the host UI.
            dismissedButtons &= ~button;
            return true;
        }
    }
    if (target && event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && (target == owner() || target == bar.window)) {
        // Alt+F4 can target either half of an embedded window. Vulkan guests
        // must get a chance to handle the close request or cancel it.
        SDL_Window* guest = owner();
        if (guest && (SDL_GetWindowFlags(guest) & SDL_WINDOW_VULKAN)) {
            event.window.windowID = SDL_GetWindowID(guest);
            return false;
        }
        SDL_Event quit = {};
        quit.type = SDL_EVENT_QUIT;
        SDL_PushEvent(&quit);
        return true;
    }
    if (!sdlStatusBarOwns(target)) {
        if (target == owner() && (event.type >= SDL_EVENT_WINDOW_FIRST && event.type <= SDL_EVENT_WINDOW_LAST)) dirty = true;
        if (target == owner() && event.type == SDL_EVENT_WINDOW_RESIZED && runtimeFullscreen >= 0) {
            // X11, Wayland and Cocoa may apply a fullscreen size after the
            // toggle returns. Refresh software scaling from the configured size.
            if (auto screen = std::dynamic_pointer_cast<KNativeScreenSDL>(KNativeSystem::getScreen()))
                screen->hostFullscreenChanged(target, fullscreen(target));
        }
        return false;
    }
    // Ignore queued input for the popup after it has been hidden.
    if (target == menu.window && !opened && !(event.type >= SDL_EVENT_WINDOW_FIRST && event.type <= SDL_EVENT_WINDOW_LAST)) {
        return true;
    }
    // SDL's Windows backend tracks top-level WM_ACTIVATE, not child
    // WM_SETFOCUS. Route host activation/guest-area input to the embedded view.
    int mouseY = 0;
    if (event.type == SDL_EVENT_MOUSE_WHEEL) sdlMouseState(nullptr, &mouseY);
    bool guestEvent = !opened && (event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP ||
        event.type == SDL_EVENT_TEXT_INPUT || event.type == SDL_EVENT_TEXT_EDITING ||
        (event.type == SDL_EVENT_MOUSE_MOTION && event.motion.y < guestHeight) ||
        (event.type == SDL_EVENT_MOUSE_WHEEL && mouseY < guestHeight) ||
        ((event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_BUTTON_UP) && event.button.y < guestHeight) ||
        ((event.type == SDL_EVENT_WINDOW_FOCUS_GAINED ||
            event.type == SDL_EVENT_WINDOW_FOCUS_LOST)));
    if (embedded && target == bar.window && guestEvent) {
        if (event.type == SDL_EVENT_WINDOW_FOCUS_GAINED) focusGuest();
        event.window.windowID = ownerId;
        return false;
    }
    if (releaseCapture) *releaseCapture = event.type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
        event.type == SDL_EVENT_MOUSE_MOTION || event.type == SDL_EVENT_KEY_DOWN;
    if ((event.type >= SDL_EVENT_WINDOW_FIRST && event.type <= SDL_EVENT_WINDOW_LAST)) {
        if (event.type == SDL_EVENT_WINDOW_EXPOSED || event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) dirty = true;
        if (target == menu.window && event.type == SDL_EVENT_WINDOW_FOCUS_LOST) closeMenu(false);
        if (target == bar.window && event.type == SDL_EVENT_WINDOW_FOCUS_GAINED && !opened) focusGuest();
    } else if ((event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_BUTTON_UP) && event.button.button == SDL_BUTTON_LEFT) {
        int width, height;
        SDL_GetWindowSize(target, &width, &height);
        if (target == bar.window) {
            int top = wayland ? 0 : guestHeight;
            int control = event.button.y >= top && event.button.y < top + barHeight ? barControlAt(event.button.x, width) : 0;
            if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) { barPressed = control == 1; fullscreenPressed = control == 2; }
            else {
                if (wasBarPressed && control == 1) sdlStatusBarOpen();
                else if (wasFullscreenPressed && control == 2) sdlStatusBarToggleFullscreen();
            }
        } else {
            int row = event.button.x >= 4 && event.button.x < width - 4 &&
                event.button.y >= 4 && event.button.y < height - 4 ? (int)(event.button.y - 4) / rowHeight : -1;
            if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
                pressedMenuRow = row;
                pressedMenuRemove = removeControl(row, event.button.x);
            }
            else {
                if (row >= 0 && row == wasMenuRow && wasMenuRemove == removeControl(row, event.button.x)) activate(row, (int)event.button.x);
            }
        }
    } else if (event.type == SDL_EVENT_MOUSE_MOTION && target == menu.window) {
        hover = (int)(event.motion.y - 4) / rowHeight;
        dirty = true;
    } else if (event.type == SDL_EVENT_MOUSE_WHEEL && target == menu.window) {
        const int ticks = sdlWheelTicks(event.wheel.y, menuWheelRemainder);
        if (ticks) {
            firstDisc = std::clamp(firstDisc - ticks, 0, std::max(0, (int)state.discs.size() - maxDiscs));
            dirty = true;
        }
    } else if (event.type == SDL_EVENT_KEY_DOWN) {
        if (event.key.key == SDLK_ESCAPE) closeMenu(true);
        else if (event.key.key == SDLK_DOWN) {
            if (hover == visibleDiscs() && firstDisc + visibleDiscs() < (int)state.discs.size()) ++firstDisc;
            else hover = (hover + 1) % rows();
        } else if (event.key.key == SDLK_UP) {
            if (hover == 1 && firstDisc) --firstDisc;
            else hover = (hover + rows() - 1) % rows();
        } else if (event.key.key == SDLK_RETURN || event.key.key == SDLK_SPACE) activate(hover, 0);
        else if ((event.key.key == SDLK_DELETE || event.key.key == SDLK_BACKSPACE) && removeControl(hover, menuWidth)) activate(hover, menuWidth);
        dirty = true;
    }
    return true;
}

void sdlStatusBarShutdown() {
#ifdef __linux__
    imagePicker.cancel();
#endif
    releaseWayland();
    if (embedded && owner()) embedGuest(owner(), bar.window, false);
    embedded = false;
    menu.destroy();
    bar.destroy();
    hint.destroy();
    atlas.reset();
    font = nullptr;
    ownerId = 0;
    opened = false;
    barPressed = false;
    fullscreenPressed = fullscreenKeyDown = false;
    barHover = 0;
    captureState = SdlMouseCaptureState::Free;
    hintUntil = 0;
    hintPresented = false;
    hintOwnerWidth = 0;
    runtimeFullscreen = -1;
    haveHiddenHostPosition = false;
    haveWindowedBounds = false;
    pressedMenuRow = -1;
    dismissedButtons = 0;
    state = {};
    nextRefresh = 0;
    dirty = true;
#ifdef __APPLE__
    macStatusBarReleaseImages();
#endif
}

void sdlStatusBarConfigure(bool value) {
    sdlStatusBarShutdown();
    enabled = value;
}

void sdlStatusBarWindowDestroyed(SDL_Window* window) {
    if (window && SDL_GetWindowID(window) == ownerId) {
        hideHint();
        hint.destroy();
#ifdef __linux__
        imagePicker.cancel();
#endif
        closeMenu(false);
        releaseWayland();
        if (embedded) { hideHost(); embedGuest(window, bar.window, false); }
        embedded = false;
        ownerId = 0;
    }
}
#endif
