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

#include "bufferaccess.h"
#include "kstat.h"
#include "kscheduler.h"
#include "../emulation/softmmu/soft_ram.h"
#include "../emulation/cpu/normal/normalCPU.h"
#include "knativesystem.h"
#include "ksignal.h"
#include "pixelformat.h"
#include "../io/fsfilenode.h"
#include "../x11/x11.h"

#include <time.h>

bool KSystem::modesInitialized = false;
U32 KSystem::skipFrameFPS = 0;
VideoOption KSystem::videoOption = VIDEO_NORMAL;
BString KSystem::openglLib;
bool KSystem::soundEnabled = true;
bool KSystem::enableSoundAfterMouseClick = false;
unsigned int KSystem::nextThreadId=10;
BHashTable<U32, KProcessPtr > KSystem::processes;
BOXEDWINE_MUTEX KSystem::processPublicationMutex;
BOXEDWINE_MUTEX KSystem::fileCacheMutex;
U32 KSystem::pentiumLevel = 4;
bool KSystem::shutingDown;
U32 KSystem::killTime;
U32 KSystem::killTime2;
bool KSystem::adjustClock;
U32 KSystem::adjustClockFactor=100;
U32 KSystem::startTimeTicks;
U64 KSystem::startTimeMicroCounter;
U64 KSystem::startTimeSystemTime;
BString KSystem::title;
U32 KSystem::cpuCount = 1;
#ifdef BOXEDWINE_MULTI_THREADED
U32 KSystem::cpuAffinityCountForApp = 0;
#endif
U32 KSystem::pollRate = DEFAULT_POLL_RATE;
BWriteFile KSystem::logFile;
std::function<void(BString line)> KSystem::watchTTY;
bool KSystem::ttyPrepend;
bool KSystem::noErrorDialog;
BString KSystem::exePath;
std::shared_ptr<FsNode> KSystem::procNode;
U32 KSystem::wineMajorVersion;
bool KSystem::disableHideCursor = false;
bool KSystem::forceRelativeMouse = false;
U32 KSystem::relativeMouseSensitivity = 100;
bool KSystem::cacheReads = false;
bool KSystem::clockSpinPark = true;
U32 KSystem::clockSpinMinReads = 8;
U32 KSystem::clockSpinMaxWork = 2000; // guest instructions between reads, single-threaded builds
U32 KSystem::clockSpinMaxGapUs = 20; // microseconds between reads, multi-threaded builds
bool KSystem::clockSpinCheckCallers = true;
BString KSystem::showWindowTimestamp;
U32 KSystem::pageSize = 4096;
bool KSystem::canJitUse4KPage = false;

#if defined(BOXEDWINE_X64) && !defined(BOXEDWINE_USE_SSE_FOR_FPU)
bool KSystem::useF64 = false;
#else
bool KSystem::useF64 = true;
#endif

BOXEDWINE_CONDITION KSystem::processesCond(std::make_shared<BoxedWineCondition>(B("KSystem::processesCond")));

#ifdef BOXEDWINE_MULTI_THREADED
void KSystem::setCpuAffinityCountForApp(U32 count) {
    cpuAffinityCountForApp = count;
    U32 hostCount = Platform::getCpuCount();
    cpuCount = count && count < hostCount ? count : hostCount;
}
#endif

void KSystem::init(bool disableLinearMemory) {
#ifdef BOXEDWINE_MULTI_THREADED
    setCpuAffinityCountForApp(cpuAffinityCountForApp);
#endif
    KSystem::adjustClock = false;
    KSystem::nextThreadId=10;
    KSystem::processes.clear();
    KSystem::pentiumLevel = 4;
	KSystem::shutingDown = false;
    KSystem::startTimeTicks = KNativeSystem::getTicks();
    KSystem::startTimeMicroCounter = Platform::getMicroCounter();
    KSystem::startTimeSystemTime = Platform::getSystemTimeAsMicroSeconds();
    KSystem::killTime = 0;
    KSystem::killTime2 = 0;
    KSystem::pageSize = Platform::getPagePermissionGranularity() * K_PAGE_SIZE;
#ifdef BOXEDWINE_HOST_EXCEPTIONS
    KSystem::canJitUse4KPage = Platform::getPagePermissionGranularity() == 1 && sizeof(void*) > 4; // don't use 4k jit optimization for 32-bit since it will run out of address space easily
#endif
    ramPageConfigureLinearMemory(disableLinearMemory);
}

void stopNativeSocketsThread();
void KSystem::destroy() {
	KThread::setCurrentThread(nullptr);
	KSystem::shutingDown = true;
    while (true) {
        KProcessPtr p;
        {
            BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(processesCond);
            if (KSystem::processes.size()) {
                for (auto& process : KSystem::processes) {
                    if (process.value && process.value->getThreadCount()) {
                        p = process.value;
                        break;
                    }
                }
            }
        }
        if (!p) {
            break;
        }
        p->killAllThreads();
    }
#ifdef BOXEDWINE_MULTI_THREADED
    // A thread leaves its process's list before its final memory/decoder
    // cleanup. Wait for that cleanup too before freeing shared engine pools.
    extern std::atomic<int> platformThreadCount;
    while (platformThreadCount.load()) {
        // Final cursor/window cleanup may be waiting synchronously on us.
        if (isMainthread()) KNativeSystem::processMainThreadCallbacks();
        Platform::nanoSleep(1000000);
    }
#endif
    KSystem::setProcNode(nullptr);
	KSystem::processes.clear();
    KProcess::shutdownPendingMappedFileRetirements();
	KSystem::shutingDown = false;
	Fs::shutDown();
    DecodedOp::clearCache();
    KMemory::shutdown();
    XServer::shutdown();
    shutdownRam();
#ifdef BOXEDWINE_MULTI_THREADED
    stopNativeSocketsThread();
#endif
}

U32 KSystem::getProcessCount() {
    BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(processesCond);
    return (U32)KSystem::processes.size();
}

U32 KSystem::uname(KThread* thread, U32 address) {
    char name[65] = {};
    strcpy(name, "Boxedwine");
    std::shared_ptr<FsNode> hostName = Fs::getNodeFromLocalPath(B(""), B("/etc/hostname"), true);
    if (hostName) {
        FsOpenNode* openHostName = hostName->open(K_O_RDONLY);
        if (openHostName) {
            S32 read = (S32)openHostName->readNative((U8*)name, 64);
            if (read > 0) {
                name[read < 64 ? read : 64] = 0;
                for (S32 i = 0; i < read && i < 64; i++) {
                    if (name[i] == '\r' || name[i] == '\n') {
                        name[i] = 0;
                        break;
                    }
                }
            }
            openHostName->close();
        }
    }
    KMemory* memory = thread->memory;
    memory->strcpy(address, "Linux"); // sysname
    memory->strcpy(address + 65, name); // nodename
    memory->strcpy(address + 130, "5.15.10-20-generic"); // release
#ifdef BOXEDWINE_MULTI_THREADED
    if (getCpuCount() > 1) {
        memory->strcpy(address + 105, "SMP Boxedwine"); // version
    } else {
        memory->strcpy(address + 105, "Boxedwine"); // version
    }
#else
    memory->strcpy(address + 105, "Boxedwine"); // version
#endif
    memory->strcpy(address + 260, "i686"); // machine
    return 0;
}

