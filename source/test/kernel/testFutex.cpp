/*
 *  Copyright (C) 2012-2026  The BoxedWine Team
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 */

#include "boxedwine.h"

#ifdef __TEST

#include "../cpu/testCPU.h"
#include "ksignal.h"

#include <atomic>
#include <chrono>
#include <thread>

namespace {

constexpr U32 TEST_FUTEX_ADDRESS = TEST_HEAP_ADDRESS + 0x980;
constexpr U32 TEST_FUTEX_WAIT = 0;
constexpr U32 TEST_FUTEX_WAKE = 1;
constexpr U32 TEST_FUTEX_PRIVATE_FLAG = 128;
constexpr U32 TEST_FUTEX_VALUE = 0x12345678;
constexpr U32 TEST_FUTEX_ADDRESS2 = TEST_HEAP_ADDRESS + 0x9A0;
constexpr U32 TEST_FUTEX_TIMESPEC = TEST_HEAP_ADDRESS + 0x9C0;
constexpr U32 TEST_FUTEX_REQUEUE = 3;
constexpr U32 TEST_FUTEX_CMP_REQUEUE = 4;
constexpr U32 TEST_FUTEX_WAKE_OP = 5;
constexpr U32 TEST_FUTEX_LOCK_PI = 6;
constexpr U32 TEST_FUTEX_WAIT_BITSET = 9;
constexpr U32 TEST_FUTEX_WAKE_BITSET = 10;
constexpr U32 TEST_FUTEX_CLOCK_REALTIME = 256;
constexpr U32 TEST_FUTEX_MAX_COUNT = 0x7FFFFFFF;

U32 testFutexWakeOp(U32 op, U32 oparg, U32 cmp, U32 cmparg) {
    return ((op & 0xf) << 28) | ((cmp & 0xf) << 24) | ((oparg & 0xfff) << 12) | (cmparg & 0xfff);
}

void testFutexExpect(U32 result, S32 expected, const char* what) {
    if (result != (U32)expected) {
        testFail("%s: expected %d, got %d", what, expected, (S32)result);
    }
}

void testFutexWriteTimespec(U32 address, U32 seconds, U32 nanos) {
    testContext().memory->writed(address, seconds);
    testContext().memory->writed(address + 4, nanos);
}

bool waitForFutexWorker(const std::atomic<bool>& done, U32 timeoutMs) {
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (!done.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return done.load(std::memory_order_acquire);
}

} // namespace

void testSharedFutexUnmappedAddressReturnsEFAULT() {
    TestContext& context = testContext();
    constexpr U32 address = 0x61000000;
    if (context.memory->mmap(context.thread, address, K_PAGE_SIZE,
        K_PROT_READ | K_PROT_WRITE, K_MAP_FIXED | K_MAP_PRIVATE, -1, 0) != address) {
        testFail("map shared-futex test page");
        return;
    }
    context.memory->writed(address, TEST_FUTEX_VALUE);
    if (context.thread->futex(address, TEST_FUTEX_WAKE, 1, 0, 0, 0, false) != 0) {
        testFail("mapped shared futex wake without waiters must return zero");
    }
    if (context.memory->unmap(address, K_PAGE_SIZE) != 0) {
        testFail("unmap shared-futex test page");
        return;
    }
    for (bool time64 : {false, true}) {
        for (U32 command : {TEST_FUTEX_WAIT, TEST_FUTEX_WAKE}) {
            U32 result = context.thread->futex(address, command, TEST_FUTEX_VALUE,
                0, 0, 0, time64);
            if (result != (U32)-K_EFAULT) {
                testFail("unmapped shared futex command %u time64 %d expected EFAULT, got %d",
                    command, time64, (S32)result);
            }
        }
    }
}

void testTerminatingThreadDoesNotEnterFutexWait() {
#ifdef BOXEDWINE_MULTI_THREADED
    TestContext& context = testContext();
    KThread* mainThread = context.thread;
    KThread* waiter = context.process->createThread();
    std::atomic<bool> done(false);
    std::atomic<U32> result(0);

    context.memory->writed(TEST_FUTEX_ADDRESS, TEST_FUTEX_VALUE);
    waiter->terminating = true;

    std::thread worker([waiter, &done, &result]() {
        KThread::setCurrentThread(waiter);
        result.store(waiter->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAIT | TEST_FUTEX_PRIVATE_FLAG, TEST_FUTEX_VALUE, 0, 0, 0, false), std::memory_order_release);
        done.store(true, std::memory_order_release);
        KThread::setCurrentThread(nullptr);
    });

    if (!waitForFutexWorker(done, 100)) {
        KThread::setCurrentThread(mainThread);
        mainThread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAKE | TEST_FUTEX_PRIVATE_FLAG, 1, 0, 0, 0, false);
        waitForFutexWorker(done, 1000);
        testFail("terminating thread entered futex wait before returning EINTR");
    }

    worker.join();
    KThread::setCurrentThread(mainThread);

    const U32 expected = -K_EINTR;
    if (result.load(std::memory_order_acquire) != expected) {
        testFail("terminating futex wait expected %d (0x%X), got %d (0x%X)", (S32)expected, expected, (S32)result.load(std::memory_order_acquire), result.load(std::memory_order_acquire));
    }

    context.process->deleteThread(waiter);
#endif
}

void testFutexArgumentErrors() {
    TestContext& context = testContext();
    KThread* thread = context.thread;
    context.memory->writed(TEST_FUTEX_ADDRESS, TEST_FUTEX_VALUE);

    testFutexExpect(thread->futex(TEST_FUTEX_ADDRESS + 1, TEST_FUTEX_WAIT | TEST_FUTEX_PRIVATE_FLAG, TEST_FUTEX_VALUE, 0, 0, 0, false),
        -K_EINVAL, "unaligned futex wait");
    testFutexExpect(thread->futex(TEST_FUTEX_ADDRESS + 2, TEST_FUTEX_WAKE, 1, 0, 0, 0, false),
        -K_EINVAL, "unaligned futex wake");
    testFutexExpect(thread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAIT | TEST_FUTEX_PRIVATE_FLAG, TEST_FUTEX_VALUE + 1, 0, 0, 0, false),
        -K_EWOULDBLOCK, "private wait with a different value");
    testFutexExpect(thread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAIT, TEST_FUTEX_VALUE + 1, 0, 0, 0, false),
        -K_EWOULDBLOCK, "shared wait with a different value");
    testFutexExpect(thread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAIT_BITSET | TEST_FUTEX_PRIVATE_FLAG, TEST_FUTEX_VALUE, 0, 0, 0, false),
        -K_EINVAL, "wait with an empty bitset");
    testFutexExpect(thread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAKE_BITSET | TEST_FUTEX_PRIVATE_FLAG, 1, 0, 0, 0, false),
        -K_EINVAL, "wake with an empty bitset");
    testFutexExpect(thread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_LOCK_PI | TEST_FUTEX_PRIVATE_FLAG, 0, 0, 0, 0, false),
        -K_ENOSYS, "unsupported priority-inheritance command");
    testFutexExpect(thread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAKE | TEST_FUTEX_CLOCK_REALTIME, 1, 0, 0, 0, false),
        -K_ENOSYS, "FUTEX_CLOCK_REALTIME on a wake");
    testFutexExpect(thread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_REQUEUE | TEST_FUTEX_PRIVATE_FLAG, (U32)-1, 0, TEST_FUTEX_ADDRESS2, 0, false),
        -K_EINVAL, "requeue with a negative wake count");

    context.memory->memset(TEST_FUTEX_TIMESPEC, 0, 16);
    for (bool time64 : {false, true}) {
        testFutexExpect(thread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAIT | TEST_FUTEX_CLOCK_REALTIME,
            TEST_FUTEX_VALUE, TEST_FUTEX_TIMESPEC, 0, 0, time64), -K_ENOSYS, "realtime flag on relative wait");
    }

    testFutexWriteTimespec(TEST_FUTEX_TIMESPEC, 0, 1000000000);
    testFutexExpect(thread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAIT | TEST_FUTEX_PRIVATE_FLAG, TEST_FUTEX_VALUE, TEST_FUTEX_TIMESPEC, 0, 0, false),
        -K_EINVAL, "timeout with tv_nsec out of range");
    testFutexWriteTimespec(TEST_FUTEX_TIMESPEC, (U32)-1, 0);
    testFutexExpect(thread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAIT | TEST_FUTEX_PRIVATE_FLAG, TEST_FUTEX_VALUE, TEST_FUTEX_TIMESPEC, 0, 0, false),
        -K_EINVAL, "timeout with negative tv_sec");
}

void testMonotonicClockIgnoresWallTimeChanges() {
    TestContext& context = testContext();
    auto readClockUs = [&](U32 id, bool time64) -> U64 {
        U32 result = time64 ? KSystem::clock_gettime64(context.thread, id, TEST_FUTEX_TIMESPEC)
                            : KSystem::clock_gettime(context.thread, id, TEST_FUTEX_TIMESPEC);
        testFutexExpect(result, 0, "read guest clock");
        U64 seconds = time64 ? context.memory->readq(TEST_FUTEX_TIMESPEC) : context.memory->readd(TEST_FUTEX_TIMESPEC);
        U32 nanos = context.memory->readd(TEST_FUTEX_TIMESPEC + (time64 ? 8 : 4));
        return seconds * 1000000 + nanos / 1000;
    };

    const U64 wallUs = KSystem::getSystemTimeAsMicroSeconds();
    constexpr U64 hourUs = 3600ULL * 1000000;
    for (bool time64 : {false, true}) {
        for (U64 jumpedUs : {wallUs + hourUs, wallUs - hourUs}) {
            // Bracket the guest read with unmodified samples so no timing tolerance is needed.
            const U64 before = KSystem::getMicroCounter();
            Platform::testWallTimeUs = jumpedUs;
            const U64 realtime = readClockUs(0, time64);
            const U64 monotonic = readClockUs(1, time64);
            Platform::testWallTimeUs = 0;
            const U64 after = KSystem::getMicroCounter();
            if (realtime != jumpedUs) {
                testFail("CLOCK_REALTIME did not follow the wall clock change (time64 %d)", time64);
            }
            if (monotonic < before || monotonic > after) {
                testFail("CLOCK_MONOTONIC followed the wall clock change (time64 %d)", time64);
            }
        }
    }
}

