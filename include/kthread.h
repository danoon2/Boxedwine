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

#ifndef __KTHREAD_H__
#define __KTHREAD_H__

#define MAX_POLL_DATA 256

#define TLS_ENTRIES 10
#define TLS_ENTRY_START_INDEX 10

class OpenGLVetexPointer {
public:
    OpenGLVetexPointer() = default;
    U32 size = 0;
    U32 type = 0;
    U32 stride = 0;
    U32 count = 0; // used by marshalEdgeFlagPointerEXT
    U32 ptr = 0;
    U8* marshal = nullptr;
    std::vector<U8> marshalBuffer;
    U32 lastMarshalledPtr = 0;
    U32 marshal_size = 0;
    U32 refreshEachCall = 0;
    bool enabled = false;
    bool normalized = false;
    bool isArrayBuffer = false;
    bool isVertexAttrib = false;
};
typedef std::shared_ptr<OpenGLVetexPointer> OpenGLVetexPointerPtr;

class KProcess;
class Memory;
class Wnd;

class KThreadGlContext {
public:
    KThreadGlContext() = default;
    KThreadGlContext(void* context):context(context) {}
    void* context = nullptr;
    bool hasBeenMadeCurrent = false;
    bool sharing = false;
    std::shared_ptr<Wnd> wnd;
};

typedef std::shared_ptr<KThreadGlContext> KThreadGlContextPtr;

// Guest CPU usage in microseconds. Read both fields from the same sample.
struct KCpuTime {
    U64 user = 0;
    U64 kernel = 0;
    U64 total(bool userOnly = false) const { return user + (userOnly ? 0 : kernel); }
    void add(KCpuTime other) {
        user += other.user;
        kernel += other.kernel;
    }
};

class KThread {
public:
    KThread(U32 id, const KProcessPtr& process);
    ~KThread();

    static void runOnMainThread(std::function<void()> callback);

    void addCallbackOnExit(std::function<void(U32 id)> callback) {callbacksOnExit.push_back(callback);}

    void reset();

    struct user_desc* getLDT(U32 index);
    bool isLdtEmpty(struct user_desc* desc);
    // info is the siginfo to deliver; nullptr means SI_USER from the calling thread.
    U32 signal(U32 signal, bool wait, const U32* info = nullptr, U32 eipCount = 0);
    // Returns false when a real-time signal could not be queued. A null info
    // means SI_USER from the calling thread.
    bool queuePendingSignal(U32 signal, const U32* info = nullptr);
    // Takes the lowest pending signal in mask, from the thread then the
    // process, and writes its siginfo. Returns 0 if none is pending.
    U32 takePendingSignal(U64 mask, U32* info);
    bool readyForSignal(U32 signal);
    void cleanup();

    void seg_mapper(U32 address, bool readFault, bool writeFault, bool throwException=true, bool executeFault=false);
    void seg_access(U32 address, bool readFault, bool writeFault, bool throwException=true, bool executeFault=false);
    void seg_instructionFetch(U32 address, bool throwException=true);
    bool runSignals(std::unique_lock<std::mutex>* signalLock = nullptr);
    void runSignal(U32 signal, U32 trapNo, U32 errorNo, bool fault = false, const U32* signalInfo = nullptr,
        std::unique_lock<std::mutex>* signalLock = nullptr);
    U32 lastPageFaultAddress = 0;
    void signalIllegalInstruction(int code);
    void signalTrap();
    void signalDebugTrap(U32 code, U32 dr6, bool fault = false);
    bool debugTrapBeforeInstruction();
    bool hasHardwareBreakpointAt(U32 address) const;
    bool hasExecutableBreakpointEnabled() const;
    bool hasMemoryWriteBreakpointEnabled() const;
    void updateDebugTrapActive();
    void checkDebugTrapOnMemoryWrite(U32 address, U32 len);
    bool isDebugTrapActive() const;
    void setPtraceStop(U32 signal);
    void resumeFromPtraceStop();
    void waitForPtraceResume();
    void clone(KThread* from, bool copySignalFrames = true);
    void setupStack();
    void setTLS(struct user_desc* desc);