U32 KSystem::ugetrlimit(KThread * thread, U32 resource, U32 rlim) {
    KMemory* memory = thread->memory;

    switch (resource) {
        case 2: // RLIMIT_DATA
            memory->writed(rlim, MAX_DATA_SIZE);
            memory->writed(rlim + 4, MAX_DATA_SIZE);
            break;
        case 3: // RLIMIT_STACK
            memory->writed(rlim, MAX_STACK_SIZE);
            memory->writed(rlim + 4, MAX_STACK_SIZE);
            break;
        case 4: // RLIMIT_CORE
            memory->writed(rlim, 1024 * 1024 * 4);
            memory->writed(rlim + 4, 1024 * 1024 * 4);
            break;
        case 5: // RLIMIT_DATA
            memory->writed(rlim, MAX_DATA_SIZE);
            memory->writed(rlim + 4, MAX_DATA_SIZE);
            break;
        case 6: // RLIMIT_MEMLOCK
            memory->writed(rlim, 64 * 1024 * 1024);
            memory->writed(rlim + 4, 64 * 1024 * 1024);
            break;
        case 7: // RLIMIT_NOFILE
            memory->writed(rlim, MAX_NUMBER_OF_FILES);
            memory->writed(rlim + 4, MAX_NUMBER_OF_FILES);
            break;
        case 9: // RLIMIT_AS
            memory->writed(rlim, MAX_ADDRESS_SPACE);
            memory->writed(rlim + 4, MAX_ADDRESS_SPACE);
            break;
        default:
            kpanic_fmt("ugetrlimit resource %d not implemented", resource);
    }
    return 0;
}

#define K_CLOCK_REALTIME 0
#define K_CLOCK_MONOTONIC 1
#define K_CLOCK_PROCESS_CPUTIME_ID 2
#define K_CLOCK_THREAD_CPUTIME_ID 3
#define K_CLOCK_MONOTONIC_RAW 4
#define K_CLOCK_REALTIME_COARSE 5
#define K_CLOCK_MONOTONIC_COARSE 6
#define K_CLOCK_BOOTTIME 7
#define K_CLOCK_REALTIME_ALARM 8
#define K_CLOCK_BOOTTIME_ALARM 9
#define K_CLOCK_TAI 11

// Clock ids below zero name the CPU-time clock of a process or thread, as
// clock_getcpuclockid() and pthread_getcpuclockid() build them:
// ~(id >> 3) is the pid or tid (0 for the caller), bit 2 selects a thread
// and bits 0-1 the kind of time.
#define K_CPUCLOCK_PROF 0
#define K_CPUCLOCK_VIRT 1
#define K_CPUCLOCK_SCHED 2
#define K_CPUCLOCK_PERTHREAD_MASK 4
#define K_CPUCLOCK_CLOCK_MASK 3

bool KSystem::isRealtimeClock(U32 clockId) {
    return clockId == K_CLOCK_REALTIME || clockId == K_CLOCK_REALTIME_COARSE ||
        clockId == K_CLOCK_REALTIME_ALARM || clockId == K_CLOCK_TAI;
}

U32 KSystem::getClockMicroseconds(KThread* thread, U32 clockId, U64& microseconds) {
    S32 id = (S32)clockId;
    if (id < 0) {
        U32 kind = (U32)id & K_CPUCLOCK_CLOCK_MASK;
        if (kind > K_CPUCLOCK_SCHED) {
            return -K_EINVAL;
        }
        bool userOnly = kind == K_CPUCLOCK_VIRT;
        U32 pid = (U32)~(id >> 3);
        if (id & K_CPUCLOCK_PERTHREAD_MASK) {
            KCpuTime times;
            if (!pid || pid == thread->id) {
                times = thread->getCpuTimes();
            } else if (!thread->process->getThreadCpuTimes(pid, times)) {
                return -K_EINVAL;
            }
            microseconds = times.total(userOnly);
        } else {
            KProcessPtr process = pid ? KSystem::getProcess(pid) : thread->process;
            if (!process) {
                return -K_EINVAL;
            }
            microseconds = process->getCpuTimes().total(userOnly);
        }
        return 0;
    }
    if (isRealtimeClock(clockId)) {
        microseconds = KSystem::getSystemTimeAsMicroSeconds();
        return 0;
    }
    switch (id) {
    case K_CLOCK_MONOTONIC:
    case K_CLOCK_MONOTONIC_RAW:
    case K_CLOCK_MONOTONIC_COARSE:
    case K_CLOCK_BOOTTIME: // the emulator never suspends, so boot time is monotonic time
    case K_CLOCK_BOOTTIME_ALARM:
        microseconds = KSystem::getMicroCounter();
        return 0;
    case K_CLOCK_PROCESS_CPUTIME_ID:
        microseconds = thread->process->getCpuTimes().total();
        return 0;
    case K_CLOCK_THREAD_CPUTIME_ID:
        microseconds = thread->getCpuTimes().total();
        return 0;
    default:
        return -K_EINVAL;
    }
}

// A 32-bit task's timespec is two 32-bit fields. The time64 variant is the
// 16-byte __kernel_timespec, whose 64-bit tv_nsec Linux writes in full.
static U32 writeClockTimespec(KMemory* memory, U32 address, U64 seconds, U32 nanos, bool time64) {
    if (!memory->canWrite(address, time64 ? 16 : 8)) {
        return -K_EFAULT;
    }
    if (time64) {
        memory->writeq(address, seconds);
        memory->writeq(address + 8, nanos);
    } else {
        memory->writed(address, (U32)seconds);
        memory->writed(address + 4, nanos);
    }
    return 0;
}

static U32 clockGettime(KThread* thread, U32 clockId, U32 tp, bool time64) {
    U64 microseconds = 0;
    U32 result = KSystem::getClockMicroseconds(thread, clockId, microseconds);
    if (result) {
        return result;
    }
    return writeClockTimespec(thread->memory, tp, microseconds / 1000000, (U32)(microseconds % 1000000) * 1000, time64);
}

// Every Boxedwine clock counts in microseconds.
static U32 clockGetres(KThread* thread, U32 clockId, U32 res, bool time64) {
    U64 microseconds = 0;
    U32 result = KSystem::getClockMicroseconds(thread, clockId, microseconds);
    if (result || !res) {
        return result;
    }
    return writeClockTimespec(thread->memory, res, 0, 1000, time64);
}

U32 KSystem::clock_gettime(KThread* thread, U32 clock_id, U32 tp) {
    return clockGettime(thread, clock_id, tp, false);
}

U32 KSystem::clock_gettime64(KThread* thread, U32 clock_id, U32 tp) {
    return clockGettime(thread, clock_id, tp, true);
}

U32 KSystem::clock_getres(KThread* thread, U32 clk_id, U32 timespecAddress) {
    return clockGetres(thread, clk_id, timespecAddress, false);
}

U32 KSystem::clock_getres64(KThread* thread, U32 clk_id, U32 timespecAddress) {
    return clockGetres(thread, clk_id, timespecAddress, true);
}

KThread* KSystem::getThreadById(U32 threadId) {
    KThread* result = nullptr;
    BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(processesCond);

    for (auto& p : processes) {
        const KProcessPtr& process = p.value;
        if (process) {
            result = process->getThreadById(threadId);
        }
        if (result) {
            break;
        }
    }
    return result;
}