void testFutexExpiredTimeoutsUseTheRequestedClock() {
    TestContext& context = testContext();
    KThread* thread = context.thread;
    context.memory->writed(TEST_FUTEX_ADDRESS, TEST_FUTEX_VALUE);

    // A zero relative timeout expires at once.
    testFutexWriteTimespec(TEST_FUTEX_TIMESPEC, 0, 0);
    testFutexExpect(thread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAIT | TEST_FUTEX_PRIVATE_FLAG, TEST_FUTEX_VALUE, TEST_FUTEX_TIMESPEC, 0, 0, false),
        -K_ETIMEDOUT, "zero relative timeout");

    // Absolute deadlines in the past on CLOCK_MONOTONIC (the default for
    // FUTEX_WAIT_BITSET) and on CLOCK_REALTIME.
    U64 monotonicUs = KSystem::getMicroCounter();
    testFutexWriteTimespec(TEST_FUTEX_TIMESPEC, (U32)(monotonicUs / 1000000), (U32)(monotonicUs % 1000000) * 1000);
    testFutexExpect(thread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAIT_BITSET | TEST_FUTEX_PRIVATE_FLAG, TEST_FUTEX_VALUE, TEST_FUTEX_TIMESPEC, 0, 0xffffffff, false),
        -K_ETIMEDOUT, "past CLOCK_MONOTONIC deadline");

    U64 realtimeUs = KSystem::getSystemTimeAsMicroSeconds() - 1000000;
    testFutexWriteTimespec(TEST_FUTEX_TIMESPEC, (U32)(realtimeUs / 1000000), (U32)(realtimeUs % 1000000) * 1000);
    testFutexExpect(thread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAIT_BITSET | TEST_FUTEX_PRIVATE_FLAG | TEST_FUTEX_CLOCK_REALTIME, TEST_FUTEX_VALUE, TEST_FUTEX_TIMESPEC, 0, 0xffffffff, false),
        -K_ETIMEDOUT, "past CLOCK_REALTIME deadline");

    // time64 layout: 64-bit tv_sec, then 32-bit tv_nsec and padding.
    context.memory->writeq(TEST_FUTEX_TIMESPEC, 0);
    context.memory->writed(TEST_FUTEX_TIMESPEC + 8, 0);
    context.memory->writed(TEST_FUTEX_TIMESPEC + 12, 0xFFFFFFFF);
    testFutexExpect(thread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAIT_BITSET | TEST_FUTEX_PRIVATE_FLAG, TEST_FUTEX_VALUE, TEST_FUTEX_TIMESPEC, 0, 0xffffffff, true),
        -K_ETIMEDOUT, "past time64 CLOCK_MONOTONIC deadline");

    // A thread that timed out is no longer queued.
    testFutexExpect(thread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAKE | TEST_FUTEX_PRIVATE_FLAG, TEST_FUTEX_MAX_COUNT, 0, 0, 0, false),
        0, "wake after timeouts");
}

void testFutexTime64TimeoutReadsWholeTimespec() {
    TestContext& context = testContext();
    KThread* thread = context.thread;
    constexpr U32 page = 0x63000000;
    if (context.memory->mmap(context.thread, page, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE,
        K_MAP_FIXED | K_MAP_PRIVATE | K_MAP_ANONYMOUS, -1, 0) != page) {
        testFail("map time64 timespec page");
        return;
    }
    context.memory->unmap(page + K_PAGE_SIZE, K_PAGE_SIZE);
    context.memory->writed(TEST_FUTEX_ADDRESS, TEST_FUTEX_VALUE);

    // __kernel_timespec is 16 bytes; here only the first 12 are mapped.
    U32 timespec = page + K_PAGE_SIZE - 12;
    context.memory->writeq(timespec, 0);
    context.memory->writed(timespec + 8, 0);
    testFutexExpect(thread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAIT | TEST_FUTEX_PRIVATE_FLAG, TEST_FUTEX_VALUE, timespec, 0, 0, true),
        -K_EFAULT, "time64 timeout ending on an unmapped page");

    // With all 16 bytes mapped, a 32-bit task's tv_nsec padding is ignored.
    timespec = page + K_PAGE_SIZE - 16;
    context.memory->writeq(timespec, 0);
    context.memory->writed(timespec + 8, 0);
    context.memory->writed(timespec + 12, 0xFFFFFFFF);
    testFutexExpect(thread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAIT | TEST_FUTEX_PRIVATE_FLAG, TEST_FUTEX_VALUE, timespec, 0, 0, true),
        -K_ETIMEDOUT, "time64 zero timeout with tv_nsec padding set");
    context.memory->unmap(page, K_PAGE_SIZE);
}

void testFutexWakeOpUpdatesSecondWord() {
    TestContext& context = testContext();
    KThread* thread = context.thread;
    const U32 command = TEST_FUTEX_WAKE_OP | TEST_FUTEX_PRIVATE_FLAG;
    struct {
        U32 op;
        U32 oparg;
        U32 before;
        U32 after;
    } cases[] = {
        {0, 5, 1, 5},                 // SET
        {1, 5, 1, 6},                 // ADD
        {1, 0xfff, 1, 0},             // ADD of a sign-extended -1
        {2, 6, 1, 7},                 // OR
        {3, 1, 3, 2},                 // ANDN
        {4, 3, 1, 2},                 // XOR
        {0 | 8, 4, 0, 1u << 4},       // SET with FUTEX_OP_OPARG_SHIFT
    };
    for (const auto& c : cases) {
        context.memory->writed(TEST_FUTEX_ADDRESS2, c.before);
        testFutexExpect(thread->futex(TEST_FUTEX_ADDRESS, command, 1, 1, TEST_FUTEX_ADDRESS2, testFutexWakeOp(c.op, c.oparg, 0, 0), false),
            0, "wake-op without waiters");
        U32 after = context.memory->readd(TEST_FUTEX_ADDRESS2);
        if (after != c.after) {
            testFail("wake-op %u oparg %u on %u: expected %u, got %u", c.op, c.oparg, c.before, c.after, after);
        }
    }

    context.memory->writed(TEST_FUTEX_ADDRESS2, 9);
    testFutexExpect(thread->futex(TEST_FUTEX_ADDRESS, command, 1, 1, TEST_FUTEX_ADDRESS2, testFutexWakeOp(5, 1, 0, 0), false),
        -K_ENOSYS, "unknown wake-op operation");
    if (context.memory->readd(TEST_FUTEX_ADDRESS2) != 9) {
        testFail("an unknown wake-op operation changed the second word");
    }
    testFutexExpect(thread->futex(TEST_FUTEX_ADDRESS, command, 1, 1, TEST_FUTEX_ADDRESS2, testFutexWakeOp(0, 1, 6, 0), false),
        -K_ENOSYS, "unknown wake-op comparison");
    if (context.memory->readd(TEST_FUTEX_ADDRESS2) != 1) {
        testFail("an invalid comparison must still perform the SET");
    }
}

void testFutexCmpRequeueChecksValue() {
    TestContext& context = testContext();
    KThread* thread = context.thread;
    context.memory->writed(TEST_FUTEX_ADDRESS, TEST_FUTEX_VALUE);
    testFutexExpect(thread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_CMP_REQUEUE | TEST_FUTEX_PRIVATE_FLAG, 1, TEST_FUTEX_MAX_COUNT, TEST_FUTEX_ADDRESS2, TEST_FUTEX_VALUE + 1, false),
        -K_EAGAIN, "cmp-requeue with a different value");
    testFutexExpect(thread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_CMP_REQUEUE | TEST_FUTEX_PRIVATE_FLAG, 1, TEST_FUTEX_MAX_COUNT, TEST_FUTEX_ADDRESS2, TEST_FUTEX_VALUE, false),
        0, "cmp-requeue without waiters");
    testFutexExpect(thread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_REQUEUE | TEST_FUTEX_PRIVATE_FLAG, 1, TEST_FUTEX_MAX_COUNT, TEST_FUTEX_ADDRESS2, 0, false),
        0, "requeue without waiters");
}

#ifdef BOXEDWINE_MULTI_THREADED
namespace {

bool waitForFutexBlock(KThread* thread, const std::atomic<bool>& done) {
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!done.load() && std::chrono::steady_clock::now() < deadline) {
        {
            BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(thread->waitingCondSync);
            if (thread->waitingCond) {
                return true;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}

// Runs a blocking call on a new guest thread of the test process.
class FutexTestWaiter {
public:
    FutexTestWaiter(U32 addr, U32 op, U32 value, U32 pTime = 0, U32 val3 = 0)
        : FutexTestWaiter([=](KThread* guest) {
            return guest->futex(addr, op, value, pTime, 0, val3, false);
        }) {}

    explicit FutexTestWaiter(const std::function<U32(KThread*)>& call) {
        thread = KThread::currentThread()->process->createThread();
        KThread* guest = thread;
        worker = std::thread([this, guest, call]() {
            KThread::setCurrentThread(guest);
            result.store(call(guest), std::memory_order_release);
            done.store(true, std::memory_order_release);
            KThread::setCurrentThread(nullptr);
        });
        // Establish queue order before the test starts another waiter or wakes one.
        if (!waitForFutexBlock(thread, done)) {
            testFail("futex test worker %u did not block", thread->id);
        }
    }

    ~FutexTestWaiter() {
        if (!done.load()) {
            // An alias or requeue can leave this worker on a different address.
            BOXEDWINE_CONDITION cond;
            {
                BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(thread->waitingCondSync);
                thread->terminating = true;
                cond = thread->waitingCond;
            }
            if (cond) {
                BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(cond);
                BOXEDWINE_CONDITION_SIGNAL(cond);
            }
        }
        worker.join();
        thread->process->deleteThread(thread);
    }

    bool finished(U32 timeoutMs = 2000) {
        return waitForFutexWorker(done, timeoutMs);
    }

    U32 value() const {
        return result.load(std::memory_order_acquire);
    }

    KThread* thread = nullptr;
    std::atomic<bool> done{false};
    std::atomic<U32> result{0};
    std::thread worker;
};

} // namespace

void testFutexWakeReleasesWaiter() {
    TestContext& context = testContext();
    context.memory->writed(TEST_FUTEX_ADDRESS, TEST_FUTEX_VALUE);
    for (U32 flags : {0u, TEST_FUTEX_PRIVATE_FLAG}) {
        FutexTestWaiter waiter(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAIT | flags, TEST_FUTEX_VALUE);
        U32 other = flags ^ TEST_FUTEX_PRIVATE_FLAG;
        testFutexExpect(context.thread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAKE | other, 1, 0, 0, 0, false),
            0, "opposite-mode wake");
        testFutexExpect(context.thread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAKE | flags, 1, 0, 0, 0, false),
            1, "matching wake");
        if (!waiter.finished()) {
            testFail("woken waiter did not return");
        } else {
            testFutexExpect(waiter.value(), 0, "futex wait result");
        }
    }
}

void testFutexConditionCacheOnExec() {
    ScopedTestProcess fixture;
    KThread* thread = fixture.thread;
    KMemory* memory = fixture.memory;
    // Advance 1 ms per clock read so each 2 ms timeout reaches the host wait.
    thread->testFutexClock = [ms = 0ULL](bool) mutable { return ms++ * 1000; };
    for (int cycle = 0; cycle < 2; ++cycle) {
        memory->mmap(thread, TEST_HEAP_ADDRESS, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE,
            K_MAP_FIXED | K_MAP_PRIVATE | K_MAP_ANONYMOUS, -1, 0);
        memory->writed(TEST_FUTEX_ADDRESS, TEST_FUTEX_VALUE);
        memory->writed(TEST_FUTEX_TIMESPEC, 0);
        memory->writed(TEST_FUTEX_TIMESPEC + 4, 2000000);

        std::weak_ptr<BoxedWineCondition> cached;
        for (int pass = 0; pass < 2; ++pass) {
            testFutexExpect(thread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAIT | TEST_FUTEX_PRIVATE_FLAG,
                TEST_FUTEX_VALUE, TEST_FUTEX_TIMESPEC, 0, 0, false), -K_ETIMEDOUT, "futex timeout before exec");
            BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(thread->waitingCondSync);
            if (thread->waitingCond || !thread->futexCond) {
                testFail("expected an idle cached futex condition after timeout");
                return;
            }
            if (pass && cached.lock() != thread->futexCond) {
                testFail("successive waits did not reuse the futex condition");
                return;
            }
            cached = thread->futexCond;
        }

        memory->execvReset(false);
        thread->reset();
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(thread->waitingCondSync);
        if (thread->futexCond || !cached.expired()) {
            testFail("exec reset retained the cached futex condition");
            return;
        }
    }
}

