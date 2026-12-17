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
    U64 baseline = context.process->getCpuTimes().total();
    KThread* worker = context.process->createThread();
    KThread::setCurrentThread(thread);
    if (worker->getCpuTimes().total() != 0) {
        testFail("an unstarted thread accrued CPU time");
    }
#if defined(BOXEDWINE_MULTI_THREADED) && !defined(__EMSCRIPTEN__)
    // Bind a new guest to this host thread after the host has already run.
    worker->startCpuClock();
    U64 idleStart = worker->getCpuTimes().total();
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    U64 idleEnd = worker->getCpuTimes().total();
    if (idleEnd - idleStart > 40000) {
        testFail("a sleeping thread accrued wall time as CPU time");
    }
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (worker->getCpuTimes().total() == idleEnd && std::chrono::steady_clock::now() < deadline) {
        // Execute until the native clock advances, including on coarse Windows clocks.
    }
    if (worker->getCpuTimes().total() <= idleEnd) {
        testFail("a busy thread accrued no CPU time");
    }
#elif defined(BOXEDWINE_MULTI_THREADED)
    worker->userTime = 6000000;
#else
    worker->kernelTime = 1000000;
    worker->userTime = 5000000;
#endif
    U64 before = 0;
    expectSignalResult(KSystem::getClockMicroseconds(thread, 2, before), 0, "process CPU time with the worker");
    context.process->deleteThread(worker);
    KThread::setCurrentThread(thread);
    U64 after = 0;
    expectSignalResult(KSystem::getClockMicroseconds(thread, 2, after), 0, "process CPU time after the worker exits");
    if (before <= baseline || after < before) {
        testFail("process CPU time did not retain work across thread exit");
    }
#if !defined(BOXEDWINE_MULTI_THREADED) || defined(__EMSCRIPTEN__)
    if (after - baseline != 6000000) {
        testFail("exited worker should contribute exactly six CPU seconds");
    }
#endif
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
    context.memory->writeq(TEST_CLOCK_TIMESPEC, 0);
    context.memory->writeq(TEST_CLOCK_TIMESPEC + 8, 1000);
    auto sleep = [&](U32 clock, U32 flags) {
        return thread->clockNanoSleep(clock, flags, TEST_CLOCK_TIMESPEC, 0, true, 2);
    };
    expectSignalResult(sleep(1, 1), 0, "TIMER_ABSTIME deadline in the past");
    expectSignalResult(sleep(0, 1), 0, "TIMER_ABSTIME realtime deadline in the past");
    expectSignalResult(sleep(1, 2), -K_EINVAL, "unknown clock_nanosleep flag");
    expectSignalResult(sleep(3, 0), -K_EINVAL, "clock_nanosleep on a CPU clock");
    expectSignalResult(sleep(10, 0), -K_EINVAL, "clock_nanosleep on an unknown clock");
}

namespace {

// Exercise the i386 syscall table and signal frames with an isolated guest.
struct SignalGuest : ScopedTestProcess {
    static constexpr U32 handler = TEST_CODE_ADDRESS + 0x100;

    SignalGuest() {
        for (U32 page : {TEST_STACK_ADDRESS - K_PAGE_SIZE, TEST_HEAP_ADDRESS, TEST_CODE_ADDRESS}) {
            U32 prot = K_PROT_READ | K_PROT_WRITE;
            if (page == TEST_CODE_ADDRESS) {
                prot |= K_PROT_EXEC;
            }
            memory->mmap(thread, page, K_PAGE_SIZE, prot, K_MAP_FIXED | K_MAP_PRIVATE, -1, 0);
        }
        memory->writew(TEST_CODE_ADDRESS, 0x80cd);
        memory->writeb(TEST_CODE_ADDRESS + 2, 0xc3);
        memory->writeb(handler, 0xc3);
        thread->cpu->reg[4].u32 = TEST_STACK_ADDRESS;
        process->sigActions[K_SIGUSR1].handlerAndSigAction = handler;
        process->sigActions[K_SIGUSR1].flags = K_SA_SIGINFO | K_SA_RESTART;
    }