U32 KSystem::tgkill(U32 threadGroupId, U32 threadId, U32 signal, U32 eipCount) {
    KThread* result = KSystem::getThreadById(threadId);

    if (!result) {
        return -K_ESRCH;;
    }
    // these signals should be asychronous, but either there is a bug in boxedwine in the kernel/syscall code or there is a race condition in wine,
    // either way, blocking on SIGQUIT which is sent by wineserver seems to stop a server protocol error during shutdown.  I saw this frequently 
    // starting in Wine 6.23 when closing notepad
    U32 info[K_SIG_INFO_SIZE];
    kSignalInfoFromCaller(info, signal, K_SI_TKILL);
    return result->signal(signal, signal == 3, info, eipCount);
}

U32 KSystem::sigqueueinfo(KThread* caller, S32 pid, S32 tid, U32 signal, U32 infoAddress, bool toThread, U32 eipCount) {
    if (toThread && (pid <= 0 || tid <= 0)) {
        return -K_EINVAL;
    }
    if (signal > 64) {
        return -K_EINVAL;
    }
    if (!caller->memory->canRead(infoAddress, 128)) {
        return -K_EFAULT;
    }
    U32 info[K_SIG_INFO_SIZE];
    for (U32 i = 0; i < K_SIG_INFO_SIZE; i++) {
        info[i] = caller->memory->readd(infoAddress + i * 4);
    }
    // Only the kernel may send si_code >= 0 or SI_TKILL to another task, so
    // a sender cannot pass off a signal as kill(), tgkill() or a kernel one.
    S32 code = (S32)info[2];
    U32 target = toThread ? (U32)tid : (U32)pid;
    if ((code >= 0 || code == K_SI_TKILL) && caller->id != target) {
        return -K_EPERM;
    }
    info[0] = signal;
    KProcessPtr process = pid > 0 ? KSystem::getProcess(pid) : nullptr;
    if (!process) {
        return -K_ESRCH;
    }
    if (toThread) {
        KThread* thread = process->getThreadById(tid);
        if (!thread) {
            return -K_ESRCH;
        }
        return signal ? thread->signal(signal, false, info, eipCount) : 0;
    }
    return signal ? process->signal(signal, info, eipCount) : 0;
}

/*
 struct sysinfo {
    long uptime;             // Seconds since boot
    unsigned long loads[3];  // 1, 5, and 15 minute load averages
    unsigned long totalram;  // Total usable main memory size
    unsigned long freeram;   // Available memory size
    unsigned long sharedram; // Amount of shared memory
    unsigned long bufferram; // Memory used by buffers
    unsigned long totalswap; // Total swap space size
    unsigned long freeswap;  // Swap space still available
    unsigned short procs;    // Number of current processes
    unsigned long totalhigh; // Total high memory size
    unsigned long freehigh;  // Available high memory size
    unsigned int mem_unit;   // Memory unit size in bytes
    char _f[20-2*sizeof(long)-sizeof(int)]; // Padding to 64 bytes
};
*/

U32 KSystem::sysinfo(KThread* thread, U32 address) {
    KMemory* memory = thread->memory;

    memory->writed(address, KSystem::getMilliesSinceStart()/1000); address+=4;
    memory->writed(address, 0); address+=4;
    memory->writed(address, 0); address+=4;
    memory->writed(address, 0); address+=4;
    memory->writed(address, 262144); address+=4; // 1 GB
    memory->writed(address, 196608); address+=4;
    memory->writed(address, 0); address+=4;
    memory->writed(address, 0); address+=4;
    memory->writed(address, 0); address+=4;
    memory->writed(address, 0); address+=4;
    memory->writew(address, (U16)KSystem::processes.size()); address+=2;
    memory->writew(address, 0); address += 2;
    memory->writed(address, 0); address+=4;
    memory->writed(address, 0); address+=4;
    memory->writed(address, K_PAGE_SIZE);
    return 0;
}

U32 syscall_ioperm(U32 from, U32 num, U32 turn_on) {
    return 0;
}

void KSystem::printStacks() {
    for (auto& n : KSystem::processes) {
        const KProcessPtr& process = n.value;

        klog_fmt("process %X %s%s", process->id, process->terminated?"TERMINATED ":"", process->commandLine.c_str());
        process->printStack();
    }
}

U32 KSystem::kill(S32 pid, U32 signal, U32 eipCount) {
    KProcessPtr process;
    {
        BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(processesCond);

        if (pid>0) {        
            process = KSystem::processes[pid];
        } else if (pid == 0 || pid == -1) {
            kpanic_fmt("kill with pid = %d not implemented", pid);
        } else {
            process = KSystem::processes[-pid];
        }
        if (!process) {
            return -K_ESRCH;
        }
    }
    if (signal!=0) {
        return process->signal(signal, nullptr, eipCount);
    }
    return 0;
}

void KSystem::wakeThreadsWaitingOnProcessStateChanged() {
    BOXEDWINE_CONDITION_SIGNAL_ALL(processesCond);
}

namespace {

bool ptraceTraceeBelongsToWaiter(KThread* waiter, KThread* tracee) {
    return waiter && waiter->process && tracee && tracee->ptraceTracerProcessId && tracee->ptraceTracerProcessId == waiter->process->id;
}

bool hasWaitablePtraceRelationship(KThread* waiter, KThread* tracee) {
    if (!tracee) {
        return false;
    }
    if (!tracee->ptraceTracerProcessId) {
        return tracee->ptraceStopPending;
    }
    return ptraceTraceeBelongsToWaiter(waiter, tracee);
}

bool canReportPtraceStop(KThread* waiter, KThread* tracee) {
    return tracee && tracee->ptraceStopPending && hasWaitablePtraceRelationship(waiter, tracee);
}

bool ptraceTerminatedProcessBelongsToWaiter(KThread* waiter, const KProcessPtr& tracee) {
    return waiter && waiter->process && tracee && tracee->terminated && tracee->ptraceTracerProcessId && tracee->ptraceTracerProcessId == waiter->process->id;
}

bool waitSelectionMatchesProcess(S32 pid, const KProcessPtr& process, U32 parentGroupId) {
    return pid == -1 || (pid == 0 && process->groupId == parentGroupId) || (pid < -1 && process->groupId == (U32)(-pid));
}

bool waitSelectionMatchesPtraceTermination(S32 pid, const KProcessPtr& process, U32 parentGroupId) {
    if (pid > 0) {
        return process->id == (U32)pid || process->ptraceTraceeThreadId == (U32)pid;
    }
    return waitSelectionMatchesProcess(pid, process, parentGroupId);
}

U32 reportPtraceStop(KThread* waiter, KThread* tracee, U32 statusAddress) {
    tracee->ptraceStopPending = false;
    if (statusAddress) {
        U32 stopSignal = tracee->ptraceStopSignal ? tracee->ptraceStopSignal : K_SIGSTOP;
        waiter->memory->writed(statusAddress, (stopSignal << 8) | 0x7f);
    }
    return tracee->id;
}

} // namespace

KThread* KSystem::getThreadByIdNoProcessLock(U32 threadId) {
    for (auto& n : KSystem::processes) {
        KProcessPtr process = n.value;
        KThread* thread = process ? process->getThreadById(threadId) : nullptr;
        if (thread) {
            return thread;
        }
    }
    return nullptr;
}