void testFutexWakeAfterMismatchedWait() {
    TestContext& context = testContext();
    context.memory->writed(TEST_FUTEX_ADDRESS, TEST_FUTEX_VALUE);
    testFutexWriteTimespec(TEST_FUTEX_TIMESPEC, 1, 0);
    KThread* contender = context.process->createThread();
    auto raceTimedWaits = [&]() {
        ChangeThread current(contender);
        for (int i = 0; i < 2; ++i) {
            testFutexExpect(contender->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAIT | TEST_FUTEX_PRIVATE_FLAG,
                TEST_FUTEX_VALUE + 1, TEST_FUTEX_TIMESPEC, 0, 0, false), -K_EWOULDBLOCK, "raced timed wait");
        }
    };
    auto wake = [&](U32 address) {
        return context.thread->futex(address, TEST_FUTEX_WAKE | TEST_FUTEX_PRIVATE_FLAG, 1, 0, 0, 0, false);
    };

    raceTimedWaits();
    for (int i = 0; i < 10; ++i) {
        testFutexExpect(wake(TEST_FUTEX_ADDRESS), 0, "empty wake after a mismatched wait");
    }
    {
        FutexTestWaiter waiter(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAIT | TEST_FUTEX_PRIVATE_FLAG, TEST_FUTEX_VALUE);
        // Flipping bits 2 and 8 keeps the same bucket but changes the futex key.
        constexpr U32 otherAddress = TEST_FUTEX_ADDRESS ^ 0x104;
        testFutexExpect(wake(otherAddress), 0, "wake a different word in the same bucket");

        // A different thread losing the race must not hide a real sleeper.
        raceTimedWaits();
        testFutexExpect(wake(TEST_FUTEX_ADDRESS), 1, "wake an existing waiter after a mismatched wait");
        if (!waiter.finished()) {
            testFail("existing futex waiter was not released");
        } else {
            testFutexExpect(waiter.value(), 0, "existing wait result");
        }
    }
    context.process->deleteThread(contender);
}

void testFutexSysVSharedWake() {
    TestContext& context = testContext();
    KThread* thread = context.thread;
    U32 id = KSystem::shmget(thread, 0, K_PAGE_SIZE, 0600);
    U32 first = 0, second = 0;
    if (KSystem::shmat(thread, id, 0, 0, 0, &first) ||
        KSystem::shmat(thread, id, 0, 0, 0, &second) || first == second) {
        testFail("could not attach a System V segment at two addresses");
    } else {
        context.memory->writed(first, TEST_FUTEX_VALUE);
        FutexTestWaiter waiter(first, TEST_FUTEX_WAIT, TEST_FUTEX_VALUE);
        testFutexExpect(thread->futex(second, TEST_FUTEX_WAKE, 1, 0, 0, 0, false), 1, "wake through shmat alias");
        if (!waiter.finished() || waiter.value() != 0) {
            testFail("shmat alias wake did not release the waiter");
        }
    }
    if (second) {
        KSystem::shmdt(thread, second);
    }
    if (first) {
        KSystem::shmdt(thread, first);
    }
}

void testFutexSharedMappingWake() {
    TestContext& context = testContext();
    KThread* mainThread = context.thread;
    constexpr U32 address = 0x62000000;
    if (context.memory->mmap(context.thread, address, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE,
        K_MAP_FIXED | K_MAP_SHARED | K_MAP_ANONYMOUS, -1, 0) != address) {
        testFail("map shared futex page");
        return;
    }
    context.memory->writed(address, TEST_FUTEX_VALUE);
    {
        FutexTestWaiter waiter(address, TEST_FUTEX_WAIT, TEST_FUTEX_VALUE);
        KThread::setCurrentThread(mainThread);
        testFutexExpect(mainThread->futex(address, TEST_FUTEX_WAKE, 1, 0, 0, 0, false), 1, "shared wake");
        if (!waiter.finished()) {
            testFail("woken shared waiter did not return");
        } else {
            testFutexExpect(waiter.value(), 0, "woken shared waiter");
        }
    }
    KThread::setCurrentThread(mainThread);
    context.memory->unmap(address, K_PAGE_SIZE);
}

void testFutexBitsetSelectsWaiters() {
    TestContext& context = testContext();
    KThread* mainThread = context.thread;
    context.memory->writed(TEST_FUTEX_ADDRESS, TEST_FUTEX_VALUE);
    testFutexWriteTimespec(TEST_FUTEX_TIMESPEC, 0x7FFFFFFF, 0);
    const U32 wakeBitset = TEST_FUTEX_WAKE_BITSET | TEST_FUTEX_PRIVATE_FLAG;
    {
        FutexTestWaiter waiter(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAIT_BITSET | TEST_FUTEX_PRIVATE_FLAG, TEST_FUTEX_VALUE, TEST_FUTEX_TIMESPEC, 0x1);
        KThread::setCurrentThread(mainThread);
        testFutexExpect(mainThread->futex(TEST_FUTEX_ADDRESS, wakeBitset, 1, 0, 0, 0x2, false), 0, "wake with a disjoint bitset");
        testFutexExpect(mainThread->futex(TEST_FUTEX_ADDRESS, wakeBitset, 1, 0, 0, 0x1, false), 1, "wake with a matching bitset");
        if (!waiter.finished()) {
            testFail("bitset waiter did not return");
        }
    }
    {
        // A plain FUTEX_WAIT matches every bitset.
        FutexTestWaiter waiter(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAIT | TEST_FUTEX_PRIVATE_FLAG, TEST_FUTEX_VALUE);
        KThread::setCurrentThread(mainThread);
        testFutexExpect(mainThread->futex(TEST_FUTEX_ADDRESS, wakeBitset, 1, 0, 0, 0x80000000, false), 1, "bitset wake of a plain waiter");
        if (!waiter.finished()) {
            testFail("plain waiter did not return");
        }
    }
    KThread::setCurrentThread(mainThread);
}

void testFutexWakeHandoffPreservesBitset() {
    TestContext& context = testContext();
    context.memory->writed(TEST_FUTEX_ADDRESS, TEST_FUTEX_VALUE);
    constexpr U32 wait = TEST_FUTEX_WAIT_BITSET | TEST_FUTEX_PRIVATE_FLAG;
    constexpr U32 wake = TEST_FUTEX_WAKE_BITSET | TEST_FUTEX_PRIVATE_FLAG;

    auto checkHandoff = [&](U32 firstMask, U32 wakeMask, U32 disjointMask, U32 eligibleMask) {
        U32 woken = 0;
        FutexTestWaiter first(TEST_FUTEX_ADDRESS, wait, TEST_FUTEX_VALUE, 0, firstMask);
        FutexTestWaiter disjoint(TEST_FUTEX_ADDRESS, wait, TEST_FUTEX_VALUE, 0, disjointMask);
        FutexTestWaiter eligible(TEST_FUTEX_ADDRESS, wait, TEST_FUTEX_VALUE, 0, eligibleMask);
        if (context.failed) {
            return;
        }

        // Deliver the wake after the signal interrupts the first waiter but
        // before it can remove itself from the queue.
        first.thread->testBeforeFutexWaitExitHook = [&]() {
            woken = first.thread->futex(TEST_FUTEX_ADDRESS, wake, 1, 0, 0, wakeMask, false);
        };
        KSigAction saved = context.process->sigActions[K_SIGUSR1];
        context.process->sigActions[K_SIGUSR1].handlerAndSigAction = TEST_CODE_ADDRESS;
        first.thread->signal(K_SIGUSR1, false);
        context.process->sigActions[K_SIGUSR1] = saved;
        if (!first.finished()) {
            testFail("interrupted futex waiter did not exit");
            return;
        }
        testFutexExpect(first.value(), -K_CONTINUE, "signal interrupted first waiter");
        testFutexExpect(woken, 1, "wake during signal exit");
        testFutexExpect(context.thread->futex(TEST_FUTEX_ADDRESS, wake, 1, 0, 0, eligibleMask, false),
            0, "handoff already woke the eligible waiter");
        testFutexExpect(context.thread->futex(TEST_FUTEX_ADDRESS, wake, 1, 0, 0, disjointMask, false),
            1, "handoff left the disjoint waiter queued");
        if (!eligible.finished() || !disjoint.finished()) {
            testFail("futex handoff waiters did not finish");
        }
    };
    checkHandoff(0xffffffff, 0x1, 0x2, 0x1);
    // The full wake mask also includes bits absent from the first waiter's mask.
    checkHandoff(0x1, 0x3, 0x4, 0x2);
}

void testInterruptedFutexWaitHandsOffWake() {
    TestContext& context = testContext();
    context.memory->writed(TEST_FUTEX_ADDRESS, TEST_FUTEX_VALUE);
    constexpr U32 futexSyscall = 240;
    for (bool terminate : {false, true}) {
        FutexTestWaiter first([](KThread* guest) {
            CPU* cpu = guest->cpu;
            cpu->eip.u32 = TEST_CODE_ADDRESS;
            EAX = futexSyscall;
            EBX = TEST_FUTEX_ADDRESS;
            ECX = TEST_FUTEX_WAIT | TEST_FUTEX_PRIVATE_FLAG;
            EDX = TEST_FUTEX_VALUE;
            ESI = EDI = EBP = 0;
            ksyscall(cpu, 2);
            return EAX;
        });
        FutexTestWaiter peer(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAIT | TEST_FUTEX_PRIVATE_FLAG, TEST_FUTEX_VALUE);
        if (context.failed) {
            return;
        }

        // Publish the interruption without notifying the condition separately.
        // The single wake below makes both events visible when the wait returns.
        {
            BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(first.thread->waitingCondSync);
            if (terminate) {
                first.thread->terminating = true;
            } else {
                first.thread->startSignal = true;
                first.thread->queuePendingSignal(K_SIGUSR1);
            }
        }
        auto wake = [&]() {
            return context.thread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAKE | TEST_FUTEX_PRIVATE_FLAG, 1, 0, 0, 0, false);
        };
        testFutexExpect(wake(), 1, "wake interrupted futex waiter");
        if (!first.finished()) {
            testFail("interrupted futex syscall did not return");
            return;
        }
        if (terminate) {
            testFutexExpect(first.value(), -K_EINTR, "terminating futex syscall");
        } else {
            testFutexExpect(first.value(), futexSyscall, "interrupted syscall number");
            testFutexExpect(first.thread->cpu->eip.u32, TEST_CODE_ADDRESS, "interrupted syscall EIP");
        }
        testFutexExpect(wake(), 0, "peer must not need another wake");
        if (!peer.finished() || peer.value() != 0) {
            testFail("peer did not complete the futex wait successfully");
        }
    }
}

