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

#include "kscheduler.h"
#include "ksignal.h"
#include "../io/fsfilenode.h"
#include "bufferaccess.h"
#include "kstat.h"
#if defined(BOXEDWINE_MULTI_THREADED) && defined(BOXEDWINE_OPENGL)
#include "knativesystem.h"
#endif
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

#if defined(BOXEDWINE_MULTI_THREADED) && (defined(_M_X64) || defined(_M_IX86))
#include <intrin.h>
#define BOXEDWINE_FUTEX_BACKOFF
#endif

static bool signalIsIgnoredByDefault(U32 signal) {
    return signal == K_SIGURG || signal == K_SIGCONT || signal == K_SIGCHLD || signal == K_SIGWINCH;
}

static bool signalShouldInterruptWaitingThread(KThread* thread, U32 signal) {
    KSigAction* action = &thread->process->sigActions[signal];

    if (signal == K_SIGKILL || signal == K_SIGSTOP) {
        return true;
    }
    if (action->handlerAndSigAction == K_SIG_IGN) {
        return false;
    }
    if (action->handlerAndSigAction == K_SIG_DFL && signalIsIgnoredByDefault(signal)) {
        return false;
    }
    return true;
}

// Skip ignored signals, but install only one handler at a time. Its return
// will reconsider the remaining process signals with the restored mask.
static void deliverPendingProcessSignal(KThread* thread) {
    const U32 depth = thread->inSignal;
    while (thread->process->pendingSignals) {
        if (!thread->runSignals() || thread->inSignal != depth) {
            break;
        }
    }
}

thread_local KThread* KThread::runningThread;

KThread::~KThread() {
    memory->threadCleanup(id);
    for (auto& callback : callbacksOnExit) {
        callback(id);
    }
    this->internalCleanup();
    CPU* cpu = this->cpu;
    this->cpu = nullptr;
    delete cpu;
#if defined(BOXEDWINE_MULTI_THREADED) && !defined(__EMSCRIPTEN__)
    if (nativeCpuClock) {
        Platform::closeThreadCpuClock(nativeCpuClock);
    }
#endif
}

void KThread::cleanup() {
#if defined(BOXEDWINE_MULTI_THREADED) && defined(BOXEDWINE_OPENGL)
    // Release the native GL binding on its owning thread before process
    // cleanup can destroy its drawable or another thread deletes the context.
    // An application can exit without explicitly releasing its current context.
    if (currentContext && currentThread() == this) {
        if (auto gl = KNativeSystem::getOpenGL(true)) {
            if (gl->glMakeCurrent(this, nullptr, 0)) {
                currentContext = 0;
                currentDrawable = 0;
                currentReadDrawable = 0;
            }
        }
    }
#endif
    memory->threadCleanup(id);
    internalCleanup();
}

void KThread::internalCleanup() {
    {
        BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(this->waitingForSignalToEndCond);
        BOXEDWINE_CONDITION_SIGNAL_ALL(this->waitingForSignalToEndCond);
    }
    // Linux completes robust-futex cleanup before clearing/waking the child
    // TID. A joining thread may reclaim the exited thread's robust-list/TLS
    // storage as soon as that notification is visible.
    this->exitRobustList();
    this->robustList = 0;
    if (!KSystem::shutingDown && this->clear_child_tid && this->process && memory->canWrite(this->clear_child_tid, 4)) {
        memory->writed(this->clear_child_tid, 0);
        this->futex(this->clear_child_tid, 1, 0xffffffff, 0, 0, 0, false);        
    }
	this->clear_child_tid = 0;
#ifndef BOXEDWINE_MULTI_THREADED
    if (this->waitingCond) {
        BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(*this->waitingCond);
        this->waitThreadNode.remove();
        this->waitingCond = nullptr;
    }
#endif    
    this->clearFutexes();    
    if (this->process) {
        this->process->removeThread(this);
    }
    unscheduleThread(this);
}

void KThread::reset() {
    // exec discards signal frames, but preserves the calling thread's active
    // mask, including changes made inside a handler.
    this->sigMask = this->inSignal ? this->inSigMask : this->sigMask;
    this->inSignal = 0;
    this->inSigMask = 0;
    this->sigsuspendActive = false;
    clockSleepEipCount = 0;
    this->lastPageFaultAddress = 0;
    memory->threadCleanup(id);
    this->clearFutexes();
    this->cpu->reset();
    this->updateDebugTrapActive();
    this->alternateStack = 0;
    this->alternateStackSize = 0;
    this->setupStack();    
}

void KThread::setupStack() {  
    U32 stack = memory->mmap(this, 0, MAX_STACK_SIZE, K_PROT_NONE, K_MAP_ANONYMOUS|K_MAP_PRIVATE, -1, 0);
    // will all by on demand
    memory->mprotect(this, stack + K_PAGE_SIZE, MAX_STACK_SIZE - 2 * K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE);    
    U32 stackPageCount = MAX_STACK_SIZE >> K_PAGE_SHIFT;
    U32 stackPageStart = stack >> K_PAGE_SHIFT;
    this->cpu->reg[4].u32 = (stackPageStart + stackPageCount - 1) << K_PAGE_SHIFT;  
    // Keep the hot top of the stack out of a native page shared with the
    // 4 KiB guard. The allocation and its guest permissions stay unchanged.
    if (ramPageUseLinearMemory() && !std::getenv("BOXEDWINE_ALIGN_STACK_SLOW")) {
        const U32 groupBytes = ramPageLinearMemoryPageCount() * K_PAGE_SIZE;
        this->cpu->reg[4].u32 &= ~(groupBytes - 1);
    }
    // touch the first 16 pages now so that they are ready
    for (int i = 1; i < 17; i++) {
        memory->readd(this->cpu->reg[4].u32 - K_PAGE_SIZE * i);
    }
}

KThread::KThread(U32 id, const KProcessPtr& process) : 
    id(id),
    process(process),
    memory(process->memory),
    ptraceCond(std::make_shared<BoxedWineCondition>(B("KThread::ptraceCond"))),
    waitingForSignalToEndCond(std::make_shared<BoxedWineCondition>(B("KThread::waitingForSignalToEndCond"))),
    sigWaitCond(std::make_shared<BoxedWineCondition>(B("KThread::sigWaitCond"))),
    pollCond(std::make_shared<BoxedWineCondition>(B("KThread::pollCond"))),
#ifndef BOXEDWINE_MULTI_THREADED
    scheduledThreadNode(this),
    waitThreadNode(this),            
#endif
    sleepCond(std::make_shared<BoxedWineCondition>(B("KThread::sleepCond")))
    {

    this->sigMask = 0;
    for (int i=0;i<TLS_ENTRIES;i++) {
        this->tls[i].seg_not_present = 1;
        this->tls[i].read_exec_only = 1;
    }
    this->cpu = CPU::allocCPU(memory);
    this->cpu->thread = this;
    if (process->name=="services.exe") {
        this->log=true;
    }
    this->name = BString::valueOf(id);
    if (process->taskNode) {
        this->threadNode = Fs::addFileNode(process->taskNode->path + B("/") + BString::valueOf(id), B(""), B(""), true, process->taskNode);
        this->commNode = Fs::addVirtualFile(threadNode->path + B("/comm"), [this](const std::shared_ptr<FsNode>& node, U32 flags, U32 data) {
            return new BufferAccess(node, flags, &this->name);
            }, K__S_IREAD | K__S_IWRITE, k_mdev(0, 0), threadNode);
    }
    //BString tmp = BString::valueOf(id);
    //tmp += ".txt";
    //if (id==11)
    //this->cpu->logFile.createNew(tmp);
}

bool KThread::isLdtEmpty(struct user_desc* desc) {
    return (!desc || (desc->seg_not_present==1 && desc->read_exec_only==1));
}

struct user_desc* KThread::getLDT(U32 index) {
    if (index>=TLS_ENTRY_START_INDEX && index<TLS_ENTRIES+TLS_ENTRY_START_INDEX) {
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(tlsMutex);
        return &this->tls[index-TLS_ENTRY_START_INDEX];
    } else if (index<LDT_ENTRIES) {
        return this->process->getLDT(index);
    }
    return nullptr;
}

void KThread::setTLS(struct user_desc* desc) {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(tlsMutex);
    S32 index = (S32)desc->entry_number - TLS_ENTRY_START_INDEX;
    if (index >= 0 && index < TLS_ENTRIES) {
        this->tls[index] = *desc;
    } else {
        kpanic("KThread::setTLS");
    }
}

bool KThread::readyForSignal(U32 signal) {
    if (signal == 0) {
        return false;
    }
    return ((1ULL << (signal - 1)) & ~(this->inSignal ? this->inSigMask : this->sigMask)) != 0;
}

void kSignalInfoFromCaller(U32* info, U32 signal, S32 code) {
    memset(info, 0, K_SIG_INFO_SIZE * sizeof(U32));
    info[0] = signal;
    info[2] = (U32)code;
    KThread* sender = KThread::currentThread();
    if (sender && sender->process) {
        info[3] = sender->process->id;
        info[4] = sender->process->userId;
    }
}

bool KThread::queuePendingSignal(U32 signal, const U32* info) {
    U32 callerInfo[K_SIG_INFO_SIZE];
    if (!info) {
        kSignalInfoFromCaller(callerInfo, signal, K_SI_USER);
        info = callerInfo;
    }
    {
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(this->pendingSignalsMutex);
        if (!this->pendingSignalQueue.add(this->pendingSignals, signal, info)) {
            return false;
        }
    }
#ifdef BOXEDWINE_JIT
    this->cpu->jitSignalPending.store(1, std::memory_order_release);
#endif
    return true;
}

U32 KThread::takePendingSignal(U64 mask, U32* info) {
    {
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(this->pendingSignalsMutex);
        U64 todo = this->pendingSignals & mask;
        for (U32 i = 0; todo && i < 64; i++) {
            if (todo & (1ULL << i)) {
                this->pendingSignalQueue.take(this->pendingSignals, i + 1, info);
                return i + 1;
            }
        }
    }
    {
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(this->process->pendingSignalsMutex);
        U64 todo = this->process->pendingSignals & mask;
        for (U32 i = 0; todo && i < 64; i++) {
            if (todo & (1ULL << i)) {
                this->process->pendingSignalQueue.take(this->process->pendingSignals, i + 1, info);
                return i + 1;
            }
        }
    }
    return 0;
}

U32 KThread::signal(U32 signal, bool wait, const U32* info, U32 eipCount) {
    if (signal==0) {
        return 0;
    }
    U32 callerInfo[K_SIG_INFO_SIZE];
    if (!info) {
        kSignalInfoFromCaller(callerInfo, signal, K_SI_USER);
        info = callerInfo;
    }
#ifdef BOXEDWINE_MULTI_THREADED
    std::unique_lock<std::mutex> signalLock(this->sigWaitCond->m);
#endif
    if (this->sigWaitMask & (1ULL << (signal - 1))) {
        if (this->foundWaitSignal) {
            // The waiter already has a signal it has not consumed yet. Keep
            // this one pending for the next sigtimedwait instead of
            // overwriting it.
            return this->queuePendingSignal(signal, info) ? 0 : -K_EAGAIN;
        }
        memcpy(this->foundWaitSignalInfo, info, sizeof(this->foundWaitSignalInfo));
        this->foundWaitSignalInfo[0] = signal;
        this->foundWaitSignal = signal;
        BOXEDWINE_CONDITION_SIGNAL(this->sigWaitCond);
        return 0;
    }

    if (signal == K_SIGKILL || signal == K_SIGSTOP || readyForSignal(signal)) {
        // A synchronous self-send saves the completed syscall in the guest
        // frame. The dispatcher must then leave the handler registers alone.
        if (this == KThread::currentThread() && eipCount) {
            if (!signalShouldInterruptWaitingThread(this, signal)) {
                return 0;
            }
            this->cpu->reg[0].u32 = 0;
            this->cpu->eip.u32 += eipCount;
#ifdef BOXEDWINE_MULTI_THREADED
            this->runSignal(signal, -1, 0, false, info, &signalLock);
#else
            this->runSignal(signal, -1, 0, false, info);
#endif
            return -K_CONTINUE;
        }
#ifdef BOXEDWINE_MULTI_THREADED
        if (this != KThread::currentThread()) {
            // :TODO: how to interrupt the thread (the current approache assumes the thread will yield to the signal)
            {
                bool handled = false;

                BOXEDWINE_CONDITION cond;
                {
                    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(this->waitingCondSync);
                    cond = this->waitingCond;
                }
                if (cond && signalShouldInterruptWaitingThread(this, signal)) {
                    // sigtimedwait uses the mutex already held by signalLock.
                    std::unique_lock<std::mutex> waitLock;
                    if (cond != sigWaitCond) {
                        waitLock = std::unique_lock<std::mutex>(cond->m);
                    }
                    bool stillWaiting = false;
                    {
                        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(this->waitingCondSync);
                        stillWaiting = this->waitingCond == cond;
                        if (stillWaiting) {
                            if (signal != K_SIGQUIT && !queuePendingSignal(signal, info)) {
                                return -K_EAGAIN;
                            }
                            this->startSignal = true;
                        }
                    }
                    if (stillWaiting) {
                        if (signal == K_SIGQUIT) {
                            this->runSignal(signal, -1, 0, false, info);
                        }
                        BOXEDWINE_CONDITION_SIGNAL(cond);
                        handled = true;
                    }
                }
                if (!handled && !this->queuePendingSignal(signal, info)) {
                    return -K_EAGAIN;
                }
            }
            if (wait && !this->terminating) {
                BOXEDWINE_CONDITION c;
                {
                    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(this->waitingCondSync);
                    c = this->waitingCond;
                }
                if (c && c != sigWaitCond) {
                    BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(c);
                    BOXEDWINE_CONDITION_SIGNAL_ALL(c);
                }
                // A registering futex waiter needs sigWaitCond to dispatch the
                // queued signal. Lock completion first so its return cannot
                // notify us between releasing sigWaitCond and starting the wait.
                const auto completion = this->waitingForSignalToEndCond;
                BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(completion);
                signalLock.unlock();
                BOXEDWINE_CONDITION_WAIT_TIMEOUT(completion, 1000);
            }
            return 0;
        }
#endif
        this->runSignal(signal, -1, 0, false, info);
        if (wait && KThread::currentThread()!=this) {
            BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(this->waitingForSignalToEndCond);
            BOXEDWINE_CONDITION_WAIT_TIMEOUT(this->waitingForSignalToEndCond, 1000);
        }        
    } else {
        if (!this->queuePendingSignal(signal, info)) {
            return -K_EAGAIN;
        }
        this->process->signalFd(this, signal);
    }
    return 0;
}

#define FUTEX_WAIT		0
#define FUTEX_WAKE		1
#define FUTEX_FD		2
#define FUTEX_REQUEUE		3
#define FUTEX_CMP_REQUEUE	4
#define FUTEX_WAKE_OP		5
#define FUTEX_LOCK_PI		6
#define FUTEX_UNLOCK_PI		7
#define FUTEX_TRYLOCK_PI	8
#define FUTEX_WAIT_BITSET	9
#define FUTEX_WAKE_BITSET	10
#define FUTEX_WAIT_REQUEUE_PI	11
#define FUTEX_CMP_REQUEUE_PI	12

#define FUTEX_PRIVATE_FLAG	128
#define FUTEX_CLOCK_REALTIME	256
#define FUTEX_CMD_MASK		~(FUTEX_PRIVATE_FLAG | FUTEX_CLOCK_REALTIME)

#define FUTEX_BITSET_MATCH_ANY	0xffffffff

