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
#include <sys/time.h>
#include <dirent.h>
#include <fcntl.h>
#include <string.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <SDL3/SDL.h>
#include <sys/mman.h>
#include "pixelformat.h"
#include UNISTD
#include <utime.h>
#include <thread>
#include <pthread.h>
#include <time.h>
#ifdef __MACH__
#include <mach/mach.h>
#include <mach/processor_info.h>
#include <sys/sysctl.h>
#endif
#ifdef __EMSCRIPTEN__
#include <emscripten/threading.h>
#endif

int Platform::open(const char* path, int flags, int mode) {
    return ::open(path, flags, mode);
}

FILE* Platform::fopen(const char* path, const char* mode) {
    return ::fopen(path, mode);
}

int Platform::access(const char* path, int mode) {
    return ::access(path, mode);
}

int Platform::stat(const char* path, Stat* buf) {
    return ::stat(path, buf);
}

int Platform::unlink(const char* path) {
    return ::unlink(path);
}

int Platform::rename(const char* from, const char* to) {
    return ::rename(from, to);
}

int Platform::mkdir(const char* path) {
    return ::mkdir(path, 0777);
}

int Platform::rmdir(const char* path) {
    return ::rmdir(path);
}

int Platform::utime(const char* path, Utimbuf* times) {
    return ::utime(path, times);
}

unsigned long long int Platform::getSystemTimeAsMicroSeconds() {
#ifdef __TEST
    if (testWallTimeUs) {
        return testWallTimeUs;
    }
#endif
	struct timeval  tv;
	gettimeofday(&tv, NULL);
	return ((unsigned long long int)tv.tv_sec) * 1000000l + (tv.tv_usec);
}

void Platform::init() {
}

void Platform::writeCodeToMemory(void* address, U32 len, std::function<void()> callback) {
#ifdef BOXEDWINE_MAC_JIT
    if (__builtin_available(macOS 11.0, *)) {
        pthread_jit_write_protect_np(false);
    }
#endif
    callback();
#ifdef BOXEDWINE_MAC_JIT
    if (__builtin_available(macOS 11.0, *)) {
        pthread_jit_write_protect_np(true);
    }
#endif
#ifndef __EMSCRIPTEN__
    // GCC, this is required for ARM, but for x86 it will just do nothing
    __builtin___clear_cache((char*)address, (char*)address+len);
#endif //__EMSCRIPTEN__
}

void Platform::writeCodeToMemory(void* address, U32 len, WriteCodeCallback callback, void* context) noexcept {
#ifdef BOXEDWINE_MAC_JIT
    if (__builtin_available(macOS 11.0, *)) {
        pthread_jit_write_protect_np(false);
    }
#endif
    callback(context);
#ifdef BOXEDWINE_MAC_JIT
    if (__builtin_available(macOS 11.0, *)) {
        pthread_jit_write_protect_np(true);
    }
#endif
#ifndef __EMSCRIPTEN__
    __builtin___clear_cache((char*)address, (char*)address + len);
#endif
}

void Platform::listNodes(BString nativePath, std::vector<ListNodeResult>& results) {
	DIR *dp = NULL;
	struct dirent *dptr = NULL;

	dp = opendir(nativePath.c_str());
	if (dp) {
        while(NULL != (dptr = readdir(dp))) {
			if (strcmp(dptr->d_name, ".") && strcmp(dptr->d_name, ".."))  {
				results.push_back(ListNodeResult(BString::copy(dptr->d_name), (dptr->d_type & DT_DIR)!=0));
			}
        }
        closedir(dp);
    }
}

#ifndef __MACH__
int getPixelFormats(PixelFormat* pfs, int maxPfs) {
    pfs[1].nSize = 40;
    pfs[1].nVersion = 1;
    pfs[1].dwFlags = K_PFD_SUPPORT_OPENGL|K_PFD_DRAW_TO_WINDOW|K_PFD_DOUBLEBUFFER;
    pfs[1].iPixelType = K_PFD_TYPE_RGBA;                  
    pfs[1].cRedBits = 8;
    pfs[1].cRedShift = 16;
    pfs[1].cGreenBits = 8;
    pfs[1].cGreenShift = 8;
    pfs[1].cBlueBits = 8;
    pfs[1].cBlueShift = 0;
    pfs[1].cAlphaBits = 0;
    pfs[1].cAccumRedBits = 0;
    pfs[1].cAccumGreenBits = 0;
    pfs[1].cAccumBlueBits = 0;
    pfs[1].cAccumAlphaBits = 0;
    pfs[1].cAccumBits = 0;
    pfs[1].cDepthBits = 24;
    pfs[1].cStencilBits = 8;
    pfs[1].cColorBits = 32;
    memcpy(&pfs[2], &pfs[1], sizeof(PixelFormat));
    pfs[1].dwFlags|=K_PFD_GENERIC_FORMAT;
    return 2;
}
#endif

