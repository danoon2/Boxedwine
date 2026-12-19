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

#include "kinotify.h"

#include "log.h"
#include "kscheduler.h"
#include "ksignal.h"
#include "ksocket.h"
#include "kepoll.h"
#include "kevent.h"

#include <random>
#include <thread>

U64 sysCallTime;
extern struct Block emptyBlock;

#define ARG1 EBX
#define ARG2 ECX
#define ARG3 EDX
#define ARG4 ESI
#define ARG5 EDI
#define ARG6 EBP

#define SARG2 memory->readd(ARG2)
#define SARG3 memory->readd(ARG2+4)
#define SARG4 memory->readd(ARG2+8)
#define SARG5 memory->readd(ARG2+12)
#define SARG6 memory->readd(ARG2+16)
#define SARG7 memory->readd(ARG2+20)

typedef U32 (*SyscallFunc)(CPU* cpu, U32 eipCount);

#define SYSCALL_PROCESS     0x01
#define SYSCALL_THREAD      0x02
#define SYSCALL_FILE        0x04
#define SYSCALL_READ        0x08
#define SYSCALL_WRITE       0x10
#define SYSCALL_SYSTEM      0x20
#define SYSCALL_SIGNAL      0x40
#define SYSCALL_MEMORY      0x80
#define SYSCALL_SOCKET      0x100
#define SYSCALL_FUTEX       0x200

#ifdef _DEBUG
static U32 syscallMask = 0;
#else
static U32 syscallMask = 0;
#endif

#ifdef __clang__
// Clang supports printf checking on template parameter packs as an extension.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wgcc-compat"
#endif

template<typename ... Args>
#ifdef __clang__
__attribute__((format(printf, 3, 4)))
#endif
void sysLog(U32 type, CPU* cpu, const char* msg, Args ... args) {
    if (type & syscallMask) {
        std::printf(msg, args ...);
    }
}

template<typename ... Args>
#ifdef __clang__
__attribute__((format(printf, 3, 4)))
#endif
void sysLog1(U32 type, CPU* cpu, const char* msg, Args ... args) {
    if (type & syscallMask) {
        printf("%.4X/%.4X %s ", cpu->thread->process->id, cpu->thread->id, cpu->thread->process->name.c_str());
        std::printf(msg, args ...);
    }
}

#ifdef __clang__
#pragma clang diagnostic pop
#endif

void sysLog1_nofmt(U32 type, CPU* cpu, const char* msg) {
    if (type & syscallMask) {
        printf("%.4X/%.4X %s ", cpu->thread->process->id, cpu->thread->id, cpu->thread->process->name.c_str());
        klog_nonewline(msg);
    }
}

#define SYS_LOG if (syscallMask) sysLog
#define SYS_LOG1 if (syscallMask) sysLog1
#define SYS_LOG1_NO_FMT if (syscallMask) sysLog1_nofmt