// FUTEX_WAKE_OP encoding (include/uapi/linux/futex.h)
#define FUTEX_OP_SET		0
#define FUTEX_OP_ADD		1
#define FUTEX_OP_OR		2
#define FUTEX_OP_ANDN		3
#define FUTEX_OP_XOR		4
#define FUTEX_OP_OPARG_SHIFT	8
#define FUTEX_OP_CMP_EQ		0
#define FUTEX_OP_CMP_NE		1
#define FUTEX_OP_CMP_LT		2
#define FUTEX_OP_CMP_LE		3
#define FUTEX_OP_CMP_GT		4
#define FUTEX_OP_CMP_GE		5

namespace {

// CLONE_VM shares KMemoryData across distinct KMemory wrappers. On anonymous
// private pages Linux distinguishes ordinary futexes (FUT_OFF_MMSHARED)
// from FUTEX_PRIVATE_FLAG even when the address space and address match.
struct FutexKey {
    const KMemoryData* space = nullptr; // null for shared backing memory
    U64 address = 0; // guest address or shared host RAM address
    bool isPrivate = false;

    bool operator==(const FutexKey& other) const {
        return space == other.space && address == other.address && isPrivate == other.isPrivate;
    }
    bool operator!=(const FutexKey& other) const {
        return !(*this == other);
    }
};

struct FutexKeyHash {
    size_t operator()(const FutexKey& key) const {
        U64 h = key.address ^ ((U64)(uintptr_t)key.space * 0x9E3779B97F4A7C15ull);
        return (size_t)(h ^ (h >> 29)) ^ (size_t)key.isPrivate;
    }
};

U64 waitClockUs(KThread* thread, bool realtime) {
#ifdef __TEST
    if (thread->testWaitClock) {
        return thread->testWaitClock(realtime);
    }
#endif
    return realtime ? KSystem::getSystemTimeAsMicroSeconds() : KSystem::getMicroCounter();
}

// Relative host waits cannot notice wall-clock jumps. Bound realtime
// rechecks and keep other waits within the host clock scaling range.
U32 deadlineWaitMs(U64 remainingUs, bool realtime) {
    constexpr U64 realtimeRecheckMs = 50;
    constexpr U64 maxWaitMs = 60 * 60 * 1000;
    return (U32)std::min((remainingUs - 1) / 1000 + 1, realtime ? realtimeRecheckMs : maxWaitMs);
}

// One reusable waiter per thread and signal context. It is queued from the moment
// its value check succeeds until a wake or requeue moves it, or until the
// thread leaves on its own (timeout, signal, termination).
//
// When nested, lock futexTableMutex, waiter->cond and waitingCondSync in
// that order. Only the table lock protects key and queued. A wake sets
// wakeBitset under both the table and condition locks, so either suffices
// to check for a wake.
struct FutexWaiter {
    FutexWaiter() : cond(std::make_shared<BoxedWineCondition>(B("futex"))) {}

    BOXEDWINE_CONDITION cond;
    FutexKey key;
    U32 waitBitset = 0;
    U32 wakeBitset = 0; // All valid wake masks are nonzero.
    U64 enqueueSequence = 0;
    U64 wakeCutoff = 0; // Last enqueue allowed to receive this wake, including further handoffs.
    U64 deadlineUs = 0;
    bool hasTimeout = false;
    bool clockRealtime = false;
    bool queued = false;
    // Single threaded builds return -K_WAIT and re-enter the syscall until it
    // completes; this marks a wait that is still in progress.
    bool inSyscall = false;

    U32 nextWaitMs(KThread* thread) const {
        U64 nowUs = waitClockUs(thread, clockRealtime);
        if (nowUs >= deadlineUs) {
            return 0;
        }
        return deadlineWaitMs(deadlineUs - nowUs, clockRealtime);
    }
};

BOXEDWINE_MUTEX_NR futexTableMutex;
#ifdef BOXEDWINE_FUTEX_BACKOFF
// Wine's critical sections race timed private waits against releases. After
// repeated wait mismatches, a stream of empty wakes can keep the releaser
// competing for the same lock. Give the other thread a chance to enter.
//
// Hints are protected by futexTableMutex. Collisions just evict a hint.
// The real queue always decides who wakes and what the syscall returns.
struct FutexContention {
    U32 pid = 0;
    U32 address = 0;
    U32 waiterId = 0;
    U32 since = 0;
    U32 misses = 0;
};
#endif

struct FutexBucket {
    std::unordered_map<FutexKey, std::deque<FutexWaiter*>, FutexKeyHash> queues;
#ifdef BOXEDWINE_FUTEX_BACKOFF
    FutexContention hint;
#endif
};

// Keep the empty-queue fast path available when other words have sleepers.
// The map still compares the full key, and one table lock covers all buckets.
#ifdef BOXEDWINE_FUTEX_BACKOFF
FutexBucket futexBuckets[64];
#else
FutexBucket futexBuckets[1];
#endif

FutexBucket& futexBucket(const FutexKey& key) {
    return futexBuckets[((key.address >> 2) ^ (key.address >> 8)) % std::size(futexBuckets)];
}

#ifdef BOXEDWINE_MULTI_THREADED
// A host thread leaves futexWait before executing a signal handler.
using ThreadFutexWaiters = std::array<std::shared_ptr<FutexWaiter>, 1>;
#else
// A suspended syscall is resumed only in its original signal context.
using ThreadFutexWaiters = std::vector<std::shared_ptr<FutexWaiter>>;
#endif
std::unordered_map<KThread*, ThreadFutexWaiters> futexWaiters;

class FutexTableLock {
public:
    FutexTableLock() {
        BOXEDWINE_MUTEX_LOCK(futexTableMutex);
    }
    ~FutexTableLock() {
        BOXEDWINE_MUTEX_UNLOCK(futexTableMutex);
    }
    FutexTableLock(const FutexTableLock&) = delete;
    FutexTableLock& operator=(const FutexTableLock&) = delete;
};

U32 futexLoad(const U8* ram) {
#ifdef BOXEDWINE_MULTI_THREADED
    return std::atomic_ref<U32>(*(U32*)ram).load();
#else
    U32 value;
    memcpy(&value, ram, 4);
    return value;
#endif
}

// Computes 0 or a negative errno.
U32 getFutexKey(KMemory* memory, U32 address, bool isPrivate, FutexKey& key) {
    if (address & 3) {
        return -K_EINVAL;
    }
    if (!isPrivate) {
        // Linux resolves the page for a shared futex even for a wake, so an
        // unmapped address fails with EFAULT.
        U8* ram = memory->getRamPtr(address, 4, false, true);
        if (!ram) {
            return -K_EFAULT;
        }
        if (memory->mapShared(address >> K_PAGE_SHIFT)) {
            key = {nullptr, (U64)(uintptr_t)ram, false};
            return 0;
        }
    }
    key = {memory->getData(), address, isPrivate};
    return 0;
}

// FUTEX_WAIT supplies a duration. FUTEX_WAIT_BITSET supplies an absolute
// timestamp in the selected clock, which can be beyond the time32 range.
U32 readGuestTimespecUs(KMemory* memory, U32 pTime, bool time64, U64& timeoutUs) {
    timeoutUs = 0;
    if (!pTime) {
        return 0;
    }
    S64 seconds;
    S64 nanos;
    if (time64) {
        // Linux copies the whole 16-byte __kernel_timespec, then keeps only
        // the low 32 bits of tv_nsec for a 32-bit task (get_timespec64).
        if (!memory->canRead(pTime, 16)) {
            return -K_EFAULT;
        }
        seconds = (S64)memory->readq(pTime);
        nanos = (S64)memory->readd(pTime + 8);
    } else {
        if (!memory->canRead(pTime, 8)) {
            return -K_EFAULT;
        }
        seconds = (S32)memory->readd(pTime);
        nanos = (S32)memory->readd(pTime + 4);
    }
    if (seconds < 0 || nanos < 0 || nanos >= 1000000000) {
        return -K_EINVAL;
    }
    // A valid time64 value can exceed the range of a microsecond counter.
    // Saturate it without confusing it with an absent timeout.
    U64 micros = (nanos + 999) / 1000;
    timeoutUs = (U64)seconds > (UINT64_MAX - micros) / 1000000
        ? UINT64_MAX : (U64)seconds * 1000000 + micros;
    return 0;
}

// The callers below hold the table lock. Keep the sequence across empty
// queues so a later wait on the same key cannot inherit an earlier wake.
U64 futexEnqueueSequence = 0;

void enqueueFutexWaiter(std::deque<FutexWaiter*>& queue, const FutexKey& key, FutexWaiter* waiter) {
    queue.push_back(waiter);
    waiter->key = key;
    waiter->enqueueSequence = ++futexEnqueueSequence;
    waiter->queued = true;
}

void dequeueFutexWaiter(FutexWaiter* waiter) {
    auto& futexQueues = futexBucket(waiter->key).queues;
    auto it = futexQueues.find(waiter->key);
    if (it != futexQueues.end()) {
        std::deque<FutexWaiter*>& queue = it->second;
        queue.erase(std::remove(queue.begin(), queue.end(), waiter), queue.end());
        if (queue.empty()) {
            futexQueues.erase(it);
        }
    }
    waiter->queued = false;
}

// Linux takes FUTEX_WAKE and FUTEX_WAKE_OP counts as an int and stops after
// `++woken >= count`, so a count of zero or less still wakes one waiter.
U32 futexWakeCount(U32 count) {
    return (S32)count <= 0 ? 1 : count;
}

// Wakes up to maxWake waiters on key, oldest first, whose bitset intersects bitset.
U32 wakeFutexWaiters(const FutexKey& key, U32 maxWake, U32 bitset, U64 wakeCutoff = futexEnqueueSequence) {
    auto& futexQueues = futexBucket(key).queues;
    auto it = futexQueues.find(key);
    if (it == futexQueues.end() || !maxWake) {
        return 0;
    }
    std::deque<FutexWaiter*>& queue = it->second;
    U32 count = 0;
    for (auto entry = queue.begin(); entry != queue.end() && count < maxWake;) {
        FutexWaiter* waiter = *entry;
        if (waiter->enqueueSequence > wakeCutoff) {
            break; // Both new and requeued waiters join at the tail.
        }
        if (!(waiter->waitBitset & bitset)) {
            ++entry;
            continue;
        }
        {
            BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(waiter->cond);
            waiter->wakeBitset = bitset;
            waiter->wakeCutoff = wakeCutoff;
            waiter->queued = false;
            BOXEDWINE_CONDITION_SIGNAL(waiter->cond);
        }
        entry = queue.erase(entry);
        count++;
    }
    if (queue.empty()) {
        futexQueues.erase(it);
    }
    return count;
}

#ifdef BOXEDWINE_FUTEX_BACKOFF
// A pair trading turns can miss a wait before each wake. Only publish a
// hint after a second miss on the same word without a wake-one call
// in between. An unaligned address cannot name a futex.
constexpr U32 noFutexAddress = 0xffffffff;
thread_local U32 lastMissedFutex = noFutexAddress;

U32 wakeOnePrivateFutex(KThread* thread, const FutexKey& key) {
    lastMissedFutex = noFutexAddress;
    {
        FutexTableLock lock;
        FutexBucket& bucket = futexBucket(key);
        U32 woken = bucket.queues.empty() ? 0 : wakeFutexWaiters(key, 1, FUTEX_BITSET_MATCH_ANY);
        FutexContention& hint = bucket.hint;
        if (!hint.waiterId || hint.address != key.address || hint.pid != thread->process->id) {
            return woken;
        }
        if (woken || hint.waiterId == thread->id || KSystem::getMilliesSinceStart() - hint.since > 1) {
            hint.waiterId = 0;
            return woken;
        }
        if (++hint.misses == 8) {
            hint.waiterId = 0;
        }
    }
    // Bounded CPU backoff outside the table lock. Never delay a real wake.
    for (int i = 0; i < 64; ++i) {
        _mm_pause();
    }
    return 0;
}
#endif

// Moves up to maxRequeue waiters, oldest first, from one futex to another
// without waking them. Returns how many were moved.
U32 requeueFutexWaiters(const FutexKey& from, const FutexKey& to, U32 maxRequeue) {
    auto& futexQueues = futexBucket(from).queues;
    auto it = futexQueues.find(from);
    if (it == futexQueues.end() || !maxRequeue) {
        return 0;
    }
    if (from == to) {
        return std::min(maxRequeue, (U32)it->second.size());
    }
    // References to unordered_map elements survive a rehash, iterators do not.
    std::deque<FutexWaiter*>& source = it->second;
    std::deque<FutexWaiter*>& target = futexBucket(to).queues[to];
    U32 count = 0;
    while (!source.empty() && count < maxRequeue) {
        FutexWaiter* waiter = source.front();
        source.pop_front();
        enqueueFutexWaiter(target, to, waiter);
        count++;
    }
    if (source.empty()) {
        futexQueues.erase(from);
    }
    return count;
}

#ifndef BOXEDWINE_MULTI_THREADED
// A signal can arrive after a wake or timer made the thread runnable but
// before the dispatcher resumed the syscall. Settle that wait exactly once.
bool interruptFutexWait(KThread* thread, U32& result) {
    FutexTableLock lock;
    auto it = futexWaiters.find(thread);
    if (it == futexWaiters.end() || thread->inSignal >= it->second.size()) {
        return false;
    }
    const auto& waiter = it->second[thread->inSignal];
    if (!waiter || !waiter->inSyscall) {
        return false;
    }
    waiter->inSyscall = false;
    if (waiter->queued) {
        dequeueFutexWaiter(waiter.get());
    }
    if (waiter->wakeBitset) {
        result = 0;
    } else if (waiter->hasTimeout && !waiter->nextWaitMs(thread)) {
        result = -K_ETIMEDOUT;
    }
    return true;
}
#endif

bool futexWaitTerminating(KThread* thread) {
#ifdef BOXEDWINE_MULTI_THREADED
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(thread->waitingCondSync);
#endif
    return thread->terminating;
}

// Settle a timeout or interruption against any wake that selected this waiter.
U32 leaveFutexWait(KThread* thread, const std::shared_ptr<FutexWaiter>& waiter, U32 result) {
    FutexTableLock lock;
    // Check termination after taking the table lock so a racing wake cannot
    // turn a terminating thread's timeout into success and bypass handoff.
    if (result == (U32)-K_ETIMEDOUT && futexWaitTerminating(thread)) {
        result = -K_EINTR;
    }
    waiter->inSyscall = false;
    if (waiter->queued) {
        dequeueFutexWaiter(waiter.get());
        return result;
    }
    if (!waiter->wakeBitset) {
        return result; // the thread's futex state was cleared
    }
    // A wake arrived while the thread was leaving.
    if (result == (U32)-K_ETIMEDOUT) {
        return 0;
    }
    // Preserve both the original mask and the set of eligible queue entries.
    U32 handedOff = wakeFutexWaiters(waiter->key, 1, waiter->wakeBitset, waiter->wakeCutoff);
    if (!handedOff && result == (U32)-K_CONTINUE) {
        // A signal interrupted the host wait, but a wake already selected us.
        // Without an eligible peer, restarting the syscall would lose that wake.
        return 0;
    }
    return result;
}

U32 finishFutexWait(const std::shared_ptr<FutexWaiter>& waiter) {
    waiter->inSyscall = false;
    return 0;
}

U32 futexWait(KThread* thread, U32 addr, U32 value, U32 pTime, bool time64, bool absolute, bool clockRealtime, U32 bitset, bool isPrivate) {
    KMemory* memory = thread->memory;
    std::shared_ptr<FutexWaiter> waiter;

#ifdef BOXEDWINE_MULTI_THREADED
    constexpr U32 depth = 0;
#else
    // Only resume a wait in its original signal frame. Its key may have
    // changed through requeue, and a handler can wait on the same address.
    const U32 depth = thread->inSignal;
    {
        FutexTableLock lock;
        auto it = futexWaiters.find(thread);
        if (it != futexWaiters.end() && depth < it->second.size()) {
            waiter = it->second[depth];
        }
    }
#endif
    if (!waiter || !waiter->inSyscall) {
        FutexKey key;
        U32 result = getFutexKey(memory, addr, isPrivate, key);
        if (result) {
            return result;
        }
        U64 timeoutUs;
        result = readGuestTimespecUs(memory, pTime, time64, timeoutUs);
        if (result) {
            return result;
        }
        U64 deadlineUs = timeoutUs;
        if (!absolute && timeoutUs) {
            U64 startUs = waitClockUs(thread, false);
            deadlineUs = startUs + std::min<U64>(timeoutUs, UINT64_MAX - startUs);
        }
#ifdef BOXEDWINE_FUTEX_BACKOFF
        // Under Wine lock contention a burst of timed private waits can
        // leave a wake behind a long line of waits on the table mutex.
        // Allow only one contended wait to block there, and let wakes
        // bypass the wait mutex. Compare and enqueue under the table lock.
        std::unique_lock<std::mutex> lock(futexTableMutex, std::defer_lock);
        if (isPrivate && !absolute && timeoutUs) {
            if (!lock.try_lock()) {
                static std::mutex waitMutex;
                std::lock_guard<std::mutex> waitLock(waitMutex);
                lock.lock();
            }
        } else {
            lock.lock();
        }
#else
        FutexTableLock lock;
#endif
        U8* ram = memory->getRamPtr(addr, 4, false);
        if (!ram) {
            return -K_EFAULT;
        }
        // Loading and comparing the futex word and queueing the waiter are
        // atomic with respect to wake, requeue and wake-op, which all hold the
        // table lock.
        if (futexLoad(ram) != value) {
#ifdef BOXEDWINE_FUTEX_BACKOFF
            if (isPrivate && timeoutUs && !absolute) {
                if (lastMissedFutex == addr) {
                    futexBucket(key).hint = {thread->process->id, addr, thread->id, KSystem::getMilliesSinceStart(), 0};
                }
                lastMissedFutex = addr;
            }
#endif
            return -K_EWOULDBLOCK;
        }
        auto& waiters = futexWaiters[thread];
#ifndef BOXEDWINE_MULTI_THREADED
        if (depth >= waiters.size()) {
            waiters.resize(depth + 1);
        }
#endif
        auto& entry = waiters[depth];
        if (!entry) {
            entry = std::make_shared<FutexWaiter>();
        }
        waiter = entry;
        waiter->wakeBitset = 0;
        waiter->waitBitset = bitset;
        waiter->hasTimeout = pTime != 0;
        waiter->clockRealtime = clockRealtime;
        waiter->deadlineUs = deadlineUs;
        waiter->inSyscall = true;
        enqueueFutexWaiter(futexBucket(key).queues[key], key, waiter.get());
    }
#if defined(__TEST) && defined(BOXEDWINE_MULTI_THREADED)
    if (thread->testAfterFutexEnqueueHook) {
        thread->testAfterFutexEnqueueHook();
    }
#endif

    while (true) {
        {
            BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(waiter->cond);
            if (waiter->wakeBitset) {
                break;
            }
        }
#ifdef BOXEDWINE_MULTI_THREADED
        // As in sigsuspend, serialize the pending check and registration
        // with signal(). Otherwise a signal can be queued just before sleep.
        std::unique_lock<std::mutex> signalLock(thread->sigWaitCond->m);
#endif
        if (thread->pendingSignals || thread->process->pendingSignals) {
            U32 signalDepth = thread->inSignal;
#ifdef BOXEDWINE_MULTI_THREADED
            bool dispatched = thread->runSignals(&signalLock);
#else
            bool dispatched = thread->runSignals();
#endif
            if (dispatched) {
                if (thread->inSignal == signalDepth && !futexWaitTerminating(thread)) {
                    continue; // ignored signal, retain the original deadline
                }
                return leaveFutexWait(thread, waiter, -K_CONTINUE);
            }
        }
#if defined(__TEST) && defined(BOXEDWINE_MULTI_THREADED)
        if (thread->testBeforeFutexWaitRegistrationHook) {
            thread->testBeforeFutexWaitRegistrationHook();
        }
#endif
        U32 exitResult = 0;
        {
            BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(waiter->cond);
            if (waiter->wakeBitset) {
                break;
            }
            U32 waitMs = waiter->hasTimeout ? waiter->nextWaitMs(thread) : 0;
            if (waiter->hasTimeout && !waitMs) {
                exitResult = -K_ETIMEDOUT;
            } else {
#ifdef BOXEDWINE_MULTI_THREADED
                {
                    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(thread->waitingCondSync);
                    // signalProcess sets the pending bit before checking waitingCond
                    // under this lock. Either we see the bit or it sees the waiter.
                    const U64 mask = thread->inSignal ? thread->inSigMask : thread->sigMask;
                    if (thread->process->pendingSignals & ~mask) {
                        continue; // release the wait locks before running the handler
                    }
                    if (thread->futexCond != waiter->cond) {
                        thread->futexCond = waiter->cond;
                    }
                    thread->waitingCond = waiter->cond;
                }
                signalLock.unlock();
#endif
                if (waiter->hasTimeout) {
                    BOXEDWINE_CONDITION_WAIT_TIMEOUT(waiter->cond, waitMs);
                } else {
                    BOXEDWINE_CONDITION_WAIT(waiter->cond);
                }
            }
#ifdef BOXEDWINE_MULTI_THREADED
            if (!exitResult) {
                // Consume startSignal before settling a racing wake. Otherwise
                // ksyscall would discard a successful return from leaveFutexWait.
                if (futexWaitTerminating(thread)) {
                    exitResult = -K_EINTR;
                } else if (thread->startSignal) {
                    thread->startSignal = false;
                    exitResult = -K_CONTINUE;
                } else if (waiter->wakeBitset) {
                    return finishFutexWait(waiter);
                }
            }
#endif
        }
        if (exitResult) {
#if defined(__TEST) && defined(BOXEDWINE_MULTI_THREADED)
            if (thread->testBeforeFutexWaitExitHook) {
                thread->testBeforeFutexWaitExitHook();
            }
#endif
            return leaveFutexWait(thread, waiter, exitResult);
        }
    }

#ifdef BOXEDWINE_MULTI_THREADED
    // A wake can select us before we publish waitingCond. Check for a
    // concurrent termination after dropping the wait locks, since handing
    // the wake to an eligible peer takes the futex table lock.
    if (futexWaitTerminating(thread)) {
        return leaveFutexWait(thread, waiter, -K_EINTR);
    }
#endif
    return finishFutexWait(waiter);
}

// Applies a FUTEX_WAKE_OP operation to *ram and returns the old value.
U32 futexWakeOpModify(U8* ram, U32 op, U32 oparg) {
    auto apply = [op, oparg](U32 old) -> U32 {
        switch (op) {
        case FUTEX_OP_SET: return oparg;
        case FUTEX_OP_ADD: return old + oparg;
        case FUTEX_OP_OR: return old | oparg;
        case FUTEX_OP_ANDN: return old & ~oparg;
        default: return old ^ oparg; // FUTEX_OP_XOR, validated by the caller
        }
    };
#ifdef BOXEDWINE_MULTI_THREADED
    std::atomic_ref<U32> word(*(U32*)ram);
    U32 old = word.load();
    while (!word.compare_exchange_weak(old, apply(old))) {
    }
    return old;
#else
    U32 old;
    memcpy(&old, ram, 4);
    U32 result = apply(old);
    memcpy(ram, &result, 4);
    return old;
#endif
}

bool futexWakeOpCompare(U32 cmp, S32 old, S32 cmparg) {
    switch (cmp) {
    case FUTEX_OP_CMP_EQ: return old == cmparg;
    case FUTEX_OP_CMP_NE: return old != cmparg;
    case FUTEX_OP_CMP_LT: return old < cmparg;
    case FUTEX_OP_CMP_LE: return old <= cmparg;
    case FUTEX_OP_CMP_GT: return old > cmparg;
    default: return old >= cmparg; // FUTEX_OP_CMP_GE, validated by the caller
    }
}

S32 signExtend12(U32 value) {
    return (S32)(value << 20) >> 20;
}

} // namespace

