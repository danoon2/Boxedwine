/*
 *  Copyright (C) 2012-2026  The BoxedWine Team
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

#ifndef __KPROCESS_H__
#define __KPROCESS_H__

 // Not all Linux kenerals have the same layout, but this is a common one that seems to be used by many, other option is 0x80000
#define ADDRESS_PROCESS_MMAP_START		     0xC0000
// first page searched for guest mappings below ADDRESS_PROCESS_MMAP_START
#define ADDRESS_PROCESS_MMAP_LOW_START	     0x10000
#define ADDRESS_PROCESS_LOADER			     0xF0000
#define ADDRESS_PROCESS_FRAME_BUFFER_ADDRESS 0xF8000000

#include "../source/util/bheap.h"

class MappedFileCache;
class BoxedVulkanInfo;
class GlMappedBuffer;

struct MappedFileRetirementDiagnostic {
    std::atomic<S32> pendingError{0};
    S32 reportedError = 0;
    bool hasReportedError = false;
#ifdef __TEST
    std::atomic<U32> reportCount{0};
#endif
};

class MappedFileLease {
public:
    explicit MappedFileLease(const std::shared_ptr<MappedFileCache>& cache) : cache(cache) {}

    // Piece accounting is protected by the owning process's mappedFilesMutex.
    void addPiece();
    bool removePiece();
    bool tryReserveClone() noexcept;
    void releaseCloneReservation() noexcept;
    U32 retire() noexcept;
    bool isRetired() const { return retired; }
#ifdef __TEST
    U32 getPieceCountForTest() const { return pieceCount; }
    void setTestBeforePieceRemovalHook(const std::shared_ptr<std::function<void()>>& hook) {
        testBeforePieceRemovalHook = hook;
    }
#endif

private:
    std::shared_ptr<MappedFileCache> cache;
    U32 pieceCount = 1;
    bool retired = false;
    std::atomic<U32> cloneReservations{0};
#ifdef __TEST
    std::shared_ptr<std::function<void()>> testBeforePieceRemovalHook;
#endif
};

class MappedFile {
public:
    MappedFile() : retirementDiagnostic(std::make_shared<MappedFileRetirementDiagnostic>()) {}
    MappedFile(const MappedFile& other) :
        systemCacheEntry(other.systemCacheEntry), lease(other.lease), file(other.file),
        address(other.address), len(other.len), offset(other.offset),
        offsetValid(other.offsetValid), shared(other.shared),
        mayWrite(other.mayWrite), key(other.key),
        retirementDiagnostic(other.retirementDiagnostic) {}

    bool tryGetFileOffset(U64 delta, U64& result) const {
        if (!offsetValid || offset > std::numeric_limits<U64>::max() - delta) {
            return false;
        }
        result = offset + delta;
        return true;
    }

    bool advanceFileOffset(U64 delta) {
        U64 advanced;
        if (!tryGetFileOffset(delta, advanced)) {
            offsetValid = false;
            return false;
        }
        offset = advanced;
        return true;
    }
    std::shared_ptr<MappedFileCache> systemCacheEntry;
    std::shared_ptr<MappedFileLease> lease;
    std::shared_ptr<KFile> file;
    U32 address = 0;
    U64 len = 0;
    U64 offset = 0;
    bool offsetValid = true;
    bool shared = false;
    // Linux retains whether the original mapping may ever become writable.
    // A read-only MAP_SHARED file mapping must not gain PROT_WRITE merely
    // because another mapping supplied a writable cache owner.
    bool mayWrite = false;
    U32 key = 0; // key to KProcess::mappedFiles
    // Intrusive ownership used only after the final live piece is detached.
    // Queue links are intentionally excluded from the mapping copy constructor.
    std::shared_ptr<MappedFile> pendingRetirementNext;
    bool pendingRetirementQueued = false;
    // A queued entry retains its KFile, which is the stable backing-file
    // identity associated with this diagnostic.
    std::shared_ptr<MappedFileRetirementDiagnostic> retirementDiagnostic;
#ifdef __TEST
    S32 getPendingRetirementErrorForTest() const {
        return retirementDiagnostic->pendingError.load(std::memory_order_acquire);
    }
    U32 getPendingRetirementErrorReportCountForTest() const {
        return retirementDiagnostic->reportCount.load(std::memory_order_acquire);
    }
#endif
};

typedef std::shared_ptr<MappedFile> MappedFilePtr;

class KSigAction {
public:
    U32 handlerAndSigAction = 0;
    U64 mask = 0;
    U32 flags = 0;
    U32 restorer = 0;

    void writeSigAction(KMemory* memory, U32 address, U32 sigsetSize);
    void readSigAction(KMemory* memory, U32 address, U32 sigsetSize);
    void reset() {
        handlerAndSigAction = 0;
        mask = 0;
        flags = 0;
        restorer = 0;
    }
};

#define MAX_SIG_ACTIONS 64

#define K_PROT_NONE  0x0
#define K_PROT_READ  0x01
#define K_PROT_WRITE 0x02
#define K_PROT_EXEC  0x04

#define K_MAP_SHARED 0x01
#define K_MAP_PRIVATE 0x02
#define K_MAP_FIXED 0x10
#define K_MAP_ANONYMOUS 0x20
#define K_MAP_32BIT 0x40

#define K_MAP_GROWSDOWN       0x00100                /* Stack-like segment.  */
#define K_MAP_DENYWRITE       0x00800                /* ETXTBSY */
#define K_MAP_EXECUTABLE      0x01000                /* Mark it as an executable.  */
#define K_MAP_LOCKED          0x02000                /* Lock the mapping.  */
#define K_MAP_NORESERVE       0x04000                /* Don't check for reservations.  */
#define K_MAP_POPULATE        0x08000                /* Populate (prefault) pagetables.  */
#define K_MAP_NONBLOCK        0x10000                /* Do not block on IO.  */
#define K_MAP_STACK           0x20000

