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
#include "sdlEvents.h"
#include "sdlcallback.h"
#if defined(__EMSCRIPTEN__) && defined(BOXEDWINE_MULTI_THREADED)
#include <atomic>
#include <pthread.h>
#include <emscripten/emscripten.h>
#include <emscripten/proxying.h>
#endif

Uint32 sdlCustomEvent;

bool registerBoxedwineEvents() {
    if (sdlCustomEvent) return true;
    const Uint32 first = SDL_RegisterEvents(2);
    if (!first) return false;
    sdlCustomEvent = first;
    return true;
}

void KNativeSystem::processMainThreadCallbacks() {
#ifdef BOXEDWINE_MULTI_THREADED
    if (!sdlCustomEvent) return;
    SDL_Event event = {};
    while (SDL_PeepEvents(&event, 1, SDL_GETEVENT, sdlCustomEvent, sdlCustomEvent) == 1) {
        static_cast<SdlCallback*>(event.user.data1)->run();
    }
#endif
}

#ifdef BOXEDWINE_MULTI_THREADED

#ifdef __EMSCRIPTEN__
// In the browser the SDL thread runs its loop once per animation frame, and a
// queued callback otherwise waits for the next frame's processEvents. Ask the
// SDL thread to run queued callbacks as soon as it returns to the browser's
// event loop. One request at a time: the flag is cleared before the
// drain, so a callback queued during the drain asks again.
static std::atomic<pthread_t> sdlThread{0};
static std::atomic<bool> sdlWakePending{false};
static std::atomic<bool> sdlWakeEnabled{true};
static std::atomic<bool> sdlWakePostFailed{false};

// The system queue can run inside SDL_Delay. Keep a private queue for
// the lifetime of the module so wakes run on return to the event loop.
static em_proxying_queue* sdlWakeQueue() {
    static em_proxying_queue* const queue = em_proxying_queue_create();
    return queue;
}

bool sdlDispatchCanWake() {
    return sdlWakeEnabled.load() && sdlThread.load() && !sdlWakePostFailed.load();
}

// Only the SDL thread accesses this budget. Emscripten can execute several
// successive wakes without returning to the browser, so share it across all
// wakes until the next frame. Charge work time only, excluding idle gaps.
static constexpr double sdlWakeBudgetMs = 4.0;
static double sdlWakeRemainingMs;
static bool sdlWakeShutdown;

bool sdlDispatchBeginFrame() {
    if (sdlWakeShutdown) {
        sdlWakeShutdown = false;
        return false;
    }
    sdlWakeRemainingMs = sdlWakeBudgetMs;
    // Only advertise a wake target if we have a queue to reach it.
    if (sdlWakeQueue()) sdlThread.store(pthread_self());
    return true;
}

// The SDL thread owns the drain. A nested notification may clear its pending
// flag, but must leave the queue and the outer wake's deadline alone.
void sdlWake(void*) {
    static bool inWake = false;
    sdlWakePostFailed.store(false);
    sdlWakePending.store(false);
    if (inWake || sdlWakeRemainingMs <= 0) return;
    struct WakeGuard {
        WakeGuard() { inWake = true; }
        ~WakeGuard() { inWake = false; }
    } guard;

    const double deadline = emscripten_get_now() + sdlWakeRemainingMs;
    SDL_Event event;
    // Process the queued prefix through the last callback in FIFO order.
    // Do not pump new events here. The frame loop owns quit and cleanup.
    while (SDL_PeepEvents(&event, 1, SDL_PEEKEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST) == 1) {
        if (event.type == SDL_EVENT_QUIT) break;
        if (event.type != sdlCustomEvent && !SDL_HasEvent(sdlCustomEvent)) break;
        if (SDL_PeepEvents(&event, 1, SDL_GETEVENT, event.type, event.type) != 1) break;
        if (event.type == sdlCustomEvent) {
            static_cast<SdlCallback*>(event.user.data1)->run();
        } else if (!sdlDispatchInputEvent(&event)) {
            // QUIT stays queued above. Preserve any other shutdown request
            // from an already consumed event for the next frame.
            sdlWakeShutdown = true;
            sdlWakeRemainingMs = 0;
            break;
        }
        sdlWakeRemainingMs = deadline - emscripten_get_now();
        if (sdlWakeRemainingMs <= 0) break;
    }
}

static void sdlRequestWake() {
    pthread_t target = sdlThread.load();
    if (!target || !sdlWakeEnabled.load() || sdlWakePending.exchange(true)) {
        return;
    }
    if (!emscripten_proxy_async(sdlWakeQueue(), target, sdlWake, nullptr)) {
        // Keep trying on subsequent requests. Until a wake is delivered,
        // the frame loop is the only way to pick up follow-up callbacks.
        sdlWakePostFailed.store(true);
        sdlWakePending.store(false);
    }
}

// Console switch for comparing with the frame-paced behaviour: 0 off, 1 on.
extern "C" EMSCRIPTEN_KEEPALIVE void boxedwine_sdl_dispatch_wake(int on) {
    sdlWakeEnabled.store(on != 0);
}
#endif

static SdlCallback* freeSdlCallbacks;
static BOXEDWINE_MUTEX freeSdlCallbacksMutex;

SdlCallback* allocSdlCallback() {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(freeSdlCallbacksMutex);
    if (freeSdlCallbacks) {
        SdlCallback* result = freeSdlCallbacks;
        freeSdlCallbacks = freeSdlCallbacks->next;
        return result;
    }
    return new SdlCallback();
}

void freeSdlCallback(SdlCallback* callback) {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(freeSdlCallbacksMutex);
    callback->next = freeSdlCallbacks;
    freeSdlCallbacks = callback;
}

void SdlCallback::run() {
    result = pfn();
    std::unique_lock<std::mutex> lock(cond->m);
    completed = true;
    cond->c.notify_one();
}

U32 sdlDispatch(std::function<U32()> p) {
    if (isMainthread()) {
        return p();
    }
    SdlCallback* callback = allocSdlCallback();
    // SDL copies the event into its queue. The callback lives until completion.
    SDL_Event event = {};
    event.type = sdlCustomEvent;
    event.user.data1 = callback;
    callback->pfn = p;
    {
        BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(callback->cond);
        callback->completed = false;
        if (!SDL_PushEvent(&event)) {
            callback->pfn = nullptr;
            freeSdlCallback(callback);
            kpanic("Failed to queue SDL callback");
            return 0;
        }
#ifdef __EMSCRIPTEN__
        sdlRequestWake();
#endif
        // This is a host call whose captures can refer to the caller's stack.
        // Guest signals, termination, and spurious wakeups must not release or
        // recycle it while the UI thread still owns the queued callback.
        callback->cond->c.wait(boxedWineCriticalSection, [callback]() {
            return callback->completed;
        });
    }
    U32 result = callback->result;
    callback->pfn = nullptr;
    freeSdlCallback(callback);    
    return result;
}

#endif