void testFutexRequeueMovesWaiters() {
    TestContext& context = testContext();
    KThread* mainThread = context.thread;
    const U32 privateFlag = TEST_FUTEX_PRIVATE_FLAG;
    context.memory->writed(TEST_FUTEX_ADDRESS, TEST_FUTEX_VALUE);
    context.memory->writed(TEST_FUTEX_ADDRESS2, 0);
    {
        FutexTestWaiter first(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAIT | privateFlag, TEST_FUTEX_VALUE);
        FutexTestWaiter second(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAIT | privateFlag, TEST_FUTEX_VALUE);
        FutexTestWaiter third(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAIT | privateFlag, TEST_FUTEX_VALUE);
        KThread::setCurrentThread(mainThread);

        // Wake one, move the other two.
        testFutexExpect(mainThread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_CMP_REQUEUE | privateFlag, 1, TEST_FUTEX_MAX_COUNT, TEST_FUTEX_ADDRESS2, TEST_FUTEX_VALUE, false),
            3, "cmp-requeue of three waiters");
        if (!first.finished() || second.finished(0) || third.finished(0)) {
            testFail("cmp-requeue should wake only the first waiter");
        }
        testFutexExpect(mainThread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAKE | privateFlag, TEST_FUTEX_MAX_COUNT, 0, 0, 0, false),
            0, "wake on the old futex after requeue");
        testFutexExpect(mainThread->futex(TEST_FUTEX_ADDRESS2, TEST_FUTEX_WAKE | privateFlag, TEST_FUTEX_MAX_COUNT, 0, 0, 0, false),
            2, "wake on the new futex after requeue");
        if (!first.finished() || !second.finished() || !third.finished()) {
            testFail("requeued waiters did not return");
        } else {
            testFutexExpect(first.value(), 0, "first requeued waiter");
            testFutexExpect(second.value(), 0, "second requeued waiter");
            testFutexExpect(third.value(), 0, "third requeued waiter");
        }
    }
    KThread::setCurrentThread(mainThread);
}

void testFutexWakeOpWakesBothFutexes() {
    TestContext& context = testContext();
    KThread* mainThread = context.thread;
    const U32 privateFlag = TEST_FUTEX_PRIVATE_FLAG;
    context.memory->writed(TEST_FUTEX_ADDRESS, TEST_FUTEX_VALUE);
    context.memory->writed(TEST_FUTEX_ADDRESS2, 0);
    {
        FutexTestWaiter waiter1(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAIT | privateFlag, TEST_FUTEX_VALUE);
        FutexTestWaiter waiter2(TEST_FUTEX_ADDRESS2, TEST_FUTEX_WAIT | privateFlag, 0);
        KThread::setCurrentThread(mainThread);

        // An invalid comparison must leave both waiters for the next wake.
        testFutexExpect(mainThread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAKE_OP | privateFlag, 1, 1, TEST_FUTEX_ADDRESS2, testFutexWakeOp(0, 0, 6, 0), false),
            -K_ENOSYS, "invalid wake-op comparison with waiters");

        // *uaddr2 += 1, then wake uaddr2 too if its old value was 0.
        testFutexExpect(mainThread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAKE_OP | privateFlag, 1, 1, TEST_FUTEX_ADDRESS2, testFutexWakeOp(1, 1, 0, 0), false),
            2, "wake-op waking both futexes");
        if (context.memory->readd(TEST_FUTEX_ADDRESS2) != 1) {
            testFail("wake-op did not add to the second word");
        }
        if (!waiter1.finished() || !waiter2.finished()) {
            testFail("wake-op waiters did not return");
        }
    }
    KThread::setCurrentThread(mainThread);
}

void testFutexNonPositiveWakeCountsWakeOne() {
    TestContext& context = testContext();
    KThread* mainThread = context.thread;
    const U32 privateFlag = TEST_FUTEX_PRIVATE_FLAG;
    context.memory->writed(TEST_FUTEX_ADDRESS, TEST_FUTEX_VALUE);
    context.memory->writed(TEST_FUTEX_ADDRESS2, 0);
    {
        FutexTestWaiter first(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAIT | privateFlag, TEST_FUTEX_VALUE);
        FutexTestWaiter second(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAIT | privateFlag, TEST_FUTEX_VALUE);
        FutexTestWaiter third(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAIT | privateFlag, TEST_FUTEX_VALUE);
        FutexTestWaiter other(TEST_FUTEX_ADDRESS2, TEST_FUTEX_WAIT | privateFlag, 0);
        KThread::setCurrentThread(mainThread);

        // Linux treats the count as an int and wakes one waiter for 0 or -1.
        testFutexExpect(mainThread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAKE | privateFlag, 0, 0, 0, 0, false),
            1, "FUTEX_WAKE with a count of 0");
        testFutexExpect(mainThread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAKE | privateFlag, (U32)-1, 0, 0, 0, false),
            1, "FUTEX_WAKE with a count of -1");
        // Both FUTEX_WAKE_OP counts behave the same way: one waiter on each futex.
        testFutexExpect(mainThread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAKE_OP | privateFlag, (U32)-1, (U32)-1, TEST_FUTEX_ADDRESS2, testFutexWakeOp(1, 1, 0, 0), false),
            2, "FUTEX_WAKE_OP with counts of -1");
        if (!first.finished() || !second.finished() || !third.finished() || !other.finished()) {
            testFail("waiters woken with non-positive counts did not return");
        }
    }
    KThread::setCurrentThread(mainThread);
}

void testFutexMonotonicWaitsIgnoreWallTimeChanges() {
    TestContext& context = testContext();
    context.memory->writed(TEST_FUTEX_ADDRESS, TEST_FUTEX_VALUE);
    const U64 jumpedUs = KSystem::getSystemTimeAsMicroSeconds() + 3600ULL * 1000000;
    for (U32 op : {TEST_FUTEX_WAIT, TEST_FUTEX_WAIT_BITSET}) {
        U32 seconds = 60;
        if (op == TEST_FUTEX_WAIT_BITSET) {
            seconds += (U32)(KSystem::getMicroCounter() / 1000000);
        }
        testFutexWriteTimespec(TEST_FUTEX_TIMESPEC, seconds, 0);
        FutexTestWaiter waiter([=](KThread* thread) {
            // Advance wall time after the deadline is set but before the first timeout check.
            thread->testAfterFutexEnqueueHook = [=]() { Platform::testWallTimeUs = jumpedUs; };
            U32 result = thread->futex(TEST_FUTEX_ADDRESS, op | TEST_FUTEX_PRIVATE_FLAG,
                TEST_FUTEX_VALUE, TEST_FUTEX_TIMESPEC, 0, 0xffffffff, false);
            Platform::testWallTimeUs = 0;
            return result;
        });
        testFutexExpect(context.thread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAKE | TEST_FUTEX_PRIVATE_FLAG,
            1, 0, 0, 0, false), 1, "wake after wall clock change");
        if (!waiter.finished() || waiter.value() != 0) {
            testFail("futex command %u did not survive a wall clock change", op);
        }
    }
}

void testFutexMonotonicDeadlineWaits() {
    TestContext& context = testContext();
    KThread* thread = context.thread;
    context.memory->writed(TEST_FUTEX_ADDRESS, TEST_FUTEX_VALUE);
    U64 deadlineUs = KSystem::getMicroCounter() + 60000;
    testFutexWriteTimespec(TEST_FUTEX_TIMESPEC, (U32)(deadlineUs / 1000000), (U32)(deadlineUs % 1000000) * 1000);
    auto start = std::chrono::steady_clock::now();
    testFutexExpect(thread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAIT_BITSET | TEST_FUTEX_PRIVATE_FLAG, TEST_FUTEX_VALUE, TEST_FUTEX_TIMESPEC, 0, 0xffffffff, false),
        -K_ETIMEDOUT, "CLOCK_MONOTONIC deadline 60ms ahead");
    auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
    if (elapsedMs < 50 || elapsedMs > 2000) {
        testFail("CLOCK_MONOTONIC deadline 60ms ahead waited %d ms", (int)elapsedMs);
    }
}
#endif

static void checkLongFutexTimeout(U32 op, bool time64, U64 durationMs) {
    constexpr U64 monotonicStartMs = 123000;
    constexpr U64 realtimeStartMs = 2147483643000ULL; // Five seconds before the signed time32 limit is exceeded.
    const bool realtime = (op & TEST_FUTEX_CLOCK_REALTIME) != 0;
    const U64 startMs = realtime ? realtimeStartMs : monotonicStartMs;
    const U64 requestedMs = op == TEST_FUTEX_WAIT ? durationMs : startMs + durationMs;
    std::atomic<U64> elapsedMs{0};
    auto clock = [&](bool wallTime) {
        return ((wallTime ? realtimeStartMs : monotonicStartMs) + elapsedMs.load()) * 1000;
    };
#ifdef BOXEDWINE_MULTI_THREADED
    TestContext& context = testContext();
#else
    ScopedTestProcess context;
    context.memory->mmap(context.thread, TEST_HEAP_ADDRESS, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE, K_MAP_FIXED | K_MAP_PRIVATE, -1, 0);
#endif
    context.memory->writed(TEST_FUTEX_ADDRESS, TEST_FUTEX_VALUE);
    U32 nanos = (U32)(requestedMs % 1000) * 1000000;
    if (time64) {
        context.memory->writeq(TEST_FUTEX_TIMESPEC, requestedMs / 1000);
        context.memory->writeq(TEST_FUTEX_TIMESPEC + 8, nanos);
    } else {
        context.memory->writed(TEST_FUTEX_TIMESPEC, (U32)(requestedMs / 1000));
        context.memory->writed(TEST_FUTEX_TIMESPEC + 4, nanos);
    }
    auto wait = [&](KThread* thread) {
        thread->testFutexClock = clock;
        return thread->futex(TEST_FUTEX_ADDRESS, op | TEST_FUTEX_PRIVATE_FLAG, TEST_FUTEX_VALUE,
            TEST_FUTEX_TIMESPEC, 0, 0xffffffff, time64);
    };

#ifdef BOXEDWINE_MULTI_THREADED
    FutexTestWaiter waiter(wait);
    BOXEDWINE_CONDITION cond;
    {
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(waiter.thread->waitingCondSync);
        cond = waiter.thread->waitingCond;
    }
    if (!cond) {
        testFail("long futex wait returned before its deadline");
        return;
    }
    // Notify the host condition without issuing FUTEX_WAKE. The waiter must
    // check its original deadline again and leave the queue with ETIMEDOUT.
    {
        BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(cond);
        elapsedMs = durationMs;
        BOXEDWINE_CONDITION_SIGNAL(cond);
    }
    if (!waiter.finished()) {
        testFail("long futex wait did not expire (op %u, time64 %d)", op, time64);
        return;
    }
    testFutexExpect(waiter.value(), -K_ETIMEDOUT, "long futex wait result");
#else
    KThread* thread = context.thread;
    testFutexExpect(wait(thread), -K_WAIT, "initial long futex wait");
    // Resume before expiration, then exactly at the original deadline. A
    // subsequent change to the guest timespec must not restart the timeout.
    context.memory->memset(TEST_FUTEX_TIMESPEC, 0, 16);
    for (U64 elapsed : {durationMs - 1, durationMs}) {
        if (!thread->waitingCond || !thread->condTimer.active) {
            testFail("long futex wait has no timer (op %u, time64 %d)", op, time64);
            return;
        }
        elapsedMs = elapsed;
        thread->waitingCond->signalAll();
        testFutexExpect(wait(thread), elapsed == durationMs ? -K_ETIMEDOUT : -K_WAIT, "long futex deadline");
    }
#endif
    testFutexExpect(context.thread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAKE | TEST_FUTEX_PRIVATE_FLAG,
        1, 0, 0, 0, false), 0, "expired futex waiter left the queue");
}

