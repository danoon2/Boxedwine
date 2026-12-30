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
#include "kscheduler.h"
#include "ksignal.h"
#include "../../io/fsfilenode.h"
#include <atomic>
#include <chrono>
#include <thread>
#include <future>
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
#include <pthread.h>
#include <sched.h>
#include <unistd.h>
#endif
#ifdef BOXEDWINE_MSVC
#undef BOOL
#include <windows.h>
#define BOOL unsigned int
#undef min
#undef max
#endif

namespace {

constexpr U32 K_WNOHANG = 1;
constexpr U32 K_SYSCALL_PTRACE = 26;
constexpr U32 K_PTRACE_POKEUSER = 6;
constexpr U32 K_PTRACE_CONT = 7;
constexpr U32 K_PTRACE_DETACH = 17;
constexpr U32 K_PTRACE_SINGLESTEP = 9;
constexpr U32 K_PTRACE_ATTACH = 16;
constexpr U32 I386_DEBUGREG_OFFSET = 252;
constexpr U32 STATUS_ADDRESS = TEST_HEAP_ADDRESS;

KProcessPtr createWaitChild(const KProcessPtr& parent, U32 groupId, bool terminated, U32 exitCode = 0) {
    KProcessPtr child = KProcess::create();
    child->parentId = parent->id;
    child->groupId = groupId;
    child->terminated = terminated;
    child->exitCode = exitCode;
    return child;
}

KProcessPtr createClonedThreadProcess(const KProcessPtr& parent, KThread* templateThread, U32 parentId, KThread** outThread) {
    KProcessPtr process = KProcess::create();
    process->memory = KMemory::create(process.get());
    process->memory->clone(parent->memory, false);

    process->groupId = parent->groupId;
    process->userId = parent->userId;
    process->effectiveUserId = parent->effectiveUserId;
    process->effectiveGroupId = parent->effectiveGroupId;
    process->currentDirectory = parent->currentDirectory;
    process->brkEnd = parent->brkEnd;
    std::copy(parent->sigActions, parent->sigActions + MAX_SIG_ACTIONS, process->sigActions);
    process->commandLine = parent->commandLine;
    process->exe = parent->exe;
    process->name = parent->name;
    process->path = parent->path;
    process->umaskValue = parent->umaskValue;
    process->loaderBaseAddress = parent->loaderBaseAddress;
    process->phdr = parent->phdr;
    process->phnum = parent->phnum;
    process->phentsize = parent->phentsize;
    process->entry = parent->entry;
    for (U32 i = 0; i < 8; i++) {
        process->hasSetSeg[i] = parent->hasSetSeg[i];
    }
    process->hasSetStackMask = parent->hasSetStackMask;
    process->parentId = parentId;

    *outThread = process->createThread();
    (*outThread)->clone(templateThread);
    return process;
}

void expectWaitResult(const char* label, U32 actual, U32 expected) {
    if (actual != expected) {
        testFail("%s expected %d (0x%X), got %d (0x%X)", label, expected, expected, actual, actual);
    }
}

void expectSignalBitClear(const char* label, U64 value, U32 signal) {
    U64 bit = 1ULL << (signal - 1);

    if (value & bit) {
        testFail("%s left signal %u pending", label, signal);
    }
}

void expectSignalBitSet(const char* label, U64 value, U32 signal) {
    U64 bit = 1ULL << (signal - 1);

    if (!(value & bit)) {
        testFail("%s did not leave signal %u pending", label, signal);
    }
}

void eraseIfPresent(U32 pid) {
    if (KSystem::getProcess(pid)) {
        KSystem::eraseProcess(pid);
    }
}

U32 runPtrace(TestContext& context, U32 request, U32 pid, U32 addr, U32 data) {
    context.cpu->reg[0].u32 = K_SYSCALL_PTRACE; // eax
    context.cpu->reg[3].u32 = request; // ebx
    context.cpu->reg[1].u32 = pid; // ecx
    context.cpu->reg[2].u32 = addr; // edx
    context.cpu->reg[6].u32 = data; // esi
    context.cpu->eip.u32 = 0;
    ksyscall(context.cpu, 2);
    return context.cpu->reg[0].u32;
}

} // namespace

