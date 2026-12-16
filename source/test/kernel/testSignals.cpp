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

#include <chrono>
#include <thread>

namespace {

constexpr U32 TEST_SIG_SET = TEST_HEAP_ADDRESS + 0xA00;
constexpr U32 TEST_SIG_TIMEOUT = TEST_HEAP_ADDRESS + 0xA10;
constexpr U32 TEST_SIG_INFO = TEST_HEAP_ADDRESS + 0xA80;   // 128 bytes
constexpr U32 TEST_SIG_QUEUED = TEST_HEAP_ADDRESS + 0xB00; // 128 bytes
constexpr U32 TEST_CLOCK_TIMESPEC = TEST_HEAP_ADDRESS + 0xB80;
constexpr U32 TEST_SIG_RT = 40;

void expectSignalResult(U32 result, S32 expected, const char* what) {
    if (result != (U32)expected) {
        testFail("%s: expected %d, got %d", what, expected, (S32)result);
    }
}

U64 signalBit(U32 signal) {
    return 1ULL << (signal - 1);
}

// Blocks signals on every thread of the test process and restores the masks
// afterwards. Earlier tests may leave other threads in the shared process;
// with the signal blocked everywhere, a process-directed signal stays
// pending on the process instead of being delivered to one of them.
class BlockedSignals {
public:
    explicit BlockedSignals(U64 mask) {
        testContext().process->iterateThreads([this, mask](KThread* thread) {
            saved.push_back({thread->id, thread->sigMask});
            thread->sigMask |= mask;
            return true;
        });
    }
    ~BlockedSignals() {
        testContext().process->iterateThreads([this](KThread* thread) {
            for (const auto& s : saved) {
                if (s.first == thread->id) {
                    thread->sigMask = s.second;
                }
            }
            return true;
        });
    }
private:
    std::vector<std::pair<U32, U64>> saved;
};

// sigtimedwait(mask) that does not block: a zero timeout returns EAGAIN.
U32 waitForSignal(U64 mask) {
    TestContext& context = testContext();
    context.memory->writeq(TEST_SIG_SET, mask);
    context.memory->writed(TEST_SIG_TIMEOUT, 0);
    context.memory->writed(TEST_SIG_TIMEOUT + 4, 0);
    for (U32 i = 0; i < 32; i++) {
        context.memory->writed(TEST_SIG_INFO + i * 4, 0xCCCCCCCC);
    }
    return context.thread->sigtimedwait(TEST_SIG_SET, TEST_SIG_INFO, TEST_SIG_TIMEOUT, 8, false);
}

U32 waitedInfo(U32 word) {
    return testContext().memory->readd(TEST_SIG_INFO + word * 4);
}

void queuedInfo(U32* info, U32 signal, S32 code, U32 value) {
    memset(info, 0, K_SIG_INFO_SIZE * sizeof(U32));
    info[0] = signal;
    info[2] = (U32)code;
    info[3] = testContext().process->id;
    info[5] = value;
}

} // namespace

void testRealtimeSignalsQueueEachInstance() {
    TestContext& context = testContext();
    KThread* thread = context.thread;
    BlockedSignals blocked(signalBit(TEST_SIG_RT));
    U32 info[K_SIG_INFO_SIZE];
    for (U32 value : {11u, 22u, 33u}) {
        queuedInfo(info, TEST_SIG_RT, K_SI_QUEUE, value);
        expectSignalResult(thread->signal(TEST_SIG_RT, false, info), 0, "queue a real-time signal");
    }
    if (thread->pendingSignalQueue.count(TEST_SIG_RT) != 3) {
        testFail("three real-time signals should be queued, found %u", thread->pendingSignalQueue.count(TEST_SIG_RT));
    }
    for (U32 value : {11u, 22u, 33u}) {
        expectSignalResult(waitForSignal(signalBit(TEST_SIG_RT)), TEST_SIG_RT, "sigtimedwait returns the real-time signal");
        expectSignalResult(waitedInfo(0), TEST_SIG_RT, "si_signo");
        expectSignalResult(waitedInfo(2), K_SI_QUEUE, "si_code");
        expectSignalResult(waitedInfo(5), value, "si_value in queue order");
        expectSignalResult(waitedInfo(31), 0, "siginfo is zero-filled to 128 bytes");
    }
    if (thread->pendingSignals & signalBit(TEST_SIG_RT)) {
        testFail("real-time signal still pending after taking every instance");
    }
    expectSignalResult(waitForSignal(signalBit(TEST_SIG_RT)), -K_EAGAIN, "sigtimedwait with nothing pending");
}