#define K_MAP_FIXED_NOREPLACE 0x100000
#define K_MAP_BOXEDWINE 0x80000000

#define K_MS_ASYNC      0x01
#define K_MS_INVALIDATE 0x02
#define K_MS_SYNC       0x04

#define K_MADV_DONTNEED 4

class KProcessTimer : public KTimerCallback {
public:
    bool run() override;
private:
    friend class KProcess;
    KProcessWeakPtr process;
};

class AttachedSHM {
public:
    AttachedSHM(const std::shared_ptr<SHM>& shm, U32 address, U32 pid) : shm(shm), address(address), pid(pid) {
        this->shm->atime = KSystem::getSystemTimeAsMicroSeconds();
        this->shm->lpid = pid;
        this->shm->incAttach();
    }
    ~AttachedSHM() {
        this->shm->dtime = KSystem::getSystemTimeAsMicroSeconds();
        this->shm->lpid = pid;
        this->shm->decAttach();
    }
    std::shared_ptr<SHM> shm;
    const U32 address;
    const U32 pid;
};

#define KProcessPtr std::shared_ptr<KProcess>

class KProcess : public std::enable_shared_from_this<KProcess> {
public:
    static KProcessPtr create();    
    KProcess(U32 id);
    ~KProcess();

    KThread* createThread();
    void removeThread(KThread* thread);
    KThread* getThreadById(U32 tid);
    U32 getThreadCount();
	void deleteThread(KThread* thread);
    void killAllThreads(KThread* exceptThisOne = nullptr);
    BString getAbsoluteExePath();
    void clone(const KProcessPtr& from);
    U32 getNextFileDescriptorHandle(int after);
    U32 alloc(KThread* thread, U32 len);
    void free(U32 address);
    U32 createString(KThread* thread, const BString& str);

