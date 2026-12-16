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

#include "ksignal.h"
#include "kscheduler.h"

void KSigAction::writeSigAction(KMemory* memory, U32 address, U32 sigsetSize) {
    memory->writed(address, this->handlerAndSigAction);
    memory->writed(address + 4, this->flags);
    memory->writed(address + 8, this->restorer);
    if (sigsetSize==4)
        memory->writed(address + 12, (U32)this->mask);
    else if (sigsetSize==8)
        memory->writeq(address + 12, this->mask);
    else
        klog_fmt("writeSigAction: can't handle sigsetSize=%d", sigsetSize);
}

void KSigAction::readSigAction(KMemory* memory, U32 address, U32 sigsetSize) {
    this->handlerAndSigAction = memory->readd(address);
    this->flags = memory->readd(address + 4);
    this->restorer = memory->readd(address + 8);
    if (sigsetSize==4)
        this->mask = memory->readd(address + 12);
    else if (sigsetSize==8)
        this->mask = memory->readq(address + 12);
    else
        klog_fmt("readSigAction: can't handle sigsetSize=%d", sigsetSize);
}

void KSignal::setBlocking(bool blocking) {
    this->blocking = blocking;
}

bool KSignal::isBlocking() {
    return this->blocking;
}

void KSignal::setAsync(bool isAsync) {
    if (isAsync)
        kpanic("KSignal::setAsync not implemented yet");
}

bool KSignal::isAsync() {
    return false;
}

KFileLock* KSignal::getLock(KFileLock* lock) {
    kdebug("KSignal::getLock not implemented yet");
    return nullptr;
}

U32 KSignal::setLock(KFileLock* lock, bool wait) {
    kdebug("KSignal::setLock not implemented yet");
    return -1;
}

bool KSignal::isOpen() {
    return true;
}

void KSignal::waitForEvents(BOXEDWINE_CONDITION& parentCondition, U32 events) {
    if (events & K_POLLIN) {
        BOXEDWINE_CONDITION_ADD_PARENT(this->lockCond, parentCondition);
    } else {
        BOXEDWINE_CONDITION_REMOVE_PARENT(this->lockCond, parentCondition);
    }
    if (events & K_POLLOUT) {
        kpanic("waiting on a signal not implemented yet");
    }
}

bool KSignal::isReadReady() {
    KThread* thread = KThread::currentThread();
    if ((thread->process->pendingSignals & this->mask) || (thread->pendingSignals & this->mask))
        return true;
    return false;
}

bool KSignal::isWriteReady() {
    kpanic("KSignal::isWriteReady not implemented yet");
    return false;
}

U32 KSignal::writeNative(U8* buffer, U32 len) {
    kpanic("KSignal::writeNative not implemented yet");
    return 0;
}

// Fills a 128-byte struct signalfd_siginfo from a signal's siginfo words.
static void writeSignal(U8* buffer, const U32* info) {
    U32* b = (U32*)buffer;
    memset(buffer, 0, 128);
    U32 signal = info[0];
    S32 code = (S32)info[2];
    b[0] = signal;
    b[1] = info[1]; // ssi_errno;    /* Error number (unused) */
    b[2] = info[2]; // ssi_code;     /* Signal code */
    b[3] = info[3]; // ssi_pid
    b[4] = info[4]; // ssi_uid
    b[5] = 0; // ssi_fd;       /* File descriptor (SIGIO) */
    b[6] = 0; // ssi_tid;      /* Kernel timer ID (POSIX timers)
    b[7] = 0; // ssi_band;     /* Band event (SIGIO) */
    b[8] = 0; // ssi_overrun;  /* POSIX timer overrun count */
    b[9] = 0; // ssi_trapno;   /* Trap number that caused signal */
    b[10] = 0; // ssi_status;   /* Exit status or signal (SIGCHLD) */    
    b[11] = 0; // ssi_int;      /* Integer sent by sigqueue(3) */
    b[12] = 0; // ssi_ptr;      /* Pointer sent by sigqueue(3) */
    b[13] = 0; 
    b[14] = 0; // ssi_utime;    /* User CPU time consumed (SIGCHLD) */
    b[15] = 0;
    b[16] = 0; // ssi_stime;    /* System CPU time consumed (SIGCHLD) */
    b[17] = 0;
    b[18] = 0; // ssi_addr;     /* Address that generated signal (for hardware-generated signals) */
    b[19] = 0;
    b[20] = 0; // ssi_addr_lsb; /* Least significant bit of address (SIGBUS; since Linux 2.6.37)

    // The siginfo union is selected by the sender's code. sigqueue may
    // send SIGCHLD or SIGIO without a child status or a poll event.
    if (code < 0 && code != K_SI_TKILL) {
        b[11] = info[5];
        b[12] = info[5];
    } else if (code > 0 && code != K_SI_KERNEL && signal == K_SIGCHLD) {
        b[10] = info[5];
    } else if (code > 0 && code != K_SI_KERNEL && signal == K_SIGIO) {
        b[3] = 0;
        b[4] = 0;
        b[5] = info[4];
        b[7] = info[3];
    }
}