    // syscalls
    U32 futex(U32 addr, U32 op, U32 value, U32 pTime, U32 val2, U32 val3, bool time64, U32 eipCount = 0);
    U32 modify_ldt(U32 func, U32 ptr, U32 count);
    U32 signalstack(U32 ss, U32 oss);
    U32 sigprocmask(U32 how, U32 set, U32 oset, U32 sigsetSize);
    U32 sigreturn();
    U32 set_robust_list(U32 head, U32 len);
    U32 get_robust_list(U32 pid, U32 head_ptr, U32 len_ptr);
    U32 rseq(U32 rseq, U32 rseq_len, U32 flags, U32 sig);
    U32 sigsuspend(U32 mask, U32 sigsetSize, U32 eipCount);
    U32 sigtimedwait(U32 set, U32 info, U32 timeout, U32 sizeofSet, bool time64);
    U32 sleep(U32 ms);
    U32 nanoSleep(U64 nano);
    U32 clockNanoSleep(U32 clock, U32 flags, U32 request, U32 remain, bool time64, U32 eipCount);
    bool waitingForClockSleep() const { return waitingCond == sleepCond && clockSleepEipCount != 0; }
    // Called before every clock read syscall; non-zero means return it (the thread parked).
    U32 clockSpinGate();

    U32 id = 0;
    U64 sigMask = 0;
    U64 inSigMask = 0;
    U32 alternateStack = 0;
    U32 alternateStackSize = 0;
    CPU* cpu = nullptr;
    KProcessPtr process;
    KMemory* const memory;
    bool interrupted = false;
    U32 inSignal = 0;    
#ifdef BOXEDWINE_MULTI_THREADED
    bool exited = false;	
    bool startSignal = false;    
#ifdef __EMSCRIPTEN__
    // Browser workers have no native per-thread CPU clock. Count guest
    // execution between dispatches, excluding waits and browser yields.
    void beginCpuSlice();
    bool endCpuSlice();
    std::atomic<U64> userTime{0};
    U64 sliceStartUs = UINT64_MAX;
#else
    void startCpuClock();
    std::atomic<U64> nativeCpuClock{0};
    KCpuTime cpuClockBase;
#endif
#else
    U64 userTime = 0;
    U64 kernelTime = 0;
#endif
    std::atomic<bool> terminating{false};
    U32 clear_child_tid = 0;
    U32 debugRegs[8] = {};
    bool ptraceStopPending = false;
    U32 ptraceStopSignal = 0;
    std::atomic<bool> ptraceStopped = false;
    bool ptraceAttached = false;
    bool ptraceSingleStep = false;
    U32 ptraceTracerProcessId = 0;
    BOXEDWINE_CONDITION ptraceCond;

    KCpuTime getCpuTimes() const;
    U32 inSysCall = 0;
    BOXEDWINE_CONDITION waitingForSignalToEndCond;
    BOXEDWINE_CONDITION sigWaitCond;
    std::atomic<U64> sigWaitMask{0};
    U64 foundWaitSignal = 0;
    U32 foundWaitSignalInfo[K_SIG_INFO_SIZE] = {};

    U64 sigsuspendSavedMask = 0;
    U32 sigsuspendReturnEip = 0;
    bool sigsuspendActive = false;
    std::atomic<U64> pendingSignals{0};
    KSignalQueue pendingSignalQueue; // guarded by pendingSignalsMutex
    BOXEDWINE_MUTEX pendingSignalsMutex;
    KThreadGlContextPtr getGlContextById(U32 id);
    void removeGlContextById(U32 id);
    KThreadGlContextPtr addGlContext(U32 id, void* context);
    void removeAllGlContexts();
    bool hasContextBeenMadeCurrentSinceCreation = false;

    BHashTable<U32, std::shared_ptr<KThreadGlContext>> glContext;
    BString name;

    std::vector<KPollData> pollData;
public:
    U32 currentContext = 0;
    U32 currentDrawable = 0;
    U32 currentReadDrawable = 0;
    U32 glLastError = 0;
    U32 eglLastError = 0x3000; // EGL_SUCCESS
    bool log = false; // syscalls
    OpenGLVetexPointer glVertextPointer; // 0 index
    BHashTable<U32, OpenGLVetexPointerPtr> glVertextPointersByIndex; // indexes greater than 0
    BHashTable<U32, OpenGLVetexPointerPtr> glVertexAttribPointerNVByIndex;
    OpenGLVetexPointer glNormalPointer;
    OpenGLVetexPointer glFogPointer;
    OpenGLVetexPointer glFogPointerEXT;
    OpenGLVetexPointer glTangentPointerEXT;
    OpenGLVetexPointer glColorPointer;
    OpenGLVetexPointer glSecondaryColorPointer;
    OpenGLVetexPointer glSecondaryColorPointerEXT;
    OpenGLVetexPointer glIndexPointer;
    U32 glClientActiveTexture = 0x84C0; // GL_TEXTURE0; kthread.h does not include OpenGL headers
    BHashTable<U32, OpenGLVetexPointerPtr> glTexCoordPointersByTexture;
    BHashTable<U32, OpenGLVetexPointerPtr> glMultiTexCoordPointerEXTByTexunit;
    BHashTable<U32, OpenGLVetexPointerPtr> glMultiTexCoordPointerSGISByTarget;
    OpenGLVetexPointer glEdgeFlagPointer;
    OpenGLVetexPointer glEdgeFlagPointerEXT;
    OpenGLVetexPointer glElementPointerAPPLE;
    OpenGLVetexPointer glElementPointerATI;
    BHashTable<U32, OpenGLVetexPointerPtr> glVariantPointerEXTById;
    OpenGLVetexPointer glMatrixIndexPointerARB;
    OpenGLVetexPointer glVertexWeightPointerEXT;
    OpenGLVetexPointer glWeightPointerARB;
    OpenGLVetexPointer glInterleavedArray;
    U32 glInterleavedArrayTexture = 0x84C0; // GL_TEXTURE0
    U32 marshalIndex = 0;