    BString getModuleName(U32 eip);
    U32 getModuleEip(U32 eip);
    MappedFilePtr getMappedFileForRange(U32 address, U32 len);
#ifdef __TEST
    static MappedFilePtr selectMappedFileForRangeForTest(const std::vector<MappedFilePtr>& mappings, U32 address, U32 len);
    U32 getMappedFileCountForTest();
    void setTestAfterMappedFileRangeSnapshotHook(const std::function<void()>& hook);
    void setTestAfterCloneMemorySnapshotHook(const std::function<void()>& hook);
    void setTestAfterCloneSnapshotLocksReleasedHook(const std::function<void()>& hook);
    void cloneMemoryAndProcessForTest(const KProcessPtr& from, bool cloneVM);
    static void setTestFailCloneAfterMappedLeaseRetention(bool fail);
    static void setTestDuringProcessPublicationHook(const std::function<void(U32)>& hook);
    void setTestBeforeCleanupProcessHook(const std::function<void()>& hook);
    static void retryPendingMappedFileRetirementsForTest();
#endif
    KFileDescriptorPtr allocFileDescriptor(const std::shared_ptr<KObject>& kobject, U32 accessFlags, U32 descriptorFlags, S32 handle, U32 afterHandle);
    KFileDescriptorPtr getFileDescriptor(FD handle);
    KFileDescriptor* getFileDescriptor_nolock(FD handle);
    void clearFdHandle(FD handle);
    U32 openFile(BString currentDirectory, BString localPath, U32 accessFlags, KFileDescriptorPtr& result, U32 mode=0666);
    bool isStopped();
    bool isTerminated();
    KThread* startProcess(BString currentDirectory, const std::vector<BString>& args, const std::vector<BString>& envValues, int userId, int groupId, int effectiveUserId, int effectiveGroupId);
    void signalProcess(U32 signal, const U32* info = nullptr);
    void signalIO(U32 code, S32 band, FD fd);
    void signalCHLD(U32 code, U32 childPid, U32 sendingUID, S32 exitCode);
    void signalALRM();
    void printStack();
    // info is the siginfo to deliver; nullptr means SI_USER from the calling thread.
    U32 signal(U32 signal, const U32* info = nullptr, U32 eipCount = 0);
    void signalFd(KThread* thread, U32 signal);
    bool isSystemProcess() {return this->systemProcess;}

    void iterateThreads(std::function<bool(KThread*)> callback);
    void iterateThreadIds(std::function<bool(U32)> callback);

#ifdef BOXEDWINE_MULTI_THREADED
    void requestThreadTermination(U32 threadId);
#ifdef __TEST
    static void setTestBeforeThreadTerminationHook(const std::function<void()>& hook);
    static void setTestBeforeSigsuspendWakeSnapshotHook(const std::function<void()>& hook);
#endif
#endif

