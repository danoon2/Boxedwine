/*
 *  Copyright (C) 2012-2026  The BoxedWine Team
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 */

#include "boxedwine.h"

#if defined(__TEST) && defined(BOXEDWINE_OPENGL_SDL) && defined(BOXEDWINE_MULTI_THREADED) && !defined(__EMSCRIPTEN__) && !defined(__APPLE__)
#include "../cpu/testCPU.h"
#include "../../opengl/sdl/sdlglInternal.h"
#include "../../../platform/sdl/sdlEvents.h"
#include "../../../platform/sdl/sdlcallback.h"
#include <thread>
#include "../../x11/x11.h"
#include "knativesystem.h"
#include "platformOpenGL.h"

void testSDLGlWindowCreationFailure() {
    extern bool doMainLoop();
    // Make SDL's temporary context window fail without exhausting host handles.
    if (SDL_WasInit(SDL_INIT_VIDEO) || !initBoxedwineEvents()) {
        testFail("GL window failure test requires an idle video backend");
        return;
    }
    const char* driver = SDL_GetHint(SDL_HINT_VIDEO_DRIVER);
    std::string previous = driver ? driver : "";
    SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "boxedwine-missing-driver", SDL_HINT_OVERRIDE);
    U32 result = 1;
    std::thread ui([&]() {
        doMainLoop();
        if (!KNativeSystem::getScreen()) KNativeSystem::initWindow(640, 480, 32, 100, 100, B("0"), 0, 0);
        KOpenGLSdl gl;
        result = gl.glCreateContext(nullptr, std::make_shared<GLPixelFormat>(), 0, 0, 0, 0, 0);
    });
    ui.join();
    SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
    if (!previous.empty()) SDL_SetHint(SDL_HINT_VIDEO_DRIVER, previous.c_str());
    KNativeSystem::shutdown();
    SDL_QuitSubSystem(SDL_INIT_EVENTS);
    if (result) testFail("GL context creation succeeded without a window");
}

void testSDLGlConcurrentInitialization() {
    extern std::atomic<int> platformThreadCount;
    extern std::function<KOpenGLPtr()> testOpenGLFactory;
    extern bool doMainLoop();
    if (platformThreadCount || KNativeSystem::getOpenGL(true)) {
        testFail("GL initialization test requires an idle native backend");
        return;
    }
    if (!initBoxedwineEvents()) {
        testFail("Could not initialize SDL callback events: %s", SDL_GetError());
        return;
    }

    constexpr int callers = 8;
    std::atomic<int> ready{0}, completed{0}, creates{0}, wrongThread{0};
    std::atomic<bool> start{false}, publishedEarly{false};
    KOpenGLPtr results[callers], uiResult;
    testOpenGLFactory = [&]() -> KOpenGLPtr {
        ++creates;
        if (!isMainthread()) ++wrongThread;
        if (KNativeSystem::getOpenGL(true)) publishedEarly = true;
        return std::make_shared<KOpenGLSdl>();
    };
    std::vector<std::thread> workers;
    for (int i = 0; i < callers; ++i) {
        workers.emplace_back([&, i]() {
            ++ready;
            while (!start) std::this_thread::yield();
            results[i] = KNativeSystem::getOpenGL();
            ++completed;
        });
    }
    while (ready != callers) std::this_thread::yield();
    start = true;
    int queued = 0;
    // Use a separate UI thread so the test runner's thread-local role is not
    // changed. With no guest threads, doMainLoop just establishes that role.
    std::thread ui([&]() {
        doMainLoop();
        SDL_Event events[callers] = {};
        U32 begin = SDL_GetTicks();
        while (queued < callers && completed != callers) {
            if (SDL_PeepEvents(&events[queued], 1, SDL_GETEVENT, sdlCustomEvent, sdlCustomEvent) == 1) {
                ++queued;
            } else {
                SDL_Delay(1);
            }
            if (SDL_GetTicks() - begin > 5000) {
                kpanic("Concurrent GL requests did not reach the UI thread");
            }
        }
        // An ordinary UI event can request GL while guest requests are queued.
        // It must not wait on a lock held by one of those guest threads.
        uiResult = KNativeSystem::getOpenGL();
        for (int i = 0; i < queued; ++i) {
            static_cast<SdlCallback*>(events[i].user.data1)->run();
        }
    });
    ui.join();
    for (auto& worker : workers) worker.join();
    bool sameBackend = uiResult != nullptr;
    for (auto& result : results) sameBackend &= result == uiResult;
    bool passed = queued == callers && creates == 1 && wrongThread == 0 &&
        !publishedEarly && sameBackend && KNativeSystem::getOpenGL(true) == uiResult;
    testOpenGLFactory = nullptr;
    KNativeSystem::shutdown();
    SDL_QuitSubSystem(SDL_INIT_EVENTS);
    if (!passed) {
        testFail("GL bootstrap: queued=%d creates=%d wrongThread=%d publishedEarly=%d sameBackend=%d",
            queued, creates.load(), wrongThread.load(), (int)publishedEarly.load(), (int)sameBackend);
    }
}