void testWaitPid() {
    TestContext& context = testContext();
    KThread* thread = context.thread;
    KProcessPtr parent = context.process;
    U32 oldGroupId = parent->groupId;
    KSigAction oldSigTrap = parent->sigActions[K_SIGTRAP];

    parent->groupId = parent->id;

    KProcessPtr nonChild = KProcess::create();
    nonChild->parentId = parent->id + 0x1000;
    nonChild->terminated = true;
    expectWaitResult("waitpid(pid) rejects non-child", KSystem::waitpid(thread, nonChild->id, 0, K_WNOHANG), (U32)-K_ECHILD);
    if (!KSystem::getProcess(nonChild->id)) {
        testFail("waitpid(pid) reaped a non-child process");
    }
    eraseIfPresent(nonChild->id);

    KProcessPtr runningChild = createWaitChild(parent, parent->groupId, false);
    expectWaitResult("waitpid(pid, K_WNOHANG) reports running child", KSystem::waitpid(thread, runningChild->id, 0, K_WNOHANG), 0);
    eraseIfPresent(runningChild->id);

    KProcessPtr exitedChild = createWaitChild(parent, parent->groupId, true, 7);
    context.memory->writed(STATUS_ADDRESS, 0);
    expectWaitResult("waitpid(pid) reaps own child", KSystem::waitpid(thread, exitedChild->id, STATUS_ADDRESS, 0), exitedChild->id);
    expectWaitResult("waitpid(pid) writes exit status", context.memory->readd(STATUS_ADDRESS), 7 << 8);
    if (KSystem::getProcess(exitedChild->id)) {
        testFail("waitpid(pid) left reaped child in process table");
        eraseIfPresent(exitedChild->id);
    }

    KProcessPtr otherGroupChild = createWaitChild(parent, parent->groupId + 1, true, 3);
    expectWaitResult("waitpid(0) ignores child in another process group", KSystem::waitpid(thread, 0, 0, K_WNOHANG), (U32)-K_ECHILD);
    eraseIfPresent(otherGroupChild->id);

    U32 targetGroupId = parent->groupId + 2;
    KProcessPtr groupChild = createWaitChild(parent, targetGroupId, true, 4);
    expectWaitResult("waitpid(-pgid) reaps matching child group", KSystem::waitpid(thread, -(S32)targetGroupId, 0, K_WNOHANG), groupChild->id);

    KProcessPtr anyChild = createWaitChild(parent, parent->groupId + 3, true, 5);
    expectWaitResult("waitpid(-1) reaps any child", KSystem::waitpid(thread, -1, 0, K_WNOHANG), anyChild->id);

    KThread* tracedThread = parent->createThread();
    tracedThread->ptraceStopPending = true;
    context.memory->writed(STATUS_ADDRESS, 0);
    expectWaitResult("waitpid(tid) reports ptrace stop", KSystem::waitpid(thread, tracedThread->id, STATUS_ADDRESS, 0), tracedThread->id);
    expectWaitResult("waitpid(tid) writes ptrace SIGSTOP status", context.memory->readd(STATUS_ADDRESS), (K_SIGSTOP << 8) | 0x7f);
    if (tracedThread->ptraceStopPending) {
        testFail("waitpid(tid) did not consume ptrace stop");
    }
    if (!parent->getThreadById(tracedThread->id)) {
        testFail("waitpid(tid) reaped ptrace-stopped thread");
    }
    parent->deleteThread(tracedThread);

    KThread* stepThread = parent->createThread();
    stepThread->clone(thread);
    stepThread->cpu->reg[4].u32 = 4096;
    stepThread->ptraceStopPending = true;
    context.memory->writed(STATUS_ADDRESS, 0);
    expectWaitResult("waitpid(tid) reports ptrace stop before singlestep", KSystem::waitpid(thread, stepThread->id, STATUS_ADDRESS, 0), stepThread->id);
    expectWaitResult("waitpid(tid) writes initial ptrace SIGSTOP status", context.memory->readd(STATUS_ADDRESS), (K_SIGSTOP << 8) | 0x7f);

    expectWaitResult("ptrace(PTRACE_SINGLESTEP) returns success", runPtrace(context, K_PTRACE_SINGLESTEP, stepThread->id, 0, 0), 0);
    if (!(stepThread->cpu->flags & TF)) {
        testFail("ptrace(PTRACE_SINGLESTEP) did not arm trace flag");
    }

    stepThread->process->sigActions[K_SIGTRAP].handlerAndSigAction = TEST_CODE_ADDRESS + 1;
    stepThread->signalDebugTrap(2, 0x4000);
    context.memory->writed(STATUS_ADDRESS, 0);
    expectWaitResult("waitpid(tid) reports ptrace singlestep trap", KSystem::waitpid(thread, stepThread->id, STATUS_ADDRESS, K_WNOHANG), stepThread->id);
    expectWaitResult("waitpid(tid) writes ptrace SIGTRAP status", context.memory->readd(STATUS_ADDRESS), (K_SIGTRAP << 8) | 0x7f);
    parent->deleteThread(stepThread);

    KThread* hardwareThread = parent->createThread();
    hardwareThread->clone(thread);
    hardwareThread->cpu->reg[4].u32 = 4096;
    expectWaitResult("ptrace(PTRACE_ATTACH) returns success", runPtrace(context, K_PTRACE_ATTACH, hardwareThread->id, 0, 0), 0);
    context.memory->writed(STATUS_ADDRESS, 0);
    expectWaitResult("waitpid(tid) reports ptrace attach stop", KSystem::waitpid(thread, hardwareThread->id, STATUS_ADDRESS, 0), hardwareThread->id);
    expectWaitResult("waitpid(tid) writes attach SIGSTOP status", context.memory->readd(STATUS_ADDRESS), (K_SIGSTOP << 8) | 0x7f);
    expectWaitResult("ptrace(PTRACE_CONT) returns success", runPtrace(context, K_PTRACE_CONT, hardwareThread->id, 0, 0), 0);
    expectWaitResult("ptrace(PTRACE_POKEUSER DR0) returns success", runPtrace(context, K_PTRACE_POKEUSER, hardwareThread->id, I386_DEBUGREG_OFFSET, TEST_CODE_ADDRESS), 0);
    expectWaitResult("ptrace(PTRACE_POKEUSER DR7) returns success", runPtrace(context, K_PTRACE_POKEUSER, hardwareThread->id, I386_DEBUGREG_OFFSET + 7 * 4, 1), 0);

    parent->sigActions[K_SIGTRAP].handlerAndSigAction = TEST_CODE_ADDRESS + 1;
    hardwareThread->signalDebugTrap(4, 1);
    context.memory->writed(STATUS_ADDRESS, 0);
    expectWaitResult("waitpid(tid) reports ptrace hardware breakpoint trap", KSystem::waitpid(thread, hardwareThread->id, STATUS_ADDRESS, K_WNOHANG), hardwareThread->id);
    expectWaitResult("waitpid(tid) writes hardware breakpoint SIGTRAP status", context.memory->readd(STATUS_ADDRESS), (K_SIGTRAP << 8) | 0x7f);
    if (hardwareThread->inSignal) {
        testFail("ptrace hardware breakpoint trap used the in-process SIGTRAP handler");
    }
    parent->deleteThread(hardwareThread);

    KThread* softwareBreakpointThread = parent->createThread();
    softwareBreakpointThread->clone(thread);
    softwareBreakpointThread->cpu->reg[4].u32 = 4096;
    softwareBreakpointThread->cpu->eip.u32 = TEST_CODE_ADDRESS;
    expectWaitResult("ptrace(PTRACE_ATTACH) for software breakpoint returns success", runPtrace(context, K_PTRACE_ATTACH, softwareBreakpointThread->id, 0, 0), 0);
    expectWaitResult("waitpid(tid) reports software breakpoint attach stop", KSystem::waitpid(thread, softwareBreakpointThread->id, STATUS_ADDRESS, 0), softwareBreakpointThread->id);
    expectWaitResult("ptrace(PTRACE_CONT) before software breakpoint returns success", runPtrace(context, K_PTRACE_CONT, softwareBreakpointThread->id, 0, 0), 0);
    parent->sigActions[K_SIGTRAP].handlerAndSigAction = TEST_CODE_ADDRESS + 0x100;
    softwareBreakpointThread->cpu->eip.u32++;
    softwareBreakpointThread->signalTrap();
    context.memory->writed(STATUS_ADDRESS, 0);
    expectWaitResult("waitpid(tid) reports ptrace software breakpoint trap", KSystem::waitpid(thread, softwareBreakpointThread->id, STATUS_ADDRESS, K_WNOHANG), softwareBreakpointThread->id);
    expectWaitResult("waitpid(tid) writes software breakpoint SIGTRAP status", context.memory->readd(STATUS_ADDRESS), (K_SIGTRAP << 8) | 0x7f);
    if (softwareBreakpointThread->inSignal) {
        testFail("ptrace software breakpoint trap used the in-process SIGTRAP handler");
    }
    if (softwareBreakpointThread->cpu->eip.u32 != TEST_CODE_ADDRESS + 1) {
        testFail("ptrace software breakpoint did not leave eip after int3");
    }
    parent->deleteThread(softwareBreakpointThread);

    KThread* attachedTraceeThread = nullptr;
    KProcessPtr attachedTracee = createClonedThreadProcess(parent, thread, parent->id + 0x2000, &attachedTraceeThread);
    expectWaitResult("ptrace(PTRACE_ATTACH) for non-child tracee returns success", runPtrace(context, K_PTRACE_ATTACH, attachedTraceeThread->id, 0, 0), 0);
    KThread* wrongWaiterThread = nullptr;
    KProcessPtr wrongWaiterProcess = createClonedThreadProcess(parent, thread, parent->id + 0x3000, &wrongWaiterThread);
    expectWaitResult("non-tracer waitpid(tid) rejects ptrace stop", KSystem::waitpid(wrongWaiterThread, attachedTraceeThread->id, 0, K_WNOHANG), (U32)-K_ECHILD);
    if (!attachedTraceeThread->ptraceStopPending) {
        testFail("non-tracer waitpid(tid) consumed ptrace stop");
    }
    context.memory->writed(STATUS_ADDRESS, 0);
    expectWaitResult("waitpid(-1) reports attached non-child ptrace stop", KSystem::waitpid(thread, -1, STATUS_ADDRESS, K_WNOHANG), attachedTraceeThread->id);
    expectWaitResult("waitpid(-1) writes attached tracee SIGSTOP status", context.memory->readd(STATUS_ADDRESS), (K_SIGSTOP << 8) | 0x7f);
    expectWaitResult("ptrace(PTRACE_DETACH) for non-child tracee returns success", runPtrace(context, K_PTRACE_DETACH, attachedTraceeThread->id, 0, 0), 0);
    wrongWaiterProcess->deleteThread(wrongWaiterThread);
    attachedTracee->deleteThread(attachedTraceeThread);

    KThread* exitingTraceeThread = nullptr;
    KProcessPtr exitingTracee = createClonedThreadProcess(parent, thread, parent->id + 0x4000, &exitingTraceeThread);
    U32 exitingTraceeThreadId = exitingTraceeThread->id;
    expectWaitResult("ptrace(PTRACE_ATTACH) for exiting non-child tracee returns success", runPtrace(context, K_PTRACE_ATTACH, exitingTraceeThreadId, 0, 0), 0);
    expectWaitResult("waitpid(tid) reports exiting tracee attach stop", KSystem::waitpid(thread, exitingTraceeThreadId, STATUS_ADDRESS, 0), exitingTraceeThreadId);
    expectWaitResult("ptrace(PTRACE_CONT) for exiting non-child tracee returns success", runPtrace(context, K_PTRACE_CONT, exitingTraceeThreadId, 0, 0), 0);
    exitingTracee->terminated = true;
    exitingTracee->exitCode = 9;
    context.memory->writed(STATUS_ADDRESS, 0);
    expectWaitResult("waitpid(tid) reports terminated non-child ptrace tracee", KSystem::waitpid(thread, exitingTraceeThreadId, STATUS_ADDRESS, K_WNOHANG), exitingTraceeThreadId);
    expectWaitResult("waitpid(tid) writes terminated ptrace tracee exit status", context.memory->readd(STATUS_ADDRESS), 9 << 8);
    if (KSystem::getProcess(exitingTracee->id)) {
        testFail("waitpid(tid) left terminated ptrace tracee in process table");
        eraseIfPresent(exitingTracee->id);
    }
    exitingTracee->deleteThread(exitingTraceeThread);

#ifndef BOXEDWINE_MULTI_THREADED
    KThread* stoppedThread = parent->createThread();
    stoppedThread->clone(thread);
    stoppedThread->cpu->eip.u32 = 0;
    context.memory->writeb(TEST_CODE_ADDRESS, 0x90);
    context.memory->writeb(TEST_CODE_ADDRESS + 1, 0xcd);
    context.memory->writeb(TEST_CODE_ADDRESS + 2, 0x97);
    context.memory->clearOpCache();
    stoppedThread->setPtraceStop(K_SIGSTOP);
    runThreadSlice(stoppedThread);
    if (stoppedThread->cpu->eip.u32 != 0) {
        testFail("ptrace-stopped thread executed in single-thread scheduler");
    }
    stoppedThread->resumeFromPtraceStop();
    runThreadSlice(stoppedThread);
    if (stoppedThread->cpu->eip.u32 == 0) {
        testFail("ptrace-resumed thread did not execute in single-thread scheduler");
    }
    parent->deleteThread(stoppedThread);
#endif

    parent->sigActions[K_SIGTRAP] = oldSigTrap;
    parent->groupId = oldGroupId;
}