void KThread::clearFutexes() {
    futexWaitEipCount = 0;
#ifdef BOXEDWINE_MULTI_THREADED
    {
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(waitingCondSync);
        futexCond.reset();
    }
#endif
    FutexTableLock lock;
    auto it = futexWaiters.find(this);
    if (it == futexWaiters.end()) {
        return;
    }
    // A thread still inside futexWait keeps the waiter alive through its own reference.
    for (const auto& waiter : it->second) {
        if (waiter && waiter->queued) {
            dequeueFutexWaiter(waiter.get());
        }
    }
    futexWaiters.erase(it);
}

constexpr U32 SIGNAL_CONTEXT_EAX = 0x40;
constexpr U32 SIGNAL_CONTEXT_EIP = 0x4C;

// In the Linux ABI the fourth argument is the timeout for the wait commands
// and a count (val2) for FUTEX_REQUEUE, FUTEX_CMP_REQUEUE and FUTEX_WAKE_OP;
// the fifth argument (val2 here) is uaddr2.
U32 KThread::futex(U32 addr, U32 op, U32 value, U32 pTime, U32 val2, U32 val3, bool time64, U32 eipCount) {
    U32 cmd = (op & FUTEX_CMD_MASK);
    bool isPrivate = (op & FUTEX_PRIVATE_FLAG) != 0;
    bool clockRealtime = (op & FUTEX_CLOCK_REALTIME) != 0;

    if (clockRealtime && cmd != FUTEX_WAIT_BITSET) {
        return -K_ENOSYS;
    }

    switch (cmd) {
    case FUTEX_WAIT:
    case FUTEX_WAIT_BITSET: {
        U32 bitset = cmd == FUTEX_WAIT ? FUTEX_BITSET_MATCH_ANY : val3;
        if (!bitset) {
            return -K_EINVAL;
        }
        futexWaitEipCount = eipCount;
        futexWaitTimed = pTime != 0;
#ifdef BOXEDWINE_MULTI_THREADED
        futexSignalContext = 0;
#endif
        U32 result = futexWait(this, addr, value, pTime, time64, cmd == FUTEX_WAIT_BITSET, clockRealtime, bitset, isPrivate);
#ifdef BOXEDWINE_MULTI_THREADED
        if (result == 0 || result == (U32)-K_ETIMEDOUT) {
            // A wake or timeout can finish the wait after its last signal check.
            if (futexWaitEipCount) {
                deliverPendingProcessSignal(this);
            }
            if (futexSignalContext) {
                // The wait has completed. Preserve its result across sigreturn
                // without changing the handler's live registers.
                memory->writed(futexSignalContext + SIGNAL_CONTEXT_EAX, result);
                memory->writed(futexSignalContext + SIGNAL_CONTEXT_EIP, futexReturnEip);
                return -K_CONTINUE;
            }
        }
#endif
        if (result != (U32)-K_WAIT && result != (U32)-K_CONTINUE) {
            futexWaitEipCount = 0;
        }
        return result;
    }
    case FUTEX_WAKE:
    case FUTEX_WAKE_BITSET: {
        U32 bitset = (cmd == FUTEX_WAKE) ? FUTEX_BITSET_MATCH_ANY : val3;
        if (!bitset) {
            return -K_EINVAL;
        }
        FutexKey key;
        U32 result = getFutexKey(memory, addr, isPrivate, key);
        if (result) {
            return result;
        }
#ifdef BOXEDWINE_FUTEX_BACKOFF
        if (isPrivate && cmd == FUTEX_WAKE && value == 1) {
            return wakeOnePrivateFutex(this, key);
        }
#endif
        FutexTableLock lock;
        return wakeFutexWaiters(key, futexWakeCount(value), bitset);
    }
    case FUTEX_REQUEUE:
    case FUTEX_CMP_REQUEUE: {
        S32 maxWake = (S32)value;
        S32 maxRequeue = (S32)pTime;
        if (maxWake < 0 || maxRequeue < 0) {
            return -K_EINVAL;
        }
        FutexKey key;
        FutexKey key2;
        U32 result = getFutexKey(memory, addr, isPrivate, key);
        if (!result) {
            result = getFutexKey(memory, val2, isPrivate, key2);
        }
        if (result) {
            return result;
        }
        FutexTableLock lock;
        if (cmd == FUTEX_CMP_REQUEUE) {
            U8* ram = memory->getRamPtr(addr, 4, false);
            if (!ram) {
                return -K_EFAULT;
            }
            if (futexLoad(ram) != val3) {
                return -K_EAGAIN;
            }
        }
        U32 woken = wakeFutexWaiters(key, (U32)maxWake, FUTEX_BITSET_MATCH_ANY);
        return woken + requeueFutexWaiters(key, key2, (U32)maxRequeue);
    }
    case FUTEX_WAKE_OP: {
        U32 wakeOp = (val3 >> 28) & 7;
        U32 cmp = (val3 >> 24) & 15;
        U32 oparg = (U32)signExtend12((val3 >> 12) & 0xfff);
        S32 cmparg = signExtend12(val3 & 0xfff);
        if (val3 & (FUTEX_OP_OPARG_SHIFT << 28)) {
            // Linux warns about and masks an out of range shift.
            oparg = 1u << (oparg & 31);
        }
        if (wakeOp > FUTEX_OP_XOR) {
            return -K_ENOSYS;
        }
        FutexKey key;
        FutexKey key2;
        U32 result = getFutexKey(memory, addr, isPrivate, key);
        if (!result) {
            result = getFutexKey(memory, val2, isPrivate, key2);
        }
        if (result) {
            return result;
        }
        FutexTableLock lock;
        U8* ram2 = memory->getRamPtr(val2, 4, true);
        if (!ram2) {
            return -K_EFAULT;
        }
        S32 old = (S32)futexWakeOpModify(ram2, wakeOp, oparg);
        // Linux validates the comparison after the atomic operation, before either wake.
        if (cmp > FUTEX_OP_CMP_GE) {
            return -K_ENOSYS;
        }
        U32 woken = wakeFutexWaiters(key, futexWakeCount(value), FUTEX_BITSET_MATCH_ANY);
        if (futexWakeOpCompare(cmp, old, cmparg)) {
            woken += wakeFutexWaiters(key2, futexWakeCount(pTime), FUTEX_BITSET_MATCH_ANY);
        }
        return woken;
    }
    default:
        kwarn_fmt("syscall __NR_futex op %d not implemented", op);
        return -K_ENOSYS;
    }
}

/*
struct robust_list {
    struct robust_list* next;
};

struct robust_list_head {
    struct robust_list list;
    U32 futex_offset;
    struct robust_list __user* list_op_pending;
};
*/

struct k_robust_list_head {
    U32 next;
    U32 futex_offset;
    U32 list_op_pending;
    U32 address;
};


// copied/ported from https://cregit.linuxsources.org/code/5.18/kernel/futex/core.c.html

static U32 fetch_robust_entry(KThread* thread, struct k_robust_list_head* entry, U32 headAddress, U32* pi) {
    *pi = headAddress & 1;
    headAddress &= ~1;
    entry->address = headAddress;

    if (!thread->memory->canRead(headAddress, 12)) {
        return -K_EFAULT;
    }
    thread->memory->memcpy(entry, headAddress, 12);
    return 0;
}

/* Constants for the pending_op argument of handle_futex_death */
#define HANDLE_DEATH_PENDING	true
#define HANDLE_DEATH_LIST	false