void testStandardSignalKeepsFirstSiginfo() {
    TestContext& context = testContext();
    KThread* thread = context.thread;
    BlockedSignals blocked(signalBit(K_SIGUSR1));
    U32 info[K_SIG_INFO_SIZE];
    queuedInfo(info, K_SIGUSR1, K_SI_QUEUE, 1);
    thread->signal(K_SIGUSR1, false, info);
    queuedInfo(info, K_SIGUSR1, K_SI_QUEUE, 2);
    thread->signal(K_SIGUSR1, false, info);
    if (thread->pendingSignalQueue.count(K_SIGUSR1) != 1) {
        testFail("a standard signal should be pending once, found %u", thread->pendingSignalQueue.count(K_SIGUSR1));
    }
    expectSignalResult(waitForSignal(signalBit(K_SIGUSR1)), K_SIGUSR1, "sigtimedwait returns SIGUSR1");
    expectSignalResult(waitedInfo(5), 1, "the first SIGUSR1 keeps its siginfo");
    expectSignalResult(waitForSignal(signalBit(K_SIGUSR1)), -K_EAGAIN, "only one SIGUSR1 was pending");
}

void testProcessSignalWaitClearsProcessPending() {
    TestContext& context = testContext();
    BlockedSignals blocked(signalBit(K_SIGUSR2));
    U32 info[K_SIG_INFO_SIZE];
    queuedInfo(info, K_SIGUSR2, K_SI_QUEUE, 7);
    expectSignalResult(context.process->signal(K_SIGUSR2, info), 0, "process-directed SIGUSR2");
    expectSignalResult(waitForSignal(signalBit(K_SIGUSR2)), K_SIGUSR2, "sigtimedwait takes a process-directed signal");
    expectSignalResult(waitedInfo(5), 7, "process-directed si_value");
    if (context.process->pendingSignals & signalBit(K_SIGUSR2)) {
        testFail("taking a process-directed signal left it pending on the process");
    }
}

void testSignalSenderIsTheCaller() {
    TestContext& context = testContext();
    BlockedSignals blocked(signalBit(K_SIGUSR1) | signalBit(K_SIGUSR2));
    U32 senderPid = 0;
    {
        ScopedTestProcess sender;
        senderPid = sender.process->id;
        expectSignalResult(KSystem::tgkill(context.process->id, context.thread->id, K_SIGUSR1), 0, "tgkill from another process");
        expectSignalResult(KSystem::kill(context.process->id, K_SIGUSR2), 0, "kill from another process");
    }
    KThread::setCurrentThread(context.thread);
    if (senderPid == context.process->id) {
        testFail("sender process must differ from the receiver");
    }
    expectSignalResult(waitForSignal(signalBit(K_SIGUSR1)), K_SIGUSR1, "tgkill signal pending");
    expectSignalResult(waitedInfo(2), K_SI_TKILL, "tgkill si_code");
    expectSignalResult(waitedInfo(3), senderPid, "tgkill si_pid is the sender");
    expectSignalResult(waitForSignal(signalBit(K_SIGUSR2)), K_SIGUSR2, "kill signal pending");
    expectSignalResult(waitedInfo(2), K_SI_USER, "kill si_code");
    expectSignalResult(waitedInfo(3), senderPid, "kill si_pid is the sender");
}