void testFutexRealtimeDeadlineFollowsClockChanges() {
    for (bool time64 : {false, true}) {
        ScopedTestProcess fixture;
        fixture.memory->mmap(fixture.thread, TEST_HEAP_ADDRESS, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE,
            K_MAP_FIXED | K_MAP_PRIVATE, -1, 0);
        fixture.memory->writed(TEST_FUTEX_ADDRESS, TEST_FUTEX_VALUE);
        // Both timespec layouts represent an absolute deadline at 150 seconds.
        fixture.memory->writeq(TEST_FUTEX_TIMESPEC, 150);
        fixture.memory->writeq(TEST_FUTEX_TIMESPEC + 8, 0);
        std::atomic<U32> wallSeconds{120};
        std::atomic<bool> sawRollback{false};
        auto wait = [&](KThread* thread) {
            thread->testFutexClock = [&](bool realtime) -> U64 {
                const U32 now = realtime ? wallSeconds.load() : 0;
                if (now == 60) {
                    sawRollback = true;
                }
                return (U64)now * 1000000;
            };
            return thread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAIT_BITSET | TEST_FUTEX_CLOCK_REALTIME |
                TEST_FUTEX_PRIVATE_FLAG, TEST_FUTEX_VALUE, TEST_FUTEX_TIMESPEC, 0, 0xffffffff, time64);
        };

#ifdef BOXEDWINE_MULTI_THREADED
        FutexTestWaiter waiter(wait);
        // Change only the clock. No host notification should be needed to
        // detect a jump, and a recheck before the deadline must keep waiting.
        wallSeconds = 60;
        if (!waitForFutexWorker(sawRollback, 1000) || waiter.done) {
            testFail("realtime futex did not recheck and keep waiting after clock rollback");
        }
        wallSeconds = 210;
        if (!waiter.finished(1000)) {
            testFail("realtime futex stayed blocked after a forward clock jump");
        } else {
            testFutexExpect(waiter.value(), -K_ETIMEDOUT, "realtime futex after clock jump");
        }
#else
        KThread* thread = fixture.thread;
        for (U32 seconds : {60u, 210u}) {
            testFutexExpect(wait(thread), -K_WAIT, "realtime futex before deadline");
            if (!thread->condTimer.active || !thread->waitingCond ||
                    thread->condTimer.remainingMs(KSystem::getMilliesSinceStart()) > 100) {
                testFail("realtime futex did not schedule a prompt clock recheck");
                return;
            }
            wallSeconds = seconds;
            thread->condTimer.run();
        }
        testFutexExpect(wait(thread), -K_ETIMEDOUT, "realtime futex after clock jump");
#endif
        testFutexExpect(fixture.thread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAKE | TEST_FUTEX_PRIVATE_FLAG,
            1, 0, 0, 0, false), 0, "wake after realtime clock jump");
    }
}

void testFutexLongTimeouts() {
    constexpr U64 dayMs = 86400000;
    for (bool time64 : {false, true}) {
        checkLongFutexTimeout(TEST_FUTEX_WAIT, time64, 0x7fffffff);
        checkLongFutexTimeout(TEST_FUTEX_WAIT, time64, 25 * dayMs);
        checkLongFutexTimeout(TEST_FUTEX_WAIT_BITSET, time64, 60 * dayMs);
    }
    checkLongFutexTimeout(TEST_FUTEX_WAIT_BITSET | TEST_FUTEX_CLOCK_REALTIME, true, 5000);
}

static void prepareFutexSignalTest(ScopedTestProcess& fixture, bool timed = false, bool time64 = false) {
    KThread* thread = fixture.thread;
    KMemory* memory = fixture.memory;
    CPU* cpu = thread->cpu;
    memory->mmap(thread, TEST_STACK_ADDRESS - K_PAGE_SIZE, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE, K_MAP_FIXED | K_MAP_PRIVATE, -1, 0);
    memory->mmap(thread, TEST_HEAP_ADDRESS, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE, K_MAP_FIXED | K_MAP_PRIVATE, -1, 0);
    memory->mmap(thread, TEST_CODE_ADDRESS, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE | K_PROT_EXEC, K_MAP_FIXED | K_MAP_PRIVATE, -1, 0);
    memory->writew(TEST_CODE_ADDRESS, 0x80cd); // int 0x80
    memory->writeb(TEST_CODE_ADDRESS + 2, 0xc3);
    memory->writeb(TEST_CODE_ADDRESS + 0x100, 0xc3);
    cpu->reg[4].u32 = TEST_STACK_ADDRESS;
    cpu->eip.u32 = TEST_CODE_ADDRESS;
    EAX = time64 ? 422 : 240; // futex_time64 or futex
    EBX = TEST_FUTEX_ADDRESS;
    ECX = TEST_FUTEX_WAIT | TEST_FUTEX_PRIVATE_FLAG;
    EDX = TEST_FUTEX_VALUE;
    ESI = timed ? TEST_FUTEX_TIMESPEC : 0;
    EDI = EBP = 0;
    for (U32 signal : {K_SIGUSR1, K_SIGUSR2}) {
        fixture.process->sigActions[signal].handlerAndSigAction = TEST_CODE_ADDRESS + 0x100;
        fixture.process->sigActions[signal].flags = K_SA_RESTART | K_SA_SIGINFO;
    }
    memory->writed(TEST_FUTEX_ADDRESS, TEST_FUTEX_VALUE);
    memory->writed(TEST_FUTEX_ADDRESS2, 0);
    memory->writeq(TEST_FUTEX_TIMESPEC, timed ? 60 : 0);
    memory->writeq(TEST_FUTEX_TIMESPEC + 8, 0);
}

static void returnFromFutexHandler(CPU* cpu) {
    testFutexExpect(cpu->pop32(), SIG_RETURN_ADDRESS, "signal return address");
    onExitSignal(cpu, nullptr);
    cpu->nextOp = nullptr;
}

#ifdef BOXEDWINE_MULTI_THREADED
static bool signalBlockedFutex(KThread* thread, U32 signal) {
    std::atomic<bool> done(false);
    bool blocked = false;
    std::thread sender([&]() {
        blocked = waitForFutexBlock(thread, done);
        if (!done.load()) {
            thread->signal(signal, false);
        }
    });
    ksyscall(thread->cpu, 2);
    done = true;
    sender.join();
    if (!blocked) {
        testFail("futex syscall did not block before the signal");
        return false;
    }
    thread->runSignals();
    return true;
}
#endif

static void checkFutexSignalRestart(bool time64) {
    for (bool timed : {false, true}) {
        for (bool restart : {false, true}) {
            ScopedTestProcess fixture;
            prepareFutexSignalTest(fixture, timed, time64);
            KThread* thread = fixture.thread;
            CPU* cpu = thread->cpu;
            KMemory* memory = fixture.memory;
            fixture.process->sigActions[K_SIGUSR1].flags = K_SA_SIGINFO | (restart ? K_SA_RESTART : 0);
            S32 syscallNumber = EAX;
#ifdef BOXEDWINE_MULTI_THREADED
            if (!signalBlockedFutex(thread, K_SIGUSR1)) {
                return;
            }
#else
            ksyscall(cpu, 2);
            thread->runSignal(K_SIGUSR1, 0, 0);
#endif
            if (thread->inSignal != 1) {
                testFail("futex syscall did not enter the signal handler");
                return;
            }
            testFutexExpect(thread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAKE | TEST_FUTEX_PRIVATE_FLAG,
                1, 0, 0, 0, false), 0, "interrupted futex left the queue");
            bool retry = restart && !timed;
            testFutexExpect(memory->readd(EDX + 0x40), retry ? syscallNumber : -K_EINTR, "saved futex result");
            testFutexExpect(memory->readd(EDX + 0x4c), TEST_CODE_ADDRESS + (retry ? 0 : 2), "saved futex EIP");
            memory->writed(TEST_FUTEX_ADDRESS, TEST_FUTEX_VALUE + 1);
            returnFromFutexHandler(cpu);
            if (retry) {
                ksyscall(cpu, 2);
            }
            testFutexExpect(EAX, retry ? -K_EAGAIN : -K_EINTR, "futex return after handler");
            testFutexExpect(cpu->eip.u32, TEST_CODE_ADDRESS + 2, "completed futex EIP");
            if (thread->interrupted) {
                testFail("futex interruption leaked into a later syscall");
            }
        }
    }
}

void testFutexSignalRestart() {
    checkFutexSignalRestart(false);
    checkFutexSignalRestart(true);
}

#ifdef BOXEDWINE_MULTI_THREADED
void testFutexSynchronousSigquitDuringRegistration() {
    ScopedTestProcess fixture;
    prepareFutexSignalTest(fixture, true);
    KThread* thread = fixture.thread;
    CPU* cpu = thread->cpu;
    auto& action = fixture.process->sigActions[K_SIGQUIT];
    action.handlerAndSigAction = TEST_CODE_ADDRESS + 0x100;
    action.flags = K_SA_SIGINFO;
    fixture.memory->writed(TEST_FUTEX_TIMESPEC, 3);

    // Queue SIGQUIT before the target publishes its wait condition. The
    // sender blocks in tgkill until the handler returns or its timeout fires.
    std::unique_ptr<FutexTestWaiter> sender;
    thread->testAfterFutexEnqueueHook = [&]() {
        sender = std::make_unique<FutexTestWaiter>([&](KThread*) {
            return KSystem::tgkill(fixture.process->id, thread->id, K_SIGQUIT);
        });
    };
    ksyscall(cpu, 2);
    thread->testAfterFutexEnqueueHook = nullptr;
    if (!sender || thread->inSignal != 1 || EAX != K_SIGQUIT) {
        testFail("futex registration did not dispatch SIGQUIT");
        return;
    }

    // A sender holding sigWaitCond until timeout cannot still be waiting
    // when the target enters the handler.
    bool waiting;
    {
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(sender->thread->waitingCondSync);
        waiting = sender->thread->waitingCond == thread->waitingForSignalToEndCond;
    }
    returnFromFutexHandler(cpu);
    if (!waiting) {
        testFail("synchronous SIGQUIT sender stopped waiting before handler entry");
    }
    if (!sender->finished(500) || sender->value() != 0) {
        testFail("signal return did not release the synchronous SIGQUIT sender");
    }
    testFutexExpect(EAX, -K_EINTR, "timed futex interrupted by synchronous SIGQUIT");
}

void testFutexTerminationDuringRegistration() {
    for (bool afterEnqueue : {true, false}) {
        ScopedTestProcess fixture;
        prepareFutexSignalTest(fixture);
        KThread* thread = fixture.thread;
        CPU* cpu = thread->cpu;
        std::unique_ptr<FutexTestWaiter> peer;
        auto wake = [&]() {
            return thread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAKE | TEST_FUTEX_PRIVATE_FLAG,
                1, 0, 0, 0, false);
        };
        auto& hook = afterEnqueue ? thread->testAfterFutexEnqueueHook : thread->testBeforeFutexWaitRegistrationHook;
        hook = [&]() {
            // Both waiters are queued, but the first has not published its
            // host wait condition yet. The wake selects it before it can exit.
            peer = std::make_unique<FutexTestWaiter>(TEST_FUTEX_ADDRESS,
                TEST_FUTEX_WAIT | TEST_FUTEX_PRIVATE_FLAG, TEST_FUTEX_VALUE);
            fixture.process->requestThreadTermination(thread->id);
            testFutexExpect(wake(), 1, "wake selected the terminating waiter");
        };
        ksyscall(cpu, 2);
        hook = nullptr;
        if (!peer || !thread->terminating) {
            testFail("missed futex termination during registration");
            return;
        }
        testFutexExpect(EAX, -K_EINTR, "terminating waiter must not consume a wake");
        testFutexExpect(wake(), 0, "surviving waiter must not need another wake");
        if (!peer->finished() || peer->value() != 0) {
            testFail("surviving futex waiter did not complete successfully");
        }
    }
}