KThread* KSystem::findSelectedPtraceStop(KThread* waiter, S32 pid, U32 parentGroupId, bool* hasPtraceTracee) {
    if (pid > 0) {
        KThread* tracee = KSystem::getThreadByIdNoProcessLock((U32)pid);
        if (hasWaitablePtraceRelationship(waiter, tracee)) {
            *hasPtraceTracee = true;
        }
        return canReportPtraceStop(waiter, tracee) ? tracee : nullptr;
    }

    for (auto& n : KSystem::processes) {
        KProcessPtr process = n.value;
        if (!process || !waitSelectionMatchesProcess(pid, process, parentGroupId)) {
            continue;
        }
        KThread* result = nullptr;
        process->iterateThreads([&](KThread* tracee) {
            if (hasWaitablePtraceRelationship(waiter, tracee)) {
                *hasPtraceTracee = true;
                if (canReportPtraceStop(waiter, tracee)) {
                    result = tracee;
                    return false;
                }
            }
            return true;
        });
        if (result) {
            return result;
        }
    }
    return nullptr;
}

KProcessPtr KSystem::findSelectedPtraceTermination(KThread* waiter, S32 pid, U32 parentGroupId, bool* hasPtraceTracee) {
    for (auto& n : KSystem::processes) {
        KProcessPtr process = n.value;
        if (!ptraceTerminatedProcessBelongsToWaiter(waiter, process)) {
            continue;
        }
        if (waitSelectionMatchesPtraceTermination(pid, process, parentGroupId)) {
            *hasPtraceTracee = true;
            return process;
        }
    }
    return nullptr;
}

U32 KSystem::waitpid(KThread* thread, S32 pid, U32 statusAddress, U32 options) {
    KProcessPtr process;
    U32 result = 0;
    U32 parentId = thread->process->id;
    U32 parentGroupId = thread->process->groupId;

#ifdef BOXEDWINE_MULTI_THREADED
    // Reaping removes the /proc entry too. Match publication and lookup's
    // outer lock order before taking the process table's condition mutex.
    std::unique_lock<std::recursive_mutex> publicationLock(processPublicationMutex);
#endif
    BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(processesCond);

    while (!process) {
        bool hasChild = false;
        bool hasPtraceTracee = false;
        KThread* ptraceStop = findSelectedPtraceStop(thread, pid, parentGroupId, &hasPtraceTracee);
        if (ptraceStop) {
            return reportPtraceStop(thread, ptraceStop, statusAddress);
        }
        KProcessPtr ptraceTermination = findSelectedPtraceTermination(thread, pid, parentGroupId, &hasPtraceTracee);
        if (ptraceTermination) {
            if (statusAddress) {
                int s = 0;
                s |= ((ptraceTermination->exitCode & 0xFF) << 8);
                s |= (ptraceTermination->signaled & 0x7F);
                thread->memory->writed(statusAddress, s);
            }
            U32 traceeThreadId = ptraceTermination->ptraceTraceeThreadId;
            U32 processId = ptraceTermination->id;
            KSystem::internalEraseProcess(processId);
            return traceeThreadId ? traceeThreadId : processId;
        }

        if (pid>0) {
            process = KSystem::processes[pid];
            if (!process || process->parentId != parentId) {
                if (hasPtraceTracee) {
                    process = 0;
                    hasChild = true;
                } else {
                    return -K_ECHILD;
                }
            } else {
                hasChild = true;
            }
            if (process && !process->isStopped() && !process->isTerminated()) {
                process = 0;
            }
        } else {
            for (auto& n : KSystem::processes) {
                KProcessPtr p = n.value;
                if (!p || p->parentId != parentId) {
                    continue;
                }
                if (waitSelectionMatchesProcess(pid, p, parentGroupId)) {
                    hasChild = true;
                    if (p->isStopped() || p->isTerminated()) {
                        process = p;
                        break;
                    }
                }
            }
            if (!hasChild && !hasPtraceTracee) {
                return -K_ECHILD;
            }
        }
        if (!process) {
            if (options & 1) { // WNOHANG
                return 0;
            } else {
#ifdef BOXEDWINE_MULTI_THREADED
                // A child must be able to publish or exit while we sleep.
                publicationLock.unlock();
#endif
                BOXEDWINE_CONDITION_WAIT(processesCond);
#ifdef BOXEDWINE_MULTI_THREADED
                // wait() reacquires processesCond. Drop it before restoring
                // the outer lock, then rescan child state in the loop.
                boxedWineCriticalSection.unlock();
                publicationLock.lock();
                boxedWineCriticalSection.lock();
				if (KThread::currentThread()->terminating) {
					return -K_EINTR;
				}
                if (KThread::currentThread()->startSignal) {
                    KThread::currentThread()->startSignal = false;
                    return -K_CONTINUE;
                }
#endif
            }
        }     
    }
    if (statusAddress!=0) {
        int s = 0;
        if (process->isStopped()) {
            s |= 0x7f;
            s|=((process->signaled & 0xFF)<< 8);
        } else if (process->isTerminated()) {
            s|=((process->exitCode & 0xFF) << 8);
            s|=(process->signaled & 0x7F);
        }
        thread->memory->writed(statusAddress, s);
    }
    result = process->id;
    KSystem::internalEraseProcess(result);
    return result;
}

U32 KSystem::times(KThread* thread, U32 buf) {
    if (buf) {
        KMemory* memory = thread->memory;

        KCpuTime times = thread->getCpuTimes();
        memory->writed(buf, (U32)times.user * 10); // user time
        memory->writed(buf + 4, (U32)times.kernel * 10); // system time
        memory->writed(buf + 8, 0); // user time of children
        memory->writed(buf + 12, 0); // system time of children
    }
    return (U32)Platform::getMicroCounter()*10;
}

U32 KSystem::setpgid(U32 pid, U32 gpid) {	
    KProcessPtr process;

    if (pid==0) {
        process = KThread::currentThread()->process;
    } else {
        BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(processesCond);
        process = processes[pid];
    }
    if (!process) {
        return 0; // :TODO:
        return -K_ESRCH;
    }
    if ((S32)gpid<0)
        return -K_EINVAL;
    if (gpid==0)
        gpid=process->id;
    process->groupId = gpid;
    return 0;
}

U32 KSystem::getpgid(U32 pid) {	
    KProcessPtr process;
    if (pid==0)
        process = KThread::currentThread()->process;
    else {
        BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(processesCond);
        process = processes[pid];
    }
    if (!process)
        return -K_ESRCH;
    return process->groupId;
}

U32 KSystem::gettimeofday(KThread* thread, U32 tv, U32 tz) {
    U64 m = Platform::getSystemTimeAsMicroSeconds();
    KMemory* memory = thread->memory;

    memory->writed(tv, (U32)(m / 1000000l));
    memory->writed(tv + 4, (U32)(m % 1000000l));
    return 0;
}

void KSystem::writeStat(KProcess* process, BString path, U32 buf, bool is64, U64 st_dev, U64 st_ino, U32 st_mode, U64 st_rdev, U64 st_size, U32 st_blksize, U64 st_blocks, U64 mtime, U32 linkCount) {
    U32 nano = (U32)(mtime % 1000) * 1000000;
    writeStat(process, path, buf, is64, st_dev, st_ino, st_mode, st_rdev, st_size, st_blksize, st_blocks, mtime, nano, mtime, nano, mtime, nano, linkCount);
}