void testSigtimedwaitTimeoutSurvivesReentry() {
    TestContext& context = testContext();
    KThread* thread = context.thread;
    BlockedSignals blocked(signalBit(K_SIGUSR1));
    // The start time below is "now - 200"; make sure that is after boot.
    while (KSystem::getMilliesSinceStart() < 300) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    const U32 now = (U32)KSystem::getMilliesSinceStart();
    context.memory->writeq(TEST_SIG_SET, signalBit(K_SIGUSR1));
    context.memory->writed(TEST_SIG_TIMEOUT, 0);
    context.memory->writed(TEST_SIG_TIMEOUT + 4, 100 * 1000000); // 100ms

    // As if an earlier pass began the wait 200ms ago (a single threaded
    // re-entry): the timeout has passed, so the call must not wait again.
    thread->condStartWaitTime = now - 200;
    U64 before = KSystem::getMilliesSinceStart();
    U32 result = thread->sigtimedwait(TEST_SIG_SET, 0, TEST_SIG_TIMEOUT, 8, false);
    U64 waited = KSystem::getMilliesSinceStart() - before;
    expectSignalResult(result, -K_EAGAIN, "re-entered sigtimedwait past its timeout");
    if (waited >= 50) {
        testFail("re-entered sigtimedwait waited %llu ms after its timeout", (unsigned long long)waited);
    }
    expectSignalResult(thread->condStartWaitTime, 0, "timeout clears the saved start time");
    expectSignalResult(thread->sigWaitMask ? 1 : 0, 0, "timeout clears the wait mask");

    // A signal found on re-entry ends the wait and clears the start time too.
    thread->condStartWaitTime = now - 50;
    thread->queuePendingSignal(K_SIGUSR1);
    result = thread->sigtimedwait(TEST_SIG_SET, 0, TEST_SIG_TIMEOUT, 8, false);
    expectSignalResult(result, K_SIGUSR1, "re-entered sigtimedwait finds the signal");
    expectSignalResult(thread->condStartWaitTime, 0, "a found signal clears the saved start time");
}

void testSignalsWhileWaiterHoldsOneAreQueued() {
    TestContext& context = testContext();
    KThread* thread = context.thread;
    BlockedSignals blocked(signalBit(TEST_SIG_RT));
    U32 info[K_SIG_INFO_SIZE];
    // As if this thread were in sigtimedwait and a first signal had already
    // been handed to it but not yet consumed.
    thread->sigWaitMask = signalBit(TEST_SIG_RT);
    queuedInfo(info, TEST_SIG_RT, K_SI_QUEUE, 1);
    expectSignalResult(thread->signal(TEST_SIG_RT, false, info), 0, "first signal to the waiter");
    queuedInfo(info, TEST_SIG_RT, K_SI_QUEUE, 2);
    expectSignalResult(thread->signal(TEST_SIG_RT, false, info), 0, "second signal while the waiter holds one");
    queuedInfo(info, TEST_SIG_RT, K_SI_QUEUE, 3);
    expectSignalResult(context.process->signal(TEST_SIG_RT, info), 0, "process signal while the waiter holds one");
    expectSignalResult(thread->foundWaitSignalInfo[5], 1, "the handed-over signal is not overwritten");
    thread->sigWaitMask = 0;

    // The waiter's sigtimedwait consumes the handed-over signal, then the
    // next calls get the others.
    expectSignalResult(waitForSignal(signalBit(TEST_SIG_RT)), TEST_SIG_RT, "consume the handed-over signal");
    expectSignalResult(waitedInfo(5), 1, "handed-over si_value");
    U32 seen = 0;
    for (U32 i = 0; i < 2; i++) {
        expectSignalResult(waitForSignal(signalBit(TEST_SIG_RT)), TEST_SIG_RT, "a later signal is still pending");
        seen |= 1u << waitedInfo(5);
    }
    expectSignalResult(seen, (1u << 2) | (1u << 3), "both later signals were kept");
    expectSignalResult(waitForSignal(signalBit(TEST_SIG_RT)), -K_EAGAIN, "nothing else pending");
}