/*
 * Are there any waiters for this robust futex:
 */
#define K_FUTEX_WAITERS		0x80000000

/*
 * The kernel signals via this bit that a thread holding a futex
 * has exited without unlocking the futex. The kernel also does
 * a FUTEX_WAKE on such futexes, after setting the bit, to wake
 * up any possible waiters:
 */
#define K_FUTEX_OWNER_DIED	0x40000000
#define K_FUTEX_TID_MASK		0x3fffffff

/*
 * Process a futex-list entry, check whether it's owned by the
 * dying task, and do notification if so:
 */
U32 KThread::handleFutexDeath(U32 uaddr, bool pi, bool pending_op) {
    U32 uval, nval, mval;

    /* Futex address must be 32bit aligned */
    if ((((unsigned long)uaddr) % 4) != 0)
        return -1;

retry:
    uval = memory->readd(uaddr);

    /*
     * Special case for regular (non PI) futexes. The unlock path in
     * user space has two race scenarios:
     *
     * 1. The unlock path releases the user space futex value and
     *    before it can execute the futex() syscall to wake up
     *    waiters it is killed.
     *
     * 2. A woken up waiter is killed before it can acquire the
     *    futex in user space.
     *
     * In both cases the TID validation below prevents a wakeup of
     * potential waiters which can cause these waiters to block
     * forever.
     *
     * In both cases the following conditions are met:
     *
     *	1) task->robust_list->list_op_pending != NULL
     *	   @pending_op == true
     *	2) User space futex value == 0
     *	3) Regular futex: @pi == false
     *
     * If these conditions are met, it is safe to attempt waking up a
     * potential waiter without touching the user space futex value and
     * trying to set the OWNER_DIED bit. The user space futex value is
     * uncontended and the rest of the user space mutex state is
     * consistent, so a woken waiter will just take over the
     * uncontended futex. Setting the OWNER_DIED bit would create
     * inconsistent state and malfunction of the user space owner died
     * handling.
     */
    if (pending_op && !pi && !uval) {
        // extern int futex_wake(u32 __user * uaddr, unsigned int flags, int nr_wake, u32 bitset);
        // is the flag FLAGS_SHARED?
        // futex_wake(uaddr, 1, 1, FUTEX_BITSET_MATCH_ANY);
        futex(uaddr, FUTEX_WAKE, 1, 0, 0, 0, false);
        return 0;
    }

    if ((uval & K_FUTEX_TID_MASK) != id) {
        return 0;
    }

    /*
     * Ok, this dying thread is truly holding a futex
     * of interest. Set the OWNER_DIED bit atomically
     * via cmpxchg, and if the value had FUTEX_WAITERS
     * set, wake up a waiter (if any). (We have to do a
     * futex_wake() even if OWNER_DIED is already set -
     * to handle the rare but possible case of recursive
     * thread-death.) The rest of the cleanup is done in
     * userspace.
     */
    mval = (uval & K_FUTEX_WAITERS) | K_FUTEX_OWNER_DIED;

    // futex_cmpxchg_value_locked     
    U32 val = memory->readd(uaddr);
    if (val == uval) {
        memory->writed(uaddr, mval);
    }
    nval = val;

    if (nval != uval)
        goto retry;

    /*
     * Wake robust non-PI futexes here. The wakeup of
     * PI futexes happens in exit_pi_state():
     */
    if (!pi && (uval & K_FUTEX_WAITERS)) {
        // futex_wake(uaddr, 1, 1, FUTEX_BITSET_MATCH_ANY);
        futex(uaddr, FUTEX_WAKE, 1, 0, 0, 0, false);
    }        

    return 0;
}

/*
 * Walk curr->robust_list (very carefully, it's a userspace list!)
 * and mark any locks found there dead, and notify any waiters.
 *
 * We silently return on any sign of list-walking problem.
 */
#define ROBUST_LIST_LIMIT 2048
void KThread::exitRobustList()
{
    BOXEDWINE_CRITICAL_SECTION;

    struct k_robust_list_head head;
    struct k_robust_list_head entry;
    struct k_robust_list_head next_entry;
    struct k_robust_list_head pending;
    unsigned int limit = ROBUST_LIST_LIMIT, pi, pip;
    unsigned int next_pi;
    U32 futex_offset = 0;
    int rc;

    if (!this->robustList || !memory->canRead(this->robustList, 12)) {
        return;
    }    
    
    memory->memcpy(&head, this->robustList, 12);
    head.address = this->robustList;        

    /*
     * Fetch the list head (which was registered earlier, via
     * sys_set_robust_list()):
     */
    if (fetch_robust_entry(this, &entry, head.next, &pi)) {
        return;
    }

    /*
     * Fetch the relative futex offset:
     */
    //U32 futexOffset = head.futex_offset;

    /*
     * Fetch any possibly pending lock-add first, and handle it
     * if it exists:
     */
    if (fetch_robust_entry(this, &pending, head.list_op_pending, &pip))
        return;

    next_entry.address = 0;	/* avoid warning with gcc */
    while (entry.address != head.address) {
        /*
         * Fetch the next entry in the list before calling
         * handle_futex_death:
         */
        rc = fetch_robust_entry(this, &next_entry, entry.next, &next_pi);
        /*
         * A pending lock might already be on the list, so
         * don't process it twice:
         */
        if (entry.address != pending.address) {
            if (handleFutexDeath(entry.address + futex_offset, pi, HANDLE_DEATH_LIST)) {
                return;
            }
        }
        if (rc) {
            return;
        }
        entry = next_entry;
        pi = next_pi;
        /*
         * Avoid excessively long or circular lists:
         */
        if (!--limit) {
            break;
        }

        // cond_resched(); // give the scheduler a chance to run a higher-priority process
    }

    if (pending.address) {
        handleFutexDeath(pending.address + futex_offset, pip, HANDLE_DEATH_PENDING);
    }
}

void KThread::signalTrap() {
    if (this->ptraceSingleStep || this->ptraceAttached) {
        this->setPtraceStop(K_SIGTRAP);
        return;
    }

    KSigAction* action = &this->process->sigActions[K_SIGTRAP];
    if (action->handlerAndSigAction == K_SIG_DFL) {
        DecodedOp* op = cpu->getNextOp();
        kpanic_fmt("%s tid=%04X eip=%08X Illegal instruction but no signal handler set up for it: %s (%hX)", process->name.c_str(), cpu->thread->id, cpu->eip.u32, op->name(), op->inst);
    }
    U32 signalInfo[K_SIG_INFO_SIZE] = {};
    signalInfo[0] = K_SIGTRAP;
    signalInfo[2] = K_SI_KERNEL;
    this->runSignal(K_SIGTRAP, 3, 0, false, signalInfo);
}

void KThread::signalDebugTrap(U32 code, U32 dr6, bool fault) {
    if (this->ptraceSingleStep || this->ptraceAttached) {
        this->ptraceSingleStep = false;
        this->debugRegs[6] = dr6;
        this->cpu->fillFlags();
        this->cpu->flags &= ~TF;
        this->cpu->updateDebugTrapActive();
        this->setPtraceStop(K_SIGTRAP);
        return;
    }

    KSigAction* action = &this->process->sigActions[K_SIGTRAP];
    if (action->handlerAndSigAction == K_SIG_DFL) {
        DecodedOp* op = cpu->getNextOp();
        kpanic_fmt("%s tid=%04X eip=%08X Debug trap but no signal handler set up for it: %s (%hX)", process->name.c_str(), cpu->thread->id, cpu->eip.u32, op->name(), op->inst);
    }
    U32 signalInfo[K_SIG_INFO_SIZE] = {};
    signalInfo[0] = K_SIGTRAP;
    signalInfo[2] = code;
    signalInfo[3] = cpu->getEipAddress();
    this->debugRegs[6] = dr6;
    // Linux preserves TF in the saved context and clears it in the handler.
    this->runSignal(K_SIGTRAP, 1, 0, fault, signalInfo);
}

namespace {

U32 debugRegisterLength(U32 len) {
    switch (len) {
    case 0: return 1;
    case 1: return 2;
    case 2: return 8;
    case 3: return 4;
    default: return 1;
    }
}

bool rangesOverlap(U32 a, U32 aLen, U32 b, U32 bLen) {
    U64 aEnd = (U64)a + aLen;
    U64 bEnd = (U64)b + bLen;
    return (U64)a < bEnd && (U64)b < aEnd;
}

}

bool KThread::debugTrapBeforeInstruction() {
    if (this->inSignal || (this->cpu->flags & RF)) {
        return false;
    }

    U32 dr7 = this->debugRegs[7];
    if (!(dr7 & 0xff)) {
        return false;
    }

    U32 eip = this->cpu->getEipAddress();
    if (!this->memory->canExec(eip >> K_PAGE_SHIFT)) {
        return false;
    }
    for (U32 i = 0; i < 4; ++i) {
        U32 enabled = (dr7 >> (i * 2)) & 3;
        U32 type = (dr7 >> (16 + i * 4)) & 3;
        if (enabled && type == 0 && this->debugRegs[i] == eip) {
            this->signalDebugTrap(4, 1u << i, true);
            return true;
        }
    }
    return false;
}

bool KThread::hasMemoryWriteBreakpointEnabled() const {
    U32 dr7 = this->debugRegs[7];
    if (!(dr7 & 0xff)) {
        return false;
    }
    for (U32 i = 0; i < 4; ++i) {
        U32 enabled = (dr7 >> (i * 2)) & 3;
        U32 type = (dr7 >> (16 + i * 4)) & 3;
        if (enabled && (type == 1 || type == 3)) {
            return true;
        }
    }
    return false;
}

void KThread::updateDebugTrapActive() {
    if (this->memory) {
        // Register first so a concurrent mapping change cannot be missed
        // between checking permissions and starting to watch the target pages.
        this->memory->updateDebugExecutionBreakpoints(this);
    }
    if (this->cpu) {
        this->cpu->updateDebugTrapActive();
    }
    if (this->memory) {
        this->memory->updateDebugMemoryWriteTrapActive();
    }
}

void KThread::checkDebugTrapOnMemoryWrite(U32 address, U32 len) {
    if (!this->cpu || !len) {
        return;
    }

    U32 dr7 = this->debugRegs[7];
    U32 dr6 = 0;
    for (U32 i = 0; i < 4; ++i) {
        U32 enabled = (dr7 >> (i * 2)) & 3;
        U32 type = (dr7 >> (16 + i * 4)) & 3;
        if (!enabled || (type != 1 && type != 3)) {
            continue;
        }

        U32 watchLen = debugRegisterLength((dr7 >> (18 + i * 4)) & 3);
        if (rangesOverlap(address, len, this->debugRegs[i], watchLen)) {
            dr6 |= 1u << i;
        }
    }
    if (!dr6) {
        return;
    }

    this->cpu->pendingDebugTrap = true;
    this->cpu->pendingDebugTrapCode = 4;
    this->cpu->pendingDebugTrapDr6 |= dr6;
    this->cpu->updateDebugTrapActive();
}

bool KThread::hasHardwareBreakpointAt(U32 address) const {
    if (!this->memory->canExec(address >> K_PAGE_SHIFT)) {
        return false;
    }
    U32 dr7 = this->debugRegs[7];
    if (!(dr7 & 0xff)) {
        return false;
    }
    for (U32 i = 0; i < 4; ++i) {
        U32 enabled = (dr7 >> (i * 2)) & 3;
        U32 type = (dr7 >> (16 + i * 4)) & 3;
        if (enabled && type == 0 && this->debugRegs[i] == address) {
            return true;
        }
    }
    return false;
}

bool KThread::hasExecutableBreakpointEnabled() const {
    U32 dr7 = this->debugRegs[7];
    for (U32 i = 0; i < 4 && (dr7 & 0xff); ++i) {
        U32 enabled = (dr7 >> (i * 2)) & 3;
        U32 type = (dr7 >> (16 + i * 4)) & 3;
        if (enabled && type == 0 && this->memory->canExec(this->debugRegs[i] >> K_PAGE_SHIFT)) {
            return true;
        }
    }
    return false;
}

bool KThread::isDebugTrapActive() const {
    if (!this->cpu) {
        return false;
    }
    if (this->cpu->debugTrapOnNextInstruction || this->cpu->pendingDebugTrap || (this->cpu->flags & TF)) {
        return true;
    }
    if (this->inSignal) {
        return false;
    }
    return this->hasMemoryWriteBreakpointEnabled() || this->hasHardwareBreakpointAt(this->cpu->getEipAddress());
}

void KThread::setPtraceStop(U32 signal) {
    {
        BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(this->ptraceCond);
        this->ptraceStopSignal = signal;
        this->ptraceStopPending = true;
        this->ptraceStopped = true;
        if (this->cpu) {
            this->cpu->yield = true;
        }
    }
#ifndef BOXEDWINE_MULTI_THREADED
    unscheduleThread(this);
#endif
    KSystem::wakeThreadsWaitingOnProcessStateChanged();
}

void KThread::resumeFromPtraceStop() {
    {
        BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(this->ptraceCond);
        this->ptraceStopPending = false;
        this->ptraceStopped = false;
        if (this->cpu) {
            this->cpu->yield = false;
        }
        BOXEDWINE_CONDITION_SIGNAL_ALL(this->ptraceCond);
    }
#ifndef BOXEDWINE_MULTI_THREADED
    if (!this->terminating && !this->waitingCond && !this->scheduledThreadNode.isInList()) {
        scheduleThread(this);
    }
#endif
}

void KThread::waitForPtraceResume() {
#ifdef BOXEDWINE_MULTI_THREADED
    if (!this->ptraceStopped.load(std::memory_order_acquire)) {
        return;
    }
    BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(this->ptraceCond);
    while (this->ptraceStopped.load(std::memory_order_relaxed) && !this->terminating) {
        BOXEDWINE_CONDITION_WAIT(this->ptraceCond);
    }
#endif
}

void KThread::signalIllegalInstruction(int code) {
    KSigAction* action = &this->process->sigActions[K_SIGILL];
    if (action->handlerAndSigAction == K_SIG_DFL) {
        DecodedOp* op = cpu->getNextOp();
        kpanic_fmt("%s tid=%04X eip=%08X Illegal instruction but no signal handler set up for it: %s (%hX)", process->name.c_str(), cpu->thread->id, cpu->eip.u32, op->name(), op->inst);
    }
    U32 signalInfo[K_SIG_INFO_SIZE] = {};
    signalInfo[0] = K_SIGILL;
    signalInfo[2] = code;
    signalInfo[3] = cpu->getEipAddress();
    this->runSignal(K_SIGILL, EXCEPTION_UD, 0, true, signalInfo);
}