    U32 call(U32 number, U32 a, U32 b, U32 c, U32 d) {
        CPU* cpu = thread->cpu;
        cpu->eip.u32 = TEST_CODE_ADDRESS;
        EAX = number;
        EBX = a;
        ECX = b;
        EDX = c;
        ESI = d;
        ksyscall(cpu, 2);
        return EAX;
    }

    void checkReturn(S32 result) {
        CPU* cpu = thread->cpu;
        expectSignalResult(cpu->eip.u32, handler, "handler entry");
        expectSignalResult(EAX, K_SIGUSR1, "handler signal");
        if (!thread->inSignal) {
            testFail("the signal handler was not installed");
            return;
        }
        expectSignalResult(cpu->pop32(), SIG_RETURN_ADDRESS, "signal return address");
        onExitSignal(cpu, nullptr);
        cpu->nextOp = nullptr;
        expectSignalResult(cpu->eip.u32, TEST_CODE_ADDRESS + 2, "resume after int 0x80");
        expectSignalResult(EAX, result, "result restored after sigreturn");
    }

    void timespec(U64 us, bool time64) {
        if (time64) {
            memory->writeq(TEST_SIG_TIMEOUT, us / 1000000);
            memory->writeq(TEST_SIG_TIMEOUT + 8, us % 1000000 * 1000);
        } else {
            memory->writed(TEST_SIG_TIMEOUT, (U32)(us / 1000000));
            memory->writed(TEST_SIG_TIMEOUT + 4, (U32)(us % 1000000 * 1000));
        }
    }
};

#ifdef BOXEDWINE_MULTI_THREADED
bool registeredWait(KThread* thread) {
    auto until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (std::chrono::steady_clock::now() < until) {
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
#endif

} // namespace

void testQueuedSelfSignalSyscalls() {
    for (bool toThread : {false, true}) {
        for (bool ignored : {false, true}) {
            SignalGuest guest;
            guest.memory->writed(TEST_SIG_QUEUED + 8, K_SI_QUEUE);
            guest.memory->writed(TEST_SIG_QUEUED + 20, 0x321);
            if (ignored) {
                guest.process->sigActions[K_SIGUSR1].handlerAndSigAction = K_SIG_IGN;
            }
            if (toThread) {
                guest.call(335, guest.process->id, guest.thread->id, K_SIGUSR1, TEST_SIG_QUEUED);
            } else {
                guest.call(178, guest.process->id, K_SIGUSR1, TEST_SIG_QUEUED, 0);
            }
            CPU* cpu = guest.thread->cpu;
            if (ignored) {
                expectSignalResult(EAX, 0, "ignored self-send result");
                expectSignalResult(cpu->eip.u32, TEST_CODE_ADDRESS + 2, "ignored self-send resume EIP");
            } else {
                if (guest.thread->inSignal) {
                    expectSignalResult(guest.memory->readd(ECX + 20), 0x321, "self-send siginfo");
                }
                guest.checkReturn(0);
            }
        }
    }
}

#ifdef BOXEDWINE_MULTI_THREADED
void testFullSignalQueueWhileWaiting() {
    SignalGuest guest;
    KThread* target = guest.process->createThread();
    KThread::setCurrentThread(guest.thread);
    U32 info[K_SIG_INFO_SIZE] = {};
    info[2] = K_SI_QUEUE;
    for (U32 i = 0; i < K_MAX_QUEUED_SIGNALS; ++i) {
        if (!target->queuePendingSignal(TEST_SIG_RT, info)) {
            testFail("signal queue filled prematurely");
            break;
        }
    }
    guest.memory->writed(TEST_SIG_QUEUED + 8, K_SI_QUEUE);
    target->waitingCond = std::make_shared<BoxedWineCondition>(B("full signal queue"));
    expectSignalResult(guest.call(335, guest.process->id, target->id, TEST_SIG_RT, TEST_SIG_QUEUED),
        -K_EAGAIN, "full queue on a waiting thread");
    expectSignalResult(target->startSignal, 0, "queue overflow must not interrupt a wait");
    target->waitingCond = nullptr;
    expectSignalResult(target->takePendingSignal(signalBit(TEST_SIG_RT), info), TEST_SIG_RT, "release one slot");
    expectSignalResult(guest.call(335, guest.process->id, target->id, TEST_SIG_RT, TEST_SIG_QUEUED),
        0, "enqueue after freeing a slot");
    expectSignalResult(target->pendingSignalQueue.count(TEST_SIG_RT), K_MAX_QUEUED_SIGNALS, "queue size");
    guest.process->deleteThread(target);
}
#endif

void testSigtimedwaitSyscalls() {
    for (bool time64 : {false, true}) {
        SignalGuest guest;
        KThread* thread = guest.thread;
        thread->sigMask = signalBit(K_SIGCHLD);
        if (time64) {
            guest.process->sigActions[K_SIGCHLD].handlerAndSigAction = K_SIG_IGN;
        }
        guest.memory->writeq(TEST_SIG_SET, thread->sigMask);
        auto wait = [&]() {
            return guest.call(time64 ? 421 : 177, TEST_SIG_SET, TEST_SIG_INFO, TEST_SIG_TIMEOUT, 8);
        };
        guest.timespec(0, time64);
        expectSignalResult(wait(), -K_EAGAIN, "empty sigtimedwait through syscall table");
        guest.timespec(2000000, time64);
#ifdef BOXEDWINE_MULTI_THREADED
        std::thread sender([&]() {
            if (registeredWait(thread)) {
                guest.process->signalCHLD(K_CLD_EXITED, 123, 4, 7);
            }
        });
        U32 result = wait();
        sender.join();
#else
        wait();
        if (!thread->waitingCond) {
            testFail("sigtimedwait did not register a waiter");
            return;
        }
        guest.process->signalCHLD(K_CLD_EXITED, 123, 4, 7);
        if (thread->waitingCond) {
            testFail("SIGCHLD left sigtimedwait asleep");
            return;
        }
        U32 result = wait();
#endif
        expectSignalResult(result, K_SIGCHLD, "blocked child signal wakes sigtimedwait");
        expectSignalResult(guest.memory->readd(TEST_SIG_INFO + 12), 123, "waited child pid");
        expectSignalResult(guest.memory->readd(TEST_SIG_INFO + 20), 7, "waited child status");
        guest.timespec(0, time64);
        expectSignalResult(wait(), -K_EAGAIN, "child notification consumed once");
    }
}

void testSignalfdSelectsLayoutByCode() {
    SignalGuest guest;
    guest.thread->sigMask = signalBit(K_SIGIO) | signalBit(K_SIGCHLD);
    KSignal fd;
    fd.mask = guest.thread->sigMask;
    U32 record[32] = {};
    for (U32 sig : {K_SIGIO, K_SIGCHLD}) {
        guest.memory->writed(TEST_SIG_QUEUED + 8, K_SI_QUEUE);
        guest.memory->writed(TEST_SIG_QUEUED + 12, guest.process->id);
        guest.memory->writed(TEST_SIG_QUEUED + 16, 34);
        guest.memory->writed(TEST_SIG_QUEUED + 20, 257);
        expectSignalResult(guest.call(178, guest.process->id, sig, TEST_SIG_QUEUED, 0), 0, "queue user signal");
        expectSignalResult(fd.readNative((U8*)record, sizeof(record)), 128, "read queued signal");
        expectSignalResult(record[3], guest.process->id, "queued ssi_pid");
        expectSignalResult(record[4], 34, "queued ssi_uid");
        expectSignalResult(record[11], 257, "queued ssi_int");
        expectSignalResult(record[12], 257, "queued ssi_ptr");
        expectSignalResult(record[5] | record[7] | record[10], 0, "no poll or child fields");
    }
    guest.process->signalIO(K_POLL_IN, 11, 12);
    expectSignalResult(fd.readNative((U8*)record, sizeof(record)), 128, "read kernel poll event");
    expectSignalResult(record[5], 12, "kernel ssi_fd");
    expectSignalResult(record[7], 11, "kernel ssi_band");
    guest.process->signalCHLD(K_CLD_EXITED, 123, 4, 7);
    expectSignalResult(fd.readNative((U8*)record, sizeof(record)), 128, "read kernel child event");
    expectSignalResult(record[10], 7, "kernel ssi_status");
}

void testClockSleepSignalFrame() {
    for (bool time64 : {false, true}) {
        for (bool absolute : {false, true}) {
            // Browser clocks can report the same tick at registration and
            // interruption. Exercise that case and a partial sleep exactly.
            constexpr U32 startUs = 1000000;
            constexpr U32 durationUs = 2000000;
            const U32 elapsedUs = time64 ? 250000 : 0;
            std::atomic<U32> nowUs{startUs};
            SignalGuest guest;
            KThread* thread = guest.thread;
            thread->testWaitClock = [&](bool) -> U64 { return nowUs.load(); };
            guest.timespec((absolute ? startUs : 0) + durationUs, time64);
            guest.memory->writeq(TEST_CLOCK_TIMESPEC, 0x12345678);
            auto interrupt = [&]() {
                nowUs = startUs + elapsedUs;
                if (time64) {
                    thread->signal(K_SIGUSR1, false);
                } else {
                    guest.process->signalProcess(K_SIGUSR1);
                }
            };
#ifdef BOXEDWINE_MULTI_THREADED
            std::thread sender([&]() {
                if (registeredWait(thread)) {
                    interrupt();
                } else {
                    nowUs = startUs + durationUs; // Let a missed registration fail without hanging.
                }
            });
#endif
            guest.call(time64 ? 407 : 267, 1, absolute ? 1 : 0, TEST_SIG_TIMEOUT, TEST_CLOCK_TIMESPEC);
#ifdef BOXEDWINE_MULTI_THREADED
            sender.join();
#else
            if (!thread->waitingCond) {
                testFail("clock_nanosleep did not yield");
                return;
            }
            interrupt();
#endif
            guest.checkReturn(-K_EINTR);
            if (absolute) {
                expectSignalResult(guest.memory->readd(TEST_CLOCK_TIMESPEC), 0x12345678, "absolute sleep preserves remain");
            } else {
                U32 seconds = guest.memory->readd(TEST_CLOCK_TIMESPEC);
                U32 nanos = guest.memory->readd(TEST_CLOCK_TIMESPEC + (time64 ? 8 : 4));
                U32 left = durationUs - elapsedUs;
                expectSignalResult(seconds, left / 1000000, "relative sleep seconds remaining");
                expectSignalResult(nanos, left % 1000000 * 1000, "relative sleep nanoseconds remaining");
            }
        }
    }
}

void testClockSleepRealtimeAdjustment() {
    SignalGuest guest;
    guest.timespec(30000000, true);
    // Move past the absolute deadline during the first relative host wait.
    U32 reads = 0;
    guest.thread->testWaitClock = [&](bool realtime) -> U64 {
        if (!realtime) {
            testFail("absolute realtime sleep read a monotonic clock");
        }
        return reads++ ? 90000000 : 1000000;
    };
    auto start = std::chrono::steady_clock::now();
    U32 result = guest.call(407, 0, 1, TEST_SIG_TIMEOUT, 0);
#ifndef BOXEDWINE_MULTI_THREADED
    if (!guest.thread->waitingCond) {
        testFail("realtime sleep did not yield");
        return;
    }
    if (guest.thread->condTimer.remainingMs(KSystem::getMilliesSinceStart()) > 50) {
        testFail("realtime sleep failed to bound the next recheck");
    }
    guest.thread->waitingCond->signalAll();
    result = guest.call(407, 0, 1, TEST_SIG_TIMEOUT, 0);
#endif
    expectSignalResult(result, 0, "clock jump completed realtime sleep");
    if (reads < 2 || std::chrono::steady_clock::now() - start > std::chrono::seconds(2)) {
        testFail("realtime deadline was not rechecked promptly");
    }
}

#endif