    inline static KThread* currentThread() {return runningThread;}
	inline static void setCurrentThread(KThread* thread) { runningThread = thread; }

    BOXEDWINE_CONDITION waitingCond = nullptr;    
    BOXEDWINE_CONDITION pollCond;
#ifdef __TEST
    std::function<U64(bool realtime)> testWaitClock;
#endif
#ifdef BOXEDWINE_MULTI_THREADED
    BOXEDWINE_MUTEX waitingCondSync;
    // Cached across waits until clearFutexes(). Under waitingCondSync,
    // signalProcess checks for a non-null waitingCond matching futexCond
    // before deferring signal delivery to the futex loop.
    BOXEDWINE_CONDITION futexCond;
#ifdef __TEST
    std::function<void()> testAfterFutexEnqueueHook;
    std::function<void()> testBeforeFutexWaitRegistrationHook;
    std::function<void()> testBeforeFutexWaitExitHook;
    std::function<void()> testBeforeFutexSignalSaveHook;
    std::function<void()> testBeforeProcessSignalClaimHook;
#endif
#else
    KListNode<KThread*> scheduledThreadNode;
    KListNode<KThread*> waitThreadNode;
        
    BoxedWineConditionTimer condTimer;
#endif

    U32 condStartWaitTime = 0;

    // Clock-spin parking state, see KThread::clockSpinGate
    struct ClockSpinState {
        U32 count = 0; // consecutive clock reads that look like a busy-wait
        U32 esp = 0;
        U32 eip = 0;
        U32 sig = 0; // hash of the caller chain, see clockSpinCallerSignature
        U64 ms = 0;
        U64 lastWork = 0; // instruction count (single-threaded) or microseconds (multi-threaded) at the last read
        U64 parkedMs = 0;
        U64 parkStart = 0;
        bool parking = false;
    } clockSpin;
private:
    U32 waitForMillies(U32 ms);
    U32 finishClockSpinPark();
    bool isOnAlternateSignalStack(U32 stackAddress) const;
    void internalCleanup();
    void exitRobustList();
    U32 handleFutexDeath(U32 uaddr, bool pi, bool pending_op);

    // The syscall may still need a signal frame after its host wait returns.
    U32 futexWaitEipCount = 0;
    bool futexWaitTimed = false;
#ifdef BOXEDWINE_MULTI_THREADED
    // An immediate signal can save the wait before the host thread leaves the queue.
    U32 futexSignalContext = 0;
    U32 futexReturnEip = 0;
#endif

    // A caught signal completes clock_nanosleep with EINTR even with SA_RESTART.
    U32 clockSleepEipCount = 0;
    U64 clockSleepDeadlineUs = 0;
    U32 clockSleepRemain = 0;
    bool clockSleepTime64 = false;
    bool clockSleepRealtime = false;
    U32 interruptClockSleep();

    U32 robustList = 0;

    std::shared_ptr<FsNode> threadNode; // in /proc/<pid>/task/<tid>
    std::shared_ptr<FsNode> commNode; // in /proc/<pid>/task/<tid>/comm

    std::vector< std::function<void(U32) > > callbacksOnExit;

    void clearFutexes();

    thread_local static KThread* runningThread;

    BOXEDWINE_CONDITION sleepCond;      

    struct user_desc tls[TLS_ENTRIES] = {};
    BOXEDWINE_MUTEX tlsMutex;

    static BOXEDWINE_MUTEX_NR futexesMutex;
};

class ChangeThread {
public:
    ChangeThread(KThread* thread);
    ~ChangeThread();
    KThread* savedThread;
};

void OPCALL onExitSignal(CPU* cpu, DecodedOp* op);

void common_signalIllegalInstruction(CPU* cpu, int code);

#endif