U32 KSignal::readNative(U8* buffer, U32 len) {
    if (len<128) {
        return -K_EINVAL; // :TODO: couldn't not find documentation on what is returned
    }
    KThread* thread = KThread::currentThread();
    while (true) {
        U32 result = 0;
        // One record per pending instance, the thread's signals first.
        while (len >= 128) {
            U32 info[K_SIG_INFO_SIZE];
            if (!thread->takePendingSignal(this->mask, info)) {
                break;
            }
            writeSignal(buffer, info);
            result += 128;
            len -= 128;
            buffer += 128;
        }
        if (result) {
            return result;
        }
        if (!this->blocking) {
            break;
        }
        {
            BOXEDWINE_CRITICAL_SECTION_WITH_CONDITION(this->lockCond);
            BOXEDWINE_CONDITION_WAIT(this->lockCond);
        }

#ifdef BOXEDWINE_MULTI_THREADED
		if (KThread::currentThread()->terminating) {
			return -K_EINTR;
		}
        if (KThread::currentThread()->startSignal) {
            KThread::currentThread()->startSignal = false;
            return -K_CONTINUE;
        }
#endif
    }
    return 0;
}

U32 KSignal::stat(KProcess* process, U32 address, bool is64) {
    kpanic("KSignal::stat not implemented yet");
    return 0;
}

U32 KSignal::map(KThread* thread, U32 address, U32 len, S32 prot, S32 flags, U64 off) {
    return 0;
}

bool KSignal::canMap() {
    return false;
}

BString KSignal::selfFd() {
    return B("anon_inode:[signal]");
}

S64 KSignal::seek(S64 pos) {
    return -K_ESPIPE; // :TODO: is this right?
}

S64 KSignal::getPos() {
    return 0;
}

U32 KSignal::ioctl(KThread* thread, U32 request) {
    return -K_ENOTTY;
}

bool KSignal::supportsLocks() {
    return false;
}

S64 KSignal::length() {
    return -1;
}

U32 syscall_signalfd4(KThread* thread, S32 fildes, U32 mask, U32 maskSize, U32 flags) {
    KFileDescriptorPtr fd;
    KMemory* memory = thread->memory;

    if (fildes>=0) {
        fd = thread->process->getFileDescriptor(fildes);
        if (!fd)
            return -K_EBADF;
        if (fd->kobject->type!=KTYPE_SIGNAL)
            return -K_EINVAL;
    } else {
        std::shared_ptr<KSignal> o = std::make_shared<KSignal>();
        fd =  thread->process->allocFileDescriptor(o, K_O_RDONLY, 0, -1, 0);
    }    
    if (flags & K_O_CLOEXEC) {
        fd->descriptorFlags|=FD_CLOEXEC;
    }
    if (flags & K_O_NONBLOCK) {
        fd->accessFlags |= K_O_NONBLOCK;
    }
    std::shared_ptr<KSignal> s = std::dynamic_pointer_cast<KSignal>(fd->kobject);
    if (maskSize==4) {
        s->mask = memory->readd(mask);
    } else if (maskSize==8) {
        s->mask = memory->readq(mask);
    } else {
        kpanic_fmt("syscall_signalfd4 unknown mask size: %d", maskSize);
    }
    s->blocking = (fd->accessFlags & K_O_NONBLOCK) == 0;
    return fd->handle;
}