void testProcessCpuTimeKeepsExitedThreads() {
    TestContext& context = testContext();
    KThread* thread = context.thread;
    KThread* worker = context.process->createThread();
#ifdef BOXEDWINE_MULTI_THREADED
    // Multi-threaded user time is wall time since the thread started, less
    // system time: make the worker 6s old with 1s of system time.
    worker->threadStartTime -= 6000000;
    worker->kernelTime = 1000000;
#else
    worker->kernelTime = 1000000; // 1s of system time
    worker->userTime = 5000000;   // 5s of user time
#endif
    KThread::setCurrentThread(thread);
    U64 before = 0;
    expectSignalResult(KSystem::getClockMicroseconds(thread, 2, before), 0, "process CPU time with the worker");
    context.process->deleteThread(worker);
    KThread::setCurrentThread(thread);
    U64 after = 0;
    expectSignalResult(KSystem::getClockMicroseconds(thread, 2, after), 0, "process CPU time after the worker exits");
    if (after < before) {
        testFail("process CPU time went backwards when a thread exited: %llu -> %llu", (unsigned long long)before, (unsigned long long)after);
    }
    if (after < 6000000) {
        testFail("process CPU time %llu lost the exited thread's 6s", (unsigned long long)after);
    }
}

void testSigqueueinfo() {
    TestContext& context = testContext();
    KThread* thread = context.thread;
    BlockedSignals blocked(signalBit(TEST_SIG_RT));
    auto writeQueued = [&](KMemory* memory, S32 code, U32 value) {
        for (U32 i = 0; i < 32; i++) {
            memory->writed(TEST_SIG_QUEUED + i * 4, 0);
        }
        memory->writed(TEST_SIG_QUEUED + 8, (U32)code);
        memory->writed(TEST_SIG_QUEUED + 20, value);
    };

    writeQueued(context.memory, K_SI_QUEUE, 0x1234);
    expectSignalResult(KSystem::sigqueueinfo(thread, context.process->id, 0, TEST_SIG_RT, TEST_SIG_QUEUED, false), 0, "rt_sigqueueinfo to own process");
    expectSignalResult(waitForSignal(signalBit(TEST_SIG_RT)), TEST_SIG_RT, "queued signal pending");
    expectSignalResult(waitedInfo(2), K_SI_QUEUE, "rt_sigqueueinfo si_code");
    expectSignalResult(waitedInfo(5), 0x1234, "rt_sigqueueinfo si_value");

    writeQueued(context.memory, K_SI_QUEUE, 0x5678);
    expectSignalResult(KSystem::sigqueueinfo(thread, context.process->id, thread->id, TEST_SIG_RT, TEST_SIG_QUEUED, true), 0, "rt_tgsigqueueinfo to own thread");
    expectSignalResult(waitForSignal(signalBit(TEST_SIG_RT)), TEST_SIG_RT, "thread-queued signal pending");
    expectSignalResult(waitedInfo(5), 0x5678, "rt_tgsigqueueinfo si_value");

    expectSignalResult(KSystem::sigqueueinfo(thread, context.process->id, 0, 65, TEST_SIG_QUEUED, false), -K_EINVAL, "signal number above 64");
    expectSignalResult(KSystem::sigqueueinfo(thread, context.process->id, 0, TEST_SIG_RT, 0x10, false), -K_EFAULT, "unreadable siginfo");
    expectSignalResult(KSystem::sigqueueinfo(thread, context.process->id, 0, 0, TEST_SIG_QUEUED, false), 0, "signal 0 checks the target only");
    expectSignalResult(KSystem::sigqueueinfo(thread, 0x7FFFFFF0, 0, TEST_SIG_RT, TEST_SIG_QUEUED, false), -K_ESRCH, "missing process");

    // Another thread may not pass off a signal as kill() (si_code >= 0) or tgkill().
    KThread* other = context.process->createThread();
    writeQueued(context.memory, K_SI_USER, 0);
    expectSignalResult(KSystem::sigqueueinfo(thread, context.process->id, other->id, TEST_SIG_RT, TEST_SIG_QUEUED, true), -K_EPERM, "SI_USER to another thread");
    writeQueued(context.memory, K_SI_TKILL, 0);
    expectSignalResult(KSystem::sigqueueinfo(thread, context.process->id, other->id, TEST_SIG_RT, TEST_SIG_QUEUED, true), -K_EPERM, "SI_TKILL to another thread");
    context.process->deleteThread(other);
    KThread::setCurrentThread(thread);
}