bool KThread::runSignals(std::unique_lock<std::mutex>* signalLock) {
    U64 mask = this->inSignal ? this->inSigMask : this->sigMask;
    U64 todoProcess = this->process->pendingSignals & ~mask;
    U64 todoThread = this->pendingSignals & ~mask;

    // It seems like linux (tiny core 13, maybe libc) sets the sigprocmask to 0x10012A03 K_SIGIO|K_SIGCHLD|K_SIGALRM|K_SIGUSR2|K_SIGUSR1|K_SIGINT|K_SIGHUP
    // then it grabs a pthread mutex via compare exchange
    // then wine sends a K_SIGQUIT signal to that thread
    // the thread dies/exits because of handling SIGKILL without releasing the pthread mutex
    // the next thread in the process that asks for the mutex hangs
    //
    // I only noticed this on multi-thread normal core with win32, I wonder if this is a race condition that normally doesn't happen under faster circumstances
    // 
    // for now I will add this hack
    //
    // hopefully it won't have any bad side effects and cause other bugs
    if ((todoThread & (1ULL << (K_SIGQUIT-1))) && (mask & (1ULL << (K_SIGIO-1)))) {
        todoThread &= ~(1ULL << (K_SIGQUIT-1)); // don't process SIGKILL now
    }
    if (!todoProcess && !todoThread) {
        return false;
    }

    for (U32 i = 0; i < 64; ++i) {
        const U64 bit = 1ULL << i;
        bool claimed = false;
        U32 info[K_SIG_INFO_SIZE];
        if (todoProcess & bit) {
#if defined(__TEST) && defined(BOXEDWINE_MULTI_THREADED)
            if (testBeforeProcessSignalClaimHook) {
                testBeforeProcessSignalClaimHook();
            }
#endif
            BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(this->process->pendingSignalsMutex);
            if (this->process->pendingSignals & bit) {
                claimed = this->process->pendingSignalQueue.take(this->process->pendingSignals, i + 1, info);
            }
        }
        if (!claimed && (todoThread & bit)) {
            BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(this->pendingSignalsMutex);
            if ((this->pendingSignals & bit) || i + 1 == K_SIGKILL) {
                claimed = this->pendingSignalQueue.take(this->pendingSignals, i + 1, info);
            }
        }
        // Fatal signal dispatch waits for other threads to exit. They may
        // need the pending signal lock to discover we already claimed it.
        if (claimed) {
            this->runSignal(i + 1, -1, 0, false, info, signalLock);
            return true;
        }
    }
    return false;
}
/*
typedef union compat_sigval {
        S32    sival_int;
        U32    sival_ptr;
} compat_sigval_t;

typedef struct compat_siginfo {
        S32 si_signo;
        S32 si_errno;
        S32 si_code;

        union {
                S32 _pad[29];

                // kill() 
                struct {
                        U32 _pid;      // sender's pid
                        U32 _uid;      // sender's uid
                } _kill;

                // POSIX.1b timers 
                struct {
                        S32 _tid;    // timer id 
                        S32 _overrun;           // overrun count 
                        compat_sigval_t _sigval;        // same as below 
                        S32 _sys_private;       // not to be passed to user 
                        S32 _overrun_incr;      // amount to add to overrun 
                } _timer;

                // POSIX.1b signals 
                struct {
                        U32 _pid;      // sender's pid 
                        U32 _uid;      // sender's uid 
                        compat_sigval_t _sigval;
                } _rt;

                // SIGCHLD 
                struct {
                        U32 _pid;      // which child 
                        U32 _uid;      // sender's uid
                        S32 _status;   // exit code 
                        S32 _utime;
                        S32 _stime;
                } _sigchld;

                // SIGCHLD (x32 version) 
                struct {
                        U32 _pid;      // which child
                        U32 _uid;      // sender's uid
                        S32 _status;   // exit code 
                        S64 _utime;
                        S64 _stime;
                } _sigchld_x32;

                // SIGILL, SIGFPE, SIGSEGV, SIGBUS 
                struct {
                        U32 _addr;     // faulting insn/memory ref. 
                } _sigfault;

                // SIGPOLL 
                struct {
                        S32 _band;      // POLL_IN, POLL_OUT, POLL_MSG 
                        S32 _fd;
                } _sigpoll;

                struct {
                        U32 _call_addr; // calling insn 
                        S32 _syscall;   // triggering system call number 
                        U32 _arch;     // AUDIT_ARCH_* of syscall 
                } _sigsys;
        } _sifields;
} compat_siginfo_t;

typedef struct fpregset
  {
    union
      {
        struct fpchip_state
          {
            int state[27];
            int status;
          } fpchip_state;

        struct fp_emul_space
          {
            char fp_emul[246];
            char fp_epad[2];
          } fp_emul_space;

        int f_fpregs[62];
      } fp_reg_set;

    long int f_wregs[33];
  } fpregset_t;


// Number of general registers. 
#define NGREG   19

enum
{
  REG_GS = 0,
#define REG_GS  REG_GS
  REG_FS,
#define REG_FS  REG_FS
  REG_ES,
#define REG_ES  REG_ES
  REG_DS,
#define REG_DS  REG_DS
  REG_EDI,
#define REG_EDI REG_EDI
  REG_ESI,
#define REG_ESI REG_ESI
  REG_EBP,
#define REG_EBP REG_EBP
  REG_ESP,
#define REG_ESP REG_ESP
  REG_EBX,
#define REG_EBX REG_EBX
  REG_EDX,
#define REG_EDX REG_EDX
  REG_ECX,
#define REG_ECX REG_ECX
  REG_EAX,
#define REG_EAX REG_EAX
  REG_TRAPNO,
#define REG_TRAPNO      REG_TRAPNO
  REG_ERR,
#define REG_ERR REG_ERR
  REG_EIP,
#define REG_EIP REG_EIP
  REG_CS,
#define REG_CS  REG_CS
  REG_EFL,
#define REG_EFL REG_EFL
  REG_UESP,
#define REG_UESP        REG_UESP
  REG_SS
#define REG_SS  REG_SS
};

// Container for all general registers. 
typedef S32 gregset_t[NGREG];

// Context to describe whole processor state. 
typedef struct
  {
    gregset_t gregs;
    fpregset_t fpregs;
  } mcontext_tt;

typedef struct sigaltstack {
        void *ss_sp;
        int ss_flags;
        S32 ss_size;
} stack_tt;

# define K_SIGSET_NWORDS (1024 / 32)
typedef struct
{
unsigned long int __val[K_SIGSET_NWORDS];
} k__sigset_t;


// Userlevel context. 
struct ucontext_ia32 {
        unsigned int      uc_flags;        // 0
        unsigned int      uc_link;         // 4
        stack_tt           uc_stack;        // 8
        mcontext_tt uc_mcontext;			   // 20
        k__sigset_t   uc_sigmask;   // mask last for extensibility 
};

*/
  
#define INFO_SIZE 128
#define CONTEXT_SIZE 768

struct FpuState {
    U32   ControlWord;
    U32   StatusWord;
    U32   TagWord;
    U32   ErrorOffset;
    U32   ErrorSelector;
    U32   DataOffset;
    U32   DataSelector;
    U8    RegisterArea[80];
    U32   Cr0NpxState;
};
void common_fxsave(CPU* cpu, U32 address);
void writeToContext(KThread* thread, U32 stack, U32 context, bool wasOnAlternateStack, U32 trapNo, U32 errorNo) {
    CPU* cpu = thread->cpu;
    KMemory* memory = thread->memory;

    bool alternateStackEnabled = thread->alternateStack && thread->alternateStackSize;
    memory->writed(context+0x8, thread->alternateStack);
    memory->writed(context+0xC, alternateStackEnabled ? (wasOnAlternateStack ? K_SS_ONSTACK : 0) : K_SS_DISABLE);
    memory->writed(context+0x10, alternateStackEnabled ? thread->alternateStackSize : 0);
    memory->writed(context+0x14, cpu->getSegValue(GS));
    memory->writed(context+0x18, cpu->getSegValue(FS));
    memory->writed(context+0x1C, cpu->getSegValue(ES));
    memory->writed(context+0x20, cpu->getSegValue(DS));
    memory->writed(context+0x24, cpu->reg[7].u32); // EDI
    memory->writed(context+0x28, cpu->reg[6].u32); // ESI
    memory->writed(context+0x2C, cpu->reg[5].u32); // EBP
    memory->writed(context+0x30, stack); // ESP
    memory->writed(context+0x34, cpu->reg[3].u32); // EBX
    memory->writed(context+0x38, cpu->reg[2].u32); // EDX
    memory->writed(context+0x3C, cpu->reg[1].u32); // ECX
    memory->writed(context + SIGNAL_CONTEXT_EAX, cpu->reg[0].u32); // EAX
    memory->writed(context+0x44, trapNo); // REG_TRAPNO
    memory->writed(context+0x48, errorNo); // REG_ERR
    memory->writed(context + SIGNAL_CONTEXT_EIP, cpu->isBig()?cpu->eip.u32:cpu->eip.u16);
    memory->writed(context+0x50, cpu->getSegValue(CS));
    memory->writed(context+0x54, cpu->flags);
    memory->writed(context+0x58, stack); // REG_UESP
    memory->writed(context+0x5C, cpu->getSegValue(SS));
    memory->writed(context+0x60, context + 0x70); // uc_mcontext.fpregs
    memory->writed(context+0x64, 0); // oldmask
    memory->writed(context+0x68, thread->lastPageFaultAddress); // cr2
    // sizeof(struct _fpstate) = 624 (0x270) on 32-bit debian 11
    memory->writed(context+0x70, cpu->fpu.CW());
    memory->writed(context+0x74, cpu->fpu.SW());
    memory->writed(context+0x78, cpu->fpu.GetTag(cpu));
    memory->writed(context+0x7C, trapNo == 16 ? (cpu->isBig() ? cpu->eip.u32 : cpu->eip.u16) : 0);
    memory->writed(context+0x80, trapNo == 16 ? cpu->getSegValue(CS) : 0);
    memory->writed(context+0x84, 0);
    memory->writed(context+0x88, 0);
    for (U32 i = 0; i < 8; i++) {
        U32 address = context + 0x8C + i * 10;
        cpu->fpu.ST80(cpu, address, cpu->fpu.STV(i));
    }
    memory->writew(context + 0xDC, 0); // status
    // magic :TODO: what should this value be, wine just checks if it has a value 
    // #define FPUX_sig(context)    (FPU_sig(context) && !((context)->uc_mcontext.fpregs->status >> 16) ? (XSAVE_FORMAT *)(FPU_sig(context) + 1) : NULL)
    memory->writew(context + 0xDE, 1);
    memory->memset(context + 0xE0, 0, 512); // wine will look for a magic number that we don't want to set. fpu->Reserved4)[12] == FP_XSTATE_MAGIC1
    common_fxsave(cpu, context + 0xE0);
}

void common_fxrstor(CPU* cpu, U32 address);

static void restoreSignalDataSegment(CPU* cpu, U32 seg, U32 value) {
    value &= 0xffff;
    if (cpu->flags & VM) {
        cpu->setSegment(seg, value);
        return;
    }

    value = CPU::makeSegmentInternal(value);
    if ((value & 0xfffc) == 0) {
        cpu->setSeg(seg, 0, value);
        return;
    }

    U32 index = value >> 3;
    struct user_desc* ldt = cpu->thread->getLDT(index);
    if (!ldt || ldt->seg_not_present) {
        // Linux's 32-bit return path has exception fixups for stale user
        // data selectors. If the same selector is still loaded, keep its
        // hidden descriptor state; otherwise treat it as cleared.
        if (cpu->seg[seg].value == value) {
            return;
        }
        cpu->setSeg(seg, 0, 0);
        return;
    }
    cpu->setSeg(seg, ldt->base_addr, value);
}

void readFromContext(CPU* cpu, U32 context) {
    KMemory* memory = (KMemory*)cpu->memory;

    restoreSignalDataSegment(cpu, GS, memory->readd(context+0x14));
    restoreSignalDataSegment(cpu, FS, memory->readd(context+0x18));
    restoreSignalDataSegment(cpu, ES, memory->readd(context+0x1C));
    restoreSignalDataSegment(cpu, DS, memory->readd(context+0x20));

    cpu->reg[7].u32 = memory->readd(context+0x24); // EDI
    cpu->reg[6].u32 = memory->readd(context+0x28); // ESI
    cpu->reg[5].u32 = memory->readd(context+0x2C); // EBP
    cpu->reg[4].u32 = memory->readd(context+0x30); // ESP

    cpu->reg[3].u32 = memory->readd(context+0x34); // EBX
    cpu->reg[2].u32 = memory->readd(context+0x38); // EDX
    cpu->reg[1].u32 = memory->readd(context+0x3C); // ECX
    cpu->reg[0].u32 = memory->readd(context + SIGNAL_CONTEXT_EAX); // EAX
    
    cpu->eip.u32 = memory->readd(context + SIGNAL_CONTEXT_EIP);
    cpu->setSegment(CS, memory->readd(context+0x50));
    cpu->flags = memory->readd(context+0x54);
    cpu->lazyFlagType = FLAGS_NONE;
    cpu->setSegment(SS, memory->readd(context+0x5C));

    /* common_fxrstor will handle this
    cpu->fpu.SetCW(memory->readd(context + 0x70));
    cpu->fpu.SetSW(memory->readd(context + 0x74));
    cpu->fpu.SetTag(memory->readd(context + 0x78));
    cpu->fpu.isMMXInUse = (memory->readw(context + 0xDE) & 0x8000) != 0;
    for (U32 i = 0; i < 8; i++) {
        U32 address = context + 0x8C + i * 10;

        if (cpu->fpu.isMMXInUse) {
            cpu->reg_mmx[i].q = cpu->memory->readq(address);
        } else {
            U32 index = (i - cpu->fpu.GetTop()) & 7;
            cpu->fpu.regs[i].d = cpu->fpu.FLD80(cpu->memory->readq(address), (S16)cpu->memory->readw(address+8));
        }
    }
    */
    common_fxrstor(cpu, context + 0xE0);
}

U32 KThread::sigreturn() {
    kpanic("KThread::sigreturn This code seems wrong, we never did a memcpy to memory of CPU, should this be readContext.  Debug this after finding a program that triggers it");
    memory->memcpy(&this->cpu, this->cpu->reg[4].u32, sizeof(CPU));
    //klog("signal return (threadId=%d)", thread->id);
    return -K_CONTINUE;
}

// https://github.com/torvalds/linux/blob/master/kernel/rseq.c
/*
struct rseq {
    U32 cpu_id_start;
    U32 cpu_id;
    U32 rseq_cs;
    U32 padding;
    U32 flags;
};
*/
// I'm not sure if this will every be able to be emulated properly, I might be stuck using Debian 11.  Debian 12 glibc uses this.
U32 KThread::rseq(U32 rseq, U32 rseq_len, U32 flags, U32 sig) {
    memory->writed(rseq, 0);
    memory->writed(rseq+4, -2); // RSEQ_CPU_ID_REGISTRATION_FAILED
    return -K_EACCES;
}

U32 KThread::set_robust_list(U32 head, U32 len) {
    if (len == 12) {
        this->robustList = head;
        return 0;
    }
    return -K_EINVAL;
}

U32 KThread::get_robust_list(U32 pid, U32 head_ptr, U32 len_ptr) {    
    KThread* thread;
    if (pid == 0) {
        thread = this;
    } else {
        thread = KSystem::getThreadById(pid);
        if (!thread) {
            return -K_ESRCH;
        }
    }
    if (!memory->canWrite(head_ptr, 4) || !memory->canWrite(len_ptr, 4)) {
        return -K_EFAULT;
    }
    memory->writed(head_ptr, this->robustList);
    memory->writed(len_ptr, 12);
    return 0;
}

