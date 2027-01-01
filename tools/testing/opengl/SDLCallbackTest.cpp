// Standalone regression for the production SDL callback queue and host threads.
#include "boxedwine.h"
#include "knativesystem.h"
#include "knativethread.h"
#include "platform/sdl/sdlEvents.h"
#include "platform/sdl/sdlcallback.h"
#include <chrono>
#include <cstdio>
#include <stdexcept>
#ifdef __EMSCRIPTEN__
#include <cstring>
#include <emscripten/emscripten.h>
#include <emscripten/proxying.h>
#include <emscripten/threading.h>
#endif

thread_local KThread* KThread::runningThread = nullptr;
// Only synchronization state is used here; this fixture deliberately has no
// guest CPU, memory, process registration, or thread cleanup side effects.
KThread::KThread(U32 id, const KProcessPtr& process) : id(id), process(process), memory(nullptr), cpu(nullptr) {}
KThread::~KThread() = default;
static std::thread::id mainThread;
bool isMainthread() { return std::this_thread::get_id() == mainThread; }
U32 KSystem::emulatedMilliesToHost(U32 ms) { return ms; }
void internal_kpanic(BString msg) { throw std::runtime_error(msg.c_str()); }
void kpanic(const char* msg) { throw std::runtime_error(msg); }
#ifdef BOXEDWINE_MSVC
// MSVC also resolves references from the guest CPU thread entry point,
// even though this fixture only starts host workers.
char* platform_strcasestr(const char* text, const char* part) { return SDL_strcasestr(text, part); }
U32 KSystem::cpuAffinityCountForApp = 0;
void Platform::setCpuAffinityForThread(KThread*, U32) { std::abort(); }
void platformSetThreadDescription(KThread*) { std::abort(); }
#endif

static void require(bool value, const char* message) {
    if (!value) {
        fprintf(stderr, "FAIL: %s\n", message);
        std::abort();
    }
}

static SdlCallback* takeCallback() {
    SDL_Event event{};
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    do {
        SDL_PumpEvents();
        if (SDL_PeepEvents(&event, 1, SDL_GETEVENT, sdlCustomEvent, sdlCustomEvent) == 1) {
            return static_cast<SdlCallback*>(event.user.data1);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    } while (std::chrono::steady_clock::now() < deadline);
    require(false, "callback was not queued");
    return nullptr;
}

static void testNativeThreadDispatch() {
    SDL_Event input = {};
    input.type = mouseConfinementEvent();
    require(SDL_PushEvent(&input) == 1, "could not queue mouse confinement");
    // Match the emulator's worker creation and join path, including the
    // Windows calling convention and the Emscripten pthread pool.
    std::unique_ptr<KNativeThread> worker(KNativeThread::createAndStartThread([](void*) -> int {
        return sdlDispatch([]() -> U32 { return isMainthread() ? 67 : 0; });
    }, B("SDL callback"), nullptr));
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!SDL_HasEvent(sdlCustomEvent)) {
        require(std::chrono::steady_clock::now() < deadline, "SDL worker did not queue a callback");
        KNativeThread::sleep(1);
    }
    KNativeSystem::processMainThreadCallbacks();
    require(SDL_HasEvent(input.type), "callback pump consumed a mouse-confinement event");
    SDL_FlushEvent(input.type);
    require(worker->wait() == 67, "SDL worker did not return the main thread result");
}

static void notifyWithoutCompletion(SdlCallback* callback) {
    std::lock_guard<std::mutex> lock(callback->cond->m);
    callback->cond->signalAll();
}

static void testUnrelatedWakeupAndReuse() {
    for (U32 cycle = 0; cycle != 20; ++cycle) {
        std::atomic<bool> returned{false};
        U32 calls = 0;
        U32 result = 0;
        std::thread worker([&] {
            result = sdlDispatch([&]() -> U32 { ++calls; return cycle + 42; });
            returned.store(true, std::memory_order_release);
        });
        SdlCallback* callback = takeCallback();
        notifyWithoutCompletion(callback);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        require(!returned.load(std::memory_order_acquire), "notification completed queued work early");
        callback->run();
        worker.join();
        require(calls == 1, "callback did not execute exactly once");
        require(result == cycle + 42, "reused callback returned an old result");
    }
}