void testProcessSignalWakesSigwaitMask() {
    TestContext& context = testContext();
    KThread* thread = context.thread;
    KProcessPtr process = context.process;
    const U64 signalBit = 1ULL << (K_SIGUSR1 - 1);
    U64 oldSigMask = thread->sigMask;
    U64 oldSigWaitMask = thread->sigWaitMask;
    U64 oldFoundWaitSignal = thread->foundWaitSignal;
    U64 oldProcessPendingSignals = process->pendingSignals;

    thread->sigMask = signalBit;
    thread->sigWaitMask = signalBit;
    thread->foundWaitSignal = 0;
    process->pendingSignals &= ~signalBit;

    expectWaitResult("process signal to sigwait mask", process->signal(K_SIGUSR1), 0);
    expectWaitResult("process signal found sigwait signal", (U32)thread->foundWaitSignal, K_SIGUSR1);
    expectSignalBitClear("process signal to sigwait mask", process->pendingSignals, K_SIGUSR1);

    thread->sigMask = oldSigMask;
    thread->sigWaitMask = oldSigWaitMask;
    thread->foundWaitSignal = oldFoundWaitSignal;
    process->pendingSignals = oldProcessPendingSignals;
}

void testSigsuspendRestoresMaskAndReturnsEintr() {
    constexpr U32 stackTop = 0x70000000;
    constexpr U32 maskAddress = TEST_HEAP_ADDRESS;
    constexpr U64 usr1 = 1ULL << (K_SIGUSR1 - 1);
    constexpr U64 usr2 = 1ULL << (K_SIGUSR2 - 1);
    const U64 originalMasks[] = {0, usr1, usr1 | (1ULL << 63)};
    ScopedTestProcess fixture;
    const KProcessPtr& process = fixture.process;
    KMemory* memory = fixture.memory;
    KThread* thread = fixture.thread;
    CPU* cpu = thread->cpu;
    memory->mmap(thread, stackTop - K_PAGE_SIZE, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE, K_MAP_FIXED | K_MAP_PRIVATE, -1, 0);
    memory->mmap(thread, maskAddress, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE, K_MAP_FIXED | K_MAP_PRIVATE, -1, 0);
    memory->mmap(thread, TEST_CODE_ADDRESS, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE | K_PROT_EXEC, K_MAP_FIXED | K_MAP_PRIVATE, -1, 0);
    memory->memset(TEST_CODE_ADDRESS, 0x90, K_PAGE_SIZE);
    process->sigActions[K_SIGUSR1].handlerAndSigAction = TEST_CODE_ADDRESS + 0x100;
    process->sigActions[K_SIGUSR1].flags = K_SA_RESTART;
    process->sigActions[K_SIGUSR1].mask = usr2;
    process->sigActions[K_SIGUSR2].handlerAndSigAction = TEST_CODE_ADDRESS + 0x200;
    process->sigActions[K_SIGUSR2].flags = K_SA_RESTART;
    auto returnFromHandler = [&]() {
        expectWaitResult("sigsuspend signal return address", cpu->pop32(), SIG_RETURN_ADDRESS);
        onExitSignal(cpu, nullptr);
        cpu->nextOp = nullptr;
    };
    for (U64 original : originalMasks) {
        cpu->reg[4].u32 = stackTop;
        cpu->eip.u32 = TEST_CODE_ADDRESS;
        thread->sigMask = original;
        memory->writeq(maskAddress, 0);
        thread->queuePendingSignal(K_SIGUSR1);
        expectWaitResult("sigsuspend pending signal", thread->sigsuspend(maskAddress, 8, 2), -K_CONTINUE);
        expectWaitResult("sigsuspend handler", cpu->eip.u32, TEST_CODE_ADDRESS + 0x100);
        thread->sigprocmask(K_SIG_SETMASK, 0, maskAddress + 8, 8);
        if (memory->readq(maskAddress + 8) != (usr1 | usr2)) testFail("handler mask did not include the temporary mask and blocked signals");

        // A second suspension inside the first handler must not overwrite its
        // saved mask or return address. Both syscalls ignore SA_RESTART.
        thread->queuePendingSignal(K_SIGUSR2);
        expectWaitResult("nested sigsuspend", thread->sigsuspend(maskAddress, 8, 2), -K_CONTINUE);
        expectWaitResult("nested sigsuspend handler", cpu->eip.u32, TEST_CODE_ADDRESS + 0x200);
        returnFromHandler();
        expectWaitResult("nested sigsuspend return", cpu->reg[0].u32, -K_EINTR);
        expectWaitResult("nested sigsuspend eip", cpu->eip.u32, TEST_CODE_ADDRESS + 0x102);
        if (thread->inSigMask != (usr1 | usr2)) testFail("nested sigsuspend lost handler mask");
        returnFromHandler();
        expectWaitResult("sigsuspend return", cpu->reg[0].u32, -K_EINTR);
        expectWaitResult("sigsuspend eip", cpu->eip.u32, TEST_CODE_ADDRESS + 2);
        if (thread->sigMask != original || thread->sigsuspendActive) testFail("sigsuspend did not restore the full original mask");
        expectWaitResult("sigsuspend invalid size", thread->sigsuspend(maskAddress, 6, 2), -K_EINVAL);
        if (thread->sigMask != original || thread->sigsuspendActive) testFail("invalid sigsuspend changed signal state");
    }
}

