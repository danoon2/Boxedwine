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
#include <cstdlib>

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

U32 KThread::signal(U32 signal, bool wait, const U32* info) {
    if (signal==0) {
        return 0;
    }
    U32 callerInfo[K_SIG_INFO_SIZE];
    if (!info) {
        kSignalInfoFromCaller(callerInfo, signal, K_SI_USER);
        info = callerInfo;
    }
    BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(this->sigWaitCond);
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
        // don't return -K_WAIT, we don't want to re-enter tgkill, instead we will return 0 once the thread wakes up

        // must set CPU state before runSignal since it will be stored
        if (this==KThread::currentThread()) {
            this->cpu->reg[0].u32 = 0; 
            this->cpu->eip.u32+=2;
        } 
#ifdef BOXEDWINE_MULTI_THREADED
        else {
            // :TODO: how to interrupt the thread (the current approache assumes the thread will yield to the signal)
            {
                bool handled = false;

                BOXEDWINE_CONDITION cond;
                {
                    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(this->waitingCondSync);
                    cond = this->waitingCond;
                }
                if (cond && signalShouldInterruptWaitingThread(this, signal)) {
                    BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(cond);
                    bool stillWaiting = false;
                    {
                        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(this->waitingCondSync);
                        stillWaiting = this->waitingCond == cond;
                        if (stillWaiting) {
                            this->startSignal = true;
                        }
                    }
                    if (stillWaiting) {
                        if (signal == K_SIGQUIT) {
                            this->runSignal(signal, -1, 0, false, info);
                        } else {
                            this->queuePendingSignal(signal, info);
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
                if (c) {
                    BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(c);
                    BOXEDWINE_CONDITION_SIGNAL_ALL(c);
                }
                BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(this->waitingForSignalToEndCond);
                BOXEDWINE_CONDITION_WAIT_TIMEOUT(this->waitingForSignalToEndCond, 1000);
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

struct futex {
public:
    futex() : cond(std::make_shared<BoxedWineCondition>(B("futex"))) {}

    U32 mask = 0;

    // these 5 fields are only updated when cond is held
    KThread* thread = nullptr;
    U64 address = 0;  
    U32 expireTimeInMillies = 0;    
    bool wake = false;
    bool waiting = false;

    BOXEDWINE_CONDITION cond;
};

static BOXEDWINE_MUTEX_NR systemFutexesMutex;
static std::vector<std::unique_ptr<futex> > systemFutexes;

class SystemFutexesLock {
public:
    SystemFutexesLock() {
        BOXEDWINE_MUTEX_LOCK(systemFutexesMutex);
    }

    ~SystemFutexesLock() {
        BOXEDWINE_MUTEX_UNLOCK(systemFutexesMutex);
    }
};

static void initFutex(struct futex* f, KThread* thread, U64 address, U32 millies) {
    f->thread = thread;
    f->address = address;
    f->expireTimeInMillies = millies;
    f->wake = false;
    f->mask = 0;
    f->waiting = false;
}

struct futex* getFutex(KThread* thread, U64 address) {
    SystemFutexesLock futexesLock;

    for (auto& entry : systemFutexes) {
        struct futex* f = entry.get();
        BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(f->cond);
        if (f->address == address && f->thread == thread) {
            return f;
        }
    }
    return nullptr;
}

struct futex* allocFutex(KThread* thread, U64 address, U32 millies) {
    SystemFutexesLock futexesLock;

    for (auto& entry : systemFutexes) {
        struct futex* f = entry.get();
        BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(f->cond);
        if (f->thread != nullptr) {
            continue;
        }
        initFutex(f, thread, address, millies);
        return f;
    }

    std::unique_ptr<futex> entry(new futex());
    struct futex* f = entry.get();
    systemFutexes.push_back(std::move(entry));
    {
        BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(f->cond);
        initFutex(f, thread, address, millies);
    }
    return f;
}

void freeFutex(struct futex* f) {
    f->thread = nullptr;
    f->address = 0;
}

void KThread::clearFutexes() {
    SystemFutexesLock futexesLock;

    for (auto& entry : systemFutexes) {
        struct futex* f = entry.get();
        BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(f->cond);
        if (f->thread == this) {
            freeFutex(f);
        }
    }
}

U32 KThread::futex(U32 addr, U32 op, U32 value, U32 pTime, U32 val2, U32 val3, bool time64) {
    U64 ramAddress = 0;
    U32 cmd = (op & FUTEX_CMD_MASK);
    bool isPrivate = (op & FUTEX_PRIVATE_FLAG) != 0;

    if (isPrivate) {
        ramAddress = addr;
    } else {
        ramAddress = (U64)memory->getRamPtr(addr, 4, false, true);
    }
    if (ramAddress == 0) {
        // A shared futex may have been unmapped before this syscall.
        // Report the guest memory error instead of terminating the emulator.
        return -K_EFAULT;
    }
    /*
    * from kernel source, if I ever implement one of these I need to note pTime actually contains val2
    if (cmd == FUTEX_REQUEUE || cmd == FUTEX_CMP_REQUEUE ||
        cmd == FUTEX_CMP_REQUEUE_PI || cmd == FUTEX_WAKE_OP)
        val2 = (u32)(unsigned long)utime;
        */    
    if (cmd ==FUTEX_WAIT || cmd == FUTEX_WAIT_BITSET) {
        //klog_fmt("%x/%x futux WAIT addr=%x op=%x val=%x ram=%x", id, process->id, addr, op, value, (U32)ramAddress);
        struct futex* f;
        U32 expireTime = 0xFFFFFFFF;

        if (pTime != 0) {
            if (time64) {
                U64 seconds = memory->readq(pTime);
                U32 nano = memory->readd(pTime + 8);

                if (cmd == FUTEX_WAIT) {
                    // FUTEX_WAIT timeout is relative
                    expireTime = (U32)(seconds * 1000 + nano / 1000000);
                } else {
                    expireTime = (U32)((seconds * 1000 + nano / 1000000) - KSystem::getSystemTimeAsMicroSeconds() / 1000);
                }
            } else {
                U32 seconds = memory->readd(pTime);
                U32 nano = memory->readd(pTime + 4);

                if (cmd == FUTEX_WAIT) {
                    // FUTEX_WAIT timeout is relative
                    expireTime = seconds * 1000 + nano / 1000000;
                } else {
                    expireTime = (U32)((seconds * 1000 + nano / 1000000) - KSystem::getSystemTimeAsMicroSeconds() / 1000);
                }
            }
            expireTime += KSystem::getMilliesSinceStart();
        }

        f = getFutex(this, ramAddress);

        if (!f) {            
            f = allocFutex(this, ramAddress, expireTime);
            if (cmd == FUTEX_WAIT_BITSET) {
                f->mask = val3;
            }
        }

        // The loading of the futex word's value, the comparison of that value
        // with the expected value, and the actual blocking will happen
        // atomically and will be totally ordered with respect to concurrent
        // operations performed by other threads on the same futex word.
        BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(f->cond);

        U32 currentValue = memory->readd(addr);
        if (currentValue != value) {
            //klog_fmt("   %x/%x futux addr=%x op=%x val=%x ram=%x NEW VALUE 2nd try %x", id, process->id, addr, op, value, (U32)ramAddress, currentValue);
            freeFutex(f);
            return -K_EWOULDBLOCK;
        }
        f->waiting = true;
        while (true) {                        
            if (this->pendingSignals) {
                // I know this is a nested if statement, but it makes setting a break point easier
                if (runSignals()) {
                    //klog_fmt("   %x/%x futux addr=%x op=%x val=%x ram=%x RAN SIGNAL", id, process->id, addr, op, value, (U32)ramAddress);
                    freeFutex(f);
                    return -K_CONTINUE;
                }
            }            
            if (f->wake) {
                freeFutex(f);
                return 0;
            }            
            if (f->expireTimeInMillies<0x7FFFFFFF) {
                S32 diff = f->expireTimeInMillies - KSystem::getMilliesSinceStart();
                if (diff<=0) {
                    freeFutex(f);
                    return -K_ETIMEDOUT;
                }
                //klog_fmt("   %x/%x futux SLEEPING %x addr=%x op=%x val=%x ram=%x", id, process->id, (U32)diff, addr, op, value, (U32)ramAddress);
                BOXEDWINE_CONDITION_WAIT_TIMEOUT(f->cond, (U32)diff);
                //klog_fmt("   %x/%x futux DONE SLEEPING %x addr=%x op=%x val=%x ram=%x wake=%d", id, process->id, (U32)diff, addr, op, value, (U32)ramAddress, f->wake);
            } else {
                //klog_fmt("   %x/%x futux SLEEPING addr=%x op=%x val=%x ram=%x", id, process->id, addr, op, value, (U32)ramAddress);
                BOXEDWINE_CONDITION_WAIT(f->cond);
                //klog_fmt("   %x/%x futux DONE SLEEPING addr=%x op=%x val=%x ram=%x wake=%d", id, process->id, addr, op, value, (U32)ramAddress, f->wake);
            }
#ifdef BOXEDWINE_MULTI_THREADED
			if (this->terminating) {
                freeFutex(f);
				return -K_EINTR;
			}
            if (KThread::currentThread()->startSignal) {
                KThread::currentThread()->startSignal = false;
                freeFutex(f);
                return -K_CONTINUE;
            }
#endif
        }
    } else if (cmd ==FUTEX_WAKE || cmd == FUTEX_WAKE_BITSET) {
        U32 count = 0;
        //klog_fmt("%x/%x futux wake addr=%x op=%x val=%x ram=%x", id, process->id, addr, op, value, (U32)ramAddress);
        {            
            SystemFutexesLock futexesLock;
            for (auto& entry : systemFutexes) {
                if (count >= value) {
                    break;
                }
                struct futex* f = entry.get();
                BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(f->cond);
                if (!f->thread) {
                    continue;
                }
                bool processCheck = (!isPrivate || f->thread->process->id == this->process->id);
                bool addressCheck = f->address == ramAddress;
                bool maskCheck = ((cmd != FUTEX_WAKE_BITSET) || (f->mask & val3));
                bool waiting = f->waiting; // there is a small gap when waiting on a futex between creating the futex and getting the lock for this to be false
                if (processCheck && addressCheck && !f->wake && maskCheck) {
                    if (!waiting) {
                        continue;
                    }
                    f->wake = true;
                    BOXEDWINE_CONDITION_SIGNAL(f->cond);
                    count++;
                }
            }
        }
        //klog_fmt("    %x/%x futux wake finished addr=%x op=%x val=%x ram=%x count=%d", id, process->id, addr, op, value, (U32)ramAddress, count);
        return count;
    } else {
        kwarn_fmt("syscall __NR_futex op %d not implemented", op);
        return -1;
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

bool KThread::runSignals() {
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
    if (todoProcess!=0 || todoThread!=0) {
        U32 i;

        for (i=0;i<64;i++) {
            if ((todoProcess & (1ULL << i))!=0) {
                BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(this->process->pendingSignalsMutex);
                if ((this->process->pendingSignals & (1ULL << i))!=0 || i + 1 == K_SIGKILL) { // SIGKILL can't be ignored
                    U32 info[K_SIG_INFO_SIZE];
                    this->process->pendingSignalQueue.take(this->process->pendingSignals, i + 1, info);
                    this->runSignal(i+1, -1, 0, false, info);
                    return true;
                }
            }
            if ((todoThread & (1ULL << i))!=0) {
                BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(this->pendingSignalsMutex);
                if ((this->pendingSignals & (1ULL << i))!=0 || i+1 == K_SIGKILL) { // SIGKILL can't be ignored
                    U32 info[K_SIG_INFO_SIZE];
                    this->pendingSignalQueue.take(this->pendingSignals, i + 1, info);
                    this->runSignal(i+1, -1, 0, false, info);
                    return true;
                }
            }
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
    memory->writed(context+0x40, cpu->reg[0].u32); // EAX
    memory->writed(context+0x44, trapNo); // REG_TRAPNO
    memory->writed(context+0x48, errorNo); // REG_ERR
    memory->writed(context+0x4C, cpu->isBig()?cpu->eip.u32:cpu->eip.u16);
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
    cpu->reg[0].u32 = memory->readd(context+0x40); // EAX
    
    cpu->eip.u32 = memory->readd(context+0x4C);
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
void KThread::runSignal(U32 signal, U32 trapNo, U32 errorNo, bool fault, const U32* signalInfo) {
    KSigAction* action = &this->process->sigActions[signal];
    if (action->handlerAndSigAction==K_SIG_DFL) {
        //klog("%x/%x default runSignal %d", this->id, this->process->id, signal);
        if (signal == K_SIGURG || signal == K_SIGCONT || signal == K_SIGCHLD || signal == K_SIGWINCH) {
            // ignored by default
        } else {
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
#ifndef BOXEDWINE_MULTI_THREADED
        if (this->waitingCond) {
            if (!(action->flags & K_SA_RESTART))
                interrupted = 1;
            this->waitingCond->signalAll(); // this will make sure it gets cleaned up properly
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

U32 KThread::clockNanoSleep(U32 clock, U32 flags, U64 nano, U32 addressRemain) {
    if (flags & ~K_TIMER_ABSTIME) {
        return -K_EINVAL;
    }
    // Sleeping on a CPU-time clock is not supported (Linux refuses the
    // calling thread's own clock with EINVAL as well).
    if ((S32)clock < 0 || clock == 2 || clock == 3) {
        return -K_EINVAL;
    }
    U64 now = 0;
    U32 result = KSystem::getClockMicroseconds(this, clock, now);
    if (result) {
        return result;
    }
    if (flags & K_TIMER_ABSTIME) {
        U64 nowNano = now * 1000;
        if (nano <= nowNano) {
            return 0;
        }
        nano -= nowNano;
    }
    return Platform::nanoSleep(nano);
}

U32 KThread::sleep(U32 ms) {
    if (ms <= NUMBER_OF_MILLIES_TO_SPIN_FOR_WAIT) {
        return Platform::nanoSleep(((U64)ms) * 1000000l);
    }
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
    U64 mask = 0;
    
    if (sizeofSet == 8) {
        mask = memory->readq(set);
    } else if (sizeofSet == 4) {
        mask = memory->readd(set);
    } else {
        kpanic_fmt("KThread::sigtimedwait unhandled sigSetSize %d", sizeofSet);
    }

    // SIGKILL and SIGSTOP cannot be waited for.
    mask &= ~((1ULL << (K_SIGKILL - 1)) | (1ULL << (K_SIGSTOP - 1)));
    if (info && !memory->canWrite(info, 128)) {
        return -K_EFAULT;
    }
    // A signal handed over by signal() while this thread waited. In single
    // threaded builds the wait returns -K_WAIT and the syscall re-enters here.
    if (this->foundWaitSignal) {
        U32 signal = (U32)this->foundWaitSignal;
        this->foundWaitSignal = 0;
        this->sigWaitMask = 0;
        if (mask & (1ULL << (signal - 1))) {
            this->condStartWaitTime = 0;
            writeSigtimedwaitInfo(memory, info, this->foundWaitSignalInfo);
            return signal;
        }
        // Not wanted by this call: leave it pending instead of losing it.
        this->queuePendingSignal(signal, this->foundWaitSignalInfo);
    }
    {
        U32 signalInfo[K_SIG_INFO_SIZE];
        U32 signal = this->takePendingSignal(mask, signalInfo);
        if (signal) {
            this->condStartWaitTime = 0;
            writeSigtimedwaitInfo(memory, info, signalInfo);
            return signal;
        }
    }
    this->sigWaitMask = mask;
    if (!timeout) {
        BOXEDWINE_CONDITION_WAIT(sigWaitCond);
#ifdef BOXEDWINE_MULTI_THREADED
        if (this->startSignal) {
            this->startSignal = false;
            this->sigWaitMask = 0;
            return -K_CONTINUE;
        }
#endif
    } else {
        U32 ms = 0;
        if (time64) {
            U64 seconds = memory->readq(timeout);
            U32 nano = memory->readd(timeout + 8);
            ms = (U32)(seconds * 1000 + nano / 1000000);
        } else {
            U32 seconds = memory->readd(timeout);
            U32 nano = memory->readd(timeout + 4);
            ms = (U32)(seconds * 1000 + nano / 1000000);
        }
        if (ms == 0) {
            this->sigWaitMask = 0;
            this->condStartWaitTime = 0;
            return -K_EAGAIN;
        }
        // The timeout runs from the first call. In single threaded builds
        // the wait returns -K_WAIT and the syscall re-enters here, so wait
        // only for what is left. A signal handler saves and restores
        // condStartWaitTime, so a restart after a handler continues too.
        U32 waitTime = ms;
        if (!this->condStartWaitTime) {
            this->condStartWaitTime = KSystem::getMilliesSinceStart();
        } else {
            U32 elapsed = KSystem::getMilliesSinceStart() - this->condStartWaitTime;
            if (elapsed >= ms) {
                this->sigWaitMask = 0;
                this->condStartWaitTime = 0;
                return -K_EAGAIN;
            }
            waitTime = ms - elapsed;
        }
        BOXEDWINE_CONDITION_WAIT_TIMEOUT(sigWaitCond, waitTime);
#ifdef BOXEDWINE_MULTI_THREADED
        if (this->startSignal) {
            this->startSignal = false;
            this->sigWaitMask = 0;
            return -K_CONTINUE;
        }
#endif
        if (!foundWaitSignal && (KSystem::getMilliesSinceStart() - this->condStartWaitTime) >= ms) {
            this->sigWaitMask = 0;
            this->condStartWaitTime = 0;
            return -K_EAGAIN;
        }
    }
    this->sigWaitMask = 0;
    this->condStartWaitTime = 0;
    if (foundWaitSignal) {
        U32 signal = (U32)this->foundWaitSignal;
        this->foundWaitSignal = 0;
        writeSigtimedwaitInfo(memory, info, this->foundWaitSignalInfo);
        return signal;
    }
    return -K_EINTR;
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

U64 KThread::getThreadUserTime() {
#ifdef BOXEDWINE_MULTI_THREADED
    return KSystem::getMicroCounter() - threadStartTime - kernelTime;
#else
    return userTime;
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