    // syscalls    
    U32 access(BString path, U32 mode);
    U32 alarm(U32 seconds);    
    U32 brk(KThread* thread, U32 address);
    U32 chdir(BString path);
    U32 chmod(BString path, U32 mode);
    U32 clone3(KThread* thread, U32 args, U32 size);
    U32 clone(KThread* thread, U32 flags, U32 child_stack, U32 ptid, U32 tls, U32 ctid);
    U32 close(FD fildes);
    U32 dup(U32 fildes);    
    U32 dup2(FD fildes, FD fildes2);
    U32 epollcreate(U32 size, U32 flags);
    U32 epollctl(FD epfd, U32 op, FD fd, U32 address);
    U32 epollwait(KThread* thread, FD epfd, U32 events, U32 maxevents, U32 timeout);
    U32 execve(KThread* thread, BString path, std::vector<BString>& args, const std::vector<BString>& envs);
    U32 exit(KThread* thread, U32 code);
    U32 exitgroup(KThread* thread, U32 code);
    U32 faccessat(U32 dirfd, BString path, U32 mode, U32 flags);
    U32 fchdir(FD fildes);
    U32 fchmod(FD fildes, U32 mode);
    U32 fchmodat(FD dirfd, BString path, U32 mode, U32 flags);
    U32 fcntrl(KThread* thread, FD fildes, U32 cmd, U32 arg);
    U32 fstat64(FD handle, U32 buf);
    U32 fstatat64(FD dirfd, BString path, U32 buf, U32 flag);
    U32 fstatfs64(FD fildes, U32 address);
    U32 statx(FD dirfd, BString path, U32 flags, U32 mask, U32 buf);
    U32 ftruncate64(FD fildes, U64 length);
    U32 fallocate(FD fildes, U32 mode, S64 offset, S64 length);
    U32 getcwd(U32 buffer, U32 size);
    U32 getdents(FD fildes, U32 dirp, U32 count, bool is64);
    U32 getrusuage(KThread* thread, U32 who, U32 usage);
    KCpuTime getCpuTimes();
    bool getThreadCpuTimes(U32 tid, KCpuTime& times);
    U32 ioctl(KThread* thread, FD fildes, U32 request);
    U32 link(BString from, BString to);
    S64 llseek(FD fildes, S64 offset, U32 whence);
    U32 lseek(FD fd, S32 offset, U32 whence);
    U32 lstat64(BString path, U32 buffer);
    U32 mkdir(BString path, U32 mode);
    U32 mkdirat(U32 dirfd, BString path, U32 mode);
    U32 mincore(U32 address, U32 length, U32 vec);    
    U32 msync(KThread* thread, U32 addr, U32 len, U32 flags);
    U32 open(BString path, U32 flags, U32 mode);
    U32 openat(FD dirfd, BString path, U32 flags, U32 mode);
    U32 prctl(U32 option, U32 arg2);
    U32 pread64(KThread* thread, FD fildes, U32 address, U32 len, U64 offset);
    U32 pwrite64(KThread* thread, FD fildes, U32 address, U32 len, U64 offset);
    U32 read(KThread* thread, FD fildes, U32 bufferAddress, U32 bufferLen);
    U32 readlink(BString path, U32 buffer, U32 bufSize);
    U32 readlinkat(FD dirfd, BString path, U32 buf, U32 bufsiz);
    U32 rename(BString from, BString to);
    U32 renameat(FD olddirfd, BString from, FD newdirfd, BString to);
    U32 rmdir(BString path);        
    U32 set_thread_area(KThread* thread, U32 info);
    U32 setitimer(U32 which, U32 newValue, U32 oldValue);
    U32 shmdt(U32 shmaddr);
    U32 sigaction(U32 sig, U32 act, U32 oact, U32 sigsetSize);    
    U32 stat64(BString path, U32 buffer);
    U32 statfs(BString path, U32 address);
    U32 statfs64(BString path, U32 address);
    U32 symlink(BString target, BString linkpath);
    U32 symlinkat(BString, FD dirfd, BString linkpath);
    U32 umask(U32 umask);
    U32 unlinkFile(BString path);
    U32 unlinkat(FD dirfd, BString path, U32 flags);    
    U32 utimes(BString path, U32 times);
    U32 utimesat(FD dirfd, BString path, U32 times, U32 flags, bool time64);
    U32 utimesat64(FD dirfd, BString path, U32 times, U32 flags);
    U32 write(KThread* thread, FD fildes, U32 bufferAddress, U32 bufferLen);
    U32 writev(KThread* thread, FD handle, U32 iov, S32 iovcnt);
    U32 sendFile(U32 outFd, U32 inFd, U32 offset, U32 count);
    U32 memfd_create(BString name, U32 flags);
    U32 timerfd_create(U32 clockid, U32 flags);
    U32 timerfd_settime(U32 fd, U32 flags, U32 newValue, U32 oldValue);
    U32 timerfd_gettime(U32 fd, U32 value);

    user_desc* getLDT(U32 index);
    std::shared_ptr<SHM> allocSHM(U32 key, U32 afterIndex);
    std::shared_ptr<SHM> getSHM(U32 key);
    U32 attachSHM(KThread* thread, U32 address, const std::shared_ptr<SHM>& shm, U32 permissions);
    void printMappedFiles();
    void cleanupProcess();
    MappedFilePtr getMappedFile(U32 key);