static U32 syscall_exit(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_PROCESS, cpu, "exit: status=%d", ARG1);
    U32 result = cpu->thread->process->exit(cpu->thread, ARG1);
    SYS_LOG(SYSCALL_PROCESS, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_read(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_READ, cpu, "read: fd=%d buf=0x%X len=%d", ARG1, ARG2, ARG3);
    U32 result = cpu->thread->process->read(cpu->thread, (FD)ARG1, ARG2, ARG3);
    SYS_LOG(SYSCALL_READ, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_write(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_WRITE, cpu, "write: fd=%d buf=0x%X len=%d", ARG1, ARG2, ARG3);
    U32 result = cpu->thread->process->write(cpu->thread, (FD)ARG1, ARG2, ARG3);
    SYS_LOG(SYSCALL_WRITE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_open(CPU* cpu, U32 eipCount) {
    BString name = cpu->memory->readString(ARG1);
    SYS_LOG1(SYSCALL_FILE, cpu, "open: name=%s flags=%x mode=%o", name.c_str(), ARG2, ARG3);
    U32 result = cpu->thread->process->open(name, ARG2, ARG3);
#ifdef BOXEDWINE_VERBOSE_SYSCALL_STUBS
    if (result>1000) {
        printf("open: name=%s flags=%x result=%X\n", name.c_str(), ARG2, result);
    }
#endif
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_close(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_FILE, cpu, "close: fd=%d", ARG1);
    U32 result = cpu->thread->process->close(ARG1);
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_waitpid(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_PROCESS, cpu, "waitpid: pid=%d status=%d options=%x", ARG1, ARG2, ARG3);
    U32 result = KSystem::waitpid(cpu->thread, (S32)ARG1, ARG2, ARG3);
    SYS_LOG(SYSCALL_PROCESS, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_link(CPU* cpu, U32 eipCount) {
    BString path1 = cpu->memory->readString(ARG1);
    BString path2 = cpu->memory->readString(ARG2);
    SYS_LOG1(SYSCALL_FILE, cpu, "link: path1=%X(%s) path2=%X(%s)", ARG1, path1.c_str(), ARG2, path2.c_str());
    U32 result = cpu->thread->process->link(path1, path2);
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_unlink(CPU* cpu, U32 eipCount) {
    BString path = cpu->memory->readString(ARG1);
    SYS_LOG1(SYSCALL_FILE, cpu, "unlink: path=%X(%s)", ARG1, path.c_str());
    U32 result = cpu->thread->process->unlinkFile(path);
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static void readStringArray(KMemory* memory, U32 address, std::vector<BString>& results) {
    while (true) {
        U32 p = memory->readd(address);
        if (!p)
            break;
        address += 4;
        results.push_back(memory->readString(p));
    }
}

static U32 syscall_execve(CPU* cpu, U32 eipCount) {
    std::vector<BString> args;
    std::vector<BString> envs;
    BString path = cpu->memory->readString(ARG1);

    readStringArray(cpu->memory, ARG2, args);
    readStringArray(cpu->memory, ARG3, envs);

    SYS_LOG1(SYSCALL_PROCESS, cpu, "execve: path=%X(%s) argv=%X envp=%X", ARG1, path.c_str(), ARG2, ARG3);
    U32 result = cpu->thread->process->execve(cpu->thread, path, args, envs);
    SYS_LOG(SYSCALL_PROCESS, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_chdir(CPU* cpu, U32 eipCount) {
    BString path = cpu->memory->readString(ARG1);

    SYS_LOG1(SYSCALL_PROCESS, cpu, "chdir: path=%X(%s)", ARG1, path.c_str());
    U32 result = cpu->thread->process->chdir(path);
    SYS_LOG(SYSCALL_PROCESS, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_time(CPU* cpu, U32 eipCount) {
    U32 result = (U32)(KSystem::getSystemTimeAsMicroSeconds() / 1000000l);
    if (ARG1)
        cpu->memory->writed(ARG1, result);
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "time: tloc=%X result=%d(0x%X)\n", ARG1, result, result);
    return result;
}

static U32 syscall_chmod(CPU* cpu, U32 eipCount) {
    BString path = cpu->memory->readString(ARG1);

    SYS_LOG1(SYSCALL_FILE, cpu, "chmod: path=%X (%s) mode=%o", ARG1, path.c_str(), ARG2);
    U32 result = cpu->thread->process->chmod(path, ARG2);
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_lseek(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_FILE, cpu, "lseek: fildes=%d offset=%d whence=%d", ARG1, ARG2, ARG3);
    U32 result = cpu->thread->process->lseek((FD)ARG1, (S32)ARG2, ARG3);
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_getpid(CPU* cpu, U32 eipCount) {    
    U32 result = cpu->thread->process->id;
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "getpid: result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_mount(CPU* cpu, U32 eipCount) {
    BString dev_name = cpu->memory->readString(ARG1);
    BString dir_name = cpu->memory->readString(ARG2);
    BString type = cpu->memory->readString(ARG3);
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "mount: dev_name=%s dir_name=%s type=%s flags=%x data=%x\n", dev_name.c_str(), dir_name.c_str(), type.c_str(), ARG4, ARG5);
    return 0;
}

static U32 syscall_getuid(CPU* cpu, U32 eipCount) {
    U32 result = cpu->thread->process->userId;
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "getuid: result=%d(0x%X)\n", result, result);
    return result;
}

namespace {

constexpr U32 K_PTRACE_PEEKTEXT = 1;
constexpr U32 K_PTRACE_PEEKDATA = 2;
constexpr U32 K_PTRACE_PEEKUSER = 3;
constexpr U32 K_PTRACE_POKETEXT = 4;
constexpr U32 K_PTRACE_POKEDATA = 5;
constexpr U32 K_PTRACE_POKEUSER = 6;
constexpr U32 K_PTRACE_CONT = 7;
constexpr U32 K_PTRACE_KILL = 8;
constexpr U32 K_PTRACE_SINGLESTEP = 9;
constexpr U32 K_PTRACE_ATTACH = 16;
constexpr U32 K_PTRACE_DETACH = 17;
constexpr U32 K_PTRACE_SETOPTIONS = 0x4200;

bool getPtraceDebugRegIndex(U32 offset, U32* index) {
    constexpr U32 I386_DEBUGREG_OFFSET = 252;
    constexpr U32 X86_64_DEBUGREG_OFFSET = 848;

    if (offset >= I386_DEBUGREG_OFFSET && offset < I386_DEBUGREG_OFFSET + 8 * 4 && ((offset - I386_DEBUGREG_OFFSET) & 3) == 0) {
        *index = (offset - I386_DEBUGREG_OFFSET) / 4;
        return true;
    }
    if (offset >= X86_64_DEBUGREG_OFFSET && offset < X86_64_DEBUGREG_OFFSET + 8 * 8 && ((offset - X86_64_DEBUGREG_OFFSET) & 7) == 0) {
        *index = (offset - X86_64_DEBUGREG_OFFSET) / 8;
        return true;
    }
    return false;
}

bool isSupportedDebugReg(U32 index) {
    return index <= 3 || index == 6 || index == 7;
}

U32 writePtracePeekResult(CPU* cpu, U32 value) {
    if (!ARG4) {
        return value;
    }
    if (!cpu->memory->canWrite(ARG4, 4)) {
        return -K_EFAULT;
    }
    cpu->memory->writed(ARG4, value);
    return 0;
}

} // namespace

static U32 syscall_ptrace(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_PROCESS, cpu, "ptrace: request=%d pid=%d addr=%X data=%X", ARG1, ARG2, ARG3, ARG4);

    KThread* target = KSystem::getThreadById(ARG2);
    U32 result = 0;

    if (!target) {
        result = -K_ESRCH;
    } else {
        switch (ARG1) {
        case K_PTRACE_ATTACH:
            target->ptraceAttached = true;
            target->ptraceTracerProcessId = cpu->thread->process->id;
            target->process->ptraceTracerProcessId = cpu->thread->process->id;
            target->process->ptraceTraceeThreadId = target->id;
            target->updateDebugTrapActive();
            target->setPtraceStop(K_SIGSTOP);
            break;
        case K_PTRACE_CONT:
            target->ptraceSingleStep = false;
            if (target->cpu) {
                target->cpu->fillFlags();
                target->cpu->flags &= ~TF;
            }
            target->updateDebugTrapActive();
            target->resumeFromPtraceStop();
            break;
        case K_PTRACE_DETACH:
            target->ptraceAttached = false;
            target->ptraceSingleStep = false;
            target->ptraceTracerProcessId = 0;
            if (target->process->ptraceTraceeThreadId == target->id) {
                target->process->ptraceTracerProcessId = 0;
                target->process->ptraceTraceeThreadId = 0;
            }
            if (target->cpu) {
                target->cpu->fillFlags();
                target->cpu->flags &= ~TF;
            }
            target->updateDebugTrapActive();
            target->resumeFromPtraceStop();
            break;
        case K_PTRACE_SINGLESTEP:
            target->ptraceSingleStep = true;
            if (target->cpu) {
                target->cpu->fillFlags();
                target->cpu->flags |= TF;
            }
            target->updateDebugTrapActive();
            target->resumeFromPtraceStop();
            break;
        case K_PTRACE_KILL:
            target->ptraceAttached = false;
            target->ptraceSingleStep = false;
            target->ptraceTracerProcessId = 0;
            target->updateDebugTrapActive();
            target->resumeFromPtraceStop();
            result = target->signal(K_SIGKILL, false);
            break;
        case K_PTRACE_PEEKUSER: {
            U32 index = 0;
            if (!getPtraceDebugRegIndex(ARG3, &index) || !isSupportedDebugReg(index)) {
                result = -K_EIO;
            } else {
                result = writePtracePeekResult(cpu, target->debugRegs[index]);
            }
            break;
        }
        case K_PTRACE_POKEUSER: {
            U32 index = 0;
            if (!getPtraceDebugRegIndex(ARG3, &index) || !isSupportedDebugReg(index)) {
                result = -K_EIO;
            } else {
                target->debugRegs[index] = ARG4;
                target->updateDebugTrapActive();
            }
            break;
        }
        case K_PTRACE_PEEKTEXT:
        case K_PTRACE_PEEKDATA:
            if (!target->memory || !target->memory->canRead(ARG3, 4)) {
                result = -K_EIO;
            } else {
                U32 value;
                {
                    ChangeThread remoteThread(target);
                    value = target->memory->readd(ARG3);
                }
                result = writePtracePeekResult(cpu, value);
            }
            break;
        case K_PTRACE_POKETEXT:
        case K_PTRACE_POKEDATA:
            if (!target->memory || !target->memory->canWrite(ARG3, 4)) {
                result = -K_EIO;
            } else {
                ChangeThread remoteThread(target);
                target->memory->writed(ARG3, ARG4);
            }
            break;
        case K_PTRACE_SETOPTIONS:
            break;
        default:
            result = -K_EINVAL;
            break;
        }
    }

    SYS_LOG(SYSCALL_PROCESS, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static KProcessPtr getProcessByPidOrThreadId(U32 id) {
    KProcessPtr process = KSystem::getProcess(id);
    if (!process) {
        KThread* thread = KSystem::getThreadById(id);
        if (thread) {
            process = thread->process;
        }
    }
    return process;
}

static U32 syscall_process_vm_readv(CPU* cpu, U32 eipCount) {
    constexpr U32 IOV_SIZE = 8;
    constexpr U32 BOXEDWINE_PROCESS_VM_IOV_MAX = 1024;
    KMemory* memory = cpu->memory;

    SYS_LOG1(SYSCALL_MEMORY, cpu, "process_vm_readv: pid=%d local_iov=%X liovcnt=%d remote_iov=%X riovcnt=%d flags=%X", ARG1, ARG2, ARG3, ARG4, ARG5, ARG6);

    if (ARG6) {
        SYS_LOG(SYSCALL_MEMORY, cpu, " result=%d(0x%X)\n", -K_EINVAL, -K_EINVAL);
        return -K_EINVAL;
    }
    if (!ARG3 || !ARG5) {
        SYS_LOG(SYSCALL_MEMORY, cpu, "%s", " result=0(0x0)\n");
        return 0;
    }
    if (ARG3 > BOXEDWINE_PROCESS_VM_IOV_MAX || ARG5 > BOXEDWINE_PROCESS_VM_IOV_MAX) {
        SYS_LOG(SYSCALL_MEMORY, cpu, " result=%d(0x%X)\n", -K_EINVAL, -K_EINVAL);
        return -K_EINVAL;
    }
    if (!memory->canRead(ARG2, ARG3 * IOV_SIZE) || !memory->canRead(ARG4, ARG5 * IOV_SIZE)) {
        SYS_LOG(SYSCALL_MEMORY, cpu, " result=%d(0x%X)\n", -K_EFAULT, -K_EFAULT);
        return -K_EFAULT;
    }

    KProcessPtr remoteProcess = getProcessByPidOrThreadId(ARG1);
    if (!remoteProcess || remoteProcess->isTerminated() || !remoteProcess->memory) {
        SYS_LOG(SYSCALL_MEMORY, cpu, " result=%d(0x%X)\n", -K_ESRCH, -K_ESRCH);
        return -K_ESRCH;
    }

    U32 localIndex = 0;
    U32 remoteIndex = 0;
    U32 localBase = memory->readd(ARG2);
    U32 localLen = memory->readd(ARG2 + 4);
    U32 remoteBase = memory->readd(ARG4);
    U32 remoteLen = memory->readd(ARG4 + 4);
    U32 total = 0;
    U8 buffer[4096];

    while (localIndex < ARG3 && remoteIndex < ARG5) {
        if (!localLen) {
            localIndex++;
            if (localIndex >= ARG3) {
                break;
            }
            localBase = memory->readd(ARG2 + localIndex * IOV_SIZE);
            localLen = memory->readd(ARG2 + localIndex * IOV_SIZE + 4);
            continue;
        }
        if (!remoteLen) {
            remoteIndex++;
            if (remoteIndex >= ARG5) {
                break;
            }
            remoteBase = memory->readd(ARG4 + remoteIndex * IOV_SIZE);
            remoteLen = memory->readd(ARG4 + remoteIndex * IOV_SIZE + 4);
            continue;
        }

        U32 todo = localLen < remoteLen ? localLen : remoteLen;
        if (todo > sizeof(buffer)) {
            todo = sizeof(buffer);
        }
        if (!memory->canWrite(localBase, todo) || !remoteProcess->memory->canRead(remoteBase, todo)) {
            if (total) {
                break;
            }
            SYS_LOG(SYSCALL_MEMORY, cpu, " result=%d(0x%X)\n", -K_EFAULT, -K_EFAULT);
            return -K_EFAULT;
        }

        {
            ChangeThread remoteThread(remoteProcess->getThread());
            remoteProcess->memory->memcpy(buffer, remoteBase, todo);
        }
        memory->memcpy(localBase, buffer, todo);
        localBase += todo;
        localLen -= todo;
        remoteBase += todo;
        remoteLen -= todo;
        total += todo;
    }

    SYS_LOG(SYSCALL_MEMORY, cpu, " result=%d(0x%X)\n", total, total);
    return total;
}

static U32 syscall_process_vm_writev(CPU* cpu, U32 eipCount) {
    constexpr U32 IOV_SIZE = 8;
    constexpr U32 BOXEDWINE_PROCESS_VM_IOV_MAX = 1024;
    KMemory* memory = cpu->memory;

    SYS_LOG1(SYSCALL_MEMORY, cpu, "process_vm_writev: pid=%d local_iov=%X liovcnt=%d remote_iov=%X riovcnt=%d flags=%X", ARG1, ARG2, ARG3, ARG4, ARG5, ARG6);

    if (ARG6) {
        SYS_LOG(SYSCALL_MEMORY, cpu, " result=%d(0x%X)\n", -K_EINVAL, -K_EINVAL);
        return -K_EINVAL;
    }
    if (!ARG3 || !ARG5) {
        SYS_LOG(SYSCALL_MEMORY, cpu, "%s", " result=0(0x0)\n");
        return 0;
    }
    if (ARG3 > BOXEDWINE_PROCESS_VM_IOV_MAX || ARG5 > BOXEDWINE_PROCESS_VM_IOV_MAX) {
        SYS_LOG(SYSCALL_MEMORY, cpu, " result=%d(0x%X)\n", -K_EINVAL, -K_EINVAL);
        return -K_EINVAL;
    }
    if (!memory->canRead(ARG2, ARG3 * IOV_SIZE) || !memory->canRead(ARG4, ARG5 * IOV_SIZE)) {
        SYS_LOG(SYSCALL_MEMORY, cpu, " result=%d(0x%X)\n", -K_EFAULT, -K_EFAULT);
        return -K_EFAULT;
    }

    KProcessPtr remoteProcess = getProcessByPidOrThreadId(ARG1);
    if (!remoteProcess || remoteProcess->isTerminated() || !remoteProcess->memory) {
        SYS_LOG(SYSCALL_MEMORY, cpu, " result=%d(0x%X)\n", -K_ESRCH, -K_ESRCH);
        return -K_ESRCH;
    }

    U32 localIndex = 0;
    U32 remoteIndex = 0;
    U32 localBase = memory->readd(ARG2);
    U32 localLen = memory->readd(ARG2 + 4);
    U32 remoteBase = memory->readd(ARG4);
    U32 remoteLen = memory->readd(ARG4 + 4);
    U32 total = 0;
    U8 buffer[4096];

    while (localIndex < ARG3 && remoteIndex < ARG5) {
        if (!localLen) {
            localIndex++;
            if (localIndex >= ARG3) {
                break;
            }
            localBase = memory->readd(ARG2 + localIndex * IOV_SIZE);
            localLen = memory->readd(ARG2 + localIndex * IOV_SIZE + 4);
            continue;
        }
        if (!remoteLen) {
            remoteIndex++;
            if (remoteIndex >= ARG5) {
                break;
            }
            remoteBase = memory->readd(ARG4 + remoteIndex * IOV_SIZE);
            remoteLen = memory->readd(ARG4 + remoteIndex * IOV_SIZE + 4);
            continue;
        }

        U32 todo = localLen < remoteLen ? localLen : remoteLen;
        if (todo > sizeof(buffer)) {
            todo = sizeof(buffer);
        }
        if (!memory->canRead(localBase, todo) || !remoteProcess->memory->canWrite(remoteBase, todo)) {
            if (total) {
                break;
            }
            SYS_LOG(SYSCALL_MEMORY, cpu, " result=%d(0x%X)\n", -K_EFAULT, -K_EFAULT);
            return -K_EFAULT;
        }

        memory->memcpy(buffer, localBase, todo);
        {
            ChangeThread remoteThread(remoteProcess->getThread());
            remoteProcess->memory->memcpy(remoteBase, buffer, todo);
        }
        localBase += todo;
        localLen -= todo;
        remoteBase += todo;
        remoteLen -= todo;
        total += todo;
    }

    SYS_LOG(SYSCALL_MEMORY, cpu, " result=%d(0x%X)\n", total, total);
    return total;
}

static U32 syscall_alarm(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_PROCESS, cpu, "alarm: seconds=%d", ARG1);
    U32 result = cpu->thread->process->alarm(ARG1);
    SYS_LOG(SYSCALL_PROCESS, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_utime(CPU* cpu, U32 eipCount) {
    BString fileName = cpu->memory->readString(ARG1);

    SYS_LOG1(SYSCALL_FILE, cpu, "utime: filename=%s times=%X", fileName.c_str(), ARG2);
    U32 result = 0;
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X) IGNOREDED\n", result, result);
    return result;
}

static U32 syscall_access(CPU* cpu, U32 eipCount) {
    BString fileName = cpu->memory->readString(ARG1);

    SYS_LOG1(SYSCALL_FILE, cpu, "access: filename=%s flags=0x%X", fileName.c_str(), ARG2);
    U32 result = cpu->thread->process->access(fileName, ARG2);
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_sync(CPU* cpu, U32 eipCount) {
    SYS_LOG1_NO_FMT(SYSCALL_FILE, cpu, "sync:");
    U32 result = 0; 
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X) IGNOREDED\n", result, result);
    return result;
}

static U32 syscall_kill(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SIGNAL|SYSCALL_PROCESS, cpu, "kill: pid=%d signal=%d", ARG1, ARG2);
    U32 result = KSystem::kill(ARG1, ARG2, eipCount);
    SYS_LOG(SYSCALL_SIGNAL|SYSCALL_PROCESS, cpu, " result=%d(0x%X) IGNOREDED\n", result, result);
    return result;
}

static U32 syscall_rename(CPU* cpu, U32 eipCount) {
    BString oldName = cpu->memory->readString(ARG1);
    BString newName = cpu->memory->readString(ARG2);

    SYS_LOG1(SYSCALL_FILE, cpu, "rename: oldName=%X(%s) newName=%X(%s)", ARG1, oldName.c_str(), ARG2, newName.c_str());
    U32 result = cpu->thread->process->rename(oldName, newName);
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_mkdir(CPU* cpu, U32 eipCount) {
    BString path = cpu->memory->readString(ARG1);

    SYS_LOG1(SYSCALL_FILE, cpu, "mkdir: path=%X (%s) mode=%X", ARG1, path.c_str(), ARG2);
    U32 result = cpu->thread->process->mkdir(path, ARG2);
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_rmdir(CPU* cpu, U32 eipCount) {
    BString path = cpu->memory->readString(ARG1);

    SYS_LOG1(SYSCALL_FILE, cpu, "rmdir: path=%X(%s)", ARG1, path.c_str());
    U32 result = cpu->thread->process->rmdir(path);
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_dup(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_FILE, cpu, "dup: fildes=%d", ARG1);
    U32 result = cpu->thread->process->dup(ARG1);
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_pipe(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_FILE, cpu, "pipe: fildes=%X", ARG1);
    U32 result = ksocketpair(cpu->thread, K_AF_UNIX, K_SOCK_STREAM, 0, ARG1, 0);
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_times(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "times: buf=%X", ARG1);
    U32 result = KSystem::times(cpu->thread, ARG1);
    SYS_LOG(SYSCALL_SYSTEM, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_brk(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_MEMORY|SYSCALL_PROCESS, cpu, "brk: address=%.8X", ARG1);
    U32 result = cpu->thread->process->brk(cpu->thread, ARG1);
    SYS_LOG(SYSCALL_MEMORY|SYSCALL_PROCESS, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_getgid(CPU* cpu, U32 eipCount) {    
    U32 result = cpu->thread->process->groupId;
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "getgid: result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_geteuid(CPU* cpu, U32 eipCount) {
    U32 result = cpu->thread->process->effectiveUserId;
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "geteuid: result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_getegid(CPU* cpu, U32 eipCount) {
    U32 result = cpu->thread->process->effectiveGroupId;
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "getegid: result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_ioctl(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_FILE, cpu, "ioctl: fd=%d request=%x", ARG1, ARG2);
    U32 result = cpu->thread->process->ioctl(cpu->thread, ARG1, ARG2);
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_fcntl(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_FILE, cpu, "syscall_fcntl: fd=%d cmd=%d", ARG1, ARG2);
    U32 result = cpu->thread->process->fcntrl(cpu->thread, ARG1, ARG2, ARG3);
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_setpgid(CPU* cpu, U32 eipCount) {	
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "setpgid: pid=%d pgid=%d", ARG1, ARG2);
    U32 result = KSystem::setpgid(ARG1, ARG2);
    SYS_LOG(SYSCALL_SYSTEM, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_umask(CPU* cpu, U32 eipCount) {	
    SYS_LOG1(SYSCALL_PROCESS, cpu, "umask: cmask=%X", ARG1);
    U32 result = cpu->thread->process->umask(ARG1);
    SYS_LOG(SYSCALL_PROCESS, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_getpgid(CPU* cpu, U32 eipCount) {	
    U32 result = KSystem::getpgid(ARG1);
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "getpgid: result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_dup2(CPU* cpu, U32 eipCount) {	
    SYS_LOG1(SYSCALL_FILE, cpu, "dup2: fildes1=%d fildes2=%d", ARG1, ARG2);
    U32 result = cpu->thread->process->dup2(ARG1, ARG2);
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_getppid(CPU* cpu, U32 eipCount) {	
    U32 result = cpu->thread->process->parentId;
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "getppid: result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_getpgrp(CPU* cpu, U32 eipCount) {	
    U32 result = cpu->thread->process->groupId;
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "getpgrp: result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_setsid(CPU* cpu, U32 eipCount) {
#ifdef BOXEDWINE_VERBOSE_SYSCALL_STUBS
    klog("setsid not implemented");
#endif
    U32 result = 0;
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "setsid: result=%d(0x%X) IGNORED\n", result, result);
    return result;
}

static U32 syscall_setrlimit(CPU* cpu, U32 eipCount) {
#ifdef BOXEDWINE_VERBOSE_SYSCALL_STUBS
    klog("setrlimit not implemented");
#endif
    U32 result = 0;
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "setrlimit: result=%d(0x%X) IGNORED\n", result, result);
    return result;
}

static U32 syscall_getrusuage(CPU* cpu, U32 eipCount) {	
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "getrusage: who=%d usuage=%X", ARG1, ARG2);
    U32 result = cpu->thread->process->getrusuage(cpu->thread, ARG1, ARG2);
    SYS_LOG(SYSCALL_SYSTEM, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_gettimeofday(CPU* cpu, U32 eipCount) {	
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "gettimeofday: tv=%X tz=%X", ARG1, ARG2);
    U32 result = cpu->thread->clockSpinGate();
    if (result) {
        return result;
    }
    result = KSystem::gettimeofday(cpu->thread, ARG1, ARG2);
    SYS_LOG(SYSCALL_SYSTEM, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_symlink(CPU* cpu, U32 eipCount) {
    BString path1 = cpu->memory->readString(ARG1);
    BString path2 = cpu->memory->readString(ARG2);

    SYS_LOG1(SYSCALL_FILE, cpu, "symlink: path1=%X(%s) path2=%X(%s)", ARG1, path1.c_str(), ARG2, path2.c_str());
    U32 result = cpu->thread->process->symlink(path1, path2);
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_readlink(CPU* cpu, U32 eipCount) {
    BString path = cpu->memory->readString(ARG1);

    U32 result = cpu->thread->process->readlink(path, ARG2, ARG3);
    if (syscallMask) {
        BString link;
        if (result > 0) {
            link = cpu->memory->readString(ARG2);
        }
        SYS_LOG1(SYSCALL_FILE, cpu, "readlink: path=%X (%s) buffer=%X (%s) bufSize=%d result=%d(0x%X)\n", ARG1, path.c_str(), ARG2, link.c_str(), ARG3, result, result);
    }
    return result;
}

static U32 syscall_mmap64(CPU* cpu, U32 eipCount) {
    KMemory* memory = cpu->memory;
    SYS_LOG1(SYSCALL_MEMORY, cpu, "mmap: address=%.8X len=%d prot=%X flags=%X fd=%d offset=%d", memory->readd(ARG1), memory->readd(ARG1+4), memory->readd(ARG1+8), memory->readd(ARG1+12), memory->readd(ARG1+16), memory->readd(ARG1+20));
    U32 result = memory->mmap(cpu->thread, memory->readd(ARG1), memory->readd(ARG1+4), memory->readd(ARG1+8), memory->readd(ARG1+12), memory->readd(ARG1+16), memory->readd(ARG1+20));
    SYS_LOG(SYSCALL_MEMORY, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_unmap(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_MEMORY, cpu, "munmap: address=%X len=%d", ARG1, ARG2);
    U32 result = cpu->memory->unmap(ARG1, ARG2);
    SYS_LOG(SYSCALL_MEMORY, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_ftruncate(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_FILE, cpu, "ftruncate: fd=%X len=%d", ARG1, ARG2);
    U32 result = cpu->thread->process->ftruncate64(ARG1, ARG2);
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_fchmod(CPU* cpu, U32 eipCount) {	
    U32 result = cpu->thread->process->fchmod(ARG1, ARG2);
    SYS_LOG1(SYSCALL_FILE, cpu, "fchmod: fd=%X mode=%o result=%d(0x%X)\n", ARG1, ARG2, result, result);
    return result;
}

static U32 syscall_setpriority(CPU* cpu, U32 eipCount) {
#ifdef BOXEDWINE_VERBOSE_SYSCALL_STUBS
    klog("setpriority not implemented");
#endif
    U32 result = 0;
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "setpriority: which=%d, who=%d, prio=%d result=%d(0x%X) IGNORED\n", ARG1, ARG2, ARG3, result, result);
    return result;
}

static U32 syscall_statfs(CPU* cpu, U32 eipCount) {
    BString path = cpu->memory->readString(ARG1);

    SYS_LOG1(SYSCALL_FILE, cpu, "statfs: path=%X(%s) buf=%X", ARG1, path.c_str(), ARG2);
    U32 result = cpu->thread->process->statfs(path, ARG2);
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_ioperm(CPU* cpu, U32 eipCount) {
#ifdef BOXEDWINE_VERBOSE_SYSCALL_STUBS
    klog_fmt("ioperm not implemented: from=0x%X len=%d on=%d", ARG1, ARG2, ARG3);
#endif
    U32 result = 0;
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "ioperm: from=%X num=%d turn_on=%X result=%d(0x%X) IGNORED\n", ARG1, ARG2, ARG3, result, result);
    return result;
}

static U32 syscall_socketcall(CPU* cpu, U32 eipCount) {
    U32 result = 0;
    KMemory* memory = cpu->memory;

    switch (ARG1) {
        case 1: // SYS_SOCKET
            SYS_LOG1(SYSCALL_SOCKET, cpu, "SYS_SOCKET: domain=%d(%s) type=%d(%s) protocol=%d(%s)", SARG2, SARG2==K_AF_UNIX?"AF_UNIX":(SARG2==K_AF_INET)?"AF_INET":"", (SARG3 & 0xFF), (SARG3 & 0xFF)==K_SOCK_STREAM?"SOCK_STREAM":((SARG3 & 0xFF)==K_SOCK_DGRAM)?"AF_SOCK_DGRAM":"", SARG4, (SARG4 == 0)?"IPPROTO_IP":(SARG4==6)?"IPPROTO_TCP":(SARG4==17)?"IPPROTO_UDP":"");
            result = ksocket(SARG2, SARG3 & 0xFF, SARG4);
            break;
        case 2: // SYS_BIND
            SYS_LOG1(SYSCALL_SOCKET, cpu, "SYS_BIND: socket=%d address=%X(%s) len=%d", SARG2, SARG3, socketAddressName(memory, SARG3, SARG4).c_str(), SARG4);
            result = kbind(cpu->thread, SARG2, SARG3, SARG4);
            break;
        case 3: // SYS_CONNECT
            SYS_LOG1(SYSCALL_SOCKET, cpu, "SYS_CONNECT: socket=%d address=%X(%s) len=%d", SARG2, SARG3, socketAddressName(memory, SARG3, SARG4).c_str(), SARG4);
            result = kconnect(cpu->thread, SARG2, SARG3, SARG4);
            break;
        case 4: // SYS_LISTEN				
            SYS_LOG1(SYSCALL_SOCKET, cpu, "SYS_LISTEN: socket=%d backlog=%d", SARG2, SARG3);
            result = klisten(cpu->thread, SARG2, SARG3);
            break;
        case 5: // SYS_ACCEPT
            SYS_LOG1(SYSCALL_SOCKET, cpu, "SYS_ACCEPT: socket=%d address=%X(%s) len=%d", SARG2, SARG3, socketAddressName(memory, SARG3, SARG4).c_str(), SARG4);
            result = kaccept(cpu->thread, SARG2, SARG3, SARG4, 0);
            break;			
        case 6: // SYS_GETSOCKNAME
            SYS_LOG1(SYSCALL_SOCKET, cpu, "SYS_GETSOCKNAME: socket=%d address=%X len=%d", SARG2, SARG3, SARG4);
            result = kgetsockname(cpu->thread, SARG2, SARG3, SARG4);
            break;			
        case 7: // SYS_GETPEERNAME
            SYS_LOG1(SYSCALL_SOCKET, cpu, "SYS_GETPEERNAME: socket=%d address=%X len=%d", SARG2, SARG3, SARG4);
            result = kgetpeername(cpu->thread, SARG2, SARG3, SARG4);
            break;		
        case 8: // SYS_SOCKETPAIR
            SYS_LOG1(SYSCALL_SOCKET, cpu, "SYS_SOCKETPAIR: af=%d(%s) type=%d(%s) socks=%X", SARG2, SARG2==K_AF_UNIX?"AF_UNIX":(SARG2==K_AF_INET)?"AF_INET":"", SARG3, SARG3==K_SOCK_STREAM?"SOCK_STREAM":(SARG3==K_SOCK_DGRAM)?"AF_SOCK_DGRAM":"", SARG5);
            result = ksocketpair(cpu->thread, SARG2, SARG3, SARG4, SARG5, 0);
            break;
        case 9: // SYS_SEND
            SYS_LOG1(SYSCALL_SOCKET, cpu, "SYS_SEND: socket=%d buffer=%X len=%d flags=%X", SARG2, SARG3, SARG4, SARG5);
            result = ksend(cpu->thread, SARG2, SARG3, SARG4, SARG5);
            break;
        case 10: // SYS_RECV
            SYS_LOG1(SYSCALL_SOCKET, cpu, "SYS_RECV: socket=%d buffer=%X len=%d flags=%X", SARG2, SARG3, SARG4, SARG5);
            result = krecv(cpu->thread, SARG2, SARG3, SARG4, SARG5);
            break;
        case 11: // SYS_SENDTO
            SYS_LOG1(SYSCALL_SOCKET, cpu, "SYS_SENDTO: socket=%d buffer=%X len=%d flags=%X dest=%s", SARG2, SARG3, SARG4, SARG5, socketAddressName(memory, SARG6, SARG7).c_str());
            result = ksendto(cpu->thread, SARG2, SARG3, SARG4, SARG5, SARG6, SARG7);
            break;
        case 12: // SYS_RECVFROM
            SYS_LOG1(SYSCALL_SOCKET, cpu, "SYS_RECVFROM: socket=%d buffer=%X len=%d flags=%X address=%s", SARG2, SARG3, SARG4, SARG5, socketAddressName(memory, SARG6, SARG7).c_str());
            result = krecvfrom(cpu->thread, SARG2, SARG3, SARG4, SARG5, SARG6, SARG7);
            break;
        case 13: // SYS_SHUTDOWN
            SYS_LOG1(SYSCALL_SOCKET, cpu, "SYS_SHUTDOWN: socket=%d how=%d", SARG2, SARG3);
            result = kshutdown(cpu->thread, SARG2, SARG3);
            break;
        case 14: // SYS_SETSOCKOPT
            SYS_LOG1(SYSCALL_SOCKET, cpu, "SYS_SETSOCKOPT: socket=%d level=%d name=%d value=%d, len=%d", SARG2, SARG3, SARG4, SARG5, SARG6);
            result = ksetsockopt(cpu->thread, SARG2, SARG3, SARG4, SARG5, SARG6);
            break;
        case 15: // SYS_GETSOCKOPT
            SYS_LOG1(SYSCALL_SOCKET, cpu, "SYS_GETSOCKOPT: socket=%d level=%d name=%d value=%d, len=%d", SARG2, SARG3, SARG4, SARG5, SARG6);
            result = kgetsockopt(cpu->thread, SARG2, SARG3, SARG4, SARG5, SARG6);
            break;		
        case 16: // SYS_SENDMSG
            SYS_LOG1(SYSCALL_SOCKET, cpu, "SYS_SENDMSG: socket=%d message=%X flags=%X", SARG2, SARG3, SARG4);
            result = ksendmsg(cpu->thread, SARG2, SARG3, SARG4);
            break;
        case 17: // SYS_RECVMSG
            SYS_LOG1(SYSCALL_SOCKET, cpu, "SYS_RECVMSG: socket=%d message=%X flags=%X", SARG2, SARG3, SARG4);
            result = krecvmsg(cpu->thread, SARG2, SARG3, SARG4);
            break;
        //case 18: // SYS_ACCEPT4
        default:
            kpanic_fmt("Unknown socket syscall: %d",ARG1);
    }
    SYS_LOG(SYSCALL_SOCKET, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_setitimer(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SIGNAL, cpu, "setitimer :which=%d newValue=%d(%d.%.06d) oldValue=%d", ARG1, ARG2, (ARG2?cpu->memory->readd(ARG2+8):0), (ARG2? cpu->memory->readd(ARG2+12):0), ARG3);
    U32 result = cpu->thread->process->setitimer(ARG1, ARG2, ARG3);
    SYS_LOG(SYSCALL_SIGNAL, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_iopl(CPU* cpu, U32 eipCount) {    
    U32 result = 0;
    SYS_LOG1(SYSCALL_SIGNAL, cpu, "iopl: level=%d result=%d(0x%X) IGNORED\n", ARG1, result, result);
    return result;
}

static U32 syscall_wait4(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_PROCESS, cpu, "wait4: pid=%d status=%d options=%x rusage=%X", ARG1, ARG2, ARG3, ARG4);
#ifdef BOXEDWINE_VERBOSE_SYSCALL_STUBS
        if (ARG4) {
            kwarn("__NR_wait4 rusuage not implemented");
        }
#endif
    U32 result = KSystem::waitpid(cpu->thread, (S32)ARG1, ARG2, ARG3);
    SYS_LOG(SYSCALL_PROCESS, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_sysinfo(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "sysinfo: address=%X", ARG1);
    U32 result = KSystem::sysinfo(cpu->thread, ARG1);
    SYS_LOG(SYSCALL_SYSTEM, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_ipc(CPU* cpu, U32 eipCount) {
    U32 result = 0;

    // ARG5 holds the pointer to be copied
    if (ARG1 == 21) { // IPCOP_shmat
        SYS_LOG1(SYSCALL_SYSTEM|SYSCALL_MEMORY, cpu, "ipc: IPCOP_shmat shmid=%d shmaddr=%d shmflg=%X", ARG2, ARG5, ARG3);
        result = KSystem::shmat(cpu->thread, ARG2, ARG5, ARG3, ARG4, nullptr);
    }  else if (ARG1 == 22) { // IPCOP_shmdt
        SYS_LOG1(SYSCALL_SYSTEM|SYSCALL_MEMORY, cpu, "ipc IPCOP_shmdt shmaddr=%d", ARG5);
        result = KSystem::shmdt(cpu->thread, ARG5);
    } else if (ARG1 == 23) { // IPCOP_shmget
        //result = -1; // :TODO: this crashes hsetroot
        SYS_LOG1(SYSCALL_SYSTEM|SYSCALL_MEMORY, cpu, "ipc: IPCOP_shmget key=%d size=%d flags=%X", ARG2, ARG3, ARG4);
        result = KSystem::shmget(cpu->thread, ARG2, ARG3, ARG4);
    } else if (ARG1 == 24) { // IPCOP_shmctl 
        SYS_LOG1(SYSCALL_SYSTEM|SYSCALL_MEMORY, cpu, "ipc: IPCOP_shmctl shmid=%d cmd=%d buf=%X", ARG2, ARG3, ARG5);
        result = KSystem::shmctl(cpu->thread, ARG2, ARG3, ARG5);
    } else {
        kpanic_fmt("__NR_ipc op %d not implemented", ARG1);
        result = 0;
    }
    SYS_LOG(SYSCALL_SYSTEM, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_fsync(CPU* cpu, U32 eipCount) {    
    U32 result = 0;
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "fsync: fd=%d result=%d(0x%X) IGNORED\n", ARG1, result, result);
    return result;
}

static U32 syscall_sigreturn(CPU* cpu, U32 eipCount) {
    SYS_LOG1_NO_FMT(SYSCALL_SIGNAL, cpu, "sigreturn:");
    U32 result = cpu->thread->sigreturn();
    SYS_LOG(SYSCALL_SIGNAL, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_rseq(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_THREAD, cpu, "rseq: struct rseq *rseq=%X rseq_len=%d flags=%X sig=%X", ARG1, ARG2, ARG3, ARG4);
    U32 result = cpu->thread->rseq(ARG1, ARG2, ARG3, ARG4);
    SYS_LOG(SYSCALL_THREAD, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_shmget(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SYSTEM | SYSCALL_MEMORY, cpu, "ipc: shmget key=%d size=%d flags=%X", ARG1, ARG2, ARG3);
    U32 result = KSystem::shmget(cpu->thread, ARG1, ARG2, ARG3);
    SYS_LOG(SYSCALL_SIGNAL, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_shmctl(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SYSTEM | SYSCALL_MEMORY, cpu, "shmctl shmid=%d cmd=%d buf=%X", ARG1, ARG2, ARG3);
    U32 result = KSystem::shmctl(cpu->thread, ARG1, ARG2, ARG3);
    SYS_LOG(SYSCALL_SIGNAL, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_shmat(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SYSTEM | SYSCALL_MEMORY, cpu, "shmat shmid=%d shmaddr=%d shmflg=%X", ARG1, ARG2, ARG3);
    U32 retAddress = 0;
    U32 result = KSystem::shmat(cpu->thread, ARG1, ARG2, ARG3, 0, &retAddress);
    if (result == 0) {
        result = retAddress;
    }
    SYS_LOG(SYSCALL_SIGNAL, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_clone3(CPU* cpu, U32 eipCount) {
    return -K_ENOSYS;
    /*
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "clone3: args=%X size=%X", ARG1, ARG2);
    U32 result = cpu->thread->process->clone3(cpu->thread, ARG1, ARG2);
    SYS_LOG(SYSCALL_SYSTEM, cpu, " result=%d(0x%X)\n", result, result);
    return result;
    */
}

static U32 syscall_clone(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "clone: flags=%X child_stack=%X ptid=%X tls=%X ctid=%X", ARG1, ARG2, ARG3, ARG4, ARG5);
    U32 result = cpu->thread->process->clone(cpu->thread, ARG1, ARG2, ARG3, ARG4, ARG5);
    SYS_LOG(SYSCALL_SYSTEM, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_uname(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "uname: name=%.8X", ARG1);
    U32 result = KSystem::uname(cpu->thread, ARG1);
    SYS_LOG(SYSCALL_SYSTEM, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_modify_ldt(CPU* cpu, U32 eipCount) {
    KMemory* memory = cpu->memory;
    SYS_LOG1(SYSCALL_PROCESS, cpu, "modify_ldt: func=%d ptr=%X(index=%d address=%X limit=%X flags=%X) count=%d", ARG1, ARG2, memory->readd(ARG2), memory->readd(ARG2+4), memory->readd(ARG2+8), memory->readd(ARG2+12), ARG3);
    U32 result = cpu->thread->modify_ldt(ARG1, ARG2, ARG3);
    SYS_LOG(SYSCALL_PROCESS, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_mprotect(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_MEMORY, cpu, "mprotect: address=%X len=%d prot=%X", ARG1, ARG2, ARG3);
    U32 result = cpu->memory->mprotect(cpu->thread, ARG1, ARG2, ARG3);
    SYS_LOG(SYSCALL_MEMORY, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_fchdir(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_PROCESS, cpu, "fchdir: fd=%d", ARG1);
    U32 result = cpu->thread->process->fchdir(ARG1);
    SYS_LOG(SYSCALL_PROCESS, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_llseek(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_FILE, cpu, "llseek: fildes=%d offset=%.8X%.8X pResult=%X whence=%d", ARG1, ARG2, ARG3, ARG4, ARG5);
    S64 r64 = cpu->thread->process->llseek(ARG1, ((U64)ARG2)<<32|ARG3, ARG5);
    if (ARG4 && r64>=0) {
        cpu->memory->writeq(ARG4, r64);
    }
    U32 result = 0;
    if (r64<0) {
        result = (U32)r64;
    }
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_getdents(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_FILE, cpu, "getdents: fd=%d dir=%X count=%d", ARG1, ARG2, ARG3);
    U32 result = cpu->thread->process->getdents(ARG1, ARG2, ARG3, false);
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_newselect(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_PROCESS, cpu, "newselect: nfd=%d readfds=%X writefds=%X errorfds=%X timeout=%d", ARG1, ARG2, ARG3, ARG4, ARG5);
    U32 result = kselect(cpu->thread, ARG1, ARG2, ARG3, ARG4, ARG5, true);
    SYS_LOG(SYSCALL_PROCESS, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_pselect6(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_PROCESS, cpu, "pselect6: nfd=%d readfds=%X writefds=%X errorfds=%X timeout=%d sigmask=%X", ARG1, ARG2, ARG3, ARG4, ARG5, ARG6);
    U32 result = kselect(cpu->thread, ARG1, ARG2, ARG3, ARG4, ARG5, false, ARG6);
    SYS_LOG(SYSCALL_PROCESS, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_pselect6_time64(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_PROCESS, cpu, "pselect6_time64: nfd=%d readfds=%X writefds=%X errorfds=%X timeout=%d sigmask=%X", ARG1, ARG2, ARG3, ARG4, ARG5, ARG6);
    U32 result = kselect(cpu->thread, ARG1, ARG2, ARG3, ARG4, ARG5, false, ARG6, true);
    SYS_LOG(SYSCALL_PROCESS, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_flock(CPU* cpu, U32 eipCount) {
#ifdef BOXEDWINE_VERBOSE_SYSCALL_STUBS
    klog("flock not implemented");
#endif
    U32 result = 0;
    SYS_LOG1(SYSCALL_FILE, cpu, "flock: fd=%d operation=%d result=%d(0x%X) IGNORED\n", ARG1, ARG2, result, result);
    return result;
}

static U32 syscall_msync(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_MEMORY, cpu, "msync addr=%X length=%d flags=%X", ARG1, ARG2, ARG3);
    U32 result = cpu->thread->process->msync(cpu->thread, ARG1, ARG2, ARG3);
    SYS_LOG(SYSCALL_MEMORY, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_writev(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_WRITE, cpu, "writev: filds=%d iov=0x%X iovcn=%d", ARG1, ARG2, ARG3);    
    U32 result = cpu->thread->process->writev(cpu->thread, ARG1, ARG2, ARG3);
    SYS_LOG(SYSCALL_WRITE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_fdatasync(CPU* cpu, U32 eipCount) {    
    U32 result = 0;
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "fdatasync: fd=%d result=%d(0x%X) IGNORED\n", ARG1, result, result);
    return result;
}

static U32 syscall_mlock(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_MEMORY, cpu, "mlock: address=0x%X len=%d", ARG1, ARG2);
    U32 result = cpu->memory->mlock(ARG1, ARG2);
    SYS_LOG(SYSCALL_MEMORY, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_munlock(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_MEMORY, cpu, "munlock: address=0x%X len=%d", ARG1, ARG2);
    U32 result = cpu->memory->munlock(ARG1, ARG2);
    SYS_LOG(SYSCALL_MEMORY, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_sched_getparam(CPU* cpu, U32 eipCount) {
    U32 result = -K_EPERM;
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "sched_getparam: pid=%d params=%X result=%d(0x%X) IGNORED\n", ARG1, ARG2, result, result);
    return result;
}

static U32 syscall_sched_getscheduler(CPU* cpu, U32 eipCount) {    
    U32 result = 0; // SCHED_OTHER
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "sched_getscheduler: pid=%d params=%X result=%d(0x%X) IGNORED\n", ARG1, ARG2, result, result);
    return result;
}

static U32 syscall_sched_yield(CPU* cpu, U32 eipCount) {
#ifndef BOXEDWINE_MULTI_THREADED
    cpu->yield = true;
#endif
    U32 result = 0;
    std::this_thread::yield();
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "yield: result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_sched_get_priority_max(CPU* cpu, U32 eipCount) {    
    U32 result = 32;
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "sched_get_priority_max: policy=%d result=%d(0x%X)\n", ARG1, result, result);
    return result;
}

static U32 syscall_sched_get_priority_min(CPU* cpu, U32 eipCount) {
    U32 result = 0;
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "sched_get_priority_min: policy=%d result=%d(0x%X)\n", ARG1, result, result);
    return result;
}

static U32 syscall_clock_nanosleep(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_THREAD, cpu, "clock_nanosleep: clock=%d flags=%x req=%X remaining=%X", ARG1, ARG2, ARG3, ARG4);
    return cpu->thread->clockNanoSleep(ARG1, ARG2, ARG3, ARG4, false, eipCount);
}

static U32 syscall_clock_nanosleep_time64(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_THREAD, cpu, "clock_nanosleep_time64: clock=%d flags=%x req=%X remaining=%X", ARG1, ARG2, ARG3, ARG4);
    return cpu->thread->clockNanoSleep(ARG1, ARG2, ARG3, ARG4, true, eipCount);
}

static U32 syscall_nanosleep(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_THREAD, cpu, "nanosleep: req=%X(%d.%.09d sec)", ARG1, cpu->memory->readd(ARG1), cpu->memory->readd(ARG1+4));
    U32 result = cpu->thread->nanoSleep(((U64)cpu->memory->readd(ARG1))*1000000000l+ cpu->memory->readd(ARG1+4));
    SYS_LOG(SYSCALL_THREAD, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_mremap(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_MEMORY, cpu, "mremap: oldaddress=%x oldsize=%d newsize=%d flags=%X", ARG1, ARG2, ARG3, ARG4);
    U32 result = cpu->memory->mremap(cpu->thread, ARG1, ARG2, ARG3, ARG4);
    SYS_LOG(SYSCALL_MEMORY, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_vm86(CPU* cpu, U32 eipCount) {
    kpanic("Application tried to enter DOS mode (vm86).  BoxedWine does not support this.");
    return 0;
}

static U32 syscall_poll(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_PROCESS, cpu, "poll: pfds=%X nfds=%d timeout=%X", ARG1, ARG2, ARG3);
    U32 result = kpoll(cpu->thread, ARG1, ARG2, ARG3);		
    SYS_LOG(SYSCALL_PROCESS, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_prctl(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_PROCESS, cpu, "prctl: options=%d", ARG1);
    U32 result = cpu->thread->process->prctl(ARG1, ARG2);
    SYS_LOG(SYSCALL_PROCESS, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_rt_sigaction(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SIGNAL, cpu, "rt_sigaction: sig=%d act=%X oact=%X", ARG1, ARG2, ARG3);
    U32 result = cpu->thread->process->sigaction(ARG1, ARG2, ARG3, ARG4);
    SYS_LOG(SYSCALL_SIGNAL, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_rt_sigprocmask(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SIGNAL, cpu, "rt_sigprocmask: how=%d set=%X(%llX) oset=%X", ARG1, ARG2, ARG2?(ARG4==4?cpu->memory->readd(ARG2):cpu->memory->readq(ARG2)):0, ARG3);
    U32 result = cpu->thread->sigprocmask(ARG1, ARG2, ARG3, ARG4);
    EAX = result;
    cpu->eip.u32+=eipCount;
    cpu->thread->runSignals();
    SYS_LOG(SYSCALL_SIGNAL, cpu, " result=%d(0x%X)\n", result, result);
    return -K_CONTINUE;
}

static U32 syscall_rt_sigsuspend(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SIGNAL, cpu, "rt_sigsuspend: mask=%X", ARG1);
    U32 result = cpu->thread->sigsuspend(ARG1, ARG2, eipCount);
    SYS_LOG(SYSCALL_SIGNAL, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_pread64(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_READ, cpu, "pread64: fd=%d buf=%X len=%d offset=%d", ARG1, ARG2, ARG3, ARG4);
    U32 result = cpu->thread->process->pread64(cpu->thread, ARG1, ARG2, ARG3, ARG4 | ((U64)ARG5) << 32);
    SYS_LOG(SYSCALL_READ, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_pwrite64(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_WRITE, cpu, "pwrite64: fd=%d buf=%X len=%d offset=%d", ARG1, ARG2, ARG3, ARG4);
    U32 result = cpu->thread->process->pwrite64(cpu->thread, ARG1, ARG2, ARG3, ARG4 | ((U64)ARG5) << 32);
    SYS_LOG(SYSCALL_WRITE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_getcwd(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_PROCESS, cpu, "getcwd: buf=%X size=%d (%s)", ARG1, ARG2, cpu->thread->process->currentDirectory.c_str());
    U32 result = cpu->thread->process->getcwd(ARG1, ARG2);
    SYS_LOG(SYSCALL_PROCESS, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_sigaltstack(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SIGNAL, cpu, "sigaltstack ss=%X oss=%X", ARG1, ARG2);
    U32 result = cpu->thread->signalstack(ARG1, ARG2);
    SYS_LOG(SYSCALL_SIGNAL, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_vfork(CPU* cpu, U32 eipCount) {    
    U32 result = cpu->thread->process->clone(cpu->thread, 0x01000000 |0x00200000 | 0x00004000, 0, 0, 0, 0);
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "vfork: result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_ugetrlimit(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "ugetrlimit: resource=%d rlim=%X", ARG1, ARG2);
    U32 result = KSystem::ugetrlimit(cpu->thread, ARG1, ARG2);
    SYS_LOG(SYSCALL_SYSTEM, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_mmap2(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_MEMORY, cpu, "mmap2: address=%.8X len=0x%X(%d) prot=%X flags=%X fd=%d offset=%d", ARG1, ARG2, ARG2, ARG3, ARG4, ARG5, ARG6);
    U32 result = cpu->memory->mmap(cpu->thread, ARG1, ARG2, ARG3, ARG4, ARG5, ((U64)ARG6)*4096l);
    SYS_LOG(SYSCALL_MEMORY, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_ftruncate64(CPU* cpu, U32 eipCount) {
    U64 len = ARG2 | ((U64)ARG3 << 32);
    SYS_LOG1(SYSCALL_FILE, cpu, "ftruncate64: fildes=%d length=%llu", ARG1, len);
    U32 result = cpu->thread->process->ftruncate64(ARG1, len);
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_statx(CPU* cpu, U32 eipCount) {
    BString path = cpu->memory->readString(ARG2);
    SYS_LOG1(SYSCALL_FILE, cpu, "statx: dirfd=%d path=%s flags=%x mask=%x statxbuf=%x", ARG1, path.c_str(), ARG3, ARG4, ARG5);
    U32 result = cpu->thread->process->statx(ARG1, path, ARG3, ARG4, ARG5);
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_stat64(CPU* cpu, U32 eipCount) {
    BString path = cpu->memory->readString(ARG1);
    SYS_LOG1(SYSCALL_FILE, cpu, "stat64: path=%s buf=%X", path.c_str(), ARG2);
    U32 result = cpu->thread->process->stat64(path, ARG2);
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_lstat64(CPU* cpu, U32 eipCount) {
    BString path = cpu->memory->readString(ARG1);
    SYS_LOG1(SYSCALL_FILE, cpu, "lstat64: path=%s buf=%X", path.c_str(), ARG2);
    U32 result = cpu->thread->process->lstat64(path, ARG2);
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_fstat64(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_FILE, cpu, "fstat64: fildes=%d buf=%X", ARG1, ARG2);
    U32 result = cpu->thread->process->fstat64(ARG1, ARG2);
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_lchown32(CPU* cpu, U32 eipCount) {
    BString path = cpu->memory->readString(ARG1);
    U32 result = 0;
    SYS_LOG1(SYSCALL_FILE, cpu, "lchown32: path=%s owner=%d group=%d result=%d(0x%X) IGNORED\n", path.c_str(), ARG2, ARG3, result, result);
    return result;
}

static U32 syscall_getuid32(CPU* cpu, U32 eipCount) {
    U32 result = cpu->thread->process->userId;
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "getuid32: result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_getgid32(CPU* cpu, U32 eipCount) {
    U32 result = cpu->thread->process->groupId;
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "getgid32: result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_geteuid32(CPU* cpu, U32 eipCount) {
    U32 result = cpu->thread->process->effectiveUserId;
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "geteuid32: result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_getegid32(CPU* cpu, U32 eipCount) {
    U32 result = cpu->thread->process->effectiveGroupId;
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "getegid32: result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_getgroups32(CPU* cpu, U32 eipCount) {
    if (ARG2!=0) {
        cpu->memory->writed(ARG2, cpu->thread->process->groupId);
    }
    U32 result = 1;
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "getgroups32: size=%d list=%X result=%d(0x%X)\n", ARG1, ARG2, result, result);
    return result;
}

static U32 syscall_setgroups32(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "setgroups32: size=%d list=%X", ARG1, ARG2);
    if (ARG1) {
        cpu->thread->process->groupId = cpu->memory->readd(ARG2);
    }
    U32 result = 0;
    SYS_LOG(SYSCALL_SYSTEM, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_fchown32(CPU* cpu, U32 eipCount) {
    U32 result = 0;
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "fchown32: fd=%d owner=%d group=%d result=%d(0x%X) IGNORED\n", ARG1, ARG2, ARG3, result, result);
    return result;
}

static U32 syscall_setresuid32(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "setresuid3: ruid=%d euid=%d suid=%d", ARG1, ARG2, ARG3);
    if (ARG1!=0xFFFFFFFF)
        cpu->thread->process->userId = ARG1;
    if (ARG2!=0xFFFFFFFF)
        cpu->thread->process->effectiveUserId = ARG2;
    U32 result = 0;
    SYS_LOG(SYSCALL_SYSTEM, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_getresuid32(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "getresuid32: ruid=%X(%d) euid=%X(%d) suid=%X(%d)", ARG1, cpu->thread->process->userId, ARG2, cpu->thread->process->effectiveUserId, ARG3, cpu->thread->process->userId);
    if (ARG1)
        cpu->memory->writed(ARG1, cpu->thread->process->userId);
    if (ARG2)
        cpu->memory->writed(ARG2, cpu->thread->process->effectiveUserId);
    if (ARG3)
        cpu->memory->writed(ARG3, cpu->thread->process->userId);
    U32 result = 0;
    SYS_LOG(SYSCALL_SYSTEM, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_setresgid32(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "setresgid32: rgid=%d egid=%d sgid=%d", ARG1, ARG2, ARG3);
    if (ARG1!=0xFFFFFFFF)
        cpu->thread->process->groupId = ARG1;
    if (ARG2!=0xFFFFFFFF)
        cpu->thread->process->effectiveGroupId = ARG2;
    U32 result = 0;
    SYS_LOG(SYSCALL_SYSTEM, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_getresgid32(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "getresgid32: rgid=%X(%d) egid=%X(%d) sgid=%X(%d)", ARG1, cpu->thread->process->groupId, ARG2, cpu->thread->process->groupId, ARG3, cpu->thread->process->groupId);
    if (ARG1)
        cpu->memory->writed(ARG1, cpu->thread->process->groupId);
    if (ARG2)
        cpu->memory->writed(ARG2, cpu->thread->process->groupId);
    if (ARG3)
        cpu->memory->writed(ARG3, cpu->thread->process->groupId);
    U32 result = 0;
    SYS_LOG(SYSCALL_SYSTEM, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_chown32(CPU* cpu, U32 eipCount) {
    BString path = cpu->memory->readString(ARG1);
    SYS_LOG1(SYSCALL_FILE, cpu, "chown32: path=%s owner=%d group=%d", path.c_str(), ARG2, ARG3);
    U32 result = 0;
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X) IGNORED\n", result, result);
    return result;
}

static U32 syscall_setuid32(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "setuid32: uid=%d", ARG1);
    cpu->thread->process->effectiveUserId = ARG1;
    U32 result = 0;
    SYS_LOG(SYSCALL_SYSTEM, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_setgid32(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "setgid32: gid=%d", ARG1);
    cpu->thread->process->groupId = ARG1;
    U32 result = 0;
    SYS_LOG(SYSCALL_SYSTEM, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_mincore(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_PROCESS, cpu, "mincore: address=%X length=%d vec=%X", ARG1, ARG2, ARG3);
    U32 result = cpu->thread->process->mincore(ARG1, ARG2, ARG3);
    SYS_LOG(SYSCALL_PROCESS, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_madvise(CPU* cpu, U32 eipCount) {    
    U32 result = 0;
    SYS_LOG1(SYSCALL_MEMORY, cpu, "madvise: address=%X len=%d advise=%d result=%d(0x%X) IGNORED\n", ARG1, ARG2, ARG3, result, result);
    return result;
}

static U32 syscall_getdents64(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_FILE, cpu, "getdents64: fd=%d dir=%X count=%d", ARG1, ARG2, ARG3);
    U32 result = cpu->thread->process->getdents(ARG1, ARG2, ARG3, true);
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_fcntl64(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_FILE, cpu, "fcntl64: fildes=%d cmd=%d arg=%d", ARG1, ARG2, ARG3);
    U32 result = cpu->thread->process->fcntrl(cpu->thread, ARG1, ARG2, ARG3);
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_gettid(CPU* cpu, U32 eipCount) {    
    U32 result = cpu->thread->id;
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "gettid: result=%d(0x%X)\n", result, result);
    return result;
}

static U32 getXAttrResult(KMemory* memory, const std::shared_ptr<FsNode>& file, const BString& name, U32 valueAddress, U32 size) {
    std::vector<U8> value;
    U32 result = Fs::getXAttr(file, name, value);
    if (result) {
        return result;
    }
    if (!size) {
        return (U32)value.size();
    }
    if (!valueAddress) {
        return -K_EFAULT;
    }
    if (value.size() > size) {
        return -K_ERANGE;
    }
    if (value.size()) {
        memory->memcpy(valueAddress, value.data(), (U32)value.size());
    }
    return (U32)value.size();
}

static std::shared_ptr<KFile> getFileFromDescriptor(const KProcessPtr& process, FD fd, U32& result) {
    KFileDescriptorPtr fileDescriptor = process->getFileDescriptor(fd);
    if (!fileDescriptor) {
        result = -K_EBADFD;
        return nullptr;
    }
    std::shared_ptr<KFile> file = std::dynamic_pointer_cast<KFile>(fileDescriptor->kobject);
    if (!file) {
        result = -K_ENOTSUP;
        return nullptr;
    }
    result = 0;
    return file;
}

static U32 syscall_fsetxattr(CPU* cpu, U32 eipCount) {
    BString name = cpu->memory->readString(ARG2);
    U32 result = 0;
    std::shared_ptr<KFile> file = getFileFromDescriptor(cpu->thread->process, ARG1, result);
    if (file) {
        std::vector<U8> value(ARG4);
        if (ARG4) {
            if (!ARG3) {
                result = -K_EFAULT;
            } else {
                cpu->memory->memcpy(value.data(), ARG3, ARG4);
                result = Fs::setXAttr(file->openFile->node, name, value.data(), ARG4);
            }
        } else {
            result = Fs::setXAttr(file->openFile->node, name, nullptr, 0);
        }
    }
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "fsetxattr: fd=%d name=%s size=%u result=%x\n", ARG1, name.c_str(), ARG4, result);
    return result;
}

static U32 syscall_getxattr(CPU* cpu, U32 eipCount) {
    BString path = cpu->memory->readString(ARG1);
    BString name = cpu->memory->readString(ARG2);

    U32 result;
    FsPathLookupOptions options;
    options.followFinalSymlink = true;
    FsPathResult resolution = Fs::resolvePath(cpu->thread->process->currentDirectory, path, options);
    if (resolution.error) {
        result = resolution.error;
    } else {
        result = getXAttrResult(cpu->memory, resolution.node, name, ARG3, ARG4);
    }
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "getxattr: path=%s name=%s size=%u result = %x\n", path.c_str(), name.c_str(), ARG4, result);
    return result;
}

static U32 syscall_lgetxattr(CPU* cpu, U32 eipCount) {
    BString path = cpu->memory->readString(ARG1);
    BString name = cpu->memory->readString(ARG2);

    U32 result;
    FsPathLookupOptions options;
    options.followFinalSymlink = false;
    FsPathResult resolution = Fs::resolvePath(cpu->thread->process->currentDirectory, path, options);
    if (resolution.error) {
        result = resolution.error;
    } else {
        result = getXAttrResult(cpu->memory, resolution.node, name, ARG3, ARG4);
    }
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "lgetxattr: path=%s name=%s size=%u result=%x\n", path.c_str(), name.c_str(), ARG4, result);
    return result;
}

static U32 syscall_fgetxattr(CPU* cpu, U32 eipCount) {
    BString name = cpu->memory->readString(ARG2);
    U32 result = 0;
    std::shared_ptr<KFile> file = getFileFromDescriptor(cpu->thread->process, ARG1, result);
    if (file) {
        result = getXAttrResult(cpu->memory, file->openFile->node, name, ARG3, ARG4);
    }

    SYS_LOG1(SYSCALL_SYSTEM, cpu, "fgetxattr: fd=%d name=%s size=%u result = %x\n", ARG1, name.c_str(), ARG4, result);
    return result;
}

static U32 syscall_flistxattr(CPU* cpu, U32 eipCount) {
    U32 result = 0;
    std::shared_ptr<KFile> file = getFileFromDescriptor(cpu->thread->process, ARG1, result);
    if (file) {
        std::vector<BString> names;
        result = Fs::listXAttrNames(file->openFile->node, names);
        if (!result) {
            U32 len = 0;
            for (auto& name : names) {
                len += name.length() + 1;
            }
            if (!ARG3) {
                result = len;
            } else if (!ARG2) {
                result = -K_EFAULT;
            } else if (len > ARG3) {
                result = -K_ERANGE;
            } else {
                U32 address = ARG2;
                for (auto& name : names) {
                    cpu->memory->memcpy(address, name.c_str(), name.length() + 1);
                    address += name.length() + 1;
                }
                result = len;
            }
        }
    }
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "flistxattr: fd=%d size=%u result = %x\n", ARG1, ARG3, result);
    return result;
}

static U32 syscall_fremovexattr(CPU* cpu, U32 eipCount) {
    BString name = cpu->memory->readString(ARG2);
    U32 result = 0;
    std::shared_ptr<KFile> file = getFileFromDescriptor(cpu->thread->process, ARG1, result);
    if (file) {
        result = Fs::removeXAttr(file->openFile->node, name);
    }

    SYS_LOG1(SYSCALL_SYSTEM, cpu, "fremovexattr: fd=%d name=%s result = %x\n", ARG1, name.c_str(), result);
    return result;
}

static U32 syscall_sendfile64(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "sendfile64: out_fd=%d int_fd=%d offset=%d count=%d", ARG1, ARG2, ARG3, ARG4);
    U32 result = cpu->thread->process->sendFile(ARG1, ARG2, ARG3, ARG4);
    SYS_LOG(SYSCALL_SYSTEM, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

#define FUTEX_WAIT 0
#define FUTEX_WAKE 1
#define FUTEX_WAIT_PRIVATE 128
#define FUTEX_WAKE_PRIVATE 129
#define FUTEX_WAIT_BITSET_PRIVATE 137
#define FUTEX_WAKE_BITSET_PRIVATE 138

static const char* getFutexOp(U32 op) {
    if (op==0) return "WAIT";
    if (op==1) return "WAKE";
    if (op==128) return "WAIT PRIVATE";
    if (op==129) return "WAKE PRIVATE";
    if (op == 137) return "WAIT BITSET PRIVATE";
    if (op == 138) return "WAKE BITSET PRIVATE";
    static BString tmp;
    tmp = BString::valueOf(op);
    return tmp.c_str();
}

static U32 syscall_futex(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_FUTEX, cpu, "futex start: address=%X op=%s value=%d\n", ARG1, getFutexOp(ARG2), ARG3);
    U32 result = cpu->thread->futex(ARG1, ARG2, ARG3, ARG4, ARG5, ARG6, false, eipCount);
    SYS_LOG1(SYSCALL_FUTEX, cpu, "futex   end: address=%X op=%s value=%d result=%d(0x%X)\n", ARG1, getFutexOp(ARG2), ARG3, result, result);
    return result;
}

static U32 syscall_futex_time64(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_FUTEX, cpu, "futex time64 start: address=%X op=%s value=%d\n", ARG1, getFutexOp(ARG2), ARG3);
    U32 result = cpu->thread->futex(ARG1, ARG2, ARG3, ARG4, ARG5, ARG6, true, eipCount);
    SYS_LOG1(SYSCALL_FUTEX, cpu, "futex time64   end: address=%X op=%s value=%d result=%d(0x%X)\n", ARG1, getFutexOp(ARG2), ARG3, result, result);
    return result;
}

static U32 syscall_sched_setaffinity(CPU* cpu, U32 eipCount) {    
    U32 result = 0;
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "sched_setaffinity: pid=%d cpusetsize=%d cpu_set_t=%X result=%d(0x%X) IGNORED\n", ARG1, ARG2, ARG3, result, result);
    return result;
}

static U32 syscall_sched_getaffinity(CPU* cpu, U32 eipCount) {
    if (!ARG3) {
        return -K_EFAULT;
    }
    if (ARG1 && !KSystem::getProcess(ARG1) && !KSystem::getThreadById(ARG1)) {
        return -K_ESRCH;
    }

    U32 cpuCount = KSystem::getCpuCount();

    U32 maskBytes = ((cpuCount + 31) / 32) * sizeof(U32);
    if (ARG2 < maskBytes) {
        return -K_EINVAL;
    }
    if (!cpu->memory->canWrite(ARG3, ARG2)) {
        return -K_EFAULT;
    }

    std::vector<U8> mask(maskBytes, 0);
    for (U32 i = 0; i < cpuCount; i++) {
        mask[i >> 3] |= 1 << (i & 7);
    }
    cpu->memory->memset(ARG3, 0, ARG2);
    cpu->memory->memcpy(ARG3, mask.data(), maskBytes);

    U32 result = maskBytes;
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "sched_getaffinity: pid=%d cpusetsize=%d mask=%X result=%d(0x%X)\n", ARG1, ARG2, ARG3, result, result);
    return result;
}

static U32 syscall_set_thread_area(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_THREAD, cpu, "set_thread_area: u_info=%X", ARG1);
    U32 result = cpu->thread->process->set_thread_area(cpu->thread, ARG1);
    SYS_LOG(SYSCALL_THREAD, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_exit_group(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "exit_group: code=%d", ARG1);
    U32 result = cpu->thread->process->exitgroup(cpu->thread, ARG1);
    SYS_LOG(SYSCALL_SYSTEM, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_epoll_create(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_PROCESS, cpu, "epoll_create: size=%d", ARG1);
    U32 result = cpu->thread->process->epollcreate(ARG1, 0);
    SYS_LOG(SYSCALL_PROCESS, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_epoll_ctl(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_PROCESS, cpu, "epoll_ctl: epfd=%d op=%d fd=%d events=%X", ARG1, ARG2, ARG3, ARG4);
    U32 result = cpu->thread->process->epollctl(ARG1, ARG2, ARG3, ARG4);
    SYS_LOG(SYSCALL_PROCESS, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_epoll_wait(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_PROCESS|SYSCALL_THREAD, cpu, "epoll_wait: epfd=%d events=%X maxevents=%d timeout=%d", ARG1, ARG2, ARG3, ARG4);
    U32 result = cpu->thread->process->epollwait(cpu->thread, ARG1, ARG2, ARG3, ARG4);
    SYS_LOG(SYSCALL_PROCESS|SYSCALL_THREAD, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_set_tid_address(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_THREAD, cpu, "set_tid_address: address=%X", ARG1);
    cpu->thread->clear_child_tid = ARG1;
    U32 result = cpu->thread->id;
    SYS_LOG(SYSCALL_THREAD, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_clock_gettime(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "clock_gettime: clock_id=%d tp=%X", ARG1, ARG2);
    U32 result = cpu->thread->clockSpinGate();
    if (result) {
        return result;
    }
    result = KSystem::clock_gettime(cpu->thread, ARG1, ARG2);
    SYS_LOG(SYSCALL_SYSTEM, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_clock_gettime64(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "clock_gettime64: clock_id=%d tp=%X", ARG1, ARG2);
    U32 result = cpu->thread->clockSpinGate();
    if (result) {
        return result;
    }
    result = KSystem::clock_gettime64(cpu->thread, ARG1, ARG2);
    SYS_LOG(SYSCALL_SYSTEM, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_clock_getres(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "clock_getres: clock_id=%d res=%X", ARG1, ARG2);
    U32 result = KSystem::clock_getres(cpu->thread, ARG1, ARG2);
    SYS_LOG(SYSCALL_SYSTEM, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_clock_getres_time64(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "clock_getres_time64: clock_id=%d res=%X", ARG1, ARG2);
    U32 result = KSystem::clock_getres64(cpu->thread, ARG1, ARG2);
    SYS_LOG(SYSCALL_SYSTEM, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_statfs64(CPU* cpu, U32 eipCount) {
    BString path = cpu->memory->readString(ARG1);
    SYS_LOG1(SYSCALL_FILE, cpu, "fstatfs64: path=%X(%s) len=%d buf=%X", ARG1, path.c_str(), ARG2, ARG3);
    U32 result = cpu->thread->process->statfs64(path, ARG3);
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_fstatfs64(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_FILE, cpu, "fstatfs64: fd=%d len=%d buf=%X", ARG1, ARG2, ARG3);
    U32 result = cpu->thread->process->fstatfs64(ARG1, ARG3);
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_rt_sigqueueinfo(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SIGNAL, cpu, "rt_sigqueueinfo: pid=%d signal=%d info=%X", ARG1, ARG2, ARG3);
    U32 result = KSystem::sigqueueinfo(cpu->thread, (S32)ARG1, 0, ARG2, ARG3, false, eipCount);
    SYS_LOG(SYSCALL_SIGNAL, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_rt_tgsigqueueinfo(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SIGNAL, cpu, "rt_tgsigqueueinfo: tgid=%d tid=%d signal=%d info=%X", ARG1, ARG2, ARG3, ARG4);
    U32 result = KSystem::sigqueueinfo(cpu->thread, (S32)ARG1, (S32)ARG2, ARG3, ARG4, true, eipCount);
    SYS_LOG(SYSCALL_SIGNAL, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_tgkill(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SIGNAL, cpu, "tgkill: threadGroupId=%d threadId=%d signal=%d", ARG1, ARG2, ARG3);
    U32 result = KSystem::tgkill(ARG1, ARG2, ARG3, eipCount);
    SYS_LOG(SYSCALL_SIGNAL, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_utimes(CPU* cpu, U32 eipCount) {
    BString fileName = cpu->memory->readString(ARG1);
    SYS_LOG1(SYSCALL_FILE, cpu, "utimes: fileName=%s times=%X", fileName.c_str(), ARG2);
    U32 result = cpu->thread->process->utimes(fileName, ARG2);
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_fadvise64(CPU* cpu, U32 eipCount) {    
    U32 result = 0;
    SYS_LOG1(SYSCALL_FILE, cpu, "fadvise64_64: fd=%d result=%d(0x%X) IGNORED\n", ARG1, result, result);
    return result;
}

static U32 syscall_inotify_init(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_FILE, cpu, "%s", "inotify_init:");
    U32 result = KInotifyObject::create(cpu->thread, 0);
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_inotify_add_watch(CPU* cpu, U32 eipCount) {
    BString path = cpu->memory->readString(ARG2);
    SYS_LOG1(SYSCALL_FILE, cpu, "inotify_add_watch: fd=%d path=%s mask=%X", ARG1, path.c_str(), ARG3);
    U32 result = KInotifyObject::addWatch(cpu->thread, ARG1, path, ARG3);
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_inotify_rm_watch(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_FILE, cpu, "inotify_rm_watch: fd=%d wd=%d", ARG1, ARG2);
    U32 result = KInotifyObject::removeWatch(cpu->thread, ARG1, ARG2);
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_openat(CPU* cpu, U32 eipCount) {
    BString name = cpu->memory->readString(ARG2);
    SYS_LOG1(SYSCALL_FILE, cpu, "openat: dirfd=%d name=%s flags=%x mode=%o", ARG1, name.c_str(), ARG3, ARG4);
#ifdef _DEBUG    
    if (name == "c_rehash.sh") {
        // not sure why installing ca_certificats with TinyCore Linux 15 needs this
        klog("c_rehash.sh hack");
        name = "/usr/local/sbin/c_rehash.sh";
    }
#endif
    U32 result = cpu->thread->process->openat(ARG1, name, ARG3, ARG4);
#ifdef BOXEDWINE_VERBOSE_SYSCALL_STUBS
    if (result>1000 && !name.contains("font") && !name.startsWith("/sys")) {
        printf("openat: dirfd=%d name=%s flags=%x result=%x\n", (int)ARG1, name.c_str(), ARG3, result);
    }
#endif
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_mkdirat(CPU* cpu, U32 eipCount) {
    BString path = cpu->memory->readString(ARG2);
    SYS_LOG1(SYSCALL_FILE, cpu, "mkdirat: dirfd=%d path=%s mode=%x", ARG1, path.c_str(), ARG3);
    U32 result = cpu->thread->process->mkdirat(ARG1, path, ARG3);
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_fchownat(CPU* cpu, U32 eipCount) {
    BString pathname = cpu->memory->readString(ARG2);
    U32 result = 0;
    SYS_LOG1(SYSCALL_FILE, cpu, "fchown32: pathname=%X(%s) owner=%d group=%d flags=%d result=%d(0x%X) IGNORED\n", ARG2, pathname.c_str(), ARG3, ARG4, ARG5, result, result);
    return result;
}

static U32 syscall_fstatat64(CPU* cpu, U32 eipCount) {
    BString path = cpu->memory->readString(ARG2);
    SYS_LOG1(SYSCALL_FILE, cpu, "statat64: dirfd=%d path=%s buf=%X flags=%x", ARG1, path.c_str(), ARG3, ARG4);
    U32 result = cpu->thread->process->fstatat64(ARG1, path, ARG3, ARG4);
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_unlinkat(CPU* cpu, U32 eipCount) {
    BString path = cpu->memory->readString(ARG2);
    SYS_LOG1(SYSCALL_FILE, cpu, "unlinkat: dirfd=%d path=%s flags=%x", ARG1, path.c_str(), ARG3);
    U32 result = cpu->thread->process->unlinkat(ARG1, path, ARG3);
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_symlinkat(CPU* cpu, U32 eipCount) {
    BString oldpath = cpu->memory->readString(ARG1);
    BString newpath = cpu->memory->readString(ARG3);
    SYS_LOG1(SYSCALL_FILE, cpu, "symlinkat: oldpath=%x(%s) dirfd=%d newpath=%X(%s)", ARG1, oldpath.c_str(), ARG2, ARG3, newpath.c_str());
    U32 result = cpu->thread->process->symlinkat(oldpath, ARG2, newpath);
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_readlinkat(CPU* cpu, U32 eipCount) {
    if (!cpu->memory->canRead(ARG2 >> K_PAGE_SHIFT)) {
        return -K_EFAULT;
    }
    BString pathname = cpu->memory->readString(ARG2);    
    SYS_LOG1(SYSCALL_FILE, cpu, "readlinkat: dirfd=%d pathname=%X(%s) ", ARG1, ARG2, pathname.c_str());
    U32 result = cpu->thread->process->readlinkat(ARG1, pathname, ARG3, ARG4);
    if (syscallMask) {
        BString buf = cpu->memory->readString(ARG3);
        SYS_LOG(SYSCALL_FILE, cpu, "buf = %X(%s) bufsiz=%d result=%d(0x%X)\n", ARG3, buf.c_str(), ARG4, result, result);
    }
    return result;
}

static U32 syscall_fchmodat(CPU* cpu, U32 eipCount) {
    BString pathname = cpu->memory->readString(ARG2);
    U32 result = cpu->thread->process->fchmodat(ARG1, pathname, ARG3, 0);
    SYS_LOG1(SYSCALL_FILE, cpu, "fchmodat pathname=%X(%s) mode=%o result=%d(0x%X)\n", ARG2, pathname.c_str(), ARG3, result, result);
    return result;
}

static U32 syscall_faccessat(CPU* cpu, U32 eipCount) {
    BString pathname = cpu->memory->readString(ARG2);
    SYS_LOG1(SYSCALL_FILE, cpu, "faccessat dirfd=%X pathname=%X(%s) mode=%X flags=%X", ARG1, ARG2, pathname.c_str(), ARG3, ARG4);
    U32 result = cpu->thread->process->faccessat(ARG1, pathname, ARG3, ARG4);
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_faccessat2(CPU* cpu, U32 eipCount) {
    BString pathname = cpu->memory->readString(ARG2);
    SYS_LOG1(SYSCALL_FILE, cpu, "faccessat2 dirfd=%X pathname=%X(%s) mode=%X flags=%X", ARG1, ARG2, pathname.c_str(), ARG3, ARG4);
    U32 result = cpu->thread->process->faccessat(ARG1, pathname, ARG3, ARG4);
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_set_robust_list(CPU* cpu, U32 eipCount) {    
    SYS_LOG1(SYSCALL_THREAD, cpu, "set_robust_list: head=%X len=%X", ARG1, ARG2);
    U32 result = cpu->thread->set_robust_list(ARG1, ARG2);
    SYS_LOG(SYSCALL_THREAD, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

/*
static U32 syscall_get_robust_list(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_THREAD, cpu, "set_robust_list: pid=%X head_ptr=%X len_ptr=%X", ARG1, ARG2, ARG3);
    U32 result = cpu->thread->get_robust_list(ARG1, ARG2, ARG3);
    SYS_LOG(SYSCALL_THREAD, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}
*/

static U32 syscall_sync_file_range(CPU* cpu, U32 eipCount) {
    U32 result = 0;
    SYS_LOG1(SYSCALL_THREAD, cpu, "sync_file_range: result=%d(0x%X) IGNORED\n", result, result);
    return result;
}

static U32 syscall_utimensat(CPU* cpu, U32 eipCount) {
    BString path = cpu->memory->readString(ARG2);
    SYS_LOG1(SYSCALL_FILE, cpu, "utimensat dirfd=%d path=%X(%s) times=%X flags=%X", ARG1, ARG2, path.c_str(), ARG3, ARG4);
    U32 result = cpu->thread->process->utimesat(ARG1, path, ARG3, ARG4, false);
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_fallocate(CPU* cpu, U32 eipCount) {
    U64 offset = ARG3 | ((U64)ARG4 << 32);
    U64 len = ARG5 | ((U64)ARG6 << 32);
    SYS_LOG1(SYSCALL_FILE, cpu, "fallocate: fd=%d mode=%x offset=%lld len=%lld",
        ARG1, ARG2, (S64)offset, (S64)len);
    U32 result = cpu->thread->process->fallocate(ARG1, ARG2, (S64)offset, (S64)len);
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_timerfd_create(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_FILE, cpu, "timerfd_create clockid=%d flags=%X", ARG1, ARG2);
    U32 result = cpu->thread->process->timerfd_create(ARG1, ARG2);
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_timerfd_settime(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_FILE, cpu, "timerfd_settime fd=%d flags=%X newValue=%X oldValue=%x", ARG1, ARG2, ARG3, ARG4);
    U32 result = cpu->thread->process->timerfd_settime(ARG1, ARG2, ARG3, ARG4);
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_timerfd_gettime(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_FILE, cpu, "timerfd_settime fd=%d value=%x", ARG1, ARG2);
    U32 result = cpu->thread->process->timerfd_gettime(ARG1, ARG2);
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_utimensat_time64(CPU* cpu, U32 eipCount) {
    BString path = cpu->memory->readString(ARG2);
    SYS_LOG1(SYSCALL_FILE, cpu, "utimensat_time64 dirfd=%d path=%X(%s) times=%X flags=%X", ARG1, ARG2, path.c_str(), ARG3, ARG4);
    U32 result = cpu->thread->process->utimesat(ARG1, path, ARG3, ARG4, true);
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_signalfd4(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SIGNAL, cpu, "signalfd4 fd=%d mask=%X(0x%0.8X%0.8X) size=%d flags=%X", ARG1, ARG2, (ARG3>=8?cpu->memory->readd(ARG2+4):0), cpu->memory->readd(ARG2), ARG3, ARG4);
    U32 result = syscall_signalfd4(cpu->thread, ARG1, ARG2, ARG3, ARG4);
    SYS_LOG(SYSCALL_SIGNAL, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_eventfd2(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SIGNAL, cpu, "eventfd2 value=%d flags=%X", ARG1, ARG2);
    U32 result = syscall_eventfd2(cpu->thread, ARG1, ARG2);
    SYS_LOG(SYSCALL_SIGNAL, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_epoll_create1(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_PROCESS, cpu, "epoll_create1: falgs=%X", ARG1);
    U32 result = cpu->thread->process->epollcreate(0, ARG1);
    SYS_LOG(SYSCALL_PROCESS, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_pipe2(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SOCKET, cpu, "pipe2 fildes=%X", ARG1);
    U32 result = ksocketpair(cpu->thread, K_AF_UNIX, K_SOCK_STREAM, 0, ARG1, ARG2);
    SYS_LOG(SYSCALL_SOCKET, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_prlimit64(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SYSTEM, cpu, "prlimit64 pid=%d resource=%d newlimit=%X oldlimit=%X", ARG1, ARG2, ARG3, ARG4);
    U32 result = KSystem::prlimit64(cpu->thread, ARG1, ARG2, ARG3, ARG4);
    SYS_LOG(SYSCALL_SYSTEM, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_sendmmsg(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SOCKET, cpu, "sendmmsg fd=%d address=%X vlen=%d flags=%X", ARG1, ARG2, ARG3, ARG4);
    U32 result = ksendmmsg(cpu->thread, ARG1, ARG2, ARG3, ARG4);
    SYS_LOG(SYSCALL_SOCKET, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_renameat(CPU* cpu, U32 eipCount) {
    BString oldpath = cpu->memory->readString(ARG2);
    BString newpath = cpu->memory->readString(ARG4);
    SYS_LOG1(SYSCALL_FILE, cpu, "renameat olddirfd=%d oldpath=%X(%s) newdirfd=%d newpath=%X(%s)", ARG1, ARG2, oldpath.c_str(), ARG3, ARG4, newpath.c_str());
    U32 result = cpu->thread->process->renameat(ARG1, oldpath, ARG3, newpath);
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_getrandom(CPU* cpu, U32 eipCount) {
    static std::mt19937 gen{ std::random_device{}() };
    static std::uniform_int_distribution<size_t> dist{ 0, 255 };

    SYS_LOG1(SYSCALL_SYSTEM, cpu, "getrandom buf=%X buflen=%d flags=%X", ARG1, ARG2, ARG3);
    U32 buf = ARG1;
    U32 count = ARG2;
    for (U32 i=0;i<count;i++) {
        cpu->memory->writeb(buf+i, (U8)dist(gen));
    }
    SYS_LOG(SYSCALL_SYSTEM, cpu, " result=%d\n", count);
    return count;
}

static U32 syscall_memfd_create(CPU* cpu, U32 eipCount) {
    BString name = cpu->memory->readString(ARG1);
    SYS_LOG1(SYSCALL_FILE, cpu, "name=%X(%s) flags=%X", ARG1, name.c_str(), ARG2);
    U32 result = cpu->thread->process->memfd_create(name, ARG2);
    SYS_LOG(SYSCALL_FILE, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

U32 syscall_socket(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SOCKET, cpu, "socket domain=%d(%s) type=%d(%s) protocol=%d(%s)", ARG1, ARG1==K_AF_UNIX?"AF_UNIX":(ARG1==K_AF_INET)?"AF_INET":"", (ARG2 & 0xFF), (ARG2 & 0xFF)==K_SOCK_STREAM?"SOCK_STREAM":((ARG2 & 0xFF)==K_SOCK_DGRAM)?"AF_SOCK_DGRAM":"", ARG3, (ARG3 == 0)?"IPPROTO_IP":(ARG3==6)?"IPPROTO_TCP":(ARG3==17)?"IPPROTO_UDP":"");
    U32 result = ksocket(ARG1, ARG2 & 0xFF, ARG3);
    SYS_LOG(SYSCALL_SOCKET, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

U32 syscall_socketpair(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SOCKET, cpu, "socketpair af=%d(%s) type=%d(%s) socks=%X", ARG1, ARG1==K_AF_UNIX?"AF_UNIX":(ARG1==K_AF_INET)?"AF_INET":"", ARG2, ARG2==K_SOCK_STREAM?"SOCK_STREAM":(ARG2==K_SOCK_DGRAM)?"AF_SOCK_DGRAM":"", ARG4);
    U32 result = ksocketpair(cpu->thread, ARG1, ARG2, ARG3, ARG4, 0);
    SYS_LOG(SYSCALL_SOCKET, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

U32 syscall_bind(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SOCKET, cpu, "bind socket=%d address=%X(%s) len=%d", ARG1, ARG2, socketAddressName(cpu->memory, ARG2, ARG3).c_str(), ARG3);
    U32 result = kbind(cpu->thread, ARG1, ARG2, ARG3);
    SYS_LOG(SYSCALL_SOCKET, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

U32 syscall_connect(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SOCKET, cpu, "connect socket=%d address=%X(%s) len=%d", ARG1, ARG2, socketAddressName(cpu->memory, ARG2, ARG3).c_str(), ARG3);
    U32 result = kconnect(cpu->thread, ARG1, ARG2, ARG3);
    SYS_LOG(SYSCALL_SOCKET, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

U32 syscall_listen(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SOCKET, cpu, "listen socket=%d backlog=%d", ARG1, ARG2);
    U32 result = klisten(cpu->thread, ARG1, ARG2);
    SYS_LOG(SYSCALL_SOCKET, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

U32 syscall_accept4(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SOCKET, cpu, "accept4 socket=%d address=%X(%s) len=%d flags=%X", ARG1, ARG2, socketAddressName(cpu->memory, ARG2, ARG3).c_str(), ARG3, ARG4);
    U32 result = kaccept(cpu->thread, ARG1, ARG2, ARG3, ARG4);
    SYS_LOG(SYSCALL_SOCKET, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

U32 syscall_getsockopt(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SOCKET, cpu, "getsockopt socket=%d level=%d name=%d value=%d, len=%d", ARG1, ARG2, ARG3, ARG4, ARG5);
    U32 result = kgetsockopt(cpu->thread, ARG1, ARG2, ARG3, ARG4, ARG5);
    SYS_LOG(SYSCALL_SOCKET, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

U32 syscall_setsockopt(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SOCKET, cpu, "setsockopt socket=%d level=%d name=%d value=%d, len=%d", ARG1, ARG2, ARG3, ARG4, ARG5);
    U32 result = ksetsockopt(cpu->thread, ARG1, ARG2, ARG3, ARG4, ARG5);
    SYS_LOG(SYSCALL_SOCKET, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

U32 syscall_getsockname(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SOCKET, cpu, "getsockname socket=%d address=%X len=%d", ARG1, ARG2, ARG3);
    U32 result = kgetsockname(cpu->thread, ARG1, ARG2, ARG3);
    SYS_LOG(SYSCALL_SOCKET, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

U32 syscall_getpeername(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SOCKET, cpu, "getpeername socket=%d address=%X len=%d", ARG1, ARG2, ARG3);
    U32 result = kgetpeername(cpu->thread, ARG1, ARG2, ARG3);
    SYS_LOG(SYSCALL_SOCKET, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

U32 syscall_sendto(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SOCKET, cpu, "sendto socket=%d buffer=%X len=%d flags=%X dest=%s", ARG1, ARG2, ARG3, ARG4, socketAddressName(cpu->memory, ARG5, ARG6).c_str());
    U32 result = ksendto(cpu->thread, ARG1, ARG2, ARG3, ARG4, ARG5, ARG6);
    SYS_LOG(SYSCALL_SOCKET, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

U32 syscall_sendmsg(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SOCKET, cpu, "sendmsg socket=%d message=%X flags=%X", ARG1, ARG2, ARG3);
    U32 result = ksendmsg(cpu->thread, ARG1, ARG2, ARG3);
    SYS_LOG(SYSCALL_SOCKET, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

U32 syscall_recvfrom(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SOCKET, cpu, "recvfrom socket=%d buffer=%X len=%d flags=%X address=%s", ARG1, ARG2, ARG3, ARG4, socketAddressName(cpu->memory, ARG5, ARG6).c_str());
    U32 result = krecvfrom(cpu->thread, ARG1, ARG2, ARG3, ARG4, ARG5, ARG6);
    SYS_LOG(SYSCALL_SOCKET, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

U32 syscall_recvmsg(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SOCKET, cpu, "recvmsg socket=%d message=%X flags=%X", ARG1, ARG2, ARG3);
    U32 result = krecvmsg(cpu->thread, ARG1, ARG2, ARG3);
    SYS_LOG(SYSCALL_SOCKET, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

U32 syscall_shutdown(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SOCKET, cpu, "shutdown socket=%d how=%d", ARG1, ARG2);
    U32 result = kshutdown(cpu->thread, ARG1, ARG2);
    SYS_LOG(SYSCALL_SOCKET, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static U32 syscall_rt_sigtimedwait(CPU* cpu, U32 eipCount) {
    return cpu->thread->sigtimedwait(ARG1, ARG2, ARG3, ARG4, false);
}

U32 syscall_sigtimedwait_time64(CPU* cpu, U32 eipCount) {
    SYS_LOG1(SYSCALL_SOCKET, cpu, "sigtimedwait set=%x info=%x timeout=%x sizeofSet=%d", ARG1, ARG2, ARG3, ARG4);
    U32 result = cpu->thread->sigtimedwait(ARG1, ARG2, ARG3, ARG4, true);
    SYS_LOG(SYSCALL_SOCKET, cpu, " result=%d(0x%X)\n", result, result);
    return result;
}

static const SyscallFunc syscallFunc[] = {
    nullptr,                  // 0
    syscall_exit,       // 1 __NR_exit
    nullptr,                  // 2
    syscall_read,       // 3 __NR_read
    syscall_write,      // 4 __NR_write
    syscall_open,       // 5 __NR_open
    syscall_close,      // 6 __NR_close
    syscall_waitpid,    // 7 __NR_waitpid
    nullptr,                  // 8
    syscall_link,       // 9 __NR_link
    syscall_unlink,     // 10 __NR_unlink
    syscall_execve,     // 11 __NR_execve
    syscall_chdir,      // 12 __NR_chdir
    syscall_time,       // 13 __NR_time
    nullptr,                  // 14
    syscall_chmod,      // 15 __NR_chmod
    nullptr,                  // 16
    nullptr,                  // 17
    nullptr,                  // 18
    syscall_lseek,      // 19 __NR_lseek
    syscall_getpid,     // 20 __NR_getpid
    syscall_mount,            // 21
    nullptr,                  // 22
    nullptr,                  // 23
    syscall_getuid,     // 24 __NR_getuid
    nullptr,                  // 25
    syscall_ptrace,     // 26 __NR_ptrace
    syscall_alarm,      // 27 __NR_alarm
    nullptr,                  // 28
    nullptr,                  // 29
    syscall_utime,      // 30 __NR_utime
    nullptr,                  // 31
    nullptr,                  // 32
    syscall_access,     // 33 __NR_access
    nullptr,                  // 34
    nullptr,                  // 35
    syscall_sync,       // 36 __NR_sync
    syscall_kill,       // 37 __NR_kill
    syscall_rename,     // 38 __NR_rename
    syscall_mkdir,      // 39 __NR_mkdir
    syscall_rmdir,      // 40 __NR_rmdir
    syscall_dup,        // 41 __NR_dup
    syscall_pipe,       // 42 __NR_pipe
    syscall_times,      // 43 __NR_times
    nullptr,                  // 44
    syscall_brk,        // 45 __NR_brk
    nullptr,                  // 46
    syscall_getgid,     // 47 __NR_getgid
    nullptr,                  // 48
    syscall_geteuid,    // 49 __NR_geteuid
    syscall_getegid,    // 50 __NR_getegid
    nullptr,                  // 51
    nullptr,                  // 52
    nullptr,                  // 53
    syscall_ioctl,            // 54 __NR_ioctl
    syscall_fcntl,            // 55
    nullptr,                  // 56
    syscall_setpgid,          // 57 __NR_setpgid
    nullptr,                  // 58
    nullptr,                  // 59
    syscall_umask,      // 60 __NR_umask
    nullptr,                  // 61
    nullptr,                  // 62
    syscall_dup2,       // 63 __NR_dup2
    syscall_getppid,    // 64 __NR_getppid
    syscall_getpgrp,    // 65 __NR_getpgrp
    syscall_setsid,     // 66 __NR_setsid
    nullptr,                  // 67
    nullptr,                  // 68
    nullptr,                  // 69
    nullptr,                  // 70
    nullptr,                  // 71
    nullptr,                  // 72
    nullptr,                  // 73
    nullptr,                  // 74
    syscall_setrlimit,  // 75 __NR_setrlimit 
    nullptr,                  // 76
    syscall_getrusuage, // 77 __NR_getrusage
    syscall_gettimeofday,// 78__NR_gettimeofday
    nullptr,                  // 79
    nullptr,                  // 80
    nullptr,                  // 81
    nullptr,                  // 82
    syscall_symlink,    // 83 __NR_symlink
    nullptr,                  // 84
    syscall_readlink,   // 85 __NR_readlink
    nullptr,                  // 86
    nullptr,                  // 87
    nullptr,                  // 88
    nullptr,                  // 89
    syscall_mmap64,     // 90 __NR_mmap
    syscall_unmap,      // 91 __NR_munmap
    nullptr,                  // 92
    syscall_ftruncate,  // 93 __NR_ftruncate
    syscall_fchmod,     // 94 __NR_fchmod
    nullptr,                  // 95
    nullptr,                  // 96
    syscall_setpriority,// 97 __NR_setpriority
    nullptr,                  // 98
    syscall_statfs,     // 99 __NR_statfs
    nullptr,                  // 100
    syscall_ioperm,     // 101 __NR_ioperm
    syscall_socketcall, // 102 __NR_socketcall
    nullptr,                  // 103
    syscall_setitimer,  // 104 __NR_setitimer 
    nullptr,                  // 105
    nullptr,                  // 106
    nullptr,                  // 107
    nullptr,                  // 108
    nullptr,                  // 109
    syscall_iopl,       // 110 __NR_iopl
    nullptr,                  // 111
    nullptr,                  // 112
    nullptr,                  // 113
    syscall_wait4,      // 114 __NR_wait4
    nullptr,                  // 115
    syscall_sysinfo,    // 116 __NR_sysinfo
    syscall_ipc,        // 117 __NR_ipc
    syscall_fsync,      // 118 __NR_fsync
    syscall_sigreturn,  // 119 __NR_sigreturn
    syscall_clone,      // 120 __NR_clone
    nullptr,                  // 121
    syscall_uname,      // 122 __NR_uname
    syscall_modify_ldt, // 123 __NR_modify_ldt
    nullptr,                  // 124
    syscall_mprotect,   // 125 __NR_mprotect
    nullptr,                  // 126
    nullptr,                  // 127
    nullptr,                  // 128
    nullptr,                  // 129
    nullptr,                  // 130
    nullptr,                  // 131
    syscall_getpgid,    // 132 __NR_getpgid
    syscall_fchdir,     // 133 __NR_fchdir
    nullptr,                  // 134
    nullptr,                  // 135
    nullptr,                  // 136
    nullptr,                  // 137
    nullptr,                  // 138
    nullptr,                  // 139
    syscall_llseek,     // 140 __NR__llseek
    syscall_getdents,   // 141 __NR_getdents
    syscall_newselect,  // 142 __NR_newselect
    syscall_flock,      // 143 __NR_flock
    syscall_msync,      // 144 __NR_msync
    nullptr,                  // 145
    syscall_writev,     // 146  __NR_writev
    nullptr,                  // 147
    syscall_fdatasync,  // 148 __NR_fdatasync
    nullptr,                  // 149
    syscall_mlock,      // 150 __NR_mlock
    syscall_munlock,    // 151 __NR_munlock
    nullptr,                  // 152
    nullptr,                  // 153
    nullptr,                  // 154
    syscall_sched_getparam, // 155 __NR_sched_getparam
    nullptr,                  // 156
    syscall_sched_getscheduler, // 157 __NR_sched_getscheduler
    syscall_sched_yield,// 158 __NR_sched_yield
    syscall_sched_get_priority_max, // 159 __NR_sched_get_priority_max
    syscall_sched_get_priority_min, // 160 __NR_sched_get_priority_min
    nullptr,                  // 161
    syscall_nanosleep,  // 162 __NR_nanosleep
    syscall_mremap,     // 163 __NR_mremap
    nullptr,                  // 164
    nullptr,                  // 165
    syscall_vm86,       // 166 __NR_vm86
    nullptr,                  // 167
    syscall_poll,       // 168 __NR_poll
    nullptr,                  // 169
    nullptr,                  // 170
    nullptr,                  // 171
    syscall_prctl,      // 172 __NR_prctl
    nullptr,                  // 173
    syscall_rt_sigaction,// 174 __NR_rt_sigaction
    syscall_rt_sigprocmask, // 175 __NR_rt_sigprocmask
    nullptr,                  // 176
    syscall_rt_sigtimedwait, // 177 __NR_rt_sigtimedwait
    syscall_rt_sigqueueinfo, // 178 __NR_rt_sigqueueinfo
    syscall_rt_sigsuspend, // 179 __NR_rt_sigsuspend
    syscall_pread64,    // 180 __NR_pread64
    syscall_pwrite64,   // 181 __NR_pwrite64
    nullptr,                  // 182
    syscall_getcwd,     // 183 __NR_getcwd
    nullptr,                  // 184
    nullptr,                  // 185
    syscall_sigaltstack,// 186 __NR_sigaltstack
    nullptr,                  // 187
    nullptr,                  // 188
    nullptr,                  // 189
    syscall_vfork,      // 190 __NR_vfork
    syscall_ugetrlimit, // 191 __NR_ugetrlimit
    syscall_mmap2,      // 192 __NR_mmap2
    nullptr,                  // 193
    syscall_ftruncate64,// 194 __NR_ftruncate64
    syscall_stat64,     // 195 __NR_stat64
    syscall_lstat64,    // 196 __NR_lstat64
    syscall_fstat64,    // 197 __NR_fstat64
    syscall_lchown32,   // 198 __NR_lchown32
    syscall_getuid32,   // 199 __NR_getuid32
    syscall_getgid32,   // 200 __NR_getgid32
    syscall_geteuid32,  // 201 __NR_geteuid32
    syscall_getegid32,  // 202 __NR_getegid32
    nullptr,                  // 203
    nullptr,                  // 204
    syscall_getgroups32,// 205 __NR_getgroups32
    syscall_setgroups32,// 206 __NR_setgroups32
    syscall_fchown32,   // 207 __NR_fchown32
    syscall_setresuid32,// 208 __NR_setresuid32
    syscall_getresuid32,// 209 __NR_getresuid32
    syscall_setresgid32,// 210 __NR_setresgid32
    syscall_getresgid32,// 211 __NR_getresgid32
    syscall_chown32,    // 212 __NR_chown32
    syscall_setuid32,   // 213 __NR_setuid32
    syscall_setgid32,   // 214 __NR_setgid32
    nullptr,                  // 215
    nullptr,                  // 216
    nullptr,                  // 217
    syscall_mincore,    // 218 __NR_mincore
    syscall_madvise,    // 219 __NR_madvise
    syscall_getdents64, // 220 __NR_getdents64
    syscall_fcntl64,    // 221 __NR_fcntl64
    nullptr,                  // 222
    nullptr,                  // 223
    syscall_gettid,     // 224 __NR_gettid
    nullptr,                  // 225
    nullptr,                  // 226
    nullptr,                  // 227
    syscall_fsetxattr,  // 228 __NR_fsetxattr
    syscall_getxattr,   // 229
    syscall_lgetxattr,  // 230
    syscall_fgetxattr,  // 231 __NR_fgetxattr
    nullptr,                  // 232
    nullptr,                  // 233
    syscall_flistxattr, // 234 __NR_flistxattr
    nullptr,                  // 235
    nullptr,                  // 236
    syscall_fremovexattr,     // 237
    nullptr,                  // 238 __NR_tkill
    syscall_sendfile64,       // 239
    syscall_futex,      // 240 __NR_futex
    syscall_sched_setaffinity, // 241 __NR_sched_setaffinity
    syscall_sched_getaffinity, // 242 __NR_sched_getaffinity
    syscall_set_thread_area, // 243 __NR_set_thread_area
    nullptr,                  // 244
    nullptr,                  // 245
    nullptr,                  // 246
    nullptr,                  // 247
    nullptr,                  // 248
    nullptr,                  // 249
    nullptr,                  // 250
    nullptr,                  // 251
    syscall_exit_group, // 252 __NR_exit_group
    nullptr,                  // 253
    syscall_epoll_create, // 254 __NR_epoll_create
    syscall_epoll_ctl,  // 255 __NR_epoll_ctl
    syscall_epoll_wait, // 256 __NR_epoll_wait
    nullptr,                  // 257
    syscall_set_tid_address, // 258 __NR_set_tid_address
    nullptr,                  // 259
    nullptr,                  // 260
    nullptr,                  // 261
    nullptr,                  // 262
    nullptr,                  // 263
    nullptr,                  // 264
    syscall_clock_gettime, // 265 __NR_clock_gettime
    syscall_clock_getres, // 266 __NR_clock_getres
    syscall_clock_nanosleep, // 267 __NR_clock_nanosleep
    syscall_statfs64,   // 268 __NR_statfs64
    syscall_fstatfs64,  // 269 __NR_fstatfs64
    syscall_tgkill,     // 270 __NR_tgkill
    syscall_utimes,     // 271 __NR_utimes
    syscall_fadvise64,  // 272 __NR_fadvise64
    nullptr,                  // 273
    nullptr,                  // 274
    nullptr,                  // 275
    nullptr,                  // 276
    nullptr,                  // 277
    nullptr,                  // 278
    nullptr,                  // 279
    nullptr,                  // 280
    nullptr,                  // 281
    nullptr,                  // 282
    nullptr,                  // 283
    nullptr,                  // 284
    nullptr,                  // 285
    nullptr,                  // 286
    nullptr,                  // 287
    nullptr,                  // 288
    nullptr,                  // 289
    nullptr,                  // 290
    syscall_inotify_init,// 291 __NR_inotify_init
    syscall_inotify_add_watch, // 292 __NR_inotify_add_watch
    syscall_inotify_rm_watch,  // 293 __NR_inotify_rm_watch
    nullptr,                  // 294
    syscall_openat,     // 295 __NR_openat
    syscall_mkdirat,    // 296 __NR_mkdirat
    nullptr,                  // 297
    syscall_fchownat,   // 298 __NR_fchownat
    nullptr,                  // 299
    syscall_fstatat64,  // 300 __NR_fstatat64
    syscall_unlinkat,   // 301 __NR_unlinkat
    syscall_renameat,   // 302
    nullptr,                  // 303
    syscall_symlinkat,  // 304 __NR_symlinkat
    syscall_readlinkat, // 305 __NR_readlinkat
    syscall_fchmodat,   // 306 __NR_fchmodat
    syscall_faccessat,  // 307 __NR_faccessat
    syscall_pselect6,   // 308 __NR_pselect6
    nullptr,                  // 309
    nullptr,                  // 310
    syscall_set_robust_list, // 311 __NR_set_robust_list
    nullptr,                  // 312
    nullptr,                  // 313
    syscall_sync_file_range, // 314 __NR_sync_file_range
    nullptr,                  // 315
    nullptr,                  // 316
    nullptr,                  // 317
    nullptr,                  // 318 __NR_getcpu
    nullptr,                  // 319
    syscall_utimensat,  // 320 __NR_utimensat
    nullptr,                  // 321
    syscall_timerfd_create,   // 322
    nullptr,                  // 323 
    syscall_fallocate,        // 324 __NR_fallocate
    syscall_timerfd_settime,  // 325
    syscall_timerfd_gettime,  // 326
    syscall_signalfd4,  // 327 __NR_signalfd4
    syscall_eventfd2,   // 328 __NR_eventfd2
    syscall_epoll_create1, // 329 __NR_epoll_create1
    nullptr,                  // 330
    syscall_pipe2,      // 331 __NR_pipe2
    nullptr,                  // 332
    nullptr,                  // 333
    nullptr,                  // 334
    syscall_rt_tgsigqueueinfo, // 335 __NR_rt_tgsigqueueinfo
    nullptr,                  // 336
    nullptr,                  // 337
    nullptr,                  // 338
    nullptr,                  // 339
    syscall_prlimit64,  // 340 __NR_prlimit64
    nullptr,                  // 341 __NR_name_to_handle_at
    nullptr,                  // 342 __NR_open_by_handle_at
    nullptr,                  // 343
    nullptr,                  // 344
    syscall_sendmmsg,   // 345 __NR_sendmmsg
    nullptr,                  // 346
    syscall_process_vm_readv, // 347 __NR_process_vm_readv
    syscall_process_vm_writev, // 348 __NR_process_vm_writev
    nullptr,                  // 349
    nullptr,                  // 350
    nullptr,                  // 351
    nullptr,                  // 352
    syscall_renameat,   // 353 __NR_renameat2
    nullptr,                  // 354
    syscall_getrandom,  // 355 __NR_getrandom
    syscall_memfd_create,// 356 __NR_memfd_create
    nullptr,                  // 357 __NR_bpf
    nullptr,                  // 358 __NR_execveat
    syscall_socket,     // 359 __NR_socket
    syscall_socketpair, // 360 __NR_socketpair
    syscall_bind,       // 361 __NR_bind
    syscall_connect,    // 362 __NR_connect
    syscall_listen,     // 363 __NR_listen
    syscall_accept4,    // 364 __NR_accept4
    syscall_getsockopt, // 365 __NR_getsockopt
    syscall_setsockopt, // 366 __NR_setsockopt
    syscall_getsockname,// 367 __NR_getsockname
    syscall_getpeername,// 368 __NR_getpeername
    syscall_sendto,     // 369 __NR_sendto
    syscall_sendmsg,    // 370 __NR_sendmsg
    syscall_recvfrom,   // 371 __NR_recvfrom
    syscall_recvmsg,    // 372 __NR_recvmsg
    syscall_shutdown,   // 373 __NR_shutdown
    nullptr,                  // __NR_userfaultfd 374
    nullptr,                  // 375
    nullptr,                  // 376
    nullptr,                  // 377
    nullptr,                  // 378
    nullptr,                  // 379
    nullptr,                  // 380
    nullptr,                  // 381
    nullptr,                  // 382
    syscall_statx,            // 383 __NR_statx
    nullptr,                  // 384
    nullptr,                  // 385
    syscall_rseq,             // 386 __NR_rseq
    nullptr,                  // 387
    nullptr,                  // 388
    nullptr,                  // 389
    nullptr,                  // 390
    nullptr,                  // 391
    nullptr,                  // 392
    nullptr,                  // 393
    nullptr,                  // 394
    syscall_shmget,           // 395
    syscall_shmctl,           // 396
    syscall_shmat,            // 397
    nullptr,                  // 398
    nullptr,                  // 399
    nullptr,                  // 400
    nullptr,                  // 401
    nullptr,                  // 402
    syscall_clock_gettime64,     // 403
    nullptr,                  // 404
    nullptr,                  // 405
    syscall_clock_getres_time64,   // 406
    syscall_clock_nanosleep_time64, // 407
    nullptr,                  // 408
    nullptr,                  // 409
    nullptr,                  // 410
    nullptr,                  // 411
    syscall_utimensat_time64, // 412
    syscall_pselect6_time64,  // 413
    nullptr,                  // 414
    nullptr,                  // 415
    nullptr,                  // 416
    nullptr,                  // 417
    nullptr,                  // 418
    nullptr,                  // 419
    nullptr,                  // 420
    syscall_sigtimedwait_time64,   // 421
    syscall_futex_time64,     // 422
    nullptr,                  // 423
    nullptr,                  // 424
    nullptr,                  // 425
    nullptr,                  // 426
    nullptr,                  // 427
    nullptr,                  // 428
    nullptr,                  // 429
    nullptr,                  // 430
    nullptr,                  // 431
    nullptr,                  // 432
    nullptr,                  // 433
    nullptr,                  // 434
    syscall_clone3,           // 435 __NR_clone3
    nullptr,                  // 436
    nullptr,                  // 437
    nullptr,                  // 438
    syscall_faccessat2        // 439 __NR_faccessat2
};

#ifndef BOXEDWINE_MULTI_THREADED
extern S32 contextTime; // about the # instruction per 10 ms
#endif
void ksyscall(CPU* cpu, U32 eipCount) {
    U32 result = -K_ENOSYS;
#ifdef BOXEDWINE_MULTI_THREADED 
    U32 syscallNo = EAX;
#endif
    if (cpu->thread->terminating) {
        terminateCurrentThread(cpu->thread); // there is a race condition, just signal it again
		return;
    }
    if (cpu->thread->pendingSignals) {
        // I know this is a nested if statement, but it makes setting a break point easier
        if (cpu->thread->runSignals()) {
            cpu->nextOp = cpu->getNextOp();
            return;
        }
    }
    if (EAX>439) {
        result = -K_ENOSYS;
        kdebug("no syscall for %d", EAX);
    } else if (!syscallFunc[EAX]) {
        result = -K_ENOSYS;
        kdebug("no syscall for %d", EAX);
    } else {
        if (EAX != 78 && EAX != 265 && EAX != 403) {
            // any syscall other than gettimeofday/clock_gettime/clock_gettime64 ends a clock-spin run
            cpu->thread->clockSpin.count = 0;
        }
#ifndef BOXEDWINE_MULTI_THREADED
        U64 startTime = KSystem::getMicroCounter();
#elif defined(__EMSCRIPTEN__)
        const bool resumeSlice = cpu->thread->endCpuSlice();
#endif
        result = syscallFunc[EAX](cpu, eipCount);
#ifndef BOXEDWINE_MULTI_THREADED
        U64 diff = KSystem::getMicroCounter()-startTime;
        sysCallTime+=diff;  
        cpu->blockInstructionCount+=(U32)(contextTime*diff/10000);
#elif defined(__EMSCRIPTEN__)
        if (resumeSlice) {
            cpu->thread->beginCpuSlice();
        }
#endif
    }    
#ifdef BOXEDWINE_MULTI_THREADED
    if (!cpu->thread->terminating && cpu->thread->startSignal) {
        cpu->thread->startSignal = false;
        result = -K_CONTINUE;
        // I saw this once with multi-thread normal cpu core and firefight, it was from syscall 4 (write)
        klog_fmt("syscall %d was not interrupted correctly by signal", syscallNo);
    }
#endif
    if (result==(U32)(-K_CONTINUE)) {

    } else if (result==(U32)(-K_WAIT)) {
        		
    } else {
        EAX = result;
        cpu->eip.u32+=eipCount;
    }
}