void KSystem::writeStat(KProcess* process, BString path, U32 buf, bool is64, U64 st_dev, U64 st_ino, U32 st_mode, U64 st_rdev, U64 st_size, U32 st_blksize, U64 st_blocks, U64 atime, U32 atimeNano, U64 mtime, U32 mtimeNano, U64 ctime, U32 ctimeNano, U32 linkCount) {
    KMemory* memory = process->memory;

    if (path == "/tmp/.X11-unix") {
        st_mode= K__S_IFDIR |K__S_ISVTX | K__S_IRWXU | K__S_IRWXG | K__S_IRWXO;
    }
    if (path == "/var/run/samba/msg.lock" || path == "/run/samba/msg.lock") {
        st_mode = K__S_IFDIR | 0x1ED; // 755
    }

     if (is64) {
        U32 at = (U32)(atime / 1000); // ms to sec
        U32 mt = (U32)(mtime / 1000);
        U32 ct = (U32)(ctime / 1000);

        memory->writeq(buf, st_dev);buf+=8;//st_dev               // 0
        buf+=4; // padding                                          // 8
        memory->writed(buf, (U32)st_ino); buf += 4;//__st_ino     // 12
        memory->writed(buf, st_mode); buf += 4;//st_mode          // 16
        memory->writed(buf, linkCount); buf += 4;//st_nlink       // 20
        if (path == "/etc/sudoers" || path == "/tmp/.X11-unix") {
            memory->writed(buf, 0); buf += 4;//st_uid             // 24
            memory->writed(buf, 0); buf += 4;//st_gid               // 28
        } else {
            memory->writed(buf, process->userId); buf += 4;//st_uid           // 24
            memory->writed(buf, process->groupId); buf += 4;//st_gid               // 28
        }        
        memory->writeq(buf, st_rdev); buf += 8;//st_rdev          // 32
        buf+=4;                                                     // 40
        memory->writeq(buf, st_size); buf += 8;//st_size          // 44
        memory->writed(buf, st_blksize); buf += 4;//st_blksize    // 52
        memory->writeq(buf, st_blocks); buf += 8; //st_blocks     // 56
        memory->writed(buf, at); buf += 4; // st_atime            // 64
        memory->writed(buf, atimeNano); buf += 4; // st_atime_nsec // 68
        memory->writed(buf, mt); buf += 4; // st_mtime            // 72
        memory->writed(buf, mtimeNano); buf += 4; // st_mtime_nsec // 76
        memory->writed(buf, ct); buf += 4; // st_ctime            // 80
        memory->writed(buf, ctimeNano); buf += 4; // st_ctime_nsec // 84
        memory->writeq(buf, st_ino); // st_ino                    // 88
     } else {
        U32 at = (U32)(atime / 1000); // ms to sec
        U32 mt = (U32)(mtime / 1000);
        U32 ct = (U32)(ctime / 1000);
        memory->writed(buf, (U32)st_dev); buf += 4;//st_dev
        memory->writed(buf, (U32)st_ino); buf += 4;//st_ino
        memory->writed(buf, st_mode); buf += 4;//st_mode
        memory->writed(buf, linkCount); buf += 4;//st_nlink
        if (path == "/etc/sudoers" || path == "/tmp/.X11-unix") {
            memory->writed(buf, 0); buf += 4;//st_uid
            memory->writed(buf, 0); buf += 4;//st_gid
        } else {
            memory->writed(buf, process->userId); buf += 4;//st_uid
            memory->writed(buf, process->groupId); buf += 4;//st_gid
        }
        memory->writed(buf, (U32)st_rdev); buf += 4;//st_rdev
        memory->writed(buf, (U32)st_size); buf += 4;//st_size
        memory->writed(buf, at); buf += 4;//st_atime
        memory->writed(buf, mt); buf += 4;//st_mtime
        memory->writed(buf, ct); buf += 4;//st_ctime
        memory->writed(buf, st_blksize); buf += 4;//st_blksize (not used on wine)
        memory->writed(buf, (U32)st_blocks);//st_blocks
     }
}

static BHashTable<U32, std::shared_ptr<SHM> > publicShm;
static BHashTable<U32, std::shared_ptr<SHM> > shmKey;

#define IPC_CREAT  00001000   /* create if key is nonexistent */
#define IPC_EXCL   00002000   /* fail if key exists */

#define PRIVATE_SHMID 0x40000000

SHM::~SHM() {
    for (RamPage& page : pages) {
        ramPageRelease(page);
    }
}

U32 KSystem::shmget(KThread* thread, U32 key, U32 size, U32 flags) {
    S32 index = -1;
    std::shared_ptr<SHM> result;

    if (key==0) { // IPC_PRIVATE
        result = thread->process->allocSHM(key, PRIVATE_SHMID);
    } else {
        result = shmKey[key];
        if (result) {
            result = shmKey[key];
            if (flags & IPC_EXCL)
                return -K_EEXIST;
            if (!(flags & IPC_CREAT))
                return -K_ENOENT;
            return result->id;
        }
        index=1;
        while (publicShm.contains(index)) {
            index++;
            if (index>=0x40000000)
                return -K_ENOSPC;
        }        
        result = std::make_shared<SHM>(index, key);
        publicShm.set(index, result);
        shmKey.set(key, result);
    }
    result->cpid = thread->process->id;
    result->cuid = thread->process->effectiveUserId;
    result->cgid = thread->process->effectiveGroupId;
    result->ctime = Platform::getSystemTimeAsMicroSeconds();
    result->len = size;
    U32 pageCount = (size+K_PAGE_SIZE-1) / K_PAGE_SIZE;
    for (U32 i=0;i<pageCount;i++) {
        result->pages.push_back(ramPageAlloc());
    }
    return result->id;
}

#define SHM_RDONLY      010000  /* read-only access */
#define SHM_RND         020000  /* round attach address to SHMLBA boundary */
#define SHM_REMAP       040000  /* take-over region on attach */
#define SHM_EXEC        0100000 /* execution access */

U32 KSystem::shmat(KThread* thread, U32 shmid, U32 shmaddr, U32 shmflg, U32 rtnAddr, U32* nativeRtnAddr) {
    U32 permissions = 0;
    std::shared_ptr<SHM> shm;

    if (shmid & PRIVATE_SHMID) {
        shm = thread->process->getSHM(shmid);
    } else {
        shm = publicShm[shmid];
    }

    if (!shm) {
        return -K_EINVAL;
    }
    if (shmaddr && (shmflg & SHM_RND)) {
        shmaddr = shmaddr & ~K_PAGE_MASK;
    }
    if (shmaddr && (shmaddr & K_PAGE_MASK)) {
        return -K_EINVAL;
    }
    if (shmflg & SHM_REMAP) {
        kpanic("syscall_shmat SHM_REMAP not implemented");
    }
    if (shmflg & SHM_RDONLY) {
        permissions = K_PROT_READ;
    } else {
        permissions = K_PROT_READ | K_PROT_WRITE;
    }
    U32 result = thread->process->memory->mapPages(thread, shmaddr >> K_PAGE_SHIFT, shm->pages, permissions | PAGE_SHARED);
    if (result == 0) {
        return -K_EINVAL;
    }
    if (rtnAddr) {
        thread->process->memory->writed(rtnAddr, result);
    }
    if (nativeRtnAddr) {
        *nativeRtnAddr = result;
    }
    thread->process->attachSHM(result, shm);
    return 0;
}


U32 KSystem::shmdt(KThread* thread, U32 shmaddr) {
   return thread->process->shmdt(shmaddr);
}

#define IPC_RMID 0     /* remove resource */
#define IPC_SET  1     /* set ipc_perm options */
#define IPC_STAT 2     /* get ipc_perm options */
#define IPC_INFO 3     /* see ipcs */