    U32 id = 0;
    U32 parentId = 0;
    U32 groupId = 0;
    U32 userId = 0;
    U32 effectiveUserId = 0;
    U32 effectiveGroupId = 0;
    // Futex registration can check for signals without taking the delivery mutex.
    std::atomic<U64> pendingSignals{0};
    KSignalQueue pendingSignalQueue; // guarded by pendingSignalsMutex
    BOXEDWINE_MUTEX pendingSignalsMutex;
    U32 signaled = 0;
    U32 exitCode = 0;
    U32 umaskValue = 0;
    // Set once exit_group starts: its status is final, as on Linux, even if a
    // SIGKILL arrives while the process is still releasing its resources.
    bool exiting = false;
    bool terminated = false;
    U32 ptraceTracerProcessId = 0;
    U32 ptraceTraceeThreadId = 0;
    KMemory* memory = nullptr;

    BString currentDirectory;
    U32 brkEnd = 0;    
    KSigAction sigActions[MAX_SIG_ACTIONS];
    KProcessTimer timer;
    BString commandLine;
    BString exe;
    BString name; // mainly used for logging
    std::vector<BString> path;        
    KThread* waitingThread = nullptr;
    U32 loaderBaseAddress = 0;
    U32 phdr = 0;
    U32 phnum = 0;
    U32 phentsize = 0;
    U32 entry = 0;
    U32 eventQueueFD = 0;
    BOXEDWINE_CONDITION exitOrExecCond;

    bool hasSetStackMask = false;
    bool hasSetSeg[8] = { false }; // 8 just to prevent bounds checking

    BHashTable<U32, U32> glStrings;
    // Native mapped addresses identify buffers across bindings and shared contexts.
    BHashTable<void*, std::shared_ptr<GlMappedBuffer>> glMappedBuffers;
    BOXEDWINE_MUTEX glMappedBuffersMutex;
    U32 glStringsiExtensions = 0;
    std::vector<U32> glStringsiExtensionsOffset;
    U32 glxStringExtensions = 0;
    U32 numberOfExtensions = 0;
#ifdef BOXEDWINE_JIT
    OpCallback startJITOp = nullptr;
    void* emulateSingleOp = nullptr;
#if (defined(__TEST) || defined(BOXEDWINE_JIT_MEMORY_EXPERIMENT) || defined(__linux__)) && defined(BOXEDWINE_JIT_X64)
    void* indirectTraceExit = nullptr;
#endif
    void* emulateOpenGL = nullptr;
#ifdef BOXEDWINE_POSIX
    void* signalHandler = nullptr;
#endif
    void* syncToHost = nullptr;
    void* syncFromHost = nullptr;
    void* blockExit = nullptr;
    void* jitCosSub = nullptr;
    void* jitCos = nullptr;
    void* jitF64ToF80 = nullptr;
    void* calculateCF[FLAGS_NULL] = {};
#endif
#ifdef BOXEDWINE_MULTI_THREADED    
    BOXEDWINE_MUTEX normalBlockMutex;
#endif
    BOXEDWINE_MUTEX fdsMutex;

    // x11 stuff
    BOXEDWINE_MUTEX keySymToNameMutex;
    BHashTable<U32, U32> keySymToName;
private:
    struct PreparedClonedMapping {
        MappedFilePtr mapping;
        std::shared_ptr<MappedFileLease> sourceLease;
    };

    static KProcessPtr createUnpublished();
    void publish();
    void cloneMemoryAndProcess(const KProcessPtr& from, bool cloneVM);
    static void prepareMappedCloneLocked(const KProcessPtr& from, std::vector<PreparedClonedMapping>& sourceMappings, std::vector<std::shared_ptr<MappedFileLease>>& reservations);
    void cloneFromPrepared(const KProcessPtr& from, std::vector<PreparedClonedMapping>& sourceMappings);
    U32 snapshotMappedFilesForRange(U32 address, U32 len, std::vector<MappedFilePtr>& result);
    void retireAllMappedFiles() noexcept;
    static void retryPendingMappedFileRetirements() noexcept;
    static void queuePendingMappedFileRetirement(const MappedFilePtr& mapping, S32 error) noexcept;
    static void shutdownPendingMappedFileRetirements() noexcept;
    BOXEDWINE_MUTEX cleanupMutex;
    bool cleanupCompleted = false;
    BHashTable<U32, KFileDescriptorPtr> fds;