static void testWakeupDuringExecution() {
    std::atomic<bool> executing{false};
    std::atomic<bool> mayFinish{false};
    std::atomic<bool> returned{false};
    U32 capturedStackValue = 0;
    U32 result = 0;
    std::thread worker([&] {
        result = sdlDispatch([&]() -> U32 {
            executing.store(true, std::memory_order_release);
            while (!mayFinish.load(std::memory_order_acquire)) std::this_thread::yield();
            capturedStackValue = 73;
            return capturedStackValue;
        });
        returned.store(true, std::memory_order_release);
    });
    SdlCallback* callback = takeCallback();
    std::thread notifier([&] {
        while (!executing.load(std::memory_order_acquire)) std::this_thread::yield();
        notifyWithoutCompletion(callback);
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        require(!returned.load(std::memory_order_acquire), "notification released executing captures");
        mayFinish.store(true, std::memory_order_release);
    });
    callback->run();
    notifier.join();
    worker.join();
    require(capturedStackValue == 73 && result == 73, "callback result was not published");
}

static void testTermination(bool alreadyTerminating) {
    KThread thread(123, nullptr);
    thread.terminating = alreadyTerminating;
    std::atomic<bool> returned{false};
    U32 result = 0;
    std::thread worker([&] {
        KThread::setCurrentThread(&thread);
        result = sdlDispatch([]() -> U32 { return 83; });
        returned.store(true, std::memory_order_release);
        KThread::setCurrentThread(nullptr);
    });
    SdlCallback* callback = takeCallback();
    {
        std::lock_guard<std::recursive_mutex> lock(thread.waitingCondSync);
        thread.terminating = true;
    }
    notifyWithoutCompletion(callback);
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    require(!returned.load(std::memory_order_acquire), "termination discarded pending UI work");
    callback->run();
    worker.join();
    require(result == 83 && thread.terminating, "termination or callback result was lost");
}

static bool SDLCALL rejectCallback(void*, SDL_Event* event) {
    return event->type != sdlCustomEvent;
}

static void testQueueRejection() {
    SDL_SetEventFilter(rejectCallback, nullptr);
    bool rejected = false;
    std::thread worker([&] {
        try {
            sdlDispatch([]() -> U32 { return 99; });
        } catch (const std::runtime_error& error) {
            rejected = std::string(error.what()) == "Failed to queue SDL callback";
        }
    });
    worker.join();
    SDL_SetEventFilter(nullptr, nullptr);
    require(rejected, "queue rejection did not report a failure");
    testUnrelatedWakeupAndReuse();
}

#ifdef __EMSCRIPTEN__
// Fail only the private wake operations. The runtime also uses proxying.
static thread_local bool failQueueCreation;
static std::atomic<bool> failNextWake;
extern "C" em_proxying_queue* __real_em_proxying_queue_create();
extern "C" em_proxying_queue* __wrap_em_proxying_queue_create() {
    return failQueueCreation ? nullptr : __real_em_proxying_queue_create();
}
extern "C" bool __real_emscripten_proxy_async(em_proxying_queue*, pthread_t, void (*)(void*), void*);
extern "C" bool __wrap_emscripten_proxy_async(em_proxying_queue* queue, pthread_t target,
                                              void (*func)(void*), void* arg) {
    if (func == sdlWake && failNextWake.exchange(false)) return false;
    return __real_emscripten_proxy_async(queue, target, func, arg);
}

static void requireFullLinger() {
    SdlCallbackLinger linger;
    linger.onEvent(true, 10.0);
    require(linger.shouldPoll(10.1) && linger.shouldPoll(11.0), "fallback stopped after 250 us");
    linger.onEvent(true, 11.0);
    require(linger.shouldPoll(11.1) && linger.shouldPoll(17.99), "fallback stopped before 8 ms");
    require(!linger.shouldPoll(18.0), "follow-up extended the 8 ms fallback");
}

static void testFrameFallback() {
    std::thread worker([] {
        require(sdlDispatch([]() -> U32 { return 33; }) == 33, "frame fallback lost callback");
    });
    takeCallback()->run();
    worker.join();
    requireFullLinger();
    require(sdlDispatchBeginFrame(), "unexpected shutdown during fallback");
    requireFullLinger();
}