void testSignalMaskInheritanceAndExec() {
    constexpr U32 stackTop = 0x70000000;
    constexpr U32 data = TEST_HEAP_ADDRESS;
    constexpr U64 initial = (1ULL << (K_SIGPIPE - 1)) | (1ULL << 63);
    constexpr U64 added = 1ULL << (K_SIGUSR2 - 1);
    ScopedTestProcess fixture;
    const KProcessPtr& process = fixture.process;
    KThread* parent = fixture.thread;
    KMemory* memory = fixture.memory;
    memory->mmap(parent, stackTop - K_PAGE_SIZE, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE, K_MAP_FIXED | K_MAP_PRIVATE, -1, 0);
    memory->mmap(parent, data, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE, K_MAP_FIXED | K_MAP_PRIVATE, -1, 0);
    memory->mmap(parent, TEST_CODE_ADDRESS, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE | K_PROT_EXEC, K_MAP_FIXED | K_MAP_PRIVATE, -1, 0);
    memory->memset(TEST_CODE_ADDRESS, 0x90, K_PAGE_SIZE);
    process->sigActions[K_SIGUSR1].handlerAndSigAction = TEST_CODE_ADDRESS + 0x100;
    process->sigActions[K_SIGALRM].handlerAndSigAction = TEST_CODE_ADDRESS + 0x200;
    auto checkMask = [&](KThread* thread, U64 expected) {
        thread->sigprocmask(K_SIG_SETMASK, 0, data, 8);
        if (thread->memory->readq(data) != expected) {
            testFail("inherited signal mask expected %llx, got %llx", expected, thread->memory->readq(data));
        }
    };
    auto returnFromHandler = [&](KThread* thread) {
        ChangeThread childCurrent(thread);
        expectWaitResult("cloned signal return address", thread->cpu->pop32(), SIG_RETURN_ADDRESS);
        onExitSignal(thread->cpu, nullptr);
        thread->cpu->nextOp = nullptr;
    };
    for (U32 depth = 0; depth <= 2; ++depth) {
        parent->cpu->reg[4].u32 = stackTop;
        parent->cpu->eip.u32 = TEST_CODE_ADDRESS;
        parent->sigMask = initial;
        parent->inSigMask = 0;
        parent->inSignal = 0;
        if (depth >= 1) parent->runSignal(K_SIGUSR1, 0, 0);
        if (depth >= 2) parent->runSignal(K_SIGALRM, 0, 0);
#ifndef BOXEDWINE_MULTI_THREADED
        // These handlers are inspected and returned from by the host test.
        // Only the real clone child below should execute guest instructions.
        unscheduleThread(parent);
#endif
        memory->writeq(data, added);
        parent->sigprocmask(K_SIG_BLOCK, data, 0, 8);
        const U64 active = initial | added | (depth >= 1 ? 1ULL << (K_SIGUSR1 - 1) : 0)
            | (depth >= 2 ? 1ULL << (K_SIGALRM - 1) : 0);

        // fork must preserve the active mask AND be able to return through
        // the copied signal frames. A fresh-stack thread must only inherit
        // the active mask; exercise the actual clone syscall path below.
        KThread* child = process->createThread();
        child->clone(parent);
        checkMask(child, active);
        expectWaitResult("fork preserves signal nesting", child->inSignal, depth);
        for (U32 i = 0; i < depth; ++i) returnFromHandler(child);
        checkMask(child, depth ? initial : active);
        expectWaitResult("fork signal nesting restored", child->inSignal, 0);
        child->clone(parent, false);
        checkMask(child, active);
        expectWaitResult("new stack has no signal frames", child->inSignal, 0);
        child->clone(parent);
        child->reset();
        checkMask(child, active);
        expectWaitResult("exec discards signal frames", child->inSignal, 0);
        process->deleteThread(child);

        // Child queries its mask and exits. No libc or Wine startup can
        // correct the inherited value before this observation.
        U32 code = TEST_CODE_ADDRESS + 0x300;
        auto byte = [&](U8 value) { memory->writeb(code++, value); };
        auto imm = [&](U8 opcode, U32 value) { byte(opcode); memory->writed(code, value); code += 4; };
        imm(0xb8, 175); // rt_sigprocmask
        imm(0xbb, K_SIG_SETMASK);
        imm(0xb9, 0);
        imm(0xba, data + 16);
        imm(0xbe, 8);
        byte(0xcd); byte(0x80);
        imm(0xb8, 1); imm(0xbb, 0); byte(0xcd); byte(0x80); // exit
        memory->writeq(data + 16, 0);
        memory->memset(data + 32, 0, 16); // no TLS descriptor
        memory->writed(data + 0x800 + 8, TEST_CODE_ADDRESS + 0x300);
        U32 tid = process->clone(parent, 0x3d0f00, data + 0x800, data + 64, data + 32, data + 64);
        for (U32 wait = 0; process->getThreadCount() > 1 && wait < 5000; ++wait) {
#ifdef BOXEDWINE_MULTI_THREADED
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
#else
            runSlice();
#endif
        }
        if (process->getThreadCount() != 1) {
            testFail("signal-mask child did not exit");
            terminateOtherThread(process, tid);
        } else if (memory->readq(data + 16) != active) {
            testFail("clone syscall lost active signal mask: expected %llx, got %llx", active, memory->readq(data + 16));
        }
        for (U32 i = 0; i < depth; ++i) returnFromHandler(parent);
    }
}