void testFutexTerminationAtTimeout() {
    TestContext& parent = testContext();
    parent.memory->writed(TEST_FUTEX_ADDRESS, TEST_FUTEX_VALUE);
    testFutexWriteTimespec(TEST_FUTEX_TIMESPEC, 1, 0);
    for (U32 flags : {0u, TEST_FUTEX_PRIVATE_FLAG}) {
        for (bool terminateOnExit : {false, true}) {
            KProcessPtr child = KProcess::create();
            child->memory = KMemory::create(child.get());
            child->memory->clone(parent.memory, true); // CLONE_VM
            KThread* thread = child->createThread();
            std::unique_ptr<FutexTestWaiter> peer;
            auto wake = [&]() {
                return parent.thread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAKE | flags, 1, 0, 0, 0, false);
            };

            U64 nowUs = 0;
            thread->testFutexClock = [&](bool) { return nowUs; };
            thread->testBeforeFutexWaitRegistrationHook = [&]() {
                // Queue the parent behind the child, then expire the child's deadline.
                ChangeThread current(parent.thread);
                peer = std::make_unique<FutexTestWaiter>(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAIT | flags, TEST_FUTEX_VALUE);
                if (!terminateOnExit) {
                    child->requestThreadTermination(thread->id);
                }
                nowUs = 1000000;
            };
            thread->testBeforeFutexWaitExitHook = [&]() {
                // The timeout was observed, but the child is still first in the queue.
                ChangeThread current(parent.thread);
                if (terminateOnExit) {
                    child->requestThreadTermination(thread->id);
                }
                testFutexExpect(wake(), 1, "wake selected the exiting child");
            };

            U32 result;
            {
                ChangeThread current(thread);
                result = thread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAIT | flags, TEST_FUTEX_VALUE,
                    TEST_FUTEX_TIMESPEC, 0, 0, false);
                child->memory->execvReset(true); // Detach before destroying the child's memory.
            }
            child->deleteThread(thread);
            KSystem::eraseProcess(child->id);

            testFutexExpect(result, -K_EINTR, "terminating child at futex timeout");
            testFutexExpect(wake(), 0, "parent must not need a second wake after child timeout");
            if (!peer || !peer->finished() || peer->value() != 0) {
                testFail("parent did not receive the terminating child's wake");
            }
        }
    }
}

void testFutexProcessSignalRegistration() {
    enum class Delivery { Pending, Registering, Woken, Masked, Ignored };
    constexpr U64 childBit = 1ULL << (K_SIGCHLD - 1);
    for (bool time64 : {false, true}) {
        for (Delivery delivery : {Delivery::Pending, Delivery::Registering, Delivery::Woken, Delivery::Masked, Delivery::Ignored}) {
            ScopedTestProcess fixture;
            prepareFutexSignalTest(fixture, false, time64);
            KThread* thread = fixture.thread;
            CPU* cpu = thread->cpu;
            auto& action = fixture.process->sigActions[K_SIGCHLD];
            action.handlerAndSigAction = delivery == Delivery::Ignored ? K_SIG_IGN : TEST_CODE_ADDRESS + 0x100;
            action.flags = K_SA_SIGINFO;
            if (delivery == Delivery::Masked) {
                thread->sigMask |= childBit;
            }

            // Queue SIGCHLD once, either before the syscall or between the
            // pending check and publication of the wait condition.
            bool sent = false;
            auto send = [&]() {
                if (!sent) {
                    sent = true;
                    fixture.process->signalCHLD(K_CLD_EXITED, 123, 1000, 0);
                    if (delivery == Delivery::Woken) {
                        // The wake wins before the waiter can process SIGCHLD.
                        testFutexExpect(thread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAKE | TEST_FUTEX_PRIVATE_FLAG,
                            1, 0, 0, 0, false), 1, "wake before SIGCHLD dispatch");
                    }
                }
            };
            if (delivery == Delivery::Pending) {
                send();
            } else {
                thread->testBeforeFutexWaitRegistrationHook = send;
            }

            // Release a real sleeper, including a waiter that missed the signal.
            // A caught signal must not need another wake.
            std::atomic<bool> done(false);
            bool blocked = false;
            U32 woken = 0;
            std::thread waker([&]() {
                blocked = waitForFutexBlock(thread, done);
                if (!done.load()) {
                    woken = thread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAKE | TEST_FUTEX_PRIVATE_FLAG,
                        1, 0, 0, 0, false);
                }
            });
            ksyscall(cpu, 2);
            done = true;
            waker.join();
            thread->testBeforeFutexWaitRegistrationHook = nullptr;

            const bool caught = delivery != Delivery::Masked && delivery != Delivery::Ignored;
            testFutexExpect(sent, true, "SIGCHLD sent to process");
            testFutexExpect(blocked, !caught, "only masked or ignored SIGCHLD permits a futex sleep");
            testFutexExpect(woken, caught ? 0 : 1, "futex wake count after SIGCHLD");
            if (thread->inSignal != (caught ? 1u : 0u)) {
                testFail("unexpected SIGCHLD handler depth %u (case %d, time64 %d)", thread->inSignal, (int)delivery, time64);
                continue;
            }
            if (caught) {
                testFutexExpect(EAX, K_SIGCHLD, "process signal handler");
                returnFromFutexHandler(cpu);
            }
            testFutexExpect(EAX, caught && delivery != Delivery::Woken ? -K_EINTR : 0, "futex result after process signal");
            testFutexExpect(cpu->eip.u32, TEST_CODE_ADDRESS + 2, "futex EIP after process signal");
            testFutexExpect((fixture.process->pendingSignals & childBit) != 0, delivery == Delivery::Masked,
                "only a masked SIGCHLD stays pending");
        }
    }
}

enum class FatalSignalRace { Single, Tgkill, Repeated };

static void checkFutexFatalProcessSignal(FatalSignalRace race) {
    ScopedTestProcess fixture;
    prepareFutexSignalTest(fixture);
    constexpr U32 wait = TEST_FUTEX_WAIT | TEST_FUTEX_PRIVATE_FLAG;
    std::atomic<bool> observed(false);
    std::atomic<bool> dispatching(false);
    bool bothObserved = false;
    bool peerExited = false;
    U32 sent = -K_ESRCH;
    U32 terminationRequests = 0;

    // Hold the peer between reading the pending bit and trying to claim it.
    // The other waiter will claim SIGIO and wait for this peer to exit.
    FutexTestWaiter peer([&](KThread* thread) {
        thread->testBeforeProcessSignalClaimHook = [&]() {
            observed = true;
            if (waitForFutexWorker(dispatching, 5000) && race == FatalSignalRace::Tgkill) {
                sent = KSystem::tgkill(fixture.process->id, fixture.thread->id, K_SIGUSR1);
            }
        };
        return thread->futex(TEST_FUTEX_ADDRESS, wait, TEST_FUTEX_VALUE, 0, 0, 0, false);
    });
    fixture.thread->testAfterFutexEnqueueHook = [&]() {
        fixture.process->signalIO(K_POLL_IN, 0, 7);
        bothObserved = waitForFutexWorker(observed, 2000);
    };
    KProcess::setTestBeforeThreadTerminationHook([&]() {
        // Queue a fresh SIGIO after the first claim so the peer can claim it
        // while the original dispatcher is still waiting for that peer.
        if (++terminationRequests == 1 && race == FatalSignalRace::Repeated) {
            fixture.process->signalIO(K_POLL_IN, 0, 8);
        }
        dispatching = true;
    });

    // Model the peer's removal on exit. On a lock cycle, remove it after
    // the timeout to let the dispatcher unwind before reporting the failure.
    std::thread reaper([&]() {
        waitForFutexWorker(dispatching, 5000);
        peerExited = peer.finished();
        fixture.process->removeThread(peer.thread);
    });
    U32 result = fixture.thread->futex(TEST_FUTEX_ADDRESS, wait, TEST_FUTEX_VALUE, 0, 0, 0, false);
    reaper.join();
    if (!peerExited && race == FatalSignalRace::Repeated) {
        // Break a mutual wait for removal so a regression fails without hanging.
        fixture.process->removeThread(fixture.thread);
        peer.finished();
    }
    KProcess::setTestBeforeThreadTerminationHook({});

    if (!bothObserved || !dispatching || !peerExited) {
        testFail("fatal SIGIO did not let the competing futex waiter exit");
        return;
    }
    testFutexExpect(terminationRequests, 1, "requests to terminate the other waiter");
    testFutexExpect(result, -K_CONTINUE, "fatal signal dispatch");
    if (race != FatalSignalRace::Repeated) {
        testFutexExpect(peer.value(), -K_EINTR, "terminated competing futex waiter");
    }
    if (race == FatalSignalRace::Tgkill) {
        testFutexExpect(sent, 0, "tgkill during fatal signal dispatch");
        if (!(fixture.thread->pendingSignals & (1ULL << (K_SIGUSR1 - 1)))) {
            testFail("tgkill did not queue SIGUSR1 on the fatal signal dispatcher");
        }
    }
    if (!fixture.thread->terminating || !peer.thread->terminating || fixture.process->pendingSignals) {
        testFail("fatal SIGIO did not terminate both waiters and clear the pending signal");
    }
}

void testFutexFatalProcessSignal() {
    checkFutexFatalProcessSignal(FatalSignalRace::Single);
}

void testFutexFatalProcessSignalTgkill() {
    checkFutexFatalProcessSignal(FatalSignalRace::Tgkill);
}

void testFutexRepeatedFatalProcessSignals() {
    checkFutexFatalProcessSignal(FatalSignalRace::Repeated);
}