void OPCALL onExitSignal(CPU* cpu, DecodedOp* op) {
    U64 count = cpu->instructionCount;

    cpu->pop32(); // signal
    cpu->pop32(); // address
    U32 context = cpu->pop32();
    cpu->thread->condStartWaitTime = cpu->pop32();
    cpu->thread->interrupted = cpu->pop32()!=0;
    U64 savedInSigMask = cpu->pop32();
    savedInSigMask |= (U64)cpu->pop32() << 32;
    U64 savedSigMask = cpu->pop32();
    savedSigMask |= (U64)cpu->pop32() << 32;

#ifdef LOG_OPS
    //klog("onExitSignal signal=%d info=%X context=%X stack=%X interrupted=%d", signal, address, context, cpu->reg[4].u32, cpu->thread->interrupted);
    //klog("    before context %.8X EAX=%.8X ECX=%.8X EDX=%.8X EBX=%.8X ESP=%.8X EBP=%.8X ESI=%.8X EDI=%.8X fs=%d(%X) fs18=%X", cpu->eip.u32, cpu->reg[0].u32, cpu->reg[1].u32, cpu->reg[2].u32, cpu->reg[3].u32, cpu->reg[4].u32, cpu->reg[5].u32, cpu->reg[6].u32, cpu->reg[7].u32, cpu->segValue[4], cpu->segAddress[4], cpu->segAddress[4]?readd(cpu->memory, cpu->segAddress[4]+0x18):0);
#endif
    readFromContext(cpu, context);
#ifdef LOG_OPS
    klog("    after  context %.8X EAX=%.8X ECX=%.8X EDX=%.8X EBX=%.8X ESP=%.8X EBP=%.8X ESI=%.8X EDI=%.8X fs=%d(%X) fs18=%X", cpu->eip.u32, cpu->reg[0].u32, cpu->reg[1].u32, cpu->reg[2].u32, cpu->reg[3].u32, cpu->reg[4].u32, cpu->reg[5].u32, cpu->reg[6].u32, cpu->reg[7].u32, cpu->seg[4].value, cpu->seg[4].address, cpu->seg[4].address ? readd(cpu->seg[4].address + 0x18) : 0);
#endif
    cpu->instructionCount = count;
    cpu->thread->inSignal--;
    cpu->thread->updateDebugTrapActive();
    
    cpu->thread->sigMask = savedSigMask;
    cpu->thread->inSigMask = savedInSigMask;

    {
        BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(cpu->thread->waitingForSignalToEndCond);
        BOXEDWINE_CONDITION_SIGNAL_ALL(cpu->thread->waitingForSignalToEndCond);
    }

    // A futex waiter can leave more process signals pending when it enters
    // the first handler. Dispatch against the restored context before decoding.
    deliverPendingProcessSignal(cpu->thread);
    cpu->nextOp = cpu->getNextOp();

    /*
    if (action->flags & K_SA_RESTORER) {
        push32(&thread->cpu, thread->cpu->eip.u32);
        thread->cpu->eip.u32 = action->restorer;
        while (thread->cpu->eip.u32!=savedState.eip.u32) {
            runCPU(&thread->cpu);
        }
    }
    */
}

// interrupted and condStartWaitTime are pushed because syscall's during the signal will clobber them
void KThread::runSignal(U32 signal, U32 trapNo, U32 errorNo, bool fault, const U32* signalInfo, std::unique_lock<std::mutex>* signalLock) {
    KSigAction* action = &this->process->sigActions[signal];
    if (action->handlerAndSigAction==K_SIG_DFL) {
        if (!signalIsIgnoredByDefault(signal)) {
            // A peer that must exit may be blocked in tgkill on our sigWaitCond.
            // A fatal signal has been claimed, so we won't register a new wait.
            if (signalLock) {
                signalLock->unlock();
            }
            process->signal(K_SIGKILL);
        }
    } else if (action->handlerAndSigAction != K_SIG_IGN) {
        U32 context = 0;
        U32 address = 0;
        U32 stack = this->cpu->reg[4].u32;
        U32 stackAddress = this->cpu->seg[SS].address + (stack & this->cpu->stackMask);
        U32 interrupted = 0;
        U64 savedSigMask = this->sigMask;
        U64 savedInSigMask = this->inSigMask;
        bool wasOnAlternateStack = this->isOnAlternateSignalStack(stackAddress);
        bool useAlternateStack = (action->flags & K_SA_ONSTACK) && this->alternateStack &&
            this->alternateStackSize && !wasOnAlternateStack;
        ChangeThread c(this);

        cpu->fillFlags();        

#ifdef LOG_OPS
        klog("runSignal %d", signal);
        klog("    before signal %.8X EAX=%.8X ECX=%.8X EDX=%.8X EBX=%.8X ESP=%.8X EBP=%.8X ESI=%.8X EDI=%.8X fs=%d(%X) fs18=%X", cpu->eip.u32, cpu->reg[0].u32, cpu->reg[1].u32, cpu->reg[2].u32, cpu->reg[3].u32, cpu->reg[4].u32, cpu->reg[5].u32, cpu->reg[6].u32, cpu->reg[7].u32, cpu->seg[4].value, cpu->seg[4].address, cpu->seg[4].address?readd(cpu->seg[4].address+0x18):0);
#endif
        this->inSigMask = action->mask | (this->inSignal ? this->inSigMask : this->sigMask);
        if (action->flags & K_SA_RESETHAND) {
            action->handlerAndSigAction=K_SIG_DFL;
        } else if (!(action->flags & K_SA_NODEFER)) {
            this->inSigMask|= 1ULL << (signal-1);
        }	
        U32 futexResult = -K_EINTR;
#ifndef BOXEDWINE_MULTI_THREADED
        bool wasFutex = interruptFutexWait(this, futexResult);
        if (this->waitingCond) {
            if (!wasFutex && !clockSleepEipCount && !(action->flags & K_SA_RESTART)) {
                interrupted = 1;
            }
            this->waitingCond->signalAll();
        }		
#endif
        // move to front of the queue
#ifndef BOXEDWINE_MULTI_THREADED
        unscheduleThread(this);
        scheduleThread(this);
#endif
		if (useAlternateStack) {
			context = this->alternateStack + this->alternateStackSize - CONTEXT_SIZE;
        } else {
	        context = stackAddress - CONTEXT_SIZE;
        }
        const U32 waitEipCount = futexWaitEipCount;
        if (waitEipCount) {
#ifdef BOXEDWINE_MULTI_THREADED
            futexReturnEip = cpu->eip.u32 + waitEipCount;
            if (!cpu->isBig()) {
                futexReturnEip = (U16)futexReturnEip;
            }
#endif
            // On x86 a caught signal interrupts timed waits even with SA_RESTART.
            // Leave an untimed restart at the syscall instruction so it checks
            // the word again. The handler may also redirect the saved EIP.
            if (futexResult != (U32)-K_EINTR || futexWaitTimed || !(action->flags & K_SA_RESTART)) {
                this->cpu->reg[0].u32 = futexResult;
                this->cpu->eip.u32 += waitEipCount;
            }
            futexWaitEipCount = 0;
#if defined(__TEST) && defined(BOXEDWINE_MULTI_THREADED)
            if (testBeforeFutexSignalSaveHook) {
                testBeforeFutexSignalSaveHook();
            }
#endif
        }
        if (clockSleepEipCount) {
            cpu->reg[0].u32 = interruptClockSleep();
            cpu->eip.u32 += clockSleepEipCount;
            clockSleepEipCount = 0;
        }
        if (this->sigsuspendActive) {
            // sigsuspend is never restarted, even for SA_RESTART handlers.
            // Save its EINTR return in this signal frame rather than relying
            // on the CPU dispatcher to reenter the syscall after the handler.
            this->cpu->reg[0].u32 = -K_EINTR;
            this->cpu->eip.u32 = this->sigsuspendReturnEip;
            if (this->inSignal) {
                savedInSigMask = this->sigsuspendSavedMask;
            } else {
                savedSigMask = this->sigsuspendSavedMask;
            }
            // Keep restoration in this frame so a nested handler can itself
            // call sigsuspend without overwriting its caller's saved mask.
            this->sigsuspendActive = false;
        }
        writeToContext(this, stack, context, wasOnAlternateStack, trapNo, errorNo);
        // Faults set RF in their saved frame; traps keep the original flags.
        if (fault) memory->writed(context + 0x54, cpu->flags | RF);
        this->cpu->flags &= ~(DF | TF | RF);
        // The interrupted instruction must not deliver a deferred debug trap
        // after execution has already transferred into the signal handler.
        this->cpu->debugTrapOnNextInstruction = false;
        this->cpu->pendingDebugTrap = false;
        this->cpu->pendingDebugTrapCode = 0;
        this->cpu->pendingDebugTrapDr6 = 0;

        this->cpu->stackMask = 0xFFFFFFFF;
        this->cpu->stackNotMask = 0;
        this->cpu->seg[SS].address = 0;
        this->cpu->reg[4].u32 = context;

        this->cpu->reg[4].u32 &= ~15;
        if (action->flags & K_SA_SIGINFO) {
            this->cpu->reg[4].u32 -= INFO_SIZE;
            address = this->cpu->reg[4].u32;
            // Every delivery carries its own siginfo. Without one, describe
            // the signal as raised by the kernel.
            U32 kernelInfo[K_SIG_INFO_SIZE] = {};
            kernelInfo[0] = signal;
            kernelInfo[2] = K_SI_KERNEL;
            const U32* info = signalInfo ? signalInfo : kernelInfo;
            for (U32 i = 0; i < K_SIG_INFO_SIZE; i++) {
                memory->writed(address + i * 4, info[i]);
            }
        }
        this->cpu->push32((U32)(savedSigMask >> 32));
        this->cpu->push32((U32)savedSigMask);
        this->cpu->push32((U32)(savedInSigMask >> 32));
        this->cpu->push32((U32)savedInSigMask);
        if (action->flags & K_SA_SIGINFO) {
                        
            this->cpu->push32(interrupted);
            this->cpu->push32(this->condStartWaitTime);
            this->cpu->push32(context);
            this->cpu->push32(address);			
            this->cpu->push32(signal);
            this->cpu->reg[0].u32 = signal;
            this->cpu->reg[1].u32 = address;
            this->cpu->reg[2].u32 = context;	
        } else {
            this->cpu->reg[0].u32 = signal;
            this->cpu->reg[1].u32 = 0;
            this->cpu->reg[2].u32 = 0;	
            this->cpu->push32(interrupted);
            this->cpu->push32(this->condStartWaitTime);
            this->cpu->push32(context);
            this->cpu->push32(0);			
            this->cpu->push32(signal);
        }
#ifdef LOG_OPS
        klog("    context %X interrupted %d", context, interrupted);
#endif
        this->cpu->push32(SIG_RETURN_ADDRESS);
        this->cpu->eip.u32 = action->handlerAndSigAction;

        this->inSignal++;
        this->updateDebugTrapActive();

        this->cpu->setSegment(CS, BOXEDWINE_INTERNAL_USER_CODE_SELECTOR);
        this->cpu->setSegment(SS, BOXEDWINE_INTERNAL_USER_DATA_SELECTOR);
        this->cpu->setSegment(DS, BOXEDWINE_INTERNAL_USER_DATA_SELECTOR);
        this->cpu->setSegment(ES, BOXEDWINE_INTERNAL_USER_DATA_SELECTOR);
        this->cpu->setIsBig(1);
#ifdef BOXEDWINE_MULTI_THREADED
        if (waitEipCount) {
            // Only a complete frame can receive the final futex result.
            futexSignalContext = context;
        }
        if (!this->startSignal) {
            BOXEDWINE_CONDITION cond;
            {
                BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(this->waitingCondSync);
                cond = this->waitingCond;
                if (cond) {
                    this->startSignal = true;
                }
            }
            if (cond) {
                BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(cond);
                BOXEDWINE_CONDITION_SIGNAL_ALL(cond);
            }
        }
#endif
    } else {
        //klog("%x/%x ignore runSignal %d", this->id, this->process->id, signal);
    }
}

// bit 0 - 0 = no page found, 1 = protection fault
// bit 1 - 0 = read access, 1 = write access
// bit 2 - 0 = kernel-mode access, 1 = user mode access
// bit 3 - 0 = n/a, 1 = use of reserved bit detected
// bit 4 - 0 = n/a, 1 = fault was an instruction fetch

namespace {

U32 pageFaultError(bool protectionFault, bool writeFault, bool executeFault) {
    U32 error = 4 | (protectionFault ? 1 : 0); // guest user-mode access
    if (writeFault) {
        error |= 2;
    }
    if (executeFault) {
        error |= 0x10;
    }
    return error;
}

}

void KThread::seg_mapper(U32 address, bool readFault, bool writeFault, bool throwException, bool executeFault) {
    this->lastPageFaultAddress = address;
    if (this->process->sigActions[K_SIGSEGV].handlerAndSigAction!=K_SIG_IGN && this->process->sigActions[K_SIGSEGV].handlerAndSigAction!=K_SIG_DFL) {
        U32 signalInfo[K_SIG_INFO_SIZE] = {};
        signalInfo[0] = K_SIGSEGV;
        signalInfo[2] = 1; // SEGV_MAPERR
        signalInfo[3] = address;
        this->runSignal(K_SIGSEGV, EXCEPTION_PAGE_FAULT, pageFaultError(false, writeFault, executeFault), true, signalInfo);
        if (throwException) {
            throw 2;
        }
    } else {
        this->memory->logPageFault(this, address);
    }
}

// motorhead demo installer, tomb raider 3 demo will trigger this
void KThread::seg_access(U32 address, bool readFault, bool writeFault, bool throwException, bool executeFault) {
    this->lastPageFaultAddress = address;
    if (this->process->sigActions[K_SIGSEGV].handlerAndSigAction!=K_SIG_IGN && this->process->sigActions[K_SIGSEGV].handlerAndSigAction!=K_SIG_DFL) {

        U32 signalInfo[K_SIG_INFO_SIZE] = {};
        signalInfo[0] = K_SIGSEGV;
        signalInfo[2] = 2; // SEGV_ACCERR
        signalInfo[3] = address;
        // Linux uses a non-present PTE for PROT_NONE, even though the VMA
        // exists and the signal code is SEGV_ACCERR.
        bool present = (this->memory->getPageFlags(address >> K_PAGE_SHIFT) & PAGE_PERMISSION_MASK) != 0;
        this->runSignal(K_SIGSEGV, EXCEPTION_PAGE_FAULT, pageFaultError(present, writeFault, executeFault), true, signalInfo);
        if (throwException) {
            throw 1;
        }
    } else {
        this->memory->logPageFault(this, address);
    }
}

void KThread::seg_instructionFetch(U32 address, bool throwException) {
    if (this->memory->isPageMapped(address >> K_PAGE_SHIFT)) {
        this->seg_access(address, false, false, throwException, true);
    } else {
        this->seg_mapper(address, false, false, throwException, true);
    }
}

void KThread::clone(KThread* from, bool copySignalFrames) {
    this->lastPageFaultAddress = from->lastPageFaultAddress;
    this->sigMask = !copySignalFrames && from->inSignal ? from->inSigMask : from->sigMask;
    // fork copies the guest stack, including any nested signal frames. Keep
    // both the active handler mask and the state needed by sigreturn.
    this->inSigMask = copySignalFrames ? from->inSigMask : 0;
    this->inSignal = copySignalFrames ? from->inSignal : 0;
    this->sigsuspendSavedMask = from->sigsuspendSavedMask;
    this->sigsuspendReturnEip = from->sigsuspendReturnEip;
    this->sigsuspendActive = copySignalFrames && from->sigsuspendActive;
    this->cpu->clone(from->cpu);
    this->cpu->thread = this;
}

U32 KThread::modify_ldt(U32 func, U32 ptr, U32 count) {
    if (func == 1 || func == 0x11) {
        int index = memory->readd(ptr);
        U32 address = memory->readd(ptr + 4);
        U32 limit = memory->readd(ptr + 8);
        U32 flags = memory->readd(ptr + 12);

        if (index>=0 && index<LDT_ENTRIES) {
            struct user_desc* ldt = this->getLDT(index);            
            
            ldt->entry_number = index;
            ldt->limit = limit;
            ldt->base_addr = address;
            ldt->flags = flags;
        } else {
            kpanic_fmt("syscall_modify_ldt invalid index: %d", index);
        }
        return 0;
    } else if (func == 0) {
        int index = memory->readd(ptr);
        if (index>=0 && index<LDT_ENTRIES) {
            struct user_desc* ldt = this->getLDT(index);

            memory->writed(ptr + 4, ldt->base_addr);
            memory->writed(ptr + 8, ldt->limit);
            memory->writed(ptr + 12, ldt->flags);
        } else {
            kpanic_fmt("syscall_modify_ldt invalid index: %d", index);
        }
        return 16;
    } else {
        kpanic_fmt("syscall_modify_ldt unknown func: %d", func);
        return -K_ENOSYS;
    }
}