void testBlockedThreadSignalStartsHandler() {
#ifdef BOXEDWINE_MULTI_THREADED
    TestContext& context = testContext();
    KProcessPtr process = context.process;
    KThread* thread = context.thread;
    KThread* target = process->createThread();
    KSigAction oldSigInt = process->sigActions[K_SIGINT];
    const U32 signalHandler = TEST_CODE_ADDRESS + 0x300;
    const U64 signalBit = 1ULL << (K_SIGINT - 1);

    target->clone(thread);
    target->cpu->reg[4].u32 = 32 * K_PAGE_SIZE;
    target->pendingSignals &= ~signalBit;
    target->sigMask &= ~signalBit;
    target->startSignal = false;
    target->cpu->eip.u32 = TEST_CODE_ADDRESS;
    process->sigActions[K_SIGINT].handlerAndSigAction = signalHandler;
    process->sigActions[K_SIGINT].flags = 0;

    {
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(target->waitingCondSync);
        target->waitingCond = std::make_shared<BoxedWineCondition>(B("testBlockedThreadSignalStartsHandler"));
    }

    expectWaitResult("signal blocked thread", target->signal(K_SIGINT, false), 0);
    if (!target->startSignal) {
        testFail("signal blocked thread did not request wait interruption");
    }
    expectSignalBitSet("signal blocked thread", target->pendingSignals, K_SIGINT);
    expectWaitResult("signal blocked thread eip before resume", target->cpu->eip.u32, TEST_CODE_ADDRESS);

    {
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(target->waitingCondSync);
        target->waitingCond = nullptr;
    }
    target->startSignal = false;
    if (!target->runSignals()) {
        testFail("resumed blocked thread did not run pending signal");
    }
    expectSignalBitClear("resumed blocked thread", target->pendingSignals, K_SIGINT);
    expectWaitResult("resumed blocked thread handler eip", target->cpu->eip.u32, signalHandler);

    process->sigActions[K_SIGINT] = oldSigInt;
    process->deleteThread(target);
#endif
}

void testBlockedThreadSigquitStartsHandlerImmediately() {
#ifdef BOXEDWINE_MULTI_THREADED
    TestContext& context = testContext();
    KProcessPtr process = context.process;
    KThread* thread = context.thread;
    KThread* target = process->createThread();
    KSigAction oldSigQuit = process->sigActions[K_SIGQUIT];
    const U32 signalHandler = TEST_CODE_ADDRESS + 0x340;
    const U64 sigquitBit = 1ULL << (K_SIGQUIT - 1);
    const U64 sigioBit = 1ULL << (K_SIGIO - 1);

    target->clone(thread);
    target->cpu->reg[4].u32 = 32 * K_PAGE_SIZE;
    target->pendingSignals &= ~sigquitBit;
    target->sigMask &= ~sigquitBit;
    target->sigMask |= sigioBit;
    target->startSignal = false;
    target->cpu->eip.u32 = TEST_CODE_ADDRESS;
    process->sigActions[K_SIGQUIT].handlerAndSigAction = signalHandler;
    process->sigActions[K_SIGQUIT].flags = 0;

    {
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(target->waitingCondSync);
        target->waitingCond = std::make_shared<BoxedWineCondition>(B("testBlockedThreadSigquitStartsHandlerImmediately"));
    }

    expectWaitResult("SIGQUIT blocked thread", target->signal(K_SIGQUIT, false), 0);
    if (!target->startSignal) {
        testFail("SIGQUIT blocked thread did not request wait interruption");
    }
    expectSignalBitClear("SIGQUIT blocked thread", target->pendingSignals, K_SIGQUIT);
    expectWaitResult("SIGQUIT blocked thread handler eip", target->cpu->eip.u32, signalHandler);

    {
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(target->waitingCondSync);
        target->waitingCond = nullptr;
    }
    target->startSignal = false;
    target->pendingSignals &= ~sigquitBit;
    process->sigActions[K_SIGQUIT] = oldSigQuit;
    process->deleteThread(target);
#endif
}

void testMemoryThreadCleanupUsesMemoryMutex() {
#ifdef BOXEDWINE_MULTI_THREADED
    TestContext& context = testContext();
    std::atomic<bool> started(false);
    std::atomic<bool> finished(false);

    std::unique_lock<std::recursive_mutex> memoryLock(context.memory->mutex);
    std::thread worker([&]() {
        started.store(true, std::memory_order_release);
        context.memory->threadCleanup(context.thread->id);
        finished.store(true, std::memory_order_release);
    });

    for (U32 i = 0; i < 100 && !started.load(std::memory_order_acquire); i++) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    if (finished.load(std::memory_order_acquire)) {
        testFail("KMemory::threadCleanup ran while KMemory::mutex was held");
    }
    memoryLock.unlock();
    worker.join();
#endif
}