int Platform::nativeSocketPair(S32 socks[2]) {
    return socketpair(AF_LOCAL, SOCK_STREAM, 0, socks);
}

U32 Platform::getCpuFreqMHz() {
    return 0; // :TODO:
}

U32 Platform::getCpuCurScalingFreqMHz(U32 cpuIndex) {
    return 0; // :TODO:
}

U32 Platform::getCpuMaxScalingFreqMHz(U32 cpuIndex) {
    return 0; // :TODO:
}


U32 Platform::getCpuCount() {
#ifdef BOXEDWINE_MULTI_THREADED
    static const U32 count = []() -> U32 {
#ifdef __EMSCRIPTEN__
        int count = emscripten_num_logical_cores();
        if (count < 2 && emscripten_has_threading_support()) {
            count = 2;
        }
#else
        int count = SDL_GetNumLogicalCPUCores();
#endif
        return count > 0 ? (U32)count : 1;
    }();
    return count;
#else
    return 1;
#endif
}

#if defined(BOXEDWINE_MULTI_THREADED) && !defined(__EMSCRIPTEN__)
U64 Platform::openThreadCpuClock() {
#ifdef __MACH__
    return mach_thread_self();
#else
    clockid_t id;
    return pthread_getcpuclockid(pthread_self(), &id) == 0 ? (U64)id : 0;
#endif
}

void Platform::readThreadCpuClock(U64 handle, U64& userUs, U64& kernelUs) {
#ifdef __MACH__
    thread_basic_info_data_t info = {};
    mach_msg_type_number_t count = THREAD_BASIC_INFO_COUNT;
    if (thread_info((thread_t)handle, THREAD_BASIC_INFO, (thread_info_t)&info, &count) == KERN_SUCCESS) {
        userUs = (U64)info.user_time.seconds * 1000000 + info.user_time.microseconds;
        kernelUs = (U64)info.system_time.seconds * 1000000 + info.system_time.microseconds;
    }
#else
    timespec ts;
    if (clock_gettime((clockid_t)handle, &ts) == 0) {
        U64 total = (U64)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
        userUs = total;
#ifdef __linux__
        // Change the Linux per-thread clock kind from SCHED to VIRT.
        if (clock_gettime(((clockid_t)handle & ~3) | 1, &ts) == 0) {
            userUs = std::min(total, (U64)ts.tv_sec * 1000000 + ts.tv_nsec / 1000);
            kernelUs = total - userUs;
        }
#endif
    }
#endif
}

void Platform::closeThreadCpuClock(U64 handle) {
#ifdef __MACH__
    mach_port_deallocate(mach_task_self(), (mach_port_t)handle);
#else
    (void)handle;
#endif
}
#endif

U32 Platform::nanoSleep(U64 nano) {
    struct timespec req, rem;

    if (nano > 999999999)
    {
        req.tv_sec = (int)(nano / 1000000000l);                  /* Must be Non-Negative */
        req.tv_nsec = (nano - ((long)req.tv_sec * 1000000000l)); /* Must be in range of 0 to 999999999 */
    } else {
        req.tv_sec = 0;        /* Must be Non-Negative */
        req.tv_nsec = nano;    /* Must be in range of 0 to 999999999 */
    }

    nanosleep(&req, &rem);
    return 0;
}

#ifdef __MACH__
extern "C" {
void MacPlatormSetThreadPriority();
void MacPlatformOpenFileLocation(const char* str);
const char* MacPlatformGetResourcePath(const char* pName);
}

void Platform::openFileLocation(BString location) {
    MacPlatformOpenFileLocation(location.c_str());
}

BString Platform::getResourceFilePath(BString location) {
    return BString::copy(MacPlatformGetResourcePath(location.c_str()));
}

void Platform::setCurrentThreadPriorityHigh() {
#ifdef BOXEDWINE_MULTI_THREADED
    MacPlatormSetThreadPriority();
#endif
}
#else
BString Platform::getResourceFilePath(BString location) {
    return BString::empty;
}

void Platform::openFileLocation(BString location) {
    BString cmd = B("xdg-open \"");
    cmd+=location;
    cmd+="\"";
    system(cmd.c_str());
}

void Platform::setCurrentThreadPriorityHigh() {

}

#endif