U32 KThread::nanoSleep(U64 nano) {
    U32 millies = (U32)(nano / 1000000);
    if (millies > NUMBER_OF_MILLIES_TO_SPIN_FOR_WAIT) {
        return sleep(millies);
    }
    return Platform::nanoSleep(nano);
}

#define K_TIMER_ABSTIME 1

U32 KThread::interruptClockSleep() {
    if (clockSleepRemain) {
        if (!memory->canWrite(clockSleepRemain, clockSleepTime64 ? 16 : 8)) {
            return -K_EFAULT;
        }
        U64 now = waitClockUs(this, false);
        U64 left = now < clockSleepDeadlineUs ? clockSleepDeadlineUs - now : 0;
        if (clockSleepTime64) {
            memory->writeq(clockSleepRemain, left / 1000000);
            memory->writeq(clockSleepRemain + 8, (left % 1000000) * 1000);
        } else {
            memory->writed(clockSleepRemain, (U32)(left / 1000000));
            memory->writed(clockSleepRemain + 4, (U32)(left % 1000000) * 1000);
        }
    }
    return -K_EINTR;
}

U32 KThread::clockNanoSleep(U32 clock, U32 flags, U32 request, U32 remain, bool time64, U32 eipCount) {
    if (!clockSleepEipCount) {
        if ((flags & ~K_TIMER_ABSTIME) || (S32)clock < 0 || clock == 2 || clock == 3) {
            return -K_EINVAL;
        }
        U64 now;
        U32 error = KSystem::getClockMicroseconds(this, clock, now);
        if (error) {
            return error;
        }
        if (!request) {
            return -K_EFAULT;
        }
        U64 duration;
        error = readGuestTimespecUs(memory, request, time64, duration);
        if (error) {
            return error;
        }
        const bool absolute = flags & K_TIMER_ABSTIME;
        clockSleepRealtime = absolute && KSystem::isRealtimeClock(clock);
        clockSleepRemain = absolute ? 0 : remain;
        clockSleepTime64 = time64;
        if (!absolute) {
            now = waitClockUs(this, false);
            duration = now + std::min(duration, UINT64_MAX - now);
        }
        clockSleepDeadlineUs = duration;
        clockSleepEipCount = eipCount;
    }

    for (;;) {
        // Close the check-to-sleep gap against both tgkill and signalProcess,
        // just as for a futex wait. Run handlers without holding sleepCond.
#ifdef BOXEDWINE_MULTI_THREADED
        std::unique_lock<std::mutex> signalLock(sigWaitCond->m);
        startSignal = false;
        if (!clockSleepEipCount) {
            return -K_CONTINUE; // SIGQUIT already installed its handler
        }
#endif
        if (terminating) {
            clockSleepEipCount = 0;
            return -K_EINTR;
        }
        if (pendingSignals || process->pendingSignals) {
#ifdef BOXEDWINE_MULTI_THREADED
            bool claimed = runSignals(&signalLock);
#else
            bool claimed = runSignals();
#endif
            if (!clockSleepEipCount || terminating) {
                clockSleepEipCount = 0;
                return -K_CONTINUE;
            }
            if (claimed) {
                continue; // ignored signal
            }
        }
        const U64 now = waitClockUs(this, clockSleepRealtime);
        if (now >= clockSleepDeadlineUs) {
            clockSleepEipCount = 0;
            return 0;
        }
        U32 waitMs = deadlineWaitMs(clockSleepDeadlineUs - now, clockSleepRealtime);
        BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(sleepCond);
#ifdef BOXEDWINE_MULTI_THREADED
        {
            BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(waitingCondSync);
            if (process->pendingSignals & ~(inSignal ? inSigMask : sigMask)) {
                continue;
            }
            waitingCond = sleepCond;
        }
        signalLock.unlock();
#endif
        BOXEDWINE_CONDITION_WAIT_TIMEOUT(sleepCond, waitMs);
    }
}

U32 KThread::sleep(U32 ms) {
    if (ms <= NUMBER_OF_MILLIES_TO_SPIN_FOR_WAIT) {
        return Platform::nanoSleep(((U64)ms) * 1000000l);
    }
    return waitForMillies(ms);
}

// Blocks (multi-threaded) or deschedules (single-threaded, returns -K_WAIT and the
// syscall is run again) until ms have passed. Never spins.
U32 KThread::waitForMillies(U32 ms) {
    while (true) {
        U32 waitTime = ms;
        if (!this->condStartWaitTime) {
            this->condStartWaitTime = KSystem::getMilliesSinceStart();
        } else {
            U32 diff = KSystem::getMilliesSinceStart() - this->condStartWaitTime;
            if (diff >= ms) {
                this->condStartWaitTime = 0;
                return 0;
            }
            waitTime = ms - diff;
        }

        {
            BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(this->sleepCond);
            BOXEDWINE_CONDITION_WAIT_TIMEOUT(this->sleepCond, waitTime);
        }
#ifdef BOXEDWINE_MULTI_THREADED
		if (this->terminating) {
			return -K_EINTR;
		}
        if (KThread::currentThread()->startSignal) {
            KThread::currentThread()->startSignal = false;
            return -K_CONTINUE;
        }
#endif
    }
}

// Clock-spin parking
//
// A guest that busy-waits on its own clock, such as a frame limiter polling
// QueryPerformanceCounter or timeGetTime (both end in clock_gettime under Wine),
// keeps a core at 100% re-reading a value that cannot reach its deadline for up
// to a millisecond. In single-threaded builds it also takes scheduler slices from
// every other guest thread. Blocking inside a clock read is always legal, since a
// real kernel can preempt a thread there, so after enough back-to-back reads that
// look like a spin the thread sleeps until the next millisecond.
//
// A read continues a run only if, since the previous clock read on this thread:
//  - no other syscall was made (ksyscall resets the run), so a game loop that
//    renders or pumps messages between reads never builds one;
//  - the syscall EIP and ESP are unchanged: one call site at one stack depth;
//  - the millisecond is unchanged, so a loop that reads once per frame never does;
//  - little guest work happened: guest instructions in single-threaded builds,
//    wall-clock microseconds in multi-threaded builds, which have no per-thread
//    instruction counter. This keeps out code that reads the clock once per object.
// A thread parks at most once per millisecond, so it cannot ping-pong forever on
// a clock that is not advancing.
//
// GetTickCount is not covered: Wine reads it from KUSER_SHARED_DATA without a syscall.

static std::atomic<U64> clockSpinReads(0);
static std::atomic<U64> clockSpinParks(0);
static std::atomic<U64> clockSpinParkedUs(0);

// Park-site tracing (debug): Module._boxedwine_clock_spin_trace(1) starts recording the
// guest stack at every park, Module._boxedwine_clock_spin_trace(2) logs the top sites
// and clears them, 0 stops. Return addresses are found by scanning the stack for values
// that follow a call instruction; the scan follows Wine's syscall frame back onto the
// PE user stack once.
static bool clockSpinTraceOn = false;
static std::mutex clockSpinTraceMutex;
static std::map<std::vector<U32>, U32> clockSpinTraceSites;
static std::map<U32, BString> clockSpinTraceNames; // address -> module+offset, filled when first seen

static bool clockSpinLooksLikeReturn(KMemory* mem, U32 v) {
    if (v < 0x10000 || !mem->canExec(v >> 12) || !mem->canRead(v - 7, 7)) {
        return false;
    }
    if (mem->readb(v - 5) == 0xE8) return true; // call rel32
    U8 m2 = mem->readb(v - 1);
    if (mem->readb(v - 2) == 0xFF && m2 >= 0xD0 && m2 <= 0xD7) return true; // call reg
    U8 m3 = mem->readb(v - 2);
    if (mem->readb(v - 3) == 0xFF && ((m3 & 0xF8) == 0x50 || m3 == 0x14 || (m3 & 0xF8) == 0x10)) return true; // call [reg+d8], [sib]
    U8 m6 = mem->readb(v - 5);
    if (mem->readb(v - 6) == 0xFF && (m6 == 0x15 || (m6 & 0xF8) == 0x90)) return true; // call [abs], [reg+d32]
    if (mem->readb(v - 7) == 0xFF && mem->readb(v - 6) == 0x94) return true; // call [sib+d32]
    if (mem->readb(v - 4) == 0xFF && mem->readb(v - 3) == 0x54) return true; // call [sib+d8]
    return false;
}

static BString clockSpinDescribe(KThread* thread, U32 v) {
    KMemory* mem = thread->memory;
    // PE image: look back for an MZ header on a 64K boundary
    for (U32 base = v & 0xFFFF0000, i = 0; i < 256 && base; i++, base -= 0x10000) {
        if (!mem->canRead(base, 0x40) || mem->readw(base) != 0x5A4D) {
            continue;
        }
        U32 pe = base + mem->readd(base + 0x3C);
        if (!mem->canRead(pe, 0x80) || mem->readd(pe) != 0x4550) {
            continue;
        }
        BString name;
        U32 exportRva = mem->readd(pe + 0x78);
        if (exportRva && mem->canRead(base + exportRva, 16)) {
            U32 nameAddr = base + mem->readd(base + exportRva + 12);
            for (int c = 0; c < 64 && mem->canRead(nameAddr + c, 1); c++) {
                U8 ch = mem->readb(nameAddr + c);
                if (!ch) break;
                name += (char)ch;
            }
        }
        if (name.isEmpty()) name = "pe";
        return BString::valueOf(v, 16) + "=" + name + "@" + BString::valueOf(base, 16) + "+" + BString::valueOf(v - base, 16);
    }
    MappedFilePtr mf = thread->process->getMappedFileForRange(v, 1);
    if (mf && mf->file && mf->file->openFile && mf->file->openFile->node) {
        BString path = mf->file->openFile->node->path;
        int slash = path.lastIndexOf('/');
        return BString::valueOf(v, 16) + "=" + path.substr(slash + 1) + "+" + BString::valueOf(v - mf->address + (U32)mf->offset, 16);
    }
    return BString::valueOf(v, 16);
}

static int clockSpinRawDumps = 0;

static void clockSpinRecordSite(CPU* cpu) {
    KMemory* mem = cpu->memory;
    if (clockSpinRawDumps > 0) {
        clockSpinRawDumps--;
        U32 sp = cpu->reg[4].u32;
        klog_fmt("clock spin raw: tid=%d eip=%x esp=%x ebp=%x", cpu->thread->id, cpu->eip.u32, sp, cpu->reg[5].u32);
        for (U32 i = 0; i < 160 && mem->canRead(sp + i * 4, 4); i++) {
            U32 v = mem->readd(sp + i * 4);
            if (clockSpinLooksLikeReturn(mem, v)) {
                klog_fmt("clock spin raw: +%03x %s", i * 4, clockSpinDescribe(cpu->thread, v).c_str());
            } else {
                klog_fmt("clock spin raw: +%03x %x", i * 4, v);
            }
        }
        U32 bp = cpu->reg[5].u32;
        for (int f = 0; f < 16 && bp && mem->canRead(bp, 8); f++) {
            U32 ret = mem->readd(bp + 4);
            klog_fmt("clock spin raw: ebp chain %x ret %s", bp, clockSpinDescribe(cpu->thread, ret).c_str());
            U32 nextBp = mem->readd(bp);
            if (nextBp <= bp) break;
            bp = nextBp;
        }
    }
    std::vector<U32> key;
    key.push_back(cpu->eip.u32);
    // frame-pointer chain first: it crosses Wine's syscall stack switch, while the scan below does not
    U32 bp = cpu->reg[5].u32;
    U32 userBp = 0; // first frame on the other side of the syscall stack switch
    for (int f = 0; f < 8 && bp && mem->canRead(bp, 8); f++) {
        if (!userBp && (bp - cpu->reg[4].u32) > 0x10000) {
            userBp = bp;
        }
        key.push_back(mem->readd(bp + 4));
        U32 nextBp = mem->readd(bp);
        if (nextBp <= bp) break;
        bp = nextBp;
    }
    key.push_back(0xFFFFFFFF);
    // frameless callers (MSVC /O2) leave no ebp frames: scan the user stack above the first user frame
    U32 a = userBp ? userBp + 8 : cpu->reg[4].u32;
    bool jumped = false;
    for (U32 i = 0; i < 256 && key.size() < 22; i++, a += 4) {
        if (!mem->canRead(a, 8)) {
            break;
        }
        U32 v = mem->readd(a);
        if (!clockSpinLooksLikeReturn(mem, v)) {
            continue;
        }
        key.push_back(v);
        // Wine's i386 syscall frame holds the user eip followed by the user esp
        U32 next = mem->readd(a + 4);
        if (!userBp && !jumped && next > 0x10000 && (next & 3) == 0 && mem->canRead(next, 4) && mem->canWrite(next >> 12) && !mem->canExec(next >> 12) && (next < a || next > a + 0x10000)) {
            key.push_back(0xFFFFFFFF); // marks the stack switch
            jumped = true;
            a = next - 4;
        }
    }
    std::lock_guard<std::mutex> lock(clockSpinTraceMutex);
    clockSpinTraceSites[key]++;
    for (U32 v : key) {
        if (v != 0xFFFFFFFF && !clockSpinTraceNames.count(v)) {
            clockSpinTraceNames[v] = clockSpinDescribe(cpu->thread, v);
        }
    }
}

static void clockSpinDumpSites() {
    std::vector<std::pair<U32, std::vector<U32>>> sorted;
    std::lock_guard<std::mutex> lock(clockSpinTraceMutex);
    {
        for (auto& it : clockSpinTraceSites) {
            sorted.push_back({it.second, it.first});
        }
        clockSpinTraceSites.clear();
    }
    std::sort(sorted.begin(), sorted.end(), [](auto& x, auto& y) { return x.first > y.first; });
    for (size_t i = 0; i < sorted.size() && i < 12; i++) {
        BString line = BString::valueOf(sorted[i].first) + " parks:";
        for (U32 v : sorted[i].second) {
            line += " ";
            if (v == 0xFFFFFFFF) line += "|"; else line += clockSpinTraceNames[v];
        }
        klog_fmt("clock spin site %s", line.c_str());
    }
}

// Return addresses above the first user-mode frame, hashed. A loop that spins on the clock
// reads it through the same call chain every time. 3DMark's driver layer reads it twice per
// vertex buffer lock (a statistics timer before and after Lock) from one stack depth, so
// EIP and ESP match while the callers differ.
static U32 clockSpinCallerSignature(CPU* cpu) {
    KMemory* mem = cpu->memory;
    U32 esp = cpu->reg[4].u32;
    U32 start = esp;
    U32 bp = cpu->reg[5].u32;
    // Wine runs the unix side of a syscall on its own stack; its ebp chain leads back to the user stack
    for (int f = 0; f < 6 && bp && mem->canRead(bp, 8); f++) {
        if (bp - esp > 0x10000) {
            start = bp + 4;
            break;
        }
        U32 next = mem->readd(bp);
        if (next <= bp) {
            break;
        }
        bp = next;
    }
    U32 sig = 0;
    for (U32 i = 0, a = start; i < 48 && mem->canRead(a, 4); i++, a += 4) {
        U32 v = mem->readd(a);
        if (clockSpinLooksLikeReturn(mem, v)) {
            sig = sig * 31 + v;
        }
    }
    return sig;
}