/* super user shmctl commands */
#define SHM_LOCK        11
#define SHM_UNLOCK      12

/* ipcs ctl commands */
#define SHM_STAT        13
#define SHM_INFO        14

#define IPC_64  0x0100  /* New version (support 32-bit UIDs, bigger
                           message sizes, etc. */

U32 KSystem::shmctl(KThread* thread, U32 shmid, U32 cmd, U32 buf) {
    std::shared_ptr<SHM> shm;
    KMemory* memory = thread->memory;

    if (shmid & PRIVATE_SHMID) {
        shm = thread->process->getSHM(shmid);
    } else {
        shm = publicShm[shmid];
    }

    if (!shm) {
        return -K_EINVAL;
    }
    if (cmd & IPC_64) {
        cmd &= ~IPC_64;
    }
    if (cmd == IPC_RMID) {
        shm->markedForDelete = 1;
    }
    if (!buf)
        return -K_EFAULT;
    if (cmd == IPC_STAT) {
        // ipc_perm
        memory->writed(buf, shm->key); buf+=4;
        memory->writed(buf, shm->cuid); buf += 4;
        memory->writed(buf, shm->cgid); buf += 4;
        memory->writed(buf, shm->cuid); buf += 4;
        memory->writed(buf, shm->cgid); buf += 4;
        memory->writew(buf, 0777); buf += 2;
        memory->writew(buf, 0); buf += 2;
        memory->writew(buf, shmid); buf += 2;
        memory->writew(buf, 0); buf += 2;
        memory->writed(buf, 0); buf += 4;
        memory->writed(buf, 0); buf += 4;
        memory->writed(buf, shm->len); buf += 4;
        memory->writed(buf, (U32)(shm->atime / 1000000)); buf += 4;
        memory->writed(buf, (U32)(shm->dtime / 1000000)); buf += 4;
        memory->writed(buf, (U32)(shm->ctime / 1000000)); buf += 4;
        memory->writed(buf, shm->cpid); buf += 4;
        memory->writed(buf, shm->lpid); buf += 4;
        memory->writew(buf, shm->nattch); buf += 2;
        memory->writew(buf, 0); buf += 2;
        memory->writed(buf, 0);
    } else {
        kpanic_fmt("Unknown syscall_shmctl cmd=%X", cmd);
    }
    return 0;
}

#define K_RLIM_INFINITY 0xFFFFFFFF

U32 KSystem::prlimit64(KThread* thread, U32 pid, U32 resource, U32 newlimit, U32 oldlimit) {
    KProcessPtr process;
    KMemory* memory = thread->memory;

    if (pid==0) {
        process = thread->process;
    } else {
        BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(processesCond);
        process = processes[pid];
        if (!process)
            return -K_ESRCH;
    }
    switch (resource) {
        case 0: // RLIMIT_CPU
            if (oldlimit!=0) {
                memory->writeq(oldlimit, 0x7FFFFFFF);
                memory->writeq(oldlimit + 8, 0x7FFFFFFF);
            }
#ifdef BOXEDWINE_VERBOSE_SYSCALL_STUBS
            if (newlimit!=0) {
                klog_fmt("prlimit64 RLIMIT_CPU set=%d ignored", (U32)memory->readq(newlimit));
            }
#endif
            break;
        case 1: // RLIMIT_FSIZE
            if (oldlimit!=0) {
                memory->writeq(oldlimit, 0x800000000);
                memory->writeq(oldlimit + 8, 0x800000000);
            }
#ifdef BOXEDWINE_VERBOSE_SYSCALL_STUBS
            if (newlimit!=0) {
                klog_fmt("prlimit64 RLIMIT_FSIZE set=%d ignored", (U32)memory->readq(newlimit));
            }
#endif
            break;
        case 2: // RLIMIT_DATA
            if (oldlimit!=0) {
                memory->writeq(oldlimit, MAX_DATA_SIZE);
                memory->writeq(oldlimit + 8, MAX_DATA_SIZE);
            }
#ifdef BOXEDWINE_VERBOSE_SYSCALL_STUBS
            if (newlimit!=0) {
                klog_fmt("prlimit64 RLIMIT_DATA set=%d ignored", (U32)memory->readq(newlimit));
            }
#endif
            break;
        case 3: // RLIMIT_STACK
            if (oldlimit!=0) {
                memory->writeq(oldlimit, MAX_STACK_SIZE);
                memory->writeq(oldlimit + 8, MAX_STACK_SIZE);
            }
#ifdef BOXEDWINE_VERBOSE_SYSCALL_STUBS
            if (newlimit!=0) {
                klog_fmt("prlimit64 RLIMIT_STACK set=%d ignored", (U32)memory->readq(newlimit));
            }
#endif
            break;
        case 4: // RLIMIT_CORE
            if (oldlimit!=0) {
                memory->writeq(oldlimit, K_RLIM_INFINITY);
                memory->writeq(oldlimit + 8, K_RLIM_INFINITY);
            }
#ifdef BOXEDWINE_VERBOSE_SYSCALL_STUBS
            if (newlimit!=0) {
                klog_fmt("prlimit64 RLIMIT_CORE set=%d ignored", (U32)memory->readq(newlimit));
            }
#endif
            break;
        case 5: // RLIMIT_RSS
            if (oldlimit!=0) {
                memory->writeq(oldlimit, MAX_DATA_SIZE);
                memory->writeq(oldlimit + 8, MAX_DATA_SIZE);
            }
#ifdef BOXEDWINE_VERBOSE_SYSCALL_STUBS
            if (newlimit!=0) {
                klog_fmt("prlimit64 RLIMIT_RSS set=%d ignored", (U32)memory->readq(newlimit));
            }
#endif
            break;
        case 6: // RLIMIT_NPROC
            if (oldlimit!=0) {
                memory->writeq(oldlimit, 4096);
                memory->writeq(oldlimit + 8, 4096);
            }
#ifdef BOXEDWINE_VERBOSE_SYSCALL_STUBS
            if (newlimit!=0) {
                klog_fmt("prlimit64 RLIMIT_NPROC set=%d ignored", (U32)memory->readq(newlimit));
            }
#endif
            break;
        case 7: // RLIMIT_NOFILE
            if (oldlimit!=0) {
                memory->writeq(oldlimit, MAX_NUMBER_OF_FILES); // some apps might iterate all the possible file handles, so don't make this too big
                memory->writeq(oldlimit + 8, MAX_NUMBER_OF_FILES);
            }
#ifdef BOXEDWINE_VERBOSE_SYSCALL_STUBS
            if (newlimit!=0) {
                klog_fmt("prlimit64 RLIMIT_NOFILE set=%d ignored", (U32)memory->readq(newlimit));
            }
#endif
            break;
        case 9: // RLIMIT_AS
            if (oldlimit!=0) {
                memory->writeq(oldlimit, K_RLIM_INFINITY);
                memory->writeq(oldlimit + 8, K_RLIM_INFINITY);
            }
#ifdef BOXEDWINE_VERBOSE_SYSCALL_STUBS
            if (newlimit!=0) {
                klog_fmt("prlimit64 RLIMIT_AS set=%d ignored", (U32)memory->readq(newlimit));
            }
#endif
            break;
        case 13: // RLIMIT_NICE	
            if (oldlimit != 0) {
                memory->writeq(oldlimit, -20);
                memory->writeq(oldlimit + 8, 20);
            }
#ifdef BOXEDWINE_VERBOSE_SYSCALL_STUBS
            if (newlimit != 0) {
                klog_fmt("prlimit64 RLIMIT_NICE set=%d ignored", (U32)memory->readq(newlimit));
            }
#endif
            break;
        case 15: // RLIMIT_RTTIME
            if (oldlimit!=0) {
                memory->writeq(oldlimit, 200);
                memory->writeq(oldlimit + 8, 200);
            }
#ifdef BOXEDWINE_VERBOSE_SYSCALL_STUBS
            if (newlimit!=0) {
                klog_fmt("prlimit64 RLIMIT_AS set=%d ignored", (U32)memory->readq(newlimit));
            }
#endif
            break;
        default:
            kpanic_fmt("prlimit64 resource %d not handled", resource);
    }
    return 0;
}