U32 Platform::getPageAllocationGranularity() {
    static U32 pageSize = getpagesize() / K_PAGE_SIZE;
    return pageSize;
}

U32 Platform::getPagePermissionGranularity() {
    static U32 pageSize = getpagesize() / K_PAGE_SIZE;
    return pageSize;
}

U32 Platform::allocateNativeMemory(U64 address) {
    if (mprotect((void*)address, getPageAllocationGranularity() << K_PAGE_SHIFT, PROT_READ | PROT_WRITE) < 0) {
        kpanic_fmt("allocNativeMemory mprotect failed: %s", strerror(errno));
    }
    return 0;
}

BString Platform::procStat() {
#ifdef __MACH__
    // macOS has no /proc/stat. Media libraries in the guest still query it,
    // so expose a Linux-style snapshot of Mach's per-processor CPU ticks.
    natural_t cpuCount = 0;
    processor_info_array_t info = nullptr;
    mach_msg_type_number_t infoCount = 0;
    mach_port_t host = mach_host_self();
    kern_return_t status = host_processor_info(host, PROCESSOR_CPU_LOAD_INFO,
            &cpuCount, &info, &infoCount);
    mach_port_deallocate(mach_task_self(), host);
    if (status != KERN_SUCCESS) {
        return BString::empty;
    }

    U64 totals[CPU_STATE_MAX] = {};
    for (natural_t cpu = 0; cpu < cpuCount; ++cpu) {
        for (unsigned int state = 0; state < CPU_STATE_MAX; ++state) {
            totals[state] += (U32)info[cpu * CPU_STATE_MAX + state];
        }
    }
    BString result;
    auto appendTimes = [&](const U64* ticks) {
        result += ticks[CPU_STATE_USER];
        result += " ";
        result += ticks[CPU_STATE_NICE];
        result += " ";
        result += ticks[CPU_STATE_SYSTEM];
        result += " ";
        result += ticks[CPU_STATE_IDLE];
        result += " 0 0 0 0 0 0\n";
    };
    result += "cpu ";
    appendTimes(totals);
    for (natural_t cpu = 0; cpu < cpuCount; ++cpu) {
        U64 ticks[CPU_STATE_MAX];
        for (unsigned int state = 0; state < CPU_STATE_MAX; ++state) {
            ticks[state] = (U32)info[cpu * CPU_STATE_MAX + state];
        }
        result += "cpu";
        result += (U32)cpu;
        result += " ";
        appendTimes(ticks);
    }
    vm_deallocate(mach_task_self(), (vm_address_t)info, infoCount * sizeof(integer_t));

    int mib[] = {CTL_KERN, KERN_BOOTTIME};
    struct timeval bootTime = {};
    size_t size = sizeof(bootTime);
    if (sysctl(mib, 2, &bootTime, &size, nullptr, 0) == 0) {
        result += "btime ";
        result += (U64)bootTime.tv_sec;
        result += "\n";
    }
    return result;
#else
    return BReadFile(B("/proc/stat")).readAll();
#endif
}

U8* Platform::reserveNativeMemory64k(U32 count) {
    U8* result = (U8*)mmap(NULL, 64 * 1024 * count, PROT_NONE, MAP_ANONYMOUS | MAP_PRIVATE , -1, 0);
    if (result == MAP_FAILED) {
        kpanic_fmt("reserveNativeMemory64k: failed to commit memory : %s", strerror(errno));
    }
    return result;
}

void Platform::commitNativeMemoryPage(void* address) {
    mprotect((void*)address, K_PAGE_SIZE, PROT_WRITE | PROT_READ);
}

U32 Platform::updateNativePermission(U64 address, U32 permission, U32 len) {
    U32 proto = 0;
    if ((permission & PAGE_READ) || (permission & PAGE_EXEC)) {
        proto |= PROT_READ;
    }
    if (permission & PAGE_WRITE) {
        proto |= PROT_WRITE;
    }
    if (!proto) {
        proto = PROT_NONE;
    }
    if (len == 0) {
        len = getPagePermissionGranularity() << K_PAGE_SHIFT;
    }
    mprotect((void*)address, len, proto);
    return 0;
}

void Platform::releaseNativeMemory(void* address, U64 len) {
    munmap(address, len);
}

U8* Platform::alloc64kBlock(U32 count, bool executable) {
    int prot = PROT_WRITE | PROT_READ;
    if (executable) {
        prot |= PROT_EXEC;
    }
    U8* result = (U8*)mmap(NULL, 64 * 1024 * count, prot, MAP_ANONYMOUS | MAP_PRIVATE | MAP_BOXEDWINE, -1, 0);
    if (result == MAP_FAILED) {
        kpanic_fmt("alloc64kBlock: failed to commit memory : %s", strerror(errno));
    }
    return result;
}