void testFutexConsecutiveProcessSignals() {
    enum class Delivery { Interrupted, Woken, Masked, Nested, IgnoredBetween };
    constexpr U64 ioBit = 1ULL << (K_SIGIO - 1);
    for (bool time64 : {false, true}) {
        for (Delivery delivery : {Delivery::Interrupted, Delivery::Woken, Delivery::Masked, Delivery::Nested, Delivery::IgnoredBetween}) {
            ScopedTestProcess fixture;
            prepareFutexSignalTest(fixture, true, time64);
            KThread* thread = fixture.thread;
            CPU* cpu = thread->cpu;
            auto& child = fixture.process->sigActions[K_SIGCHLD];
            child.handlerAndSigAction = TEST_CODE_ADDRESS + 0x100;
            child.flags = K_SA_SIGINFO;
            child.mask = delivery == Delivery::Nested ? ioBit : 0;
            auto& io = fixture.process->sigActions[K_SIGIO];
            io.handlerAndSigAction = TEST_CODE_ADDRESS + 0x200;
            io.flags = K_SA_SIGINFO;
            fixture.memory->writeb(io.handlerAndSigAction, 0xc3);
            if (delivery == Delivery::Masked) {
                thread->sigMask |= ioBit;
            }

            // Queue both signals before the futex loop can dispatch either.
            thread->testBeforeFutexWaitRegistrationHook = [&]() {
                fixture.process->signalCHLD(K_CLD_EXITED, 123, 1000, 0);
                if (delivery == Delivery::IgnoredBetween) {
                    fixture.process->signalProcess(K_SIGURG); // ignored by default
                }
                fixture.process->signalIO(K_POLL_IN, 0, 7);
                if (delivery == Delivery::Woken) {
                    testFutexExpect(thread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAKE | TEST_FUTEX_PRIVATE_FLAG,
                        1, 0, 0, 0, false), 1, "wake with two process signals pending");
                }
            };
            ksyscall(cpu, 2);
            thread->testBeforeFutexWaitRegistrationHook = nullptr;

            if (thread->inSignal != 1 || EAX != K_SIGCHLD || !(fixture.process->pendingSignals & ioBit)) {
                testFail("expected SIGCHLD with SIGIO pending after futex wait");
                return;
            }
            if (delivery == Delivery::Nested) {
                // Returning to SIGCHLD must restore its mask before checking SIGIO.
                thread->runSignal(K_SIGUSR1, 0, 0);
                returnFromFutexHandler(cpu);
                if (thread->inSignal != 1 || EAX != K_SIGCHLD || !(fixture.process->pendingSignals & ioBit)) {
                    testFail("nested signal return bypassed the SIGCHLD handler mask");
                    return;
                }
            }
            returnFromFutexHandler(cpu);
            const S32 expected = delivery == Delivery::Woken ? 0 : -K_EINTR;
            if (delivery == Delivery::Masked) {
                testFutexExpect(thread->inSignal, 0, "masked SIGIO did not enter a handler");
                testFutexExpect((fixture.process->pendingSignals & ioBit) != 0, true, "masked SIGIO stays pending");
            } else {
                if (thread->inSignal != 1 || EAX != K_SIGIO) {
                    testFail("SIGIO not delivered on SIGCHLD return (case %d, time64 %d)", (int)delivery, time64);
                    continue;
                }
                testFutexExpect(cpu->eip.u32, io.handlerAndSigAction, "SIGIO handler entry");
                testFutexExpect(fixture.memory->readd(ECX + 16), 7, "SIGIO file descriptor");
                testFutexExpect(fixture.memory->readd(EDX + 0x40), expected, "futex result saved for SIGIO");
                returnFromFutexHandler(cpu);
                testFutexExpect(thread->inSignal, 0, "both process handlers returned");
                testFutexExpect(fixture.process->pendingSignals != 0, false, "both process signals consumed");
            }
            testFutexExpect(EAX, expected, "futex result after consecutive process signals");
            testFutexExpect(cpu->eip.u32, TEST_CODE_ADDRESS + 2, "completed futex EIP after consecutive signals");
        }
    }
}

void testFutexProcessSignalTimeout() {
    enum class Delivery { BeforeTimeout, OnExit, Woken, Masked, Ignored, IgnoredFirst };
    constexpr U64 childBit = 1ULL << (K_SIGCHLD - 1);
    for (bool time64 : {false, true}) {
        for (Delivery delivery : {Delivery::BeforeTimeout, Delivery::OnExit, Delivery::Woken,
                Delivery::Masked, Delivery::Ignored, Delivery::IgnoredFirst}) {
            ScopedTestProcess fixture;
            prepareFutexSignalTest(fixture, true, time64);
            KThread* thread = fixture.thread;
            CPU* cpu = thread->cpu;
            fixture.memory->writeq(TEST_FUTEX_TIMESPEC, 0);
            auto& action = fixture.process->sigActions[K_SIGCHLD];
            action.handlerAndSigAction = delivery == Delivery::Ignored ? K_SIG_IGN : TEST_CODE_ADDRESS + 0x100;
            action.flags = K_SA_SIGINFO | K_SA_RESTART;
            if (delivery == Delivery::Masked) {
                thread->sigMask |= childBit;
            }

            // Queue SIGCHLD after the pending check, just before or just after
            // the wait loop observes the zero timeout.
            auto& hook = delivery == Delivery::BeforeTimeout ?
                thread->testBeforeFutexWaitRegistrationHook : thread->testBeforeFutexWaitExitHook;
            hook = [&]() {
                if (delivery == Delivery::IgnoredFirst) {
                    // runSignals checks SIGUSR1 before SIGCHLD.
                    fixture.process->sigActions[K_SIGUSR1].handlerAndSigAction = K_SIG_IGN;
                    fixture.process->signalProcess(K_SIGUSR1);
                }
                fixture.process->signalCHLD(K_CLD_EXITED, 123, 1000, 0);
                if (delivery == Delivery::Woken) {
                    testFutexExpect(thread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAKE | TEST_FUTEX_PRIVATE_FLAG,
                        1, 0, 0, 0, false), 1, "wake before timed-out waiter leaves the queue");
                }
            };
            ksyscall(cpu, 2);
            hook = nullptr;

            const bool caught = delivery != Delivery::Masked && delivery != Delivery::Ignored;
            const S32 expected = delivery == Delivery::Woken ? 0 : -K_ETIMEDOUT;
            if (thread->inSignal != (caught ? 1u : 0u)) {
                testFail("unexpected SIGCHLD handler depth %u at futex timeout (case %d, time64 %d)", thread->inSignal, (int)delivery, time64);
                continue;
            }
            if (caught) {
                testFutexExpect(EAX, K_SIGCHLD, "SIGCHLD handler signal number at timeout");
                testFutexExpect(cpu->eip.u32, TEST_CODE_ADDRESS + 0x100, "SIGCHLD handler entry at timeout");
                testFutexExpect(fixture.memory->readd(EDX + 0x40), expected, "saved futex result at timeout");
                testFutexExpect(fixture.memory->readd(EDX + 0x4c), TEST_CODE_ADDRESS + 2, "saved futex EIP at timeout");
                returnFromFutexHandler(cpu);
            }
            testFutexExpect(EAX, expected, "futex result after SIGCHLD at timeout");
            testFutexExpect(cpu->eip.u32, TEST_CODE_ADDRESS + 2, "completed futex EIP at timeout");
            testFutexExpect((fixture.process->pendingSignals & childBit) != 0, delivery == Delivery::Masked,
                "only a masked SIGCHLD stays pending at timeout");
        }
    }
}

void testFutexProcessSignalWake() {
    for (bool time64 : {false, true}) {
        for (bool timed : {false, true}) {
            ScopedTestProcess fixture;
            prepareFutexSignalTest(fixture, timed, time64);
            KThread* thread = fixture.thread;
            CPU* cpu = thread->cpu;
            auto& action = fixture.process->sigActions[K_SIGCHLD];
            action.handlerAndSigAction = TEST_CODE_ADDRESS + 0x100;
            action.flags = K_SA_SIGINFO | K_SA_RESTART;

            std::atomic<bool> done(false);
            bool blocked = false;
            U32 woken = 0;
            const auto waiter = std::this_thread::get_id();
            thread->testBeforeFutexSignalSaveHook = [&]() {
                // Select the waiter after deciding between EINTR and restart,
                // but before saving that decision in the signal frame.
                std::thread waker([&]() {
                    woken = thread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAKE | TEST_FUTEX_PRIVATE_FLAG,
                        1, 0, 0, 0, false);
                });
                waker.join();
                if (std::this_thread::get_id() != waiter) {
                    // If the sender is building the frame, let the waiter finish first.
                    waitForFutexWorker(done, 2000);
                }
            };
            std::thread sender([&]() {
                blocked = waitForFutexBlock(thread, done);
                fixture.process->signalCHLD(K_CLD_EXITED, 123, 1000, 0);
                if (!waitForFutexWorker(done, 2000)) {
                    // A missed notification must fail the test without hanging an untimed wait.
                    thread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAKE | TEST_FUTEX_PRIVATE_FLAG,
                        1, 0, 0, 0, false);
                }
            });
            ksyscall(cpu, 2);
            done = true;
            sender.join();
            thread->testBeforeFutexSignalSaveHook = nullptr;

            testFutexExpect(blocked, true, "futex blocked before SIGCHLD");
            testFutexExpect(woken, 1, "wake during SIGCHLD frame construction");
            if (thread->inSignal != 1) {
                testFail("missing SIGCHLD handler for futex wait");
                return;
            }
            testFutexExpect(EAX, K_SIGCHLD, "SIGCHLD handler signal number");
            testFutexExpect(cpu->eip.u32, TEST_CODE_ADDRESS + 0x100, "SIGCHLD handler entry");
            returnFromFutexHandler(cpu);
            testFutexExpect(EAX, 0, "successful wake survived SIGCHLD");
            testFutexExpect(cpu->eip.u32, TEST_CODE_ADDRESS + 2, "SIGCHLD must not restart a woken wait");
        }
    }
}

void testFutexWakeHandoffExcludesLateWaiters() {
    constexpr U32 wait = TEST_FUTEX_WAIT | TEST_FUTEX_PRIVATE_FLAG;
    for (U32 signal : {K_SIGUSR1, K_SIGQUIT}) {
        for (bool requeue : {false, true}) {
            ScopedTestProcess fixture;
            prepareFutexSignalTest(fixture);
            KThread* thread = fixture.thread;
            CPU* cpu = thread->cpu;
            auto& action = fixture.process->sigActions[signal];
            action.handlerAndSigAction = TEST_CODE_ADDRESS + 0x100;
            action.flags = K_SA_SIGINFO | K_SA_RESTART;

            auto wake = [&]() {
                return thread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAKE | TEST_FUTEX_PRIVATE_FLAG,
                    1, 0, 0, 0, false);
            };
            std::unique_ptr<FutexTestWaiter> late;
            if (requeue) {
                late = std::make_unique<FutexTestWaiter>(TEST_FUTEX_ADDRESS2, wait, 0);
            }
            thread->testBeforeFutexWaitExitHook = [&]() {
                // FUTEX_WAKE has returned before the new waiter joins this key.
                testFutexExpect(wake(), 1, "wake selected the interrupted waiter");
                if (requeue) {
                    testFutexExpect(thread->futex(TEST_FUTEX_ADDRESS2, TEST_FUTEX_REQUEUE | TEST_FUTEX_PRIVATE_FLAG,
                        0, 1, TEST_FUTEX_ADDRESS, 0, false), 1, "move waiter onto the key after wake");
                } else {
                    late = std::make_unique<FutexTestWaiter>(TEST_FUTEX_ADDRESS, wait, TEST_FUTEX_VALUE);
                }
            };
            if (!signalBlockedFutex(thread, signal)) {
                return;
            }
            thread->testBeforeFutexWaitExitHook = nullptr;
            if (thread->inSignal != 1 || !late) {
                testFail("missing handler or late futex waiter");
                return;
            }
            returnFromFutexHandler(cpu);
            testFutexExpect(EAX, 0, "original waiter kept its wake");
            testFutexExpect(cpu->eip.u32, TEST_CODE_ADDRESS + 2, "original wait must not restart");
            testFutexExpect(wake(), 1, "late waiter still needs its own wake");
            if (!late->finished() || late->value() != 0) {
                testFail("late futex waiter did not complete successfully");
            }
        }
    }
}