void testSDLGlWindowRemovalLockOrder() {
    if (!initBoxedwineEvents()) {
        testFail("Could not initialize SDL callback events: %s", SDL_GetError());
        return;
    }
    KOpenGLSdl gl;
    XWindowPtr wnd = std::make_shared<XWindow>(0, nullptr, 1, 1, 32, 0, 0, 0, 0, nullptr);
    // A borrowed window is opaque here: its destructor queues the production
    // callback but must not call SDL_DestroyWindow on this token.
    SDL_Window* borrowed = reinterpret_cast<SDL_Window*>(&gl);
    KOpenGLSdl::sdlWindowById.set(wnd->id,
        std::make_shared<SDLGlWindow>(borrowed, nullptr, 0, 0, 0, 0, false));
    std::thread worker([&]() { gl.glDestroyWindow(nullptr, wnd); });
    SDL_Event event = {};
    U32 start = SDL_GetTicks();
    while (SDL_PeepEvents(&event, 1, SDL_GETEVENT, sdlCustomEvent, sdlCustomEvent) != 1) {
        if (SDL_GetTicks() - start > 5000) {
            // Fail boundedly instead of hanging the unit runner on a missing callback.
            kpanic("GL window removal did not queue its SDL callback");
        }
        SDL_Delay(1);
    }
    // Reproduce the UI side of the cycle without blocking the test: the worker
    // is waiting for this queued callback, so its map lock must be available.
    bool unlocked = KOpenGLSdl::windowMutex.try_lock();
    if (unlocked) {
        KOpenGLSdl::windowMutex.unlock();
    }
    static_cast<SdlCallback*>(event.user.data1)->run();
    worker.join();
    bool removed = KOpenGLSdl::sdlWindowById.size() == 0;
    SDL_QuitSubSystem(SDL_INIT_EVENTS);
    if (!unlocked || !removed) {
        testFail("GL window removal retained the map lock while awaiting its UI callback");
    }
}

void testSDLGlThreadExitReleasesBinding() {
    extern std::atomic<int> platformThreadCount;
    extern std::function<KOpenGLPtr()> testOpenGLFactory;
    extern bool doMainLoop();
    if (platformThreadCount || KNativeSystem::getOpenGL(true)) {
        testFail("GL thread cleanup test requires an idle native backend");
        return;
    }
    if (!initBoxedwineEvents()) {
        testFail("Could not initialize SDL callback events: %s", SDL_GetError());
        return;
    }

    class ThreadExitGL : public KOpenGLSdl {
    public:
        unsigned calls = 0;
        bool ownerAndResourcesValid = true;
        bool glMakeCurrent(KThread* thread, const XDrawablePtr& drawable, U32 contextId) override {
            ++calls;
            ownerAndResourcesValid &= KThread::currentThread() == thread && !drawable && !contextId &&
                thread->currentContext == 17 && thread->currentDrawable == 23 && thread->currentReadDrawable == 29 &&
                thread->process->getThreadById(thread->id) == thread;
            return true;
        }
    };
    auto backend = std::make_shared<ThreadExitGL>();
    unsigned creates = 0;
    testOpenGLFactory = [&]() -> KOpenGLPtr { ++creates; return backend; };

    auto cleanThread = [&](bool hasContext) {
        KProcessPtr process = KProcess::create();
        process->memory = KMemory::create(process.get());
        KThread* thread = process->createThread();
        U32 processId = process->id;
        if (hasContext) {
            thread->currentContext = 17;
            thread->currentDrawable = 23;
            thread->currentReadDrawable = 29;
        }
        bool cleared = false;
        std::thread worker([&]() {
            KThread::setCurrentThread(thread);
            thread->cleanup();
            cleared = !thread->currentContext && !thread->currentDrawable && !thread->currentReadDrawable;
            // deleteThread repeats cleanup; it must not release another binding.
            process->deleteThread(thread);
            KThread::setCurrentThread(nullptr);
        });
        worker.join();
        KSystem::eraseProcess(processId);
        return cleared;
    };

    bool emptyCleared = cleanThread(false);
    bool didNotInitializeGL = creates == 0 && !KNativeSystem::getOpenGL(true);
    std::thread ui([&]() {
        doMainLoop();
        KNativeSystem::getOpenGL();
    });
    ui.join();
    bool cleared = cleanThread(true);
    bool passed = emptyCleared && didNotInitializeGL && creates == 1 && cleared &&
        backend->calls == 1 && backend->ownerAndResourcesValid;
    testOpenGLFactory = nullptr;
    KNativeSystem::shutdown();
    SDL_QuitSubSystem(SDL_INIT_EVENTS);
    if (!passed) {
        testFail("GL thread cleanup: initializedEarly=%d creates=%u calls=%u cleared=%d ownerAndResources=%d",
            !didNotInitializeGL, creates, backend->calls, (int)cleared, (int)backend->ownerAndResourcesValid);
    }
}

#endif