    user_desc ldt[LDT_ENTRIES];
    BOXEDWINE_MUTEX ldtMutex;

    BHashTable<U32, std::shared_ptr<SHM>> privateShm; // key is shmid
    BOXEDWINE_MUTEX privateShmMutex;

    // Protected by memory->mutex so a mapping and its attachment change together.
    // A reused base can have multiple live attachments, oldest first.
    BHashTable<U32, std::vector<std::shared_ptr<AttachedSHM>>> attachedShm;
    void cloneShmAttachmentsLocked(const KProcessPtr& from);

    friend class KMemory;
    friend class KSystem;
    friend class MappedFileLease;
    BHashTable<U32, MappedFilePtr> mappedFiles; // key is index
    // needs to be static, since during clone, the file pages and mappedFiles are cloned with the same map index, so this nextMappedFileIndex must be shared across processes
    static std::atomic_int nextMappedFileIndex;
    BOXEDWINE_MUTEX mappedFilesMutex;
#ifdef __TEST
    std::shared_ptr<std::function<void()>> testAfterMappedFileRangeSnapshotHook;
    std::shared_ptr<std::function<void()>> testAfterCloneMemorySnapshotHook;
    std::shared_ptr<std::function<void()>> testAfterCloneSnapshotLocksReleasedHook;
    std::shared_ptr<std::function<void()>> testBeforeCleanupProcessHook;
    static bool testFailCloneAfterMappedLeaseRetention;
    static std::shared_ptr<std::function<void(U32)>> testDuringProcessPublicationHook;
#endif

    BHashTable<U32, KThread*> threads;
    BOXEDWINE_MUTEX threadsMutex;
    // CPU time of threads that have left this process, in microseconds;
    // guarded by threadsMutex. Process CPU clocks and getrusage add these
    // so that they do not go backwards when a thread exits.
    KCpuTime exitedThreadsTime;
#ifdef BOXEDWINE_MULTI_THREADED
    void wakeProcessSignalWaiters(U64 signalBit);
#endif

    BOXEDWINE_MUTEX heapMutex;
    BHeap heap;
public:
    KThread* getThread() {return threads.begin()->value;}
    BOXEDWINE_CONDITION threadRemovedCondition; // will signal when a thread is removed

#ifdef BOXEDWINE_VULKAN
    U32 vulkanFreePtrAddress = 0;
    BOXEDWINE_MUTEX freeVulkanPtrMutex;
    BHashTable<void*, U32> vulkanPtrMap;
    BHashTable<void*, std::shared_ptr<BoxedVulkanInfo>> vulkanInfo;
#endif
private:

    U32 usedTLS[TLS_ENTRIES] = { 0 };
    BOXEDWINE_MUTEX usedTlsMutex;

    U32 openFileDescriptor(BString currentDirectory, BString localPath, U32 accessFlags, U32 descriptorFlags, S32 handle, U32 afterHandle, KFileDescriptorPtr& result, U32 mode=0666);    
    void setupCommandlineNode();
    void initStdio();
    std::shared_ptr<FsNode> findInPath(BString path);
    U32 readlinkInDirectory(BString currentDirectory, BString path, U32 buffer, U32 bufSize);
    void onExec(KThread* thread);
    U32 getCurrentDirectoryFromDirFD(FD dirfd, BString& currentDirectory);
    void writeStatX(KMemory* memory, U32 buf, U32 id, U32 rdev, U32 hardLinkCount, U32 userId, U32 groupId, U32 mode, U64 len, U32 atimeSeconds, U32 atimeNano, U32 mtimeSeconds, U32 mtimeNano, U32 ctimeSeconds, U32 ctimeNano);

    bool systemProcess = false;
    bool cloneVM = false; // if this process was created using CLONE_VM, then we need to be careful with its shared memory with its parent
    bool published = false;
    bool needsCommandlineNode = false;

public:
    std::shared_ptr<FsNode> processNode; // in /proc/<pid>
    std::shared_ptr<FsNode> taskNode; // in /proc/<pid>/task
    std::shared_ptr<FsNode> fdNode; // in /proc/<pid>/fd
};

#endif