static void testWakeUnwind() {
    // Drive the drain directly so the exception never crosses the proxy
    // boundary and no worker is waiting for the throwing callback.
    struct WakeError {};
    SdlCallback callback;
    SDL_Event event{};
    event.type = sdlCustomEvent;
    event.user.data1 = &callback;
    callback.pfn = []() -> U32 { throw WakeError{}; };
    require(SDL_PushEvent(&event), "could not queue throwing callback");
    try {
        sdlWake(nullptr);
        require(false, "wake did not propagate the callback exception");
    } catch (const WakeError&) {
    }

    callback.pfn = []() -> U32 { return 34; };
    require(SDL_PushEvent(&event), "could not queue callback after exception");
    sdlWake(nullptr);
    require(callback.completed && callback.result == 34, "exception left the wake guard set");
    puts("PASS: callback exception releases the wake guard");
}

static void testCallbackLinger() {
    SdlCallbackLinger linger;
    linger.onEvent(false, 9.0);
    require(!linger.shouldPoll(9.0), "ordinary input started a linger");
    linger.onEvent(true, 10.0);
    require(linger.shouldPoll(10.1) && linger.shouldPoll(10.3), "stopped before idle limit");
    linger.onEvent(false, 10.31);
    require(linger.shouldPoll(10.5) && linger.shouldPoll(10.749), "input did not reset idle time");
    require(!linger.shouldPoll(10.75), "polling extended the 250 us idle limit");

    SdlCallbackLinger busy;
    busy.onEvent(true, 20.0);
    busy.onEvent(true, 27.9);
    require(busy.shouldPoll(27.99) && !busy.shouldPoll(28.0), "follow-up extended the 8 ms window");
}

// Drive the real private queue without a frame pump. Inspect the remaining
// SDL events on the next JS turn, before anything else can consume them.
enum class WakeCase { Ordered, SlowCallback, SlowInput, Shutdown, Quit };
static std::thread firstWorker, secondWorker;
static WakeCase wakeCase;
static int inputCount;
static bool secondRan;
static std::atomic<bool> postSecond;
static void startBrowserWakeTest(WakeCase which);

// Stand in for the input backend, which is not linked in this fixture.
bool sdlDispatchInputEvent(SDL_Event* event) {
    require(isMainthread() && !secondRan, "input dispatched out of order");
    require(event->type == (inputCount ? SDL_EVENT_MOUSE_WHEEL : SDL_EVENT_WINDOW_MOUSE_LEAVE),
        "unexpected input event");
    ++inputCount;
    if (wakeCase == WakeCase::SlowInput) SDL_Delay(10);
    return wakeCase != WakeCase::Shutdown;
}

static void waitForCallbacks(int count) {
    const Uint64 start = SDL_GetTicks();
    while (SDL_PeepEvents(nullptr, 0, SDL_PEEKEVENT, sdlCustomEvent, sdlCustomEvent) < count) {
        require(SDL_GetTicks() - start < 5000, "worker did not queue browser callback");
        SDL_Delay(1);
    }
}

static void checkBrowserWake(void*) {
    SDL_Event event{};
    auto takeNext = [&] {
        return SDL_PeepEvents(&event, 1, SDL_GETEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST) == 1;
    };
    if (wakeCase == WakeCase::Ordered) {
        testCallbackLinger(); // A successful wake after a failed post restores the idle limit.
        require(inputCount == 2 && secondRan, "wake stopped at input ahead of callback");
        require(takeNext() && event.type == SDL_EVENT_KEY_UP, "wake consumed trailing input");
    } else {
        if (wakeCase == WakeCase::Quit) {
            require(takeNext() && event.type == SDL_EVENT_QUIT, "wake consumed quit");
        }
        const bool handledInput = wakeCase == WakeCase::SlowInput || wakeCase == WakeCase::Shutdown;
        require(inputCount == (handledInput ? 1 : 0), "unexpected input count");
        require(!secondRan && takeNext() && event.type == sdlCustomEvent,
            "wake ran past shutdown or its shared frame budget");
        if (wakeCase == WakeCase::Shutdown) {
            require(!sdlDispatchBeginFrame(), "wake swallowed the input shutdown request");
        }
        static_cast<SdlCallback*>(event.user.data1)->run();
    }
    firstWorker.join();
    secondWorker.join();
    switch (wakeCase) {
    case WakeCase::Ordered: startBrowserWakeTest(WakeCase::SlowCallback); break;
    case WakeCase::SlowCallback: startBrowserWakeTest(WakeCase::SlowInput); break;
    case WakeCase::SlowInput: startBrowserWakeTest(WakeCase::Shutdown); break;
    case WakeCase::Shutdown: startBrowserWakeTest(WakeCase::Quit); break;
    case WakeCase::Quit:
        puts("PASS: browser wake ordering, reentrancy, shutdown, frame and idle limits");
        SDL_Quit();
        emscripten_force_exit(0);
    }
}