void testSignalfdReadsQueuedSiginfo() {
    TestContext& context = testContext();
    KThread* thread = context.thread;
    BlockedSignals blocked(signalBit(K_SIGUSR1) | signalBit(TEST_SIG_RT));
    U32 info[K_SIG_INFO_SIZE];
    queuedInfo(info, TEST_SIG_RT, K_SI_QUEUE, 41);
    thread->signal(TEST_SIG_RT, false, info);
    queuedInfo(info, TEST_SIG_RT, K_SI_QUEUE, 42);
    thread->signal(TEST_SIG_RT, false, info);

    std::shared_ptr<KSignal> signalfd = std::make_shared<KSignal>();
    signalfd->mask = signalBit(TEST_SIG_RT);
    U32 records[3 * 32] = {};
    U32 result = signalfd->readNative((U8*)records, sizeof(records));
    expectSignalResult(result, 2 * 128, "signalfd reads one record per queued instance");
    expectSignalResult(records[0], TEST_SIG_RT, "first ssi_signo");
    expectSignalResult(records[2], K_SI_QUEUE, "first ssi_code");
    expectSignalResult(records[3], context.process->id, "first ssi_pid");
    expectSignalResult(records[11], 41, "first ssi_int");
    expectSignalResult(records[32], TEST_SIG_RT, "second ssi_signo");
    expectSignalResult(records[32 + 11], 42, "second ssi_int");
    if (thread->pendingSignals & signalBit(TEST_SIG_RT)) {
        testFail("signalfd read left the signal pending");
    }
}

void testClockIds() {
    TestContext& context = testContext();
    KThread* thread = context.thread;
    for (U32 clock : {0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 11u}) {
        expectSignalResult(KSystem::clock_gettime(thread, clock, TEST_CLOCK_TIMESPEC), 0, "clock_gettime on a Linux clock");
        expectSignalResult(KSystem::clock_gettime64(thread, clock, TEST_CLOCK_TIMESPEC), 0, "clock_gettime64 on a Linux clock");
        expectSignalResult(KSystem::clock_getres(thread, clock, TEST_CLOCK_TIMESPEC), 0, "clock_getres on a Linux clock");
        if (context.memory->readd(TEST_CLOCK_TIMESPEC) != 0 || context.memory->readd(TEST_CLOCK_TIMESPEC + 4) != 1000) {
            testFail("clock %u resolution should be 1 microsecond", clock);
        }
    }
    for (U32 clock : {10u, 12u, 0x7FFFFFFFu}) {
        expectSignalResult(KSystem::clock_gettime(thread, clock, TEST_CLOCK_TIMESPEC), -K_EINVAL, "clock_gettime on an unknown clock");
        expectSignalResult(KSystem::clock_getres(thread, clock, 0), -K_EINVAL, "clock_getres on an unknown clock");
    }
    expectSignalResult(KSystem::clock_getres(thread, 1, 0), 0, "clock_getres with no result address");
    expectSignalResult(KSystem::clock_gettime(thread, 1, 0x10), -K_EFAULT, "clock_gettime to an unmapped address");

    // The time64 result is a 16-byte __kernel_timespec with a 64-bit tv_nsec.
    context.memory->writed(TEST_CLOCK_TIMESPEC + 12, 0xFFFFFFFF);
    expectSignalResult(KSystem::clock_gettime64(thread, 1, TEST_CLOCK_TIMESPEC), 0, "clock_gettime64 monotonic");
    expectSignalResult(context.memory->readd(TEST_CLOCK_TIMESPEC + 12), 0, "clock_gettime64 writes the upper half of tv_nsec");
}

