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

#ifndef __KSIGNALQUEUE_H__
#define __KSIGNALQUEUE_H__

#include <algorithm>
#include <atomic>
#include <cstring>
#include <deque>

// The siginfo words kept for a signal: si_signo, si_errno, si_code, then the
// start of the union (sender pid/uid and si_value, child pid/uid/status,
// SIGIO band/fd, fault address).
#define K_SIG_INFO_SIZE 10

#define K_SIGRTMIN 32
#define K_SI_QUEUE (-1)
#define K_SI_TKILL (-6)

// Linux limits queued signals per user (RLIMIT_SIGPENDING); a limit per
// queue is close enough.
#define K_MAX_QUEUED_SIGNALS 1024

// Fills info for a signal sent by the calling thread: the sender's pid and
// uid, or zeros when no guest thread is running.
void kSignalInfoFromCaller(U32* info, U32 signal, S32 code);

// The pending signals of a thread or a process, each with its siginfo.
// The owner keeps the pending bitmask (bit n-1 for signal n) in its own
// field so that hot paths can test it cheaply; every call passes it in and
// must hold the owner's pendingSignalsMutex.
class KSignalQueue {
public:
    // A standard signal that is already pending keeps its first siginfo, as
    // on Linux. Each real-time signal is queued separately. Returns false
    // when a real-time signal does not fit.
    bool add(std::atomic<U64>& pending, U32 signal, const U32* info) {
        U64 bit = 1ULL << (signal - 1);
        if (signal < K_SIGRTMIN && (pending & bit)) {
            return true;
        }
        if (!(pending & bit)) {
            // The bit was cleared without take() (a test resetting the mask):
            // any entries left for this signal are stale.
            entries.erase(std::remove_if(entries.begin(), entries.end(), [signal](const Entry& entry) { return entry.info[0] == signal; }), entries.end());
        }
        if (entries.size() >= K_MAX_QUEUED_SIGNALS) {
            if (signal >= K_SIGRTMIN) {
                return false;
            }
            // Linux still makes a standard signal pending, without its siginfo.
            pending |= bit;
            return true;
        }
        Entry entry;
        memcpy(entry.info, info, sizeof(entry.info));
        entry.info[0] = signal;
        entries.push_back(entry);
        pending |= bit;
        return true;
    }

    // Removes the oldest pending instance of signal and writes its siginfo,
    // or a kernel siginfo if the signal has none. Clears the pending bit once
    // no instance remains. Returns false if the signal was not pending.
    bool take(std::atomic<U64>& pending, U32 signal, U32* info) {
        U64 bit = 1ULL << (signal - 1);
        auto matches = [signal](const Entry& entry) { return entry.info[0] == signal; };
        auto it = std::find_if(entries.begin(), entries.end(), matches);
        bool found = it != entries.end() || (pending & bit) != 0;
        if (it != entries.end()) {
            memcpy(info, it->info, sizeof(it->info));
            entries.erase(it);
        } else {
            memset(info, 0, K_SIG_INFO_SIZE * sizeof(U32));
            info[0] = signal;
            info[2] = 128; // SI_KERNEL
        }
        if (std::none_of(entries.begin(), entries.end(), matches)) {
            pending &= ~bit;
        }
        return found;
    }

    // Copies the siginfo of the oldest queued instance of signal without
    // removing it. Returns false if none is queued.
    bool peek(U32 signal, U32* info) const {
        for (const Entry& entry : entries) {
            if (entry.info[0] == signal) {
                memcpy(info, entry.info, sizeof(entry.info));
                return true;
            }
        }
        return false;
    }

    // Number of queued instances of signal (for tests and diagnostics).
    U32 count(U32 signal) const {
        return (U32)std::count_if(entries.begin(), entries.end(), [signal](const Entry& entry) { return entry.info[0] == signal; });
    }

private:
    struct Entry {
        U32 info[K_SIG_INFO_SIZE];
    };
    std::deque<Entry> entries;
};

#endif
