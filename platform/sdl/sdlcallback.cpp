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

Uint32 sdlCustomEvent;

bool registerBoxedwineEvents() {
    if (sdlCustomEvent) return true;
    const Uint32 first = SDL_RegisterEvents(2);
#if SDL_MAJOR_VERSION >= 3
    if (!first) return false;
#else
    if (first == static_cast<Uint32>(-1)) return false;
#endif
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
        if (SDL_PushEvent(&event) != 1) {
            callback->pfn = nullptr;
            freeSdlCallback(callback);
            kpanic("Failed to queue SDL callback");
            return 0;
        }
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