void Platform::clearInstructionCache(void* address, U32 len) {
#ifndef __EMSCRIPTEN__
    __builtin___clear_cache((char*)address, ((char*)address) + len);
#endif
}

#ifdef BOXEDWINE_MULTI_THREADED
#ifdef __MACH__
#include <mach/mach.h>

void Platform::setCpuAffinityForThread(KThread* thread, U32 count) {
    if (KSystem::getCpuAffinityCountForApp()) {
        U32 cores = Platform::getCpuCount();
        if (cores <= 1) {
            return;
        }
        if (count > 1) {
            count = 1;
        }
        
        thread_port_t port = pthread_mach_thread_np((pthread_t)thread->cpu->nativeHandle);
        struct thread_affinity_policy policy;

        // Threads with the same affinity tag will be scheduled to share an L2 cache "if possible". 
        policy.affinity_tag = 1;
        thread_policy_set(port, THREAD_AFFINITY_POLICY, (thread_policy_t) &policy, THREAD_AFFINITY_POLICY_COUNT);
    }
}
#elif !defined (__EMSCRIPTEN__)
void Platform::setCpuAffinityForThread(KThread* thread, U32 count) {
    if (!KSystem::getCpuAffinityCountForApp()) {
        return;
    }
    // The SDL/main thread retains the host's allowed CPU set. A guest worker
    // may already be pinned (or inherit its parent's pin), so its current mask
    // cannot be used to expand/reset affinity. Also respect taskset/cpuset limits
    // instead of assuming that CPUs 0..count-1 are available.
    cpu_set_t available;
    if (sched_getaffinity(getpid(), sizeof(available), &available) != 0) {
        kwarn_fmt("Could not read host CPU affinity: %s", strerror(errno));
        return;
    }
    cpu_set_t mask = available;
    if (count) {
        CPU_ZERO(&mask);
        U32 selected = 0;
        for (U32 i = 0; i < CPU_SETSIZE && selected < count; ++i) {
            if (CPU_ISSET(i, &available)) {
                CPU_SET(i, &mask);
                ++selected;
            }
        }
    }
#ifdef __TEST
    // Test threads stay joinable and store the owning std::thread pointer.
    pthread_t handle = ((std::thread*)thread->cpu->nativeHandle)->native_handle();
#else
    pthread_t handle = (pthread_t)thread->cpu->nativeHandle;
#endif
    // std::thread::native_handle() is pthread_t, not a Linux kernel TID.
    int error = pthread_setaffinity_np(handle, sizeof(mask), &mask);
    if (error) {
        kwarn_fmt("Could not set thread %u CPU affinity: %s", thread->id, strerror(error));
    }
}
#else
void Platform::setCpuAffinityForThread(KThread* thread, U32 count) {
}
#endif
#endif

#if defined(BOXEDWINE_64) && defined(BOXEDWINE_JIT_X64)
#include <cpuid.h>
bool platformHasBMI2() {
    int regs[4];

    __cpuid_count(7, 0, regs[0], regs[1], regs[2], regs[3]);
    if (regs[1] & (1 << 8)) {
        return true;
    }
    return false;
}
#endif

#if defined(__EMSCRIPTEN__) || !defined(__linux__)
bool enableHardwareTSO() {
    return false;
}
#else
#include <linux/prctl.h>
#include <sys/mman.h>
#include <sys/user.h>
#include <sys/prctl.h>

#ifndef PR_GET_MEM_MODEL
#define PR_GET_MEM_MODEL 0x6d4d444c
#endif
#ifndef PR_SET_MEM_MODEL
#define PR_SET_MEM_MODEL 0x4d4d444c
#endif
#ifndef PR_SET_MEM_MODEL_DEFAULT
#define PR_SET_MEM_MODEL_DEFAULT 0
#endif
#ifndef PR_SET_MEM_MODEL_TSO
#define PR_SET_MEM_MODEL_TSO 1
#endif

bool enableHardwareTSO() {
    int value = prctl(PR_GET_MEM_MODEL, 0, 0, 0, 0);
    if (value == -1) {
        return false;
    }

    if (value == PR_SET_MEM_MODEL_DEFAULT) {
        value = prctl(PR_SET_MEM_MODEL, PR_SET_MEM_MODEL_TSO, 0, 0, 0);
        if (value == 0) {
            return true;
        }
    } else if (value == PR_SET_MEM_MODEL_TSO) {
        return true;
    }
    return false;
}
#endif