U32 KThread::clockSpinGate() {
    clockSpinReads.fetch_add(1, std::memory_order_relaxed);
    ClockSpinState& s = this->clockSpin;
    if (s.parking) {
        return finishClockSpinPark();
    }
    if (!KSystem::clockSpinPark) {
        s.count = 0;
        return 0;
    }
    U64 now = KSystem::getMicroCounter();
    U64 ms = now / 1000;
#ifdef BOXEDWINE_MULTI_THREADED
    U64 work = now;
    bool littleWork = s.count && work - s.lastWork <= KSystem::clockSpinMaxGapUs;
#else
    U64 work = cpu->blockInstructionCount;
    // blockInstructionCount restarts each scheduler slice: a smaller value means the run was interrupted
    bool littleWork = s.count && work >= s.lastWork && work - s.lastWork <= KSystem::clockSpinMaxWork;
#endif
    U32 esp = cpu->reg[4].u32;
    bool sameSite = littleWork && ms == s.ms && esp == s.esp && cpu->eip.u32 == s.eip;
    // The caller chain costs a stack scan, so only the last 3 reads before a park compare it
    U32 firstChecked = KSystem::clockSpinMinReads > 3 ? KSystem::clockSpinMinReads - 2 : 2;
    if (sameSite && KSystem::clockSpinCheckCallers && s.count + 1 >= firstChecked) {
        U32 sig = clockSpinCallerSignature(cpu);
        if (s.count + 1 == firstChecked) {
            s.sig = sig;
        } else if (sig != s.sig) {
            sameSite = false;
        }
    }
    if (sameSite) {
        s.count++;
    } else {
        s.count = 1;
        s.ms = ms;
        s.esp = esp;
        s.eip = cpu->eip.u32;
    }
    s.lastWork = work;
    if (s.count < KSystem::clockSpinMinReads || (s.parkedMs == ms && s.parkStart)) {
        return 0;
    }
    s.count = 0;
    s.parking = true;
    s.parkedMs = ms;
    s.parkStart = now;
    clockSpinParks.fetch_add(1, std::memory_order_relaxed);
    if (clockSpinTraceOn) {
        clockSpinRecordSite(cpu);
    }
    return finishClockSpinPark();
}

U32 KThread::finishClockSpinPark() {
    U32 result = waitForMillies(1);
    if (result == (U32)(-K_WAIT)) {
        return result; // single-threaded: descheduled, this syscall runs again when the timer fires
    }
    this->clockSpin.parking = false;
    this->condStartWaitTime = 0;
    clockSpinParkedUs.fetch_add(KSystem::getMicroCounter() - this->clockSpin.parkStart, std::memory_order_relaxed);
    if (result == (U32)(-K_CONTINUE) || result == (U32)(-K_EINTR)) {
        return result; // a signal or thread exit interrupted the park
    }
    return 0;
}

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
extern "C" {
// From the browser console, pass -1 to keep a value:
//   Module._boxedwine_clock_spin_config(enabled, minReads, maxWork, maxGapUs)
EMSCRIPTEN_KEEPALIVE void boxedwine_clock_spin_config(int enabled, int minReads, int maxWork, int maxGapUs) {
    if (enabled >= 0) KSystem::clockSpinPark = enabled != 0;
    if (minReads > 0) KSystem::clockSpinMinReads = (U32)minReads;
    if (maxWork >= 0) KSystem::clockSpinMaxWork = (U32)maxWork;
    if (maxGapUs >= 0) KSystem::clockSpinMaxGapUs = (U32)maxGapUs;
    klog_fmt("clock spin park: enabled=%d minReads=%d maxWork=%d maxGapUs=%d", KSystem::clockSpinPark ? 1 : 0, KSystem::clockSpinMinReads, KSystem::clockSpinMaxWork, KSystem::clockSpinMaxGapUs);
}

// 0/1 turns the caller check off/on (A/B testing):  Module._boxedwine_clock_spin_callers(on)
EMSCRIPTEN_KEEPALIVE void boxedwine_clock_spin_callers(int on) {
    KSystem::clockSpinCheckCallers = on != 0;
    klog_fmt("clock spin park: caller check=%d", on != 0 ? 1 : 0);
}

// 1 records the guest stack at each park, 2 logs the top park sites and clears them, 0 stops:
//   Module._boxedwine_clock_spin_trace(mode)
EMSCRIPTEN_KEEPALIVE void boxedwine_clock_spin_trace(int mode) {
    if (mode == 2) {
        clockSpinDumpSites();
        return;
    }
    if (mode >= 10) {
        clockSpinRawDumps = mode - 10; // raw stack dumps of the next parks
        clockSpinTraceOn = true;
        return;
    }
    clockSpinTraceOn = mode != 0;
}

// Logs clock reads, parks and time parked since the previous call:
//   Module._boxedwine_clock_spin_stats()
EMSCRIPTEN_KEEPALIVE void boxedwine_clock_spin_stats() {
    static U64 lastTime;
    U64 now = KSystem::getMicroCounter();
    U64 reads = clockSpinReads.exchange(0);
    U64 parks = clockSpinParks.exchange(0);
    U64 parkedUs = clockSpinParkedUs.exchange(0);
    double seconds = lastTime ? (now - lastTime) / 1000000.0 : 0.0;
    lastTime = now;
    if (seconds > 0) {
        klog_fmt("clock spin park: %.1f s, %.0f clock reads/s, %.0f parks/s, parked %.0f ms/s (enabled=%d)", seconds, reads / seconds, parks / seconds, parkedUs / seconds / 1000.0, KSystem::clockSpinPark ? 1 : 0);
    } else {
        klog_fmt("clock spin park: counters reset (enabled=%d)", KSystem::clockSpinPark ? 1 : 0);
    }
}
}
#endif

U32 KThread::sigprocmask(U32 how, U32 set, U32 oset, U32 sigsetSize) {
    U64& currentMask = this->inSignal ? this->inSigMask : this->sigMask;
    if (oset!=0) {
        if (sigsetSize==4) {
            memory->writed(oset, (U32)currentMask);
        } else if (sigsetSize==8) {
            memory->writeq(oset, currentMask);
        } else {
            klog_fmt("sigprocmask: can't handle sigsetSize=%d", sigsetSize);
        }
        //klog("syscall_sigprocmask oset=%X", thread->sigMask);
    }
    if (set!=0) {
        U64 mask = 0;
        
        if (sigsetSize==4) {
            mask = memory->readd(set);
        } else if (sigsetSize==8) {
            mask = memory->readq(set);
        } else {
            klog_fmt("sigprocmask: can't handle sigsetSize=%d", sigsetSize);
        }
        if (how == K_SIG_BLOCK) {
            currentMask |= mask;
            //klog("syscall_sigprocmask block %X(%X)", set, thread->sigMask);
        } else if (how == K_SIG_UNBLOCK) {
            currentMask &= ~mask;
            //klog("syscall_sigprocmask unblock %X(%X)", set, thread->sigMask);
        } else if (how == K_SIG_SETMASK) {
            currentMask = mask;
            //klog("syscall_sigprocmask set %X(%X)", set, thread->sigMask);
        } else {
            kpanic_fmt("sigprocmask how %d unsupported", how);
        }
    }
    return 0;
}

// Writes a 128-byte guest siginfo_t: the words Boxedwine keeps, then zeros.
static void writeSigtimedwaitInfo(KMemory* memory, U32 address, const U32* info) {
    if (!address) {
        return;
    }
    for (U32 i = 0; i < 32; i++) {
        memory->writed(address + i * 4, i < K_SIG_INFO_SIZE ? info[i] : 0);
    }
}

U32 KThread::sigtimedwait(U32 set, U32 info, U32 timeout, U32 sizeofSet, bool time64) {
    BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(sigWaitCond);
    if (sizeofSet != 8 && sizeofSet != 4) {
        return -K_EINVAL;
    }
    if (!memory->canRead(set, sizeofSet) || (info && !memory->canWrite(info, 128))) {
        return -K_EFAULT;
    }
    U64 timeoutUs;
    U32 error = readGuestTimespecUs(memory, timeout, time64, timeoutUs);
    if (error) {
        return error;
    }
    U64 mask = sizeofSet == 8 ? memory->readq(set) : memory->readd(set);
    mask &= ~((1ULL << (K_SIGKILL - 1)) | (1ULL << (K_SIGSTOP - 1)));

    // Publish before the pending check. A process signal queued after that
    // check will lock sigWaitCond to notify us, even during registration.
    sigWaitMask = mask;
    auto finish = [&](U32 result) {
        sigWaitMask = 0;
        condStartWaitTime = 0;
        return result;
    };
    for (;;) {
        if (foundWaitSignal) {
            U32 signal = (U32)foundWaitSignal;
            foundWaitSignal = 0;
            if (mask & (1ULL << (signal - 1))) {
                writeSigtimedwaitInfo(memory, info, foundWaitSignalInfo);
                return finish(signal);
            }
            queuePendingSignal(signal, foundWaitSignalInfo);
        }
        U32 signalInfo[K_SIG_INFO_SIZE];
        U32 signal = takePendingSignal(mask, signalInfo);
        if (signal) {
            writeSigtimedwaitInfo(memory, info, signalInfo);
            return finish(signal);
        }
        if (terminating) {
            return finish(-K_EINTR);
        }
        if (timeout) {
            // Single-threaded waits return -K_WAIT and re-enter here.
            U32 now = KSystem::getMilliesSinceStart();
            if (!condStartWaitTime) {
                condStartWaitTime = now;
            }
            U64 elapsed = (U64)(now - condStartWaitTime) * 1000;
            if (elapsed >= timeoutUs) {
                return finish(-K_EAGAIN);
            }
            U32 left = deadlineWaitMs(timeoutUs - elapsed, false);
            BOXEDWINE_CONDITION_WAIT_TIMEOUT(sigWaitCond, left);
        } else {
            BOXEDWINE_CONDITION_WAIT(sigWaitCond);
        }
#ifdef BOXEDWINE_MULTI_THREADED
        if (startSignal) {
            startSignal = false;
            return finish(-K_CONTINUE);
        }
#endif
    }
}

U32 KThread::sigsuspend(U32 mask, U32 sigsetSize, U32 eipCount) {
    if (sigsetSize != 4 && sigsetSize != 8) {
        return -K_EINVAL;
    }
#ifdef BOXEDWINE_MULTI_THREADED
    // signal() holds sigWaitCond while checking the mask and publishing a
    // thread signal. Do not let it miss the transition into this wait.
    std::unique_lock<std::mutex> signalLock(this->sigWaitCond->m);
#endif
    BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(this->waitingForSignalToEndCond);
    if (!this->sigsuspendActive) {
        U64& currentMask = this->inSignal ? this->inSigMask : this->sigMask;
        U64 temporaryMask = sigsetSize == 4 ? memory->readd(mask) : memory->readq(mask);
        temporaryMask &= ~((1ULL << (K_SIGKILL - 1)) | (1ULL << (K_SIGSTOP - 1)));
        this->sigsuspendSavedMask = currentMask;
        this->sigsuspendReturnEip = this->cpu->eip.u32 + eipCount;
        this->sigsuspendActive = true;
        currentMask = temporaryMask;
    }
    if (this->runSignals()) {
        return -K_CONTINUE;
    }
#ifdef BOXEDWINE_MULTI_THREADED
    {
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(this->waitingCondSync);
        this->waitingCond = this->waitingForSignalToEndCond;
    }
    signalLock.unlock();
#endif
    BOXEDWINE_CONDITION_WAIT(this->waitingForSignalToEndCond);
#ifdef BOXEDWINE_MULTI_THREADED
    this->startSignal = false;
    return -K_CONTINUE; // so that cpu.eip is not incremented by syscall
#endif
}

bool KThread::isOnAlternateSignalStack(U32 stackAddress) const {
    return this->alternateStack && this->alternateStackSize && stackAddress > this->alternateStack &&
        (U64)stackAddress - this->alternateStack <= this->alternateStackSize;
}

U32 KThread::signalstack(U32 ss, U32 oss) {
    U32 stackAddress = this->cpu->seg[SS].address + (this->cpu->reg[4].u32 & this->cpu->stackMask);
    bool onAlternateStack = this->isOnAlternateSignalStack(stackAddress);

    if (oss!=0) {
        if (!this->memory->canWrite(oss, 12)) {
            return -K_EFAULT;
        }
        memory->writed(oss, this->alternateStack);
        memory->writed(oss + 4, this->alternateStack && this->alternateStackSize ?
            (onAlternateStack ? K_SS_ONSTACK : 0) : K_SS_DISABLE);
        memory->writed(oss + 8, this->alternateStack && this->alternateStackSize ? this->alternateStackSize : 0);
    }
    if (ss!=0) {
        if (!this->memory->canRead(ss, 12)) {
            return -K_EFAULT;
        }
        if (onAlternateStack) {
            return -K_EPERM;
        }
        U32 flags = memory->readd(ss + 4);
        if (flags & K_SS_DISABLE) {
            this->alternateStack = 0;
            this->alternateStackSize = 0;
        } else {
            this->alternateStack = memory->readd(ss);
            this->alternateStackSize = memory->readd(ss + 8);
        }
    }
    return 0;
}

#ifdef BOXEDWINE_MULTI_THREADED
#ifdef __EMSCRIPTEN__
void KThread::beginCpuSlice() {
    sliceStartUs = KSystem::getMicroCounter();
}

bool KThread::endCpuSlice() {
    if (sliceStartUs == UINT64_MAX) {
        return false;
    }
    userTime += KSystem::getMicroCounter() - sliceStartUs;
    sliceStartUs = UINT64_MAX;
    return true;
}
#else
void KThread::startCpuClock() {
    // A guest can exist before its host thread starts. Publish only after
    // taking the baseline, so an unstarted thread contributes zero.
    U64 handle = Platform::openThreadCpuClock();
    if (handle) {
        Platform::readThreadCpuClock(handle, cpuClockBase.user, cpuClockBase.kernel);
        nativeCpuClock.store(handle, std::memory_order_release);
    }
}
#endif
#endif

KCpuTime KThread::getCpuTimes() const {
#ifndef BOXEDWINE_MULTI_THREADED
    return {userTime, kernelTime};
#elif defined(__EMSCRIPTEN__)
    return {userTime.load(), 0};
#else
    KCpuTime time;
    U64 handle = nativeCpuClock.load(std::memory_order_acquire);
    if (handle) {
        Platform::readThreadCpuClock(handle, time.user, time.kernel);
        time.user -= std::min(time.user, cpuClockBase.user);
        time.kernel -= std::min(time.kernel, cpuClockBase.kernel);
    }
    return time;
#endif
}

std::shared_ptr<KThreadGlContext> KThread::getGlContextById(U32 id) {
    return this->glContext[id];
}

void KThread::removeGlContextById(U32 id) {
    this->glContext.remove(id);
}

KThreadGlContextPtr KThread::addGlContext(U32 id, void* context) {
    KThreadGlContextPtr result = std::make_shared<KThreadGlContext>(context);
    this->glContext.set(id, result);
    return result;
}

void KThread::removeAllGlContexts() {
    this->glContext.clear();
}

ChangeThread::ChangeThread(KThread* thread) {
    this->savedThread = KThread::currentThread();
    KThread::setCurrentThread(thread);
}
ChangeThread::~ChangeThread() {
    KThread::setCurrentThread(savedThread);
}

void common_signalIllegalInstruction(CPU* cpu, int code) {
    cpu->thread->signalIllegalInstruction(code);
}