void testFutexChainedWakeHandoff() {
    TestContext& context = testContext();
    context.memory->writed(TEST_FUTEX_ADDRESS, TEST_FUTEX_VALUE);
    context.memory->writed(TEST_FUTEX_ADDRESS2, 0);
    constexpr U32 wait = TEST_FUTEX_WAIT | TEST_FUTEX_PRIVATE_FLAG;
    U32 moved = 0;
    FutexTestWaiter first(TEST_FUTEX_ADDRESS, wait, TEST_FUTEX_VALUE);
    FutexTestWaiter second(TEST_FUTEX_ADDRESS, wait, TEST_FUTEX_VALUE);
    FutexTestWaiter late(TEST_FUTEX_ADDRESS2, wait, 0);
    if (context.failed) {
        return;
    }

    // Move the third waiter onto the key between the wake and its first
    // handoff. The second waiter must still use the original wake's cutoff.
    first.thread->testBeforeFutexWaitExitHook = [&]() {
        moved = first.thread->futex(TEST_FUTEX_ADDRESS2, TEST_FUTEX_REQUEUE | TEST_FUTEX_PRIVATE_FLAG,
            0, 1, TEST_FUTEX_ADDRESS, 0, false);
    };
    for (KThread* thread : {first.thread, second.thread}) {
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(thread->waitingCondSync);
        thread->startSignal = true;
        thread->queuePendingSignal(K_SIGUSR1);
    }
    auto wake = [&]() {
        return context.thread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAKE | TEST_FUTEX_PRIVATE_FLAG,
            1, 0, 0, 0, false);
    };
    testFutexExpect(wake(), 1, "wake first interrupted waiter");
    if (!first.finished() || !second.finished()) {
        testFail("wake did not reach both interrupted waiters");
        return;
    }
    testFutexExpect(moved, 1, "requeue before the first handoff");
    testFutexExpect(first.value(), -K_CONTINUE, "first waiter handed off the wake");
    testFutexExpect(second.value(), 0, "second waiter kept the original wake");
    testFutexExpect(wake(), 1, "a chained handoff must skip the late waiter");
    if (!late.finished() || late.value() != 0) {
        testFail("requeued waiter did not receive its own wake");
    }
}

void testFutexSingleWaiterSignalWake() {
    // SIGUSR1 queues a signal. SIGQUIT installs the handler before the host wait returns.
    for (U32 signal : {K_SIGUSR1, K_SIGQUIT}) {
        for (bool time64 : {false, true}) {
            for (bool timed : {false, true}) {
                ScopedTestProcess fixture;
                prepareFutexSignalTest(fixture, timed, time64);
                KThread* thread = fixture.thread;
                CPU* cpu = thread->cpu;
                fixture.process->sigActions[signal].handlerAndSigAction = TEST_CODE_ADDRESS + 0x100;
                fixture.process->sigActions[signal].flags = K_SA_SIGINFO | K_SA_RESTART;
                U32 woken = 0;
                // Wake after the signal breaks the host wait but before the only
                // waiter can remove itself. There is no peer to take the wake.
                thread->testBeforeFutexWaitExitHook = [&]() {
                    woken = thread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAKE | TEST_FUTEX_PRIVATE_FLAG,
                        1, 0, 0, 0, false);
                };
                if (!signalBlockedFutex(thread, signal)) {
                    return;
                }
                testFutexExpect(woken, 1, "wake selected the only waiter");
                if (thread->inSignal != 1) {
                    testFail("woken futex waiter did not enter the signal handler");
                    return;
                }
                testFutexExpect(EAX, signal, "signal number on handler entry");
                testFutexExpect(cpu->eip.u32, TEST_CODE_ADDRESS + 0x100, "handler entry point");
                returnFromFutexHandler(cpu);
                testFutexExpect(EAX, 0, "successful wake survived signal return");
                testFutexExpect(cpu->eip.u32, TEST_CODE_ADDRESS + 2, "woken wait must not restart");
            }
        }
    }
}
#else
void testFutexWaitInSignalHandler() {
    ScopedTestProcess fixture;
    prepareFutexSignalTest(fixture);
    KThread* thread = fixture.thread;
    CPU* cpu = thread->cpu;
    auto wait = [&](U32 address, U32 value, U32 timeout = 0) {
        return thread->futex(address, TEST_FUTEX_WAIT | TEST_FUTEX_PRIVATE_FLAG, value, timeout, 0, 0, false);
    };
    auto wake = [&](U32 address) {
        return thread->futex(address, TEST_FUTEX_WAKE | TEST_FUTEX_PRIVATE_FLAG, 1, 0, 0, 0, false);
    };
    testFutexExpect(wait(TEST_FUTEX_ADDRESS, TEST_FUTEX_VALUE), -K_WAIT, "outer wait");
    thread->runSignal(K_SIGUSR1, 0, 0);
    U32 result = wait(TEST_FUTEX_ADDRESS2, 1);
    if (result != (U32)-K_EAGAIN) {
        testFail("handler wait with a different value expected EAGAIN, got %d", (S32)result);
        return;
    }
    testFutexExpect(wait(TEST_FUTEX_ADDRESS2, 0), -K_WAIT, "handler wait");

    // Even a wait on the same address in a nested handler has its own timeout.
    thread->runSignal(K_SIGUSR2, 0, 0);
    testFutexExpect(wait(TEST_FUTEX_ADDRESS2, 0, TEST_FUTEX_TIMESPEC), -K_ETIMEDOUT, "nested handler timeout");
    testFutexExpect(wake(TEST_FUTEX_ADDRESS), 0, "outer wait removed during handler");
    testFutexExpect(wake(TEST_FUTEX_ADDRESS2), 0, "handler wait removed during nested handler");
    returnFromFutexHandler(cpu);

    testFutexExpect(wait(TEST_FUTEX_ADDRESS2, 0), -K_WAIT, "restart handler wait");
    testFutexExpect(thread->futex(TEST_FUTEX_ADDRESS2, TEST_FUTEX_REQUEUE | TEST_FUTEX_PRIVATE_FLAG,
        0, 1, TEST_FUTEX_ADDRESS, 0, false), 1, "requeue handler wait");
    fixture.memory->writed(TEST_FUTEX_ADDRESS2, 1);
    testFutexExpect(wake(TEST_FUTEX_ADDRESS), 1, "wake requeued handler wait");
    testFutexExpect(wait(TEST_FUTEX_ADDRESS2, 0), 0, "resume requeued handler wait");
    returnFromFutexHandler(cpu);
    testFutexExpect(wait(TEST_FUTEX_ADDRESS, TEST_FUTEX_VALUE), -K_WAIT, "restart outer wait");
    testFutexExpect(wake(TEST_FUTEX_ADDRESS), 1, "wake restarted outer wait");
    testFutexExpect(wait(TEST_FUTEX_ADDRESS, TEST_FUTEX_VALUE), 0, "resume outer wait");
}

void testFutexSignalRedirect() {
    ScopedTestProcess fixture;
    prepareFutexSignalTest(fixture);
    KThread* thread = fixture.thread;
    CPU* cpu = thread->cpu;
    ksyscall(cpu, 2);
    thread->runSignal(K_SIGUSR1, 0, 0);
    // Skip the restart by editing the saved registers in the signal frame.
    fixture.memory->writed(EDX + 0x4c, TEST_CODE_ADDRESS + 2);
    fixture.memory->writed(EDX + 0x40, -K_EINTR);
    returnFromFutexHandler(cpu);
    testFutexExpect(cpu->eip.u32, TEST_CODE_ADDRESS + 2, "redirected futex EIP");
    testFutexExpect(thread->futex(TEST_FUTEX_ADDRESS2, TEST_FUTEX_WAIT | TEST_FUTEX_PRIVATE_FLAG,
        0, TEST_FUTEX_TIMESPEC, 0, 0, false), -K_ETIMEDOUT, "new wait uses its own zero timeout");
    testFutexExpect(thread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAKE | TEST_FUTEX_PRIVATE_FLAG,
        1, 0, 0, 0, false), 0, "skipped wait left no waiter behind");
}

void testFutexSignalAfterWake() {
    ScopedTestProcess fixture;
    prepareFutexSignalTest(fixture, true);
    KThread* thread = fixture.thread;
    CPU* cpu = thread->cpu;
    ksyscall(cpu, 2);
    if (!thread->waitingCond || !thread->condTimer.active) {
        testFail("timed futex did not block");
        return;
    }
    // An ignored signal and a spurious notification must keep the deadline
    // even if the caller's relative timeout has since changed.
    fixture.memory->writed(TEST_FUTEX_TIMESPEC, 0);
    fixture.process->sigActions[K_SIGUSR2].handlerAndSigAction = K_SIG_IGN;
    thread->runSignal(K_SIGUSR2, 0, 0);
    if (!thread->waitingCond || !thread->condTimer.active) {
        testFail("ignored signal cancelled the futex timer");
        return;
    }
    thread->waitingCond->signalAll();
    ksyscall(cpu, 2);
    testFutexExpect(thread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAKE | TEST_FUTEX_PRIVATE_FLAG,
        1, 0, 0, 0, false), 1, "wake after ignored signal");
    // Deliver a real signal before the dispatcher can consume that wake.
    thread->runSignal(K_SIGUSR1, 0, 0);
    returnFromFutexHandler(cpu);
    testFutexExpect(EAX, 0, "wake completed before signal delivery");
    testFutexExpect(cpu->eip.u32, TEST_CODE_ADDRESS + 2, "woken futex EIP");
    testFutexExpect(thread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAIT | TEST_FUTEX_PRIVATE_FLAG,
        TEST_FUTEX_VALUE, TEST_FUTEX_TIMESPEC, 0, 0, false), -K_ETIMEDOUT, "no stale wake after signal return");
}
#endif

void testFutexCloneVmWake() {
    TestContext& context = testContext();
    KThread* parent = context.thread;
    context.memory->writed(TEST_FUTEX_ADDRESS, TEST_FUTEX_VALUE);

    // Both children see the same guest address in a private mapping. Only
    // the CLONE_VM child shares the parent's address space and futex queue.
    for (bool cloneVM : {false, true}) {
        KProcessPtr child = KProcess::create();
        child->memory = KMemory::create(child.get());
        child->memory->clone(context.memory, cloneVM);
        KThread* childThread = child->createThread();
        for (U32 flags : {0u, TEST_FUTEX_PRIVATE_FLAG}) {
#ifdef BOXEDWINE_MULTI_THREADED
            FutexTestWaiter waiter(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAIT | flags, TEST_FUTEX_VALUE);
#else
            auto wait = [&]() {
                return parent->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAIT | flags, TEST_FUTEX_VALUE, 0, 0, 0, false);
            };
            testFutexExpect(wait(), -K_WAIT, "parent futex wait");
#endif
            U32 woken;
            {
                ChangeThread current(childThread);
                woken = childThread->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAKE | flags, 1, 0, 0, 0, false);
            }
            if (woken != (U32)cloneVM) {
                testFail("child futex wake with CLONE_VM=%d flags=%u returned %d", cloneVM, flags, (S32)woken);
            }
            if (!woken) {
                testFutexExpect(parent->futex(TEST_FUTEX_ADDRESS, TEST_FUTEX_WAKE | flags, 1, 0, 0, 0, false),
                    1, "parent wakes its own waiter");
            }
#ifdef BOXEDWINE_MULTI_THREADED
            if (!waiter.finished() || waiter.value() != 0) {
                testFail("parent futex wait did not complete successfully");
            }
#else
            testFutexExpect(wait(), 0, "resume parent futex wait");
#endif
        }
        if (cloneVM) {
            // Detach the child wrapper before teardown destroys its memory.
            ChangeThread current(childThread);
            child->memory->execvReset(true);
        }
        child->deleteThread(childThread);
        KSystem::eraseProcess(child->id);
    }
}

#endif