KProcessPtr KSystem::getProcess(U32 id) {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(processPublicationMutex);
    BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(processesCond);
    return KSystem::processes[id];
}

void KSystem::setProcNode(const std::shared_ptr<FsNode>& node) {
    if (node) {
        node->setChildrenVisibilityMutex(&processPublicationMutex);
    }
    procNode = node;
}

static FsOpenNode* openProcPidStatus(const std::shared_ptr<FsNode>& node, U32 flags, U32 data) {
    KProcessPtr process = KSystem::getProcess(data);
    BString name = process && process->name.length() ? process->name : B("boxedwine");
    U32 parentId = process ? process->parentId : 0;
    char buffer[512];

    snprintf(buffer, sizeof(buffer),
        "Name:\t%s\n"
        "Pid:\t%u\n"
        "PPid:\t%u\n"
        "VmPeak:\t262144 kB\n"
        "VmSize:\t262144 kB\n"
        "VmHWM:\t65536 kB\n"
        "VmRSS:\t65536 kB\n"
        "RssAnon:\t32768 kB\n"
        "VmSwap:\t0 kB\n",
        name.c_str(), data, parentId);
    return new BufferAccess(node, flags, BString::copy(buffer));
}

void KSystem::eraseFileCache(BString name) {
    std::shared_ptr<FsNode> node = Fs::getNodeFromLocalPath(B(""), name, false);
    if (!node) {
        return;
    }
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(KSystem::fileCacheMutex);
    node->getFileIdentity()->fileCache.reset();
}

std::shared_ptr<MappedFileCache> KSystem::getFileCache(const std::shared_ptr<FsFileIdentity>& identity) {
    if (!identity) {
        return nullptr;
    }
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(KSystem::fileCacheMutex);
    return identity->fileCache.lock();
}

std::shared_ptr<MappedFileCache> KSystem::getOrCreateFileCache(
    const std::shared_ptr<FsFileIdentity>& identity, BString name,
    const std::shared_ptr<KFile>& file, U64 length, bool writable) {
    if (!identity) {
        return nullptr;
    }
    // Caller must own identity->mutationOperationMutex across its authoritative
    // backing-length read and this reconciliation. KFile's mmap helper is the
    // public path and also owns filePosMutex first.
    std::shared_ptr<MappedFileCache> cache;
    {
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(KSystem::fileCacheMutex);
        cache = identity->fileCache.lock();
        if (!cache) {
            cache = std::make_shared<MappedFileCache>(name, file, length);
            identity->fileCache = cache;
        }
    }
    cache->setLength(length);
    if (writable) {
        cache->setWriteFile(file);
    }
    return cache;
}

void KSystem::internalEraseProcess(U32 id) {
    // Caller holds processPublicationMutex before processesCond.
    KSystem::processes.remove(id);
    if (KSystem::procNode) {
        KSystem::procNode->removeChildByName(BString::valueOf(id));
    }
}

void KSystem::eraseProcess(U32 id) {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(processPublicationMutex);
    BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(processesCond);
    KSystem::internalEraseProcess(id);
    KSystem::wakeThreadsWaitingOnProcessStateChanged();
}

std::shared_ptr<FsNode> KSystem::addProcess(U32 id, const KProcessPtr& process) {
    std::shared_ptr<FsNode> processNode = prepareProcessNode(id);
    publishPreparedProcess(id, process, processNode);
    return processNode;
}

void KSystem::reserveProcessPublication() {
    BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(processesCond);
    KSystem::processes.reserve(KSystem::processes.size() + 1);
}

std::shared_ptr<FsNode> KSystem::prepareProcessNode(U32 id) {
    if (KSystem::procNode) {
        std::shared_ptr<FsNode> processNode = Fs::createFileNode(
            "/proc/" + BString::valueOf(id), B(""), B(""), true,
            KSystem::procNode);
        Fs::addVirtualFile(processNode->path + B("/status"), openProcPidStatus, K__S_IREAD, k_mdev(0, 0), processNode, id);
        return processNode;
    }
    return nullptr;
}

void KSystem::publishPreparedProcess(U32 id, const KProcessPtr& process,
    const std::shared_ptr<FsNode>& processNode) {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(processPublicationMutex);
    reserveProcessPublication();
    if (KSystem::procNode && processNode) {
        KSystem::procNode->reserveChildren(KSystem::procNode->getChildCount() + 1);
    }

    bool procAttached = false;
    try {
        if (KSystem::procNode && processNode) {
            KSystem::procNode->addChild(processNode);
            procAttached = true;
        }
        BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(processesCond);
        KSystem::processes.set(id, process);
    } catch (...) {
        if (procAttached) {
            KSystem::procNode->removeChildByName(BString::valueOf(id));
        }
        throw;
    }
}

U32 KSystem::getRunningProcessCount() {
    BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(processesCond);
    U32 count = 0;
    for (auto& n : KSystem::processes) {
        const KProcessPtr& openProcess = n.value;
        if (openProcess && !openProcess->isStopped() && !openProcess->isTerminated()) {
            count++;
        }
    }
    return count;
}

U32 KSystem::getMilliesSinceStart() {
    if (!KSystem::adjustClock) {
        return KNativeSystem::getTicks();
    }
    U32 currentTicks = KNativeSystem::getTicks();
    U32 diff = currentTicks - KSystem::startTimeTicks;
    U32 adjustedDiff = diff * KSystem::adjustClockFactor / 100;
    return KSystem::startTimeTicks + adjustedDiff;
}

U64 KSystem::getSystemTimeAsMicroSeconds() {
    if (!KSystem::adjustClock) {
        return Platform::getSystemTimeAsMicroSeconds();
    }
    U64 currentTime = Platform::getSystemTimeAsMicroSeconds();
    U64 diff = currentTime - KSystem::startTimeSystemTime;
    U64 adjustedDiff = diff * KSystem::adjustClockFactor / 100;
    return KSystem::startTimeSystemTime + adjustedDiff;
}

U64 KSystem::getMicroCounter() {
    if (!KSystem::adjustClock) {
        return Platform::getMicroCounter();
    }
    U64 currentTicks = Platform::getMicroCounter();
    U64 diff = currentTicks - KSystem::startTimeMicroCounter;
    U64 adjustedDiff = diff * KSystem::adjustClockFactor / 100;
    return KSystem::startTimeMicroCounter + adjustedDiff;
}

void KSystem::startMicroCounter() {
    Platform::startMicroCounter();
}