static void pushInput(Uint32 type) {
    SDL_Event event{};
    event.type = type;
    require(SDL_PushEvent(&event), "could not queue input");
}

static void startBrowserWakeTest(WakeCase which) {
    wakeCase = which;
    inputCount = 0;
    secondRan = false;
    postSecond = false;
    require(sdlDispatchBeginFrame(), "unexpected or repeated shutdown request");
    firstWorker = std::thread([] {
        require(sdlDispatch([]() -> U32 {
            require(isMainthread(), "browser wake ran on the wrong thread");
            if (wakeCase == WakeCase::SlowCallback) {
                // Post during the drain so a second wake can run in the
                // same turn. It must share the first wake's spent budget.
                postSecond = true;
                waitForCallbacks(1);
                sdlWake(nullptr);
                require(!secondRan, "nested wake ran inside a callback");
                SDL_Delay(10);
            }
            emscripten_async_call(checkBrowserWake, nullptr, 0);
            return 31;
        }) == 31, "first browser dispatch result");
    });
    waitForCallbacks(1);
    if (which != WakeCase::SlowCallback) {
        pushInput(which == WakeCase::Quit ? SDL_EVENT_QUIT : SDL_EVENT_WINDOW_MOUSE_LEAVE);
        if (which == WakeCase::Ordered) pushInput(SDL_EVENT_MOUSE_WHEEL);
        postSecond = true;
    }
    secondWorker = std::thread([] {
        while (!postSecond) SDL_Delay(1);
        require(sdlDispatch([]() -> U32 {
            if (wakeCase == WakeCase::Ordered) require(inputCount == 2, "callback overtook input");
            secondRan = true;
            return 32;
        }) == 32, "second browser dispatch result");
    });
    if (which != WakeCase::SlowCallback) waitForCallbacks(2);
    if (which == WakeCase::Ordered) pushInput(SDL_EVENT_KEY_UP);
}
#endif

int main(int argc, char** argv) {
    mainThread = std::this_thread::get_id();
    require(initBoxedwineEvents(), "SDL event initialization failed");
    const auto first = sdlCustomEvent;
    require(registerBoxedwineEvents() && sdlCustomEvent == first, "event IDs changed on reuse");
    require(SDL_RegisterEvents(1) == mouseConfinementEvent() + 1, "wrong number of reserved events");
    U32 inlineCalls = 0;
    require(sdlDispatch([&]() -> U32 { ++inlineCalls; return 17; }) == 17 && inlineCalls == 1,
        "main-thread callback did not execute inline");
    testNativeThreadDispatch();
    testUnrelatedWakeupAndReuse();
    testWakeupDuringExecution();
    testTermination(false);
    testTermination(true);
    testQueueRejection();
    puts("PASS: inline execution, queued and executing wakeups, termination, callback reuse, queue rejection");
#ifdef __EMSCRIPTEN__
#ifdef SDL_TEST_PROXIED_MAIN
    require(!emscripten_is_main_runtime_thread(), "SDL must run on the proxied pthread");
#endif
    requireFullLinger(); // No SDL thread registered yet.
    failQueueCreation = argc == 2 && !std::strcmp(argv[1], "--no-wake-queue");
    require(sdlDispatchBeginFrame(), "unexpected initial shutdown");
    if (failQueueCreation) {
        failQueueCreation = false;
        requireFullLinger();
        testFrameFallback();
        puts("PASS: unavailable wake queue preserves 8 ms polling");
        SDL_Quit();
        return 0;
    }
    boxedwine_sdl_dispatch_wake(0);
    testFrameFallback();
    boxedwine_sdl_dispatch_wake(1);
    testCallbackLinger();
    testWakeUnwind();
    failNextWake = true;
    testFrameFallback();
    require(!failNextWake, "wake post failure was not exercised");
    puts("PASS: disabled wakes and failed posts preserve 8 ms polling");
    startBrowserWakeTest(WakeCase::Ordered);
    emscripten_exit_with_live_runtime();
#else
    SDL_Quit();
#endif
}