void testPtraceResumeCannotLoseWakeup() {
#ifdef BOXEDWINE_MULTI_THREADED
    KProcessPtr process = KProcess::create();
    process->memory = KMemory::create(process.get());
    KThread* thread = process->createThread();
    U32 processId = process->id;
    std::atomic<bool> waiterStarted(false);
    std::atomic<bool> waiterFinished(false);
    std::atomic<bool> resumeFinished(false);

    thread->setPtraceStop(K_SIGSTOP);
    BOXEDWINE_MUTEX_LOCK(thread->waitingCondSync);
    std::thread waiter([&]() {
        KThread::setCurrentThread(thread);
        waiterStarted.store(true, std::memory_order_release);
        thread->waitForPtraceResume();
        waiterFinished.store(true, std::memory_order_release);
        KThread::setCurrentThread(nullptr);
    });

    bool waiterHasPtraceLock = false;
    for (U32 i = 0; i < 1000; i++) {
        if (waiterStarted.load(std::memory_order_acquire) && !thread->ptraceCond->m.try_lock()) {
            waiterHasPtraceLock = true;
            break;
        }
        if (waiterStarted.load(std::memory_order_acquire)) {
            thread->ptraceCond->m.unlock();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    if (!waiterHasPtraceLock) {
        testFail("ptrace waiter did not enter its condition critical section");
    }

    std::thread resumer([&]() {
        thread->resumeFromPtraceStop();
        resumeFinished.store(true, std::memory_order_release);
    });
    for (U32 i = 0; i < 100 && !resumeFinished.load(std::memory_order_acquire); i++) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    bool resumeBypassedWaiter = resumeFinished.load(std::memory_order_acquire);
    if (resumeBypassedWaiter) {
        testFail("ptrace resume bypassed the waiter condition critical section");
    }

    BOXEDWINE_MUTEX_UNLOCK(thread->waitingCondSync);
    resumer.join();

    if (resumeBypassedWaiter) {
        bool waiterRegistered = false;
        for (U32 i = 0; i < 1000; i++) {
            {
                BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(thread->waitingCondSync);
                waiterRegistered = thread->waitingCond == thread->ptraceCond;
            }
            if (waiterRegistered || waiterFinished.load(std::memory_order_acquire)) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        thread->resumeFromPtraceStop();
    }

    waiter.join();
    process->deleteThread(thread);
    KSystem::eraseProcess(processId);
#endif
}

void testLastThreadDeletionRetainsMemoryWrapper() {
    TestContext& context = testContext();
    KProcessPtr process = KProcess::create();
    process->memory = KMemory::create(process.get());
    KMemory* memory = process->memory;
    KThread* thread = process->createThread();
    U32 processId = process->id;

    KThread::setCurrentThread(thread);
    thread->cleanup();
    process->deleteThread(thread);
    KThread::setCurrentThread(context.thread);

    if (process->memory != memory) {
        testFail("last thread deletion released the KMemory wrapper before process destruction");
    }

    KSystem::eraseProcess(processId);
    process = nullptr;
}

void testExitGroupPublishesStatusAfterCleanup() {
    TestContext& context = testContext();
    KProcessPtr child = createWaitChild(context.process, context.process->groupId, false);
    child->memory = KMemory::create(child.get());
    KThread* childThread = child->createThread();
    const U32 childId = child->id;
    const U64 signalBit = 1ULL << (K_SIGCHLD - 1);
    KSigAction oldAction = context.process->sigActions[K_SIGCHLD];
    U64 oldMask = context.thread->sigMask;
    U64 oldPending = context.process->pendingSignals;
    U64 oldThreadPending = context.thread->pendingSignals;
    context.process->sigActions[K_SIGCHLD].handlerAndSigAction = TEST_CODE_ADDRESS;
    context.thread->sigMask |= signalBit;
    context.process->pendingSignals &= ~signalBit;
    context.thread->pendingSignals &= ~signalBit;
    bool reachedCleanup = false;
    bool notifiedBeforeCleanup = false;
    U32 reapedDuringCleanup = 0;
    U32 statusDuringCleanup = 0;
    child->setTestBeforeCleanupProcessHook([&]() {
        reachedCleanup = true;
        U32 queued[K_SIG_INFO_SIZE] = {};
        notifiedBeforeCleanup = context.process->pendingSignalQueue.peek(K_SIGCHLD, queued) && queued[3] == childId;
        // Reproduce a parent's nonblocking wait at the exact publication gap,
        // without relying on host scheduling or making cleanup artificially slow.
        KThread::setCurrentThread(context.thread);
        context.memory->writed(STATUS_ADDRESS, 0xdeadbeef);
        reapedDuringCleanup = KSystem::waitpid(context.thread, childId, STATUS_ADDRESS, K_WNOHANG);
        statusDuringCleanup = context.memory->readd(STATUS_ADDRESS);
        KThread::setCurrentThread(childThread);
    });

    KThread::setCurrentThread(childThread);
    child->exitgroup(childThread, 7);
    KThread::setCurrentThread(context.thread);
    child->setTestBeforeCleanupProcessHook({});
    U32 reapedAfterCleanup = KSystem::waitpid(context.thread, childId, STATUS_ADDRESS, K_WNOHANG);
    U32 finalStatus = context.memory->readd(STATUS_ADDRESS);
    U32 childInfo[K_SIG_INFO_SIZE] = {};
    {
        // Take the queued SIGCHLD so that it does not outlive the test.
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(context.process->pendingSignalsMutex);
        context.process->pendingSignalQueue.take(context.process->pendingSignals, K_SIGCHLD, childInfo);
    }
    U32 notifiedChild = childInfo[3];
    U32 notifiedStatus = childInfo[5];
    child->deleteThread(childThread);
    eraseIfPresent(childId);
    context.process->sigActions[K_SIGCHLD] = oldAction;
    context.process->pendingSignals = oldPending;
    context.thread->pendingSignals = oldThreadPending;
    context.thread->sigMask = oldMask;

    if (!reachedCleanup || notifiedBeforeCleanup) {
        testFail("exit_group notified the parent before process cleanup completed");
    }
    expectWaitResult("wait during exit_group cleanup", reapedDuringCleanup, 0);
    expectWaitResult("wait during cleanup leaves status untouched", statusDuringCleanup, 0xdeadbeef);
    expectWaitResult("wait after exit_group cleanup", reapedAfterCleanup, childId);
    expectWaitResult("wait after cleanup reports final exit status", finalStatus, 7 << 8);
    expectWaitResult("SIGCHLD reports child after cleanup", notifiedChild, childId);
    expectWaitResult("SIGCHLD reports final exit status", notifiedStatus, 7);
}

static std::function<void(CPU*)> threadStartTestEntry;

void testWaitPidPublicationLockOrder() {
#ifdef BOXEDWINE_MULTI_THREADED
    TestContext& context = testContext();
    std::shared_ptr<FsNode> previousProc = KSystem::procNode;
    KSystem::setProcNode(Fs::createFileNode(B("/proc"), B(""), B(""), true, nullptr));
    bool heldProcessTableWhileWaiting = false;
    for (bool traced : {false, true}) {
        KProcessPtr child = createWaitChild(context.process, context.process->groupId, true, 7);
        if (traced) {
            child->ptraceTracerProcessId = context.process->id;
            child->ptraceTraceeThreadId = child->id;
        }
        std::promise<void> started;
        U32 result = 0;
        std::thread waiter;
        {
            // Keep the outer publication lock unavailable. A reaper must not
            // take processesCond first: publishers acquire them in that order.
            std::unique_lock<std::recursive_mutex> publication(KSystem::processPublicationMutex);
            waiter = std::thread([&]() {
                KThread::setCurrentThread(context.thread);
                started.set_value();
                result = KSystem::waitpid(context.thread, child->id, 0, K_WNOHANG);
                KThread::setCurrentThread(nullptr);
            });
            started.get_future().wait();
            for (U32 attempt = 0; attempt < 100; ++attempt) {
                if (KSystem::processesCond->m.try_lock()) {
                    KSystem::processesCond->m.unlock();
                } else {
                    heldProcessTableWhileWaiting = true;
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
        waiter.join();
        expectWaitResult("reap under publication contention", result, child->id);
    }
    KProcessPtr runningChild = createWaitChild(context.process, context.process->groupId, false);
    U32 waitedResult = 0;
    std::thread sleeper([&]() {
        KThread::setCurrentThread(context.thread);
        waitedResult = KSystem::waitpid(context.thread, runningChild->id, 0, 0);
        KThread::setCurrentThread(nullptr);
    });
    bool asleep = false;
    for (U32 attempt = 0; attempt < 1000 && !asleep; ++attempt) {
        {
            BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(context.thread->waitingCondSync);
            asleep = context.thread->waitingCond == KSystem::processesCond;
        }
        if (!asleep) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    bool publicationAvailable = KSystem::processPublicationMutex.try_lock();
    if (publicationAvailable) {
        KSystem::processPublicationMutex.unlock();
    }
    {
        BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(KSystem::processesCond);
        runningChild->terminated = true;
        KSystem::wakeThreadsWaitingOnProcessStateChanged();
    }
    sleeper.join();
    expectWaitResult("blocking wait resumes after child exit", waitedResult, runningChild->id);
    KSystem::setProcNode(previousProc);
    if (!asleep || !publicationAvailable) {
        testFail("blocking waitpid prevented process publication while asleep");
    }
    if (heldProcessTableWhileWaiting) {
        testFail("waitpid held the process-table lock while waiting for process publication");
    }
#endif
}

void testCpuCountConfiguration() {
    // Host discovery can happen before application arguments are applied.
    // Reconfiguring an application must refresh the guest view, not the host cache.
    U32 hostCount = Platform::getCpuCount();
#ifdef BOXEDWINE_MULTI_THREADED
    U32 previousCount = KSystem::getCpuAffinityCountForApp();
    TestContext& context = testContext();
    U32 maskBytes = ((hostCount + 31) / 32) * sizeof(U32);
    bool passed = hostCount != 0;
    for (U32 requested : {0u, 1u, 2u, 0xffffffffu, 1u, 0u}) {
        KSystem::setCpuAffinityCountForApp(requested);
        U32 expected = requested && requested < hostCount ? requested : hostCount;
        passed &= Platform::getCpuCount() == hostCount;
        passed &= KSystem::getCpuCount() == expected;

        context.memory->memset(STATUS_ADDRESS, 0xff, maskBytes);
        context.cpu->reg[0].u32 = 242; // sched_getaffinity
        context.cpu->reg[3].u32 = 0; // current thread
        context.cpu->reg[1].u32 = maskBytes;
        context.cpu->reg[2].u32 = STATUS_ADDRESS;
        context.cpu->eip.u32 = 0;
        ksyscall(context.cpu, 2);
        passed &= context.cpu->reg[0].u32 == ((expected + 31) / 32) * sizeof(U32);
        for (U32 bit = 0; bit < maskBytes * 8; ++bit) {
            bool set = (context.memory->readb(STATUS_ADDRESS + bit / 8) & (1u << (bit % 8))) != 0;
            passed &= set == (bit < expected);
        }
    }
    KSystem::setCpuAffinityCountForApp(previousCount);
    if (!passed) {
        testFail("CPU count cache or guest affinity mask was stale after reconfiguration");
    }
#else
    if (hostCount != 1 || KSystem::getCpuCount() != 1) {
        testFail("single-threaded builds must report one CPU");
    }
#endif
}

void testNativeThreadAffinity() {
#if defined(BOXEDWINE_MULTI_THREADED) && defined(__linux__) && !defined(__EMSCRIPTEN__)
    cpu_set_t available;
    if (sched_getaffinity(getpid(), sizeof(available), &available)) {
        testFail("could not read the test process CPU mask");
    }
    U32 previousCount = KSystem::getCpuAffinityCountForApp();
    KSystem::setCpuAffinityCountForApp(1);
    KProcessPtr process = KProcess::create();
    process->memory = KMemory::create(process.get());
    KThread* child = process->createThread();
    std::promise<void> release;
    auto ready = release.get_future().share();
    threadStartTestEntry = [&](CPU*) { ready.wait(); };
    S32 result = platformStartThread(child, [](void* arg) -> void* {
        threadStartTestEntry(static_cast<CPU*>(arg));
        return nullptr;
    });
    bool passed = result == 0;
    if (!result) {
        auto handle = ((std::thread*)child->cpu->nativeHandle)->native_handle();
        auto checkMask = [&](U32 count) {
            cpu_set_t actual, expected = available;
            if (count) {
                CPU_ZERO(&expected);
                U32 selected = 0;
                for (U32 i = 0; i < CPU_SETSIZE && selected < count; ++i) {
                    if (CPU_ISSET(i, &available)) {
                        CPU_SET(i, &expected);
                        ++selected;
                    }
                }
            }
            return pthread_getaffinity_np(handle, sizeof(actual), &actual) == 0 &&
                CPU_EQUAL(&expected, &actual);
        };
        // Must already be pinned before entering guest code. Run this test
        // under taskset as well, to catch assumptions that CPU 0 is available.
        passed &= checkMask(1);
        Platform::setCpuAffinityForThread(child, 0);
        passed &= checkMask(0); // Reset restores a nonempty, complete host mask.
        Platform::setCpuAffinityForThread(child, 2);
        passed &= checkMask(2);
        Platform::setCpuAffinityForThread(child, CPU_SETSIZE);
        passed &= checkMask(0); // Oversized requests clamp to allowed CPUs.
        release.set_value();
        platformJoinThread(child);
    }
    threadStartTestEntry = {};
    KSystem::setCpuAffinityCountForApp(previousCount);
    process->deleteThread(child);
    KSystem::eraseProcess(process->id);
    if (!passed) {
        testFail("native thread affinity did not match the requested allowed CPUs");
    }
#elif defined(BOXEDWINE_MULTI_THREADED) && defined(BOXEDWINE_MSVC)
    DWORD_PTR available = 0, systemMask = 0;
    if (!GetProcessAffinityMask(GetCurrentProcess(), &available, &systemMask) || !available) {
        testFail("could not read the test process CPU mask");
        return;
    }
    GROUP_AFFINITY launcherAffinity = {};
    if (!GetThreadGroupAffinity(GetCurrentThread(), &launcherAffinity)) {
        testFail("could not read the launcher CPU mask");
        return;
    }
    auto expectedMask = [&](U32 count) {
        DWORD_PTR mask = count ? 0 : available;
        U32 selected = 0;
        for (U32 i = 0; count && i < sizeof(DWORD_PTR) * 8 && selected < count; ++i) {
            DWORD_PTR bit = (DWORD_PTR)1 << i;
            if (available & bit) { mask |= bit; ++selected; }
        }
        return mask;
    };
    auto checkMask = [&](HANDLE handle, U32 count) {
        GROUP_AFFINITY actual = {};
        return GetThreadGroupAffinity(handle, &actual) && actual.Mask == expectedMask(count);
    };
    U32 previousCount = KSystem::getCpuAffinityCountForApp();
    KSystem::setCpuAffinityCountForApp(1);
    KProcessPtr process = KProcess::create();
    process->memory = KMemory::create(process.get());
    KThread* child = process->createThread();
    std::promise<void> release;
    auto ready = release.get_future().share();
    bool selfPassed = false;
    threadStartTestEntry = [&](CPU*) {
        ready.wait();
        KThread::setCurrentThread(child);
        Platform::setCpuAffinityForThread(child, 1);
        selfPassed = checkMask(GetCurrentThread(), 1);
        KThread::setCurrentThread(nullptr);
    };
    S32 result;
    {
        // Initial process launch selects the guest for memory setup before
        // starting its host thread. TLS selection is not host-thread identity.
        ChangeThread selected(child);
        result = platformStartThread(child, [](void* arg) -> void* {
            threadStartTestEntry(static_cast<CPU*>(arg));
            return nullptr;
        });
    }
    GROUP_AFFINITY launcherAfter = {};
    bool launcherUnchanged = GetThreadGroupAffinity(GetCurrentThread(), &launcherAfter) &&
        launcherAfter.Group == launcherAffinity.Group && launcherAfter.Mask == launcherAffinity.Mask;
    // Restore even on failure so a regression cannot pin the unit-test worker.
    bool restored = SetThreadGroupAffinity(GetCurrentThread(), &launcherAffinity, nullptr) != 0;
    bool passed = result == 0 && launcherUnchanged && restored;
    if (!result) {
        HANDLE handle = ((std::thread*)child->cpu->nativeHandle)->native_handle();
        passed &= checkMask(handle, 1);
        for (U32 count : {0u, 2u, 64u}) {
            Platform::setCpuAffinityForThread(child, count);
            passed &= checkMask(handle, count);
        }
        release.set_value();
        platformJoinThread(child);
        passed &= selfPassed;
    }
    threadStartTestEntry = {};
    KSystem::setCpuAffinityCountForApp(previousCount);
    process->deleteThread(child);
    KSystem::eraseProcess(process->id);
    if (!passed) testFail("Windows thread affinity did not match the requested allowed CPUs");
#endif
}

void testThreadStartPublishesHandleBeforeEntry() {
#ifdef BOXEDWINE_MULTI_THREADED
    KProcessPtr process = KProcess::create();
    process->memory = KMemory::create(process.get());
    KThread* child = process->createThread();
    U32 processId = process->id;
    child->cpu->nativeHandle = 0;
    std::promise<void> entered;
    std::future<void> entryReached = entered.get_future();
    U64 observedHandle = 0;
    bool ranBeforePublication = false;
    threadStartTestEntry = [&](CPU* cpu) {
        observedHandle = cpu->nativeHandle;
        entered.set_value();
    };
    platformSetTestBeforeThreadHandlePublishedHook([&]() {
        // A real entry may exit and delete the CPU at this point. Keep it
        // allocated in the negative control while observing the same ordering.
        ranBeforePublication = entryReached.wait_for(std::chrono::milliseconds(100)) == std::future_status::ready;
    });
    S32 result = platformStartThread(child, [](void* arg) -> void* {
        threadStartTestEntry(static_cast<CPU*>(arg));
        return nullptr;
    });
    if (!result) {
        platformJoinThread(child);
    }
    platformSetTestBeforeThreadHandlePublishedHook({});
    threadStartTestEntry = {};
    if (result || ranBeforePublication || !observedHandle) {
        testFail("thread entry ran before native handle publication");
    }
    process->deleteThread(child);
    KSystem::eraseProcess(processId);
#endif
}

void testSigsuspendWakeRetainsConditionsUnderThreadLock() {
#ifdef BOXEDWINE_MULTI_THREADED
    KProcessPtr process = KProcess::create();
    process->memory = KMemory::create(process.get());
    KThread* target = process->createThread();
    target->sigMask = ~0ULL;
    U32 processId = process->id;
    BOXEDWINE_CONDITION condition = target->waitingForSignalToEndCond;
    std::unique_lock<std::mutex> suspension(condition->m);
    std::promise<void> lookupReached;
    std::promise<void> releaseLookup;
    std::future<void> release = releaseLookup.get_future();
    KProcess::setTestBeforeSigsuspendWakeSnapshotHook([&]() {
        lookupReached.set_value();
        release.wait();
    });
    std::thread sender([&]() { process->signal(K_SIGUSR1); });
    lookupReached.get_future().wait();
    std::promise<void> removalStarted;
    std::promise<void> removalFinished;
    std::future<void> removed = removalFinished.get_future();
    std::thread remover([&]() {
        removalStarted.set_value();
        // Keep the allocation alive so a missing list lock fails safely.
        process->removeThread(target);
        removalFinished.set_value();
    });
    removalStarted.get_future().wait();
    bool removedDuringLookup = removed.wait_for(std::chrono::milliseconds(100)) == std::future_status::ready;
    releaseLookup.set_value();
    // The sender must release the list lock before waiting for this condition.
    bool removedBeforeWake = removed.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
    bool retainedCondition = condition.use_count() == 3; // thread, test, snapshot
    suspension.unlock();
    remover.join();
    sender.join();
    KProcess::setTestBeforeSigsuspendWakeSnapshotHook({});
    process->deleteThread(target);
    KSystem::eraseProcess(processId);
    if (removedDuringLookup) {
        testFail("thread removal invalidated the sigsuspend condition snapshot");
    }
    if (!removedBeforeWake || !retainedCondition || condition.use_count() != 1) {
        testFail("sigsuspend wake did not retain conditions independently of the thread list");
    }
#endif
}

void testTerminationPinsThreadDuringLookup() {
#ifdef BOXEDWINE_MULTI_THREADED
    KProcessPtr process = KProcess::create();
    process->memory = KMemory::create(process.get());
    KThread* target = process->createThread();
    U32 processId = process->id;
    U32 threadId = target->id;
    std::promise<void> lookupReached;
    std::promise<void> releaseLookup;
    std::shared_future<void> release = releaseLookup.get_future().share();
    KProcess::setTestBeforeThreadTerminationHook([&]() {
        lookupReached.set_value();
        release.wait();
    });

    std::thread terminator([&]() { terminateOtherThread(process, threadId); });
    lookupReached.get_future().wait();
    std::promise<void> removalStarted;
    std::promise<void> removalFinished;
    std::future<void> removed = removalFinished.get_future();
    std::thread remover([&]() {
        removalStarted.set_value();
        // Removal is the point after which another host thread may delete the
        // object. Keep it allocated here so the negative control is safe.
        process->removeThread(target);
        removalFinished.set_value();
    });
    removalStarted.get_future().wait();
    bool removedDuringLookup = removed.wait_for(std::chrono::milliseconds(100)) == std::future_status::ready;
    releaseLookup.set_value();
    remover.join();
    terminator.join();
    KProcess::setTestBeforeThreadTerminationHook({});
    if (removedDuringLookup) {
        testFail("thread removal invalidated an in-progress termination lookup");
    }
    if (!target->terminating) {
        testFail("termination request was not delivered to the protected thread");
    }
    process->deleteThread(target);
    process->requestThreadTermination(threadId); // Already removed is harmless.
    KSystem::eraseProcess(processId);
#endif
}

#endif