U32 KSystem::emulatedMilliesToHost(U32 millies) {
    if (!KSystem::adjustClock) {
        return millies;
    }
    return millies * 100 / KSystem::adjustClockFactor;
}

U32 KSystem::getNextThreadId() {
    BOXEDWINE_CRITICAL_SECTION;
    return KSystem::nextThreadId++;
}

PixelFormat pfs[1024];
U32 numberOfPfs;

void KSystem::initDisplayModes() {
    if (!modesInitialized) {
        modesInitialized = 1;
        numberOfPfs = getPixelFormats(pfs, sizeof(pfs) / sizeof(PixelFormat));
    }
}

U32 KSystem::findPixelFormat(U32 flags, U32 colorType, U32 cRedBits, U32 cGreenBits, U32 cBlueBits, U32 cAlphaBits, U32 cAccumBits, U32 cDepthBits, U32 cStencilBits) {
    initDisplayModes();
    for (U32 i = 1; i < numberOfPfs; i++) {
        if (flags && (pfs[i].dwFlags & flags) != flags) {
            continue;
        }
        if (cRedBits && pfs[i].cRedBits != cRedBits) {
            continue;
        }
        if (cGreenBits && pfs[i].cGreenBits != cGreenBits) {
            continue;
        }
        if (cBlueBits && pfs[i].cBlueBits != cBlueBits) {
            continue;
        }
        if (cAlphaBits && pfs[i].cAlphaBits != cAlphaBits) {
            continue;
        }
        if (cAccumBits && pfs[i].cAccumBits != cAccumBits) {
            continue;
        }
        if (cDepthBits && pfs[i].cDepthBits != cDepthBits) {
            continue;
        }
        if (cStencilBits && pfs[i].cStencilBits != cStencilBits) {
            continue;
        }
        return i;
    }
    return 0;
}

PixelFormat* KSystem::getPixelFormat(U32 index) {
    initDisplayModes();
    if (index < numberOfPfs) {
        return &pfs[index];
    }
    return nullptr;
}

U32 KSystem::getPixelFormatCount() {
    initDisplayModes();
    return numberOfPfs;
}

U32 KSystem::describePixelFormat(KThread* thread, U32 hdc, U32 fmt, U32 size, U32 descr)
{
    KMemory* memory = thread->memory;

    initDisplayModes();

    if (!descr) return numberOfPfs;
    if (size < 40) return 0;
    if (fmt > numberOfPfs) {
        return 0;
    }

    memory->writew(descr, pfs[fmt].nSize); descr += 2;
    memory->writew(descr, pfs[fmt].nVersion); descr += 2;
    memory->writed(descr, pfs[fmt].dwFlags); descr += 4;
    memory->writeb(descr, pfs[fmt].iPixelType); descr++;
    memory->writeb(descr, pfs[fmt].cColorBits); descr++;
    memory->writeb(descr, pfs[fmt].cRedBits); descr++;
    memory->writeb(descr, pfs[fmt].cRedShift); descr++;
    memory->writeb(descr, pfs[fmt].cGreenBits); descr++;
    memory->writeb(descr, pfs[fmt].cGreenShift); descr++;
    memory->writeb(descr, pfs[fmt].cBlueBits); descr++;
    memory->writeb(descr, pfs[fmt].cBlueShift); descr++;
    memory->writeb(descr, pfs[fmt].cAlphaBits); descr++;
    memory->writeb(descr, pfs[fmt].cAlphaShift); descr++;
    memory->writeb(descr, pfs[fmt].cAccumBits); descr++;
    memory->writeb(descr, pfs[fmt].cAccumRedBits); descr++;
    memory->writeb(descr, pfs[fmt].cAccumGreenBits); descr++;
    memory->writeb(descr, pfs[fmt].cAccumBlueBits); descr++;
    memory->writeb(descr, pfs[fmt].cAccumAlphaBits); descr++;
    memory->writeb(descr, pfs[fmt].cDepthBits); descr++;
    memory->writeb(descr, pfs[fmt].cStencilBits); descr++;
    memory->writeb(descr, pfs[fmt].cAuxBuffers); descr++;
    memory->writeb(descr, pfs[fmt].iLayerType); descr++;
    memory->writeb(descr, pfs[fmt].bReserved); descr++;
    memory->writed(descr, pfs[fmt].dwLayerMask); descr += 4;
    memory->writed(descr, pfs[fmt].dwVisibleMask); descr += 4;
    memory->writed(descr, pfs[fmt].dwDamageMask);

    return numberOfPfs;
}

bool KSystem::isWindows() {
#if defined(_WIN32)
    return true;
#else
    return false;
#endif
}

bool KSystem::isMac() {
#if defined(__MACH__)
    return true;
#else
    return false;
#endif
}

bool KSystem::isLinux() {
#if defined(__linux__)
    return true;
#else
    return false;
#endif
}

BString KSystem::getPlatform() {
#if defined(_WIN32)
    return B("Windows");
#elif defined(__EMSCRIPTEN__)
    return B("Emscripten");
#elif defined(__MACH__)
    return B("Mac");
#elif defined(__linux__)
    return B("Linux");
#else
    return B("Unknown");
#endif
}

BString KSystem::getArchitecture() {
#if defined(i386) || defined(__i386) || defined(__i386__) || defined(__i486__) || defined(__i586__) || defined(__i686__) || defined(__IA32__)|| defined(_M_I86) || defined(_M_IX86)|| defined(__X86__) || defined(_X86_) || defined(__THW_INTEL__) || defined(__I86__) || defined(__INTEL__) || defined(__386)
    return B("x86");
#elif defined(__x86_64__) || defined(__x86_64) || defined(__amd64__) || defined(__amd64) || defined(_M_X64) || defined(_M_AMD64)
    return B("x64");
#elif defined(__aarch64__) || defined(_M_ARM64) || defined(__AARCH64EL__) || defined(__arm64)
    return B("Armv8");
#else
    return B("Unknown");
#endif
}

/*
void writePixelFormat(KThread* thread, PixelFormat* pf, U32 descr) {
    pf->nSize = readw(descr); descr += 2;
    pf->nVersion = readw(descr); descr += 2;
    pf->dwFlags = readd(descr); descr += 4;
    pf->iPixelType = readb(descr); descr++;
    pf->cColorBits = readb(descr); descr++;
    pf->cRedBits = readb(descr); descr++;
    pf->cRedShift = readb(descr); descr++;
    pf->cGreenBits = readb(descr); descr++;
    pf->cGreenShift = readb(descr); descr++;
    pf->cBlueBits = readb(descr); descr++;
    pf->cBlueShift = readb(descr); descr++;
    pf->cAlphaBits = readb(descr); descr++;
    pf->cAlphaShift = readb(descr); descr++;
    pf->cAccumBits = readb(descr); descr++;
    pf->cAccumRedBits = readb(descr); descr++;
    pf->cAccumGreenBits = readb(descr); descr++;
    pf->cAccumBlueBits = readb(descr); descr++;
    pf->cAccumAlphaBits = readb(descr); descr++;
    pf->cDepthBits = readb(descr); descr++;
    pf->cStencilBits = readb(descr); descr++;
    pf->cAuxBuffers = readb(descr); descr++;
    pf->iLayerType = readb(descr); descr++;
    pf->bReserved = readb(descr); descr++;
    pf->dwLayerMask = readd(descr); descr += 4;
    pf->dwVisibleMask = readd(descr); descr += 4;
    pf->dwDamageMask = readd(descr);
}
*/