void testCpuClocks() {
    TestContext& context = testContext();
    KThread* thread = context.thread;
    auto threadClock = [](U32 tid, U32 kind) { return (U32)(((S32)~tid << 3) | 4 | (S32)kind); };
    auto processClock = [](U32 pid, U32 kind) { return (U32)(((S32)~pid << 3) | (S32)kind); };
    // pthread_getcpuclockid and clock_getcpuclockid encodings, for a named id and for 0 (the caller).
    for (U32 kind : {0u, 1u, 2u}) {
        expectSignalResult(KSystem::clock_gettime(thread, threadClock(thread->id, kind), TEST_CLOCK_TIMESPEC), 0, "CPU clock of the calling thread");
        expectSignalResult(KSystem::clock_gettime(thread, threadClock(0, kind), TEST_CLOCK_TIMESPEC), 0, "CPU clock of thread 0");
        expectSignalResult(KSystem::clock_gettime(thread, processClock(context.process->id, kind), TEST_CLOCK_TIMESPEC), 0, "CPU clock of the process");
        expectSignalResult(KSystem::clock_gettime(thread, processClock(0, kind), TEST_CLOCK_TIMESPEC), 0, "CPU clock of process 0");
    }
    expectSignalResult(KSystem::clock_gettime(thread, threadClock(thread->id, 3), TEST_CLOCK_TIMESPEC), -K_EINVAL, "CPU clock kind 3");
    expectSignalResult(KSystem::clock_gettime(thread, processClock(0x7FFFFFF0, 2), TEST_CLOCK_TIMESPEC), -K_EINVAL, "CPU clock of a missing process");
    {
        ScopedTestProcess other;
        U32 otherThread = other.thread->id;
        KThread::setCurrentThread(thread);
        expectSignalResult(KSystem::clock_gettime(thread, threadClock(otherThread, 2), TEST_CLOCK_TIMESPEC), -K_EINVAL, "CPU clock of another process's thread");
        KThread::setCurrentThread(other.thread);
    }
    KThread::setCurrentThread(thread);

    // The thread CPU clock counts this thread only, so it cannot run ahead of the process clock.
    U64 threadTime = 0;
    U64 processTime = 0;
    expectSignalResult(KSystem::getClockMicroseconds(thread, 3, threadTime), 0, "read CLOCK_THREAD_CPUTIME_ID");
    expectSignalResult(KSystem::getClockMicroseconds(thread, 2, processTime), 0, "read CLOCK_PROCESS_CPUTIME_ID");
    if (threadTime > processTime + 1000) {
        testFail("thread CPU time %llu exceeds process CPU time %llu", (unsigned long long)threadTime, (unsigned long long)processTime);
    }
}

void testClockNanosleepFlags() {
    TestContext& context = testContext();
    KThread* thread = context.thread;
    constexpr U32 ABSTIME_FLAG = 1; // TIMER_ABSTIME
    // An absolute deadline in the past returns at once.
    expectSignalResult(thread->clockNanoSleep(1, ABSTIME_FLAG, 1000, 0), 0, "TIMER_ABSTIME deadline in the past");
    expectSignalResult(thread->clockNanoSleep(0, ABSTIME_FLAG, 1000, 0), 0, "TIMER_ABSTIME realtime deadline in the past");
    expectSignalResult(thread->clockNanoSleep(1, 2, 1000, 0), -K_EINVAL, "unknown clock_nanosleep flag");
    expectSignalResult(thread->clockNanoSleep(3, 0, 1000, 0), -K_EINVAL, "clock_nanosleep on a CPU clock");
    expectSignalResult(thread->clockNanoSleep(10, 0, 1000, 0), -K_EINVAL, "clock_nanosleep on an unknown clock");
}

#endif
