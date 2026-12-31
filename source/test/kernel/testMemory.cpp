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
#include "kevent.h"
#include "devjoystick.h"
#include "kstat.h"
#include "../../io/fsvirtualnode.h"
#include "ksignal.h"
#include "../../emulation/softmmu/kmemory_soft.h"
#include <cstdlib>
#ifdef BOXEDWINE_MULTI_THREADED
#include <atomic>
#include <thread>
#endif

void testJoystickReportReads() {
    auto node = std::make_shared<FsVirtualNode>(1, 0, B("/dev/input/boxedwine-v1"), openDevJoystick,
        K__S_IREAD | K__S_IFCHR, nullptr);
    FsOpenNodePtr first(node->open(K_O_RDONLY));
    JoystickReport state = {}, record = {};
    state.slot = 1;
    state.instance = 42;
    state.axes[0] = -12345;
    state.buttons = 0x80000001;
    publishJoystick(state);
    FsOpenNodePtr second(node->open(K_O_RDONLY));
    if (!first || !second || !first->isReadReady() || !second->isReadReady()) {
        testFail("joystick snapshot missing on existing or newly opened handle");
    } else {
        U8* bytes = (U8*)&record;
        JoystickReport initial = {};
        if (first->readNative(bytes, 13) != 13 || second->readNative((U8*)&initial, sizeof(initial)) != sizeof(initial) ||
            memcmp(&initial, &state, sizeof(initial)) || second->isReadReady()) {
            testFail("joystick readers did not have independent queues");
        }
        second.reset();
        JoystickReport update = state;
        for (int i = 0; i < 150; ++i) {
            update.axes[0] = (S16)i;
            publishJoystick(update);
        }
        if (first->readNative(bytes + 13, sizeof(record) - 13) != sizeof(record) - 13 ||
            memcmp(&record, &state, sizeof(record))) {
            testFail("joystick overflow corrupted a partial read");
        }
        int count = 0;
        while (first->isReadReady() && ++count <= 128) first->readNative(bytes, sizeof(record));
        if (count > 128 || memcmp(&record, &update, sizeof(record)) ||
            first->readNative(bytes, sizeof(record)) != (U32)-K_EWOULDBLOCK) {
            testFail("joystick overflow did not recover the current position");
        }
    }
    state.instance = 0;
    publishJoystick(state);
    FsOpenNodePtr after(node->open(K_O_RDONLY));
    if (!after || after->isReadReady() || !first ||
        first->readNative((U8*)&record, sizeof(record)) != sizeof(record) || record.instance || record.slot != 1) {
        testFail("joystick disconnect was lost or replayed to a new reader");
    }
}

void testEventWriteAcceptsReadOnlySource() {
    auto& context = testContext();
    constexpr U32 address = 0x22400000;
    if (context.memory->mmap(context.thread, address, K_PAGE_SIZE,
        K_PROT_READ | K_PROT_WRITE, K_MAP_PRIVATE | K_MAP_ANONYMOUS | K_MAP_FIXED,
        -1, 0) != address) {
        testFail("eventfd source mapping failed");
        return;
    }
    context.memory->writeq(address, 3);
    if (context.memory->mprotect(context.thread, address, K_PAGE_SIZE, K_PROT_READ)) {
        testFail("eventfd source protection failed");
    } else {
        KEvent event;
        if (event.write(context.thread, address, 8) != 8 || event.counter != 3) {
            testFail("eventfd write rejected or changed a read-only source");
        }
    }
    context.memory->unmap(address, K_PAGE_SIZE);
}

void testEventReadPreservesPrivateClone() {
    auto& context = testContext();
    constexpr U32 address = 0x22400000;
    constexpr U64 initial = 0x1122334455667788ULL;
    if (context.memory->mmap(context.thread, address, K_PAGE_SIZE,
        K_PROT_READ | K_PROT_WRITE, K_MAP_PRIVATE | K_MAP_ANONYMOUS | K_MAP_FIXED,
        -1, 0) != address) {
        testFail("eventfd destination mapping failed");
        return;
    }
    context.memory->writeq(address, initial);
    KProcessPtr child = KProcess::create();
    child->memory = KMemory::create(child.get());
    child->memory->clone(context.memory, false);
    KThread* childThread = child->createThread();
    KEvent event;
    event.counter = 7;
    if (event.read(context.thread, address, 8) != 8 ||
        context.memory->readq(address) != 7 || event.counter != 0) {
        testFail("eventfd read did not write the expected counter");
    }
    {
        ChangeThread current(childThread);
        if (child->memory->readq(address) != initial) {
            testFail("eventfd read changed another process's private mapping");
        }
    }
    if (KSystem::getProcess(child->id)) KSystem::eraseProcess(child->id);
    child.reset();
    KThread::setCurrentThread(context.thread);
    context.memory->unmap(address, K_PAGE_SIZE);
}

void testMemoryCompareAcceptsReadOnlyPages() {
    auto& context = testContext();
    constexpr U32 address = 0x22400000;
    const U64 expected[] = {0x1122334455667788ULL, 0x8877665544332211ULL};
    const U32 start = address + K_PAGE_SIZE - 8;
    if (context.memory->mmap(context.thread, address, 2 * K_PAGE_SIZE,
        K_PROT_READ | K_PROT_WRITE, K_MAP_PRIVATE | K_MAP_ANONYMOUS | K_MAP_FIXED,
        -1, 0) != address) {
        testFail("memory comparison mapping failed");
        return;
    }
    context.memory->memcpy(start, expected, sizeof(expected));
    if (context.memory->mprotect(context.thread, address, 2 * K_PAGE_SIZE, K_PROT_READ)) {
        testFail("memory comparison protection failed");
    } else {
        const U64 different[] = {expected[0], 0};
        if (context.memory->memcmp(start, expected, sizeof(expected)) != 0 ||
            context.memory->memcmp(start, different, sizeof(different)) == 0) {
            testFail("memory comparison returned the wrong result across read-only pages");
        }
    }
    context.memory->unmap(address, 2 * K_PAGE_SIZE);
}

void testNativeMemoryOverlappingMappings() {
    auto& context = testContext();
    std::vector<U8> storage(K_PAGE_SIZE * 4);
    U8* base = (U8*)(((uintptr_t)storage.data() + K_PAGE_MASK) & ~(uintptr_t)K_PAGE_MASK);
    const RamPage sharedPage{((RAM_TYPE)base >> K_PAGE_SHIFT) + 1};
    U32 first = context.memory->mapNativeMemory(base, K_PAGE_SIZE * 2);
    U32 second = context.memory->mapNativeMemory(base + K_PAGE_SIZE + 37, 128);
    if (!first || !second) {
        testFail("overlapping native mappings could not be created");
    } else {
        if (ramPageUseCount(sharedPage) != 2 || !ramPageIsNative(sharedPage)) {
            testFail("overlapping native mappings did not retain both references");
        }
        context.memory->writeb(first + K_PAGE_SIZE + 37, 0x5a);
        if (context.memory->readb(second) != 0x5a) {
            testFail("overlapping native mappings did not share their data");
        }
        context.memory->unmapNativeMemory(first, K_PAGE_SIZE * 2);
        first = 0;
        if (ramPageUseCount(sharedPage) != 1 || !ramPageIsNative(sharedPage)) {
            testFail("unmapping one native alias invalidated the remaining alias");
        }
        context.memory->writeb(second, 0xa5);
        if (base[K_PAGE_SIZE + 37] != 0xa5) {
            testFail("remaining native alias stopped sharing its host storage");
        }
    }
    if (first) context.memory->unmapNativeMemory(first, K_PAGE_SIZE * 2);
    if (second) context.memory->unmapNativeMemory(second, 128);
    if (ramPageUseCount(sharedPage) != 0) {
        testFail("native alias references remained after both mappings were removed");
    }

    RamPage continuous = ramPageAllocNativeContinuous(base, 2);
    RamPage alias = ramPageAllocNative(base + K_PAGE_SIZE);
    RamPage overlappingRange = ramPageAllocNativeContinuous(base + K_PAGE_SIZE, 1);
    if (ramPageUseCount(alias) != 3) {
        testFail("overlapping native ranges did not retain the existing page aliases");
    }
    ramPageRelease(overlappingRange);
    ramPageRelease(sharedPage);
    if (ramPageUseCount(alias) != 1 || !ramPageIsNative(alias)) {
        testFail("a native range and single-page alias did not retain independent references");
    }
    ramPageRelease(alias);
    ramPageRelease(continuous);

    // Native aliases of emulator-owned RAM must not change who owns the page.
    RamPage owned = ramPageAlloc();
    RamPage ownedAlias = ramPageAllocNative(ramPageGet(owned));
    if (ramPageUseCount(owned) != 2 || ramPageIsNative(owned)) {
        testFail("a native alias changed emulator-owned RAM ownership");
    }
    ramPageRelease(ownedAlias);
    if (ramPageUseCount(owned) != 1 || ramPageIsNative(owned)) {
        testFail("releasing a native alias invalidated emulator-owned RAM");
    }
    ramPageRelease(owned);
}

void testRamPageMetadataConcurrentGrowth() {
#ifdef BOXEDWINE_MULTI_THREADED
    // Grow the RAM table while other threads inspect live pages, as WineD3D
    // and PhysX do during 3DMark Vantage CPU test 2. Even an existing-key
    // lookup must synchronize with the table's insertions and rehashes.
    constexpr U32 readerCount = 3;
    constexpr U32 pageCount = 16384;
    std::vector<U8> storage((pageCount + 1) * K_PAGE_SIZE);
    U8* base = (U8*)(((uintptr_t)storage.data() + K_PAGE_SIZE - 1) & ~(uintptr_t)(K_PAGE_SIZE - 1));
    std::vector<RamPage> pages;
    pages.reserve(pageCount);
    for (U32 i = 0; i < readerCount; i++) {
        pages.push_back(ramPageAllocNative(base + i * K_PAGE_SIZE));
    }
    std::atomic<U32> ready{0};
    std::atomic<bool> done{false};
    std::atomic<bool> failed{false};
    std::vector<std::thread> readers;
    for (U32 i = 0; i < readerCount; i++) {
        const RamPage page = pages[i];
        readers.emplace_back([&, page]() {
            ready.fetch_add(1);
            do {
                ramPageMarkSystem(page, true);
                if (!ramPageIsSystem(page) || !ramPageIsNative(page)) failed = true;
                ramPageMarkSystem(page, false);
                if (ramPageIsSystem(page) || !ramPageIsNative(page)) failed = true;
            } while (!done.load());
        });
    }
    while (ready.load() != readerCount) std::this_thread::yield();
    for (U32 i = readerCount; i < pageCount; i++) {
        pages.push_back(ramPageAllocNative(base + i * K_PAGE_SIZE));
    }
    done = true;
    for (auto& reader : readers) reader.join();
    for (RamPage page : pages) {
        if (ramPageUseCount(page) != 1 || !ramPageIsNative(page) || ramPageIsSystem(page)) failed = true;
        ramPageRelease(page);
    }
    if (failed.load()) testFail("RAM page flags or reference counts changed during concurrent table growth");
#endif
}

void testMlockValidatesMappedAccessibleRange() {
    constexpr U32 MAP_ADDRESS = 0xc1000000;
    TestContext& context = testContext();
    KMemory* memory = context.memory;
    KThread* thread = context.thread;

    if (memory->mmap(thread, MAP_ADDRESS, K_PAGE_SIZE, K_PROT_READ,
        K_MAP_PRIVATE | K_MAP_ANONYMOUS | K_MAP_FIXED, -1, 0) != MAP_ADDRESS) {
        testFail("mlock readable page setup failed");
        return;
    }
    if (memory->mmap(thread, MAP_ADDRESS + K_PAGE_SIZE, K_PAGE_SIZE, 0,
        K_MAP_PRIVATE | K_MAP_ANONYMOUS | K_MAP_FIXED, -1, 0) != MAP_ADDRESS + K_PAGE_SIZE) {
        testFail("mlock inaccessible page setup failed");
        return;
    }

    if (memory->mlock(MAP_ADDRESS + 32, K_PAGE_SIZE - 64) != 0) {
        testFail("mlock rejected a mapped readable range");
    }
    if (memory->mlock(MAP_ADDRESS + K_PAGE_SIZE, K_PAGE_SIZE) != (U32)-K_ENOMEM) {
        testFail("mlock accepted a PROT_NONE page");
    }
    if (memory->mlock(MAP_ADDRESS, K_PAGE_SIZE * 2) != (U32)-K_ENOMEM) {
        testFail("mlock accepted a range containing a PROT_NONE page");
    }
    if (memory->mlock(MAP_ADDRESS + K_PAGE_SIZE * 2, K_PAGE_SIZE) != (U32)-K_ENOMEM) {
        testFail("mlock accepted an unmapped page");
    }
    if (memory->mlock(0xfffff000, K_PAGE_SIZE * 2) != (U32)-K_ENOMEM) {
        testFail("mlock accepted a range that overflows the guest address space");
    }
    if (memory->mlock(MAP_ADDRESS, 0) != 0) {
        testFail("mlock rejected an empty range");
    }

    if (memory->munlock(MAP_ADDRESS + K_PAGE_SIZE, K_PAGE_SIZE) != 0) {
        testFail("munlock rejected a mapped PROT_NONE page");
    }
    if (memory->munlock(MAP_ADDRESS + K_PAGE_SIZE * 2, K_PAGE_SIZE) != (U32)-K_ENOMEM) {
        testFail("munlock accepted an unmapped page");
    }
    if (memory->munlock(0xfffff000, K_PAGE_SIZE * 2) != (U32)-K_ENOMEM) {
        testFail("munlock accepted a range that overflows the guest address space");
    }
    if (memory->munlock(MAP_ADDRESS, 0) != 0) {
        testFail("munlock rejected an empty range");
    }
}

void testInitialStackLinearAlignment() {
    TestContext& context = testContext();
    KMemory* memory = context.memory;
    const U32 oldEsp = context.cpu->reg[4].u32;
    context.thread->setupStack();
    const U32 stackTop = context.cpu->reg[4].u32;
    context.cpu->reg[4].u32 = oldEsp;
    const U32 groupBytes = ramPageLinearMemoryPageCount() * K_PAGE_SIZE;
    U32 topGuard = stackTop;
    while (memory->canRead(topGuard, 1) && topGuard - stackTop < groupBytes) {
        topGuard += K_PAGE_SIZE;
    }
    const U32 mappingStart = topGuard + K_PAGE_SIZE - MAX_STACK_SIZE;
    if (memory->canRead(topGuard, 1) || memory->canWrite(topGuard, 1) ||
        memory->canRead(mappingStart, 1) || memory->canWrite(mappingStart, 1)) {
        testFail("initial stack guard permissions changed");
    }
    if (!memory->canRead(mappingStart + K_PAGE_SIZE, MAX_STACK_SIZE - 2 * K_PAGE_SIZE) ||
        !memory->canWrite(mappingStart + K_PAGE_SIZE, MAX_STACK_SIZE - 2 * K_PAGE_SIZE)) {
        testFail("initial stack usable mapping changed");
    }
    if (ramPageUseLinearMemory() && !std::getenv("BOXEDWINE_ALIGN_STACK_SLOW")) {
        if (stackTop & (groupBytes - 1)) {
            testFail("initial stack is not aligned to native memory groups");
        }
        KMemoryData* data = getMemData(memory);
        if (!data->linearMemoryMappings[(stackTop - 4) >> K_PAGE_SHIFT]) {
            testFail("initial stack top group has no direct memory mapping");
        } else {
            memory->writed(stackTop - 4, 0x12345678);
            if (*(volatile U32*)(data->linearMemoryBase + stackTop - 4) != 0x12345678) {
                testFail("initial stack direct alias does not match guest RAM");
            }
        }
    }
    memory->unmap(mappingStart, MAX_STACK_SIZE);
}

void testMmapHintPastGuestEnd() {
    const U32 savedVersion = KSystem::wineMajorVersion;
    for (U32 version : {0u, 11u}) {
        KSystem::wineMajorVersion = version;
        ScopedTestProcess guest;
        constexpr U32 flags = K_MAP_ANONYMOUS | K_MAP_PRIVATE;
        constexpr U32 hint = 0xfffff000u;
        constexpr U32 len = 2 * K_PAGE_SIZE;
        const U32 addr = guest.memory->mmap(guest.thread, hint, len, K_PROT_READ, flags, -1, 0);
        if (addr >= (U32)-4095 || addr == hint || !guest.memory->canRead(addr, len)) {
            testFail("wine=%u mmap returned %08x for a non-fixed hint past the guest end", version, addr);
        }
        for (U32 fixed : {K_MAP_FIXED, K_MAP_FIXED_NOREPLACE}) {
            if (guest.memory->mmap(guest.thread, hint, len, K_PROT_READ, flags | fixed, -1, 0) != (U32)-K_EINVAL) {
                testFail("mmap accepted an overflowing fixed range with flags %x", fixed);
            }
        }
    }
    KSystem::wineMajorVersion = savedVersion;
}

void testMmapFinalGuestPage() {
    ScopedTestProcess guest;
    KMemory* memory = guest.memory;
    KThread* thread = guest.thread;
    constexpr U32 last = 0xfffff000u;
    constexpr U32 old = last - K_PAGE_SIZE;
    constexpr U32 flags = K_MAP_PRIVATE | K_MAP_ANONYMOUS | K_MAP_FIXED;
    constexpr U32 rw = K_PROT_READ | K_PROT_WRITE;

    if (memory->mmap(thread, last, K_PAGE_SIZE, rw, flags, -1, 0) != last) {
        testFail("MAP_FIXED rejected a full page ending exactly at 4 GiB");
    } else {
        memory->writed(0xfffffffcu, 0x1234abcd);
        if (memory->mmap(thread, last, 0, rw, flags, -1, 0) != (U32)-K_EINVAL ||
            memory->mmap(thread, last, K_PAGE_SIZE + 1, rw, flags, -1, 0) != (U32)-K_EINVAL ||
            memory->readd(0xfffffffcu) != 0x1234abcd) {
            testFail("invalid MAP_FIXED request replaced the last guest page");
        }
        if (memory->unmap(last, K_PAGE_SIZE)) {
            testFail("cannot unmap the last guest page");
            return;
        }
    }

    if (memory->mmap(thread, old, K_PAGE_SIZE, rw, flags, -1, 0) != old) {
        testFail("cannot prepare mremap into the last guest page");
        return;
    }
    memory->writed(old, 0xabcdef01);
    if (memory->mremap(thread, old, K_PAGE_SIZE, 2 * K_PAGE_SIZE, 0) != old ||
        !memory->isPageMapped(last >> K_PAGE_SHIFT) || memory->readd(old) != 0xabcdef01 ||
        memory->readd(0xfffffffcu) != 0) {
        testFail("mremap could not grow in place through the last guest page");
    }
}

void testMmapFragmentedAddressSpace() {
    ScopedTestProcess guest;
    KMemory* memory = guest.memory;
    KMemoryData* data = getMemData(memory);
    constexpr U32 flags = K_MAP_PRIVATE | K_MAP_ANONYMOUS;
    constexpr U32 low = ADDRESS_PROCESS_MMAP_LOW_START;
    constexpr U32 high = ADDRESS_PROCESS_MMAP_START;
    constexpr U32 callback = CALL_BACK_ADDRESS >> K_PAGE_SHIFT;
    constexpr U32 hole = (low + 1) << K_PAGE_SHIFT;
    auto reserve = [&](U32 start, U32 end) {
        U32 page = 0;
        return data->reserveAddress(start, end - start, &page, false, false, PAGE_MAPPED) && page == start;
    };
    // Leave just one guest page, one page beyond a native allocation boundary.
    if (!reserve(low, low + 1) || !reserve(low + 2, high) ||
        !reserve(high, callback) || !reserve(callback + 1, K_NUMBER_OF_PAGES)) {
        testFail("cannot prepare fragmented mmap address space");
        return;
    }
    const U32 savedVersion = KSystem::wineMajorVersion;
    for (U32 version : {0u, 11u}) {
        KSystem::wineMajorVersion = version;
        for (U32 hint : {0u, 1u, high << K_PAGE_SHIFT}) {
            const U32 addr = memory->mmap(guest.thread, hint, K_PAGE_SIZE,
                K_PROT_READ | K_PROT_WRITE, flags, -1, 0);
            if (addr != hole) {
                testFail("wine=%u hint=%08x mmap missed the only guest page (returned %08x)", version, hint, addr);
                continue;
            }
            memory->writed(addr, 0x1234abcd);
            if (memory->readd(addr) != 0x1234abcd || memory->unmap(addr, K_PAGE_SIZE)) {
                testFail("cannot use or release the unaligned mmap fallback");
            }
        }
    }
    KSystem::wineMajorVersion = savedVersion;
    if (memory->mmap(guest.thread, 0, K_PAGE_SIZE, K_PROT_READ,
        flags | K_MAP_BOXEDWINE, -1, 0) != (U32)-K_ENOMEM) {
        testFail("internal mmap used the guest fallback");
    }
}

void testMremapShrinkAtomic() {
#ifdef BOXEDWINE_MULTI_THREADED
    ScopedTestProcess guest;
    KMemory* memory = guest.memory;
    constexpr U32 base = 0x08000000;
    constexpr U32 tail = base + K_PAGE_SIZE;
    constexpr U32 flags = K_MAP_PRIVATE | K_MAP_ANONYMOUS | K_MAP_FIXED;
    constexpr U32 rw = K_PROT_READ | K_PROT_WRITE;
    if (memory->mmap(guest.thread, base, 2 * K_PAGE_SIZE, rw, flags, -1, 0) != base) {
        testFail("cannot prepare mremap shrink");
        return;
    }

    // Try to replace the tail between validation and removal. Never block on
    // the memory lock here, since the shrinking thread waits for this probe.
    bool probed = false;
    bool replaced = false;
    memory->testBeforeMremapShrink = [&]() {
        std::thread worker([&]() {
            std::unique_lock<std::recursive_mutex> guard(memory->mutex, std::try_to_lock);
            probed = true;
            if (guard.owns_lock()) {
                replaced = memory->mmap(guest.thread, tail, K_PAGE_SIZE, rw, flags, -1, 0) == tail;
            }
        });
        worker.join();
    };
    U32 result = memory->mremap(guest.thread, base, 2 * K_PAGE_SIZE, K_PAGE_SIZE, 0);
    memory->testBeforeMremapShrink = nullptr;
    if (!probed || replaced || result != base || !memory->canRead(base, K_PAGE_SIZE) ||
        memory->isPageMapped(tail >> K_PAGE_SHIFT)) {
        testFail("mremap shrink allowed a replacement between validation and unmap or removed the wrong pages");
    }
#endif
}

void testShmCloneVm() {
    ScopedTestProcess parent;
    const U32 id = KSystem::shmget(parent.thread, 0, K_PAGE_SIZE, 0600);
    const auto shm = parent.process->getSHM(id);
    U32 base = 0;
    if (!shm || KSystem::shmat(parent.thread, id, 0, 0, 0, &base)) {
        testFail("cannot attach shared page before CLONE_VM");
        return;
    }
    auto child = std::make_shared<KProcess>(KSystem::getNextThreadId());
    child->memory = KMemory::create(child.get());
    child->cloneMemoryAndProcessForTest(parent.process, true);
    const U32 page = base >> K_PAGE_SHIFT;
    if (shm->nattch != 1) {
        testFail("CLONE_VM duplicated an attachment (nattch=%u)", (U32)shm->nattch);
    }
#ifdef BOXEDWINE_MULTI_THREADED
    bool independentlyLocked = false;
    {
        std::unique_lock<std::recursive_mutex> parentLock(parent.memory->mutex);
        std::thread worker([&]() {
            std::unique_lock<std::recursive_mutex> probe(child->memory->mutex, std::try_to_lock);
            independentlyLocked = probe.owns_lock();
        });
        worker.join();
    }
    if (independentlyLocked) {
        testFail("CLONE_VM attachment changes can race the parent memory lock");
    }
#endif
    const U32 detached = child->shmdt(base);
    if (detached || parent.memory->isPageMapped(page) || shm->nattch) {
        testFail("child shmdt did not retire the shared attachment");
    }
    // A later attachment at the same address must be visible from both wrappers.
    U32 other = 0;
    if (KSystem::shmat(parent.thread, id, base, 0, 0, &other) || other != base ||
        shm->nattch != 1 || child->shmdt(other) || shm->nattch ||
        parent.process->shmdt(base) != (U32)-K_EINVAL) {
        testFail("child shmdt missed a new attachment at the reused address");
    }
    if (KSystem::shmat(parent.thread, id, base, 0, 0, &other) ||
        child->memory->unmap(base, K_PAGE_SIZE) || shm->nattch ||
        parent.process->shmdt(base) != (U32)-K_EINVAL) {
        testFail("child munmap left a stale attachment in the parent");
    }
    const bool attached = !KSystem::shmat(parent.thread, id, base, 0, 0, &other);
    child->memory->execvReset(true);
    child.reset();
    if (!attached || shm->nattch != 1 ||
        !parent.memory->isPageMapped(page) || parent.process->shmdt(base) || shm->nattch) {
        testFail("child exec detached the parent System V mapping");
    }
}

void testMremapRangeValidation() {
    ScopedTestProcess guest;
    KMemory* memory = guest.memory;
    KThread* thread = guest.thread;
    constexpr U32 old = 0x08000000;
    constexpr U32 nearEnd = 0xfffe0000u;
    constexpr U32 flags = K_MAP_ANONYMOUS | K_MAP_PRIVATE | K_MAP_FIXED;
    constexpr U32 rw = K_PROT_READ | K_PROT_WRITE;
    constexpr U32 grow = 64 * K_PAGE_SIZE;

    if (memory->mremap(thread, old, K_PAGE_SIZE, 2 * K_PAGE_SIZE, 1) != (U32)-K_EFAULT ||
        memory->isPageMapped((old >> K_PAGE_SHIFT) + 1)) {
        testFail("mremap grew an unmapped source");
    }
    if (memory->mremap(thread, nearEnd, grow, K_PAGE_SIZE, 1) != (U32)-K_EINVAL) {
        testFail("mremap accepted a source past the end of guest memory");
    }
    if (memory->mmap(thread, nearEnd, K_PAGE_SIZE, rw, flags, -1, 0) != nearEnd) {
        testFail("cannot prepare mremap near guest end");
        return;
    }
    memory->writed(nearEnd, 0x1234abcd);
    if (memory->mremap(thread, nearEnd, K_PAGE_SIZE, grow, 0) != (U32)-K_ENOMEM ||
        !memory->isPageMapped(nearEnd >> K_PAGE_SHIFT) || memory->readd(nearEnd) != 0x1234abcd) {
        testFail("mremap should fail in-place growth past the guest end and preserve the source");
        return;
    }
    const U32 moved = memory->mremap(thread, nearEnd, K_PAGE_SIZE, grow, 1 /* MREMAP_MAYMOVE */);
    if (moved >= (U32)-4095 || memory->isPageMapped(nearEnd >> K_PAGE_SHIFT) ||
        !memory->canRead(moved, grow) || memory->readd(moved) != 0x1234abcd) {
        testFail("mremap could not relocate a mapping near the guest end");
    }
}

void testMremapAreaBoundary() {
    ScopedTestProcess guest;
    KMemory* memory = guest.memory;
    KThread* thread = guest.thread;
    constexpr U32 boundary = (U32)ADDRESS_PROCESS_MMAP_START << K_PAGE_SHIFT;
    constexpr U32 size = 2 * K_PAGE_SIZE;
    constexpr U32 old = boundary - size;
    constexpr U32 grow = size + K_PAGE_SIZE;
    constexpr U32 flags = K_MAP_ANONYMOUS | K_MAP_PRIVATE | K_MAP_FIXED;
    if (memory->mmap(thread, old, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE, flags, -1, 0) != old ||
        memory->mremap(thread, old, K_PAGE_SIZE, size, 0) != old) {
        testFail("mremap could not grow exactly to the internal boundary");
        return;
    }
    memory->writed(old + K_PAGE_SIZE, 0x1234abcd);
    if (memory->mremap(thread, old, size, grow, 0) != (U32)-K_ENOMEM ||
        memory->isPageMapped(ADDRESS_PROCESS_MMAP_START) ||
        !memory->canRead(old, size) || memory->readd(old + K_PAGE_SIZE) != 0x1234abcd) {
        testFail("in-place mremap crossed the internal boundary or damaged the source");
        return;
    }
    const U32 moved = memory->mremap(thread, old, size, grow, 1);
    if (moved >= (U32)-4095 || (moved < boundary && moved + grow > boundary) ||
        memory->isPageMapped(old >> K_PAGE_SHIFT) || memory->isPageMapped(ADDRESS_PROCESS_MMAP_START - 1) ||
        !memory->canRead(moved, grow) || memory->readd(moved + K_PAGE_SIZE) != 0x1234abcd ||
        memory->readd(moved + size) != 0) {
        testFail("mremap did not relocate the mapping intact at the internal boundary");
    }
}

void testMremapAfterFutexWake() {
    ScopedTestProcess guest;
    KMemory* memory = guest.memory;
    KThread* thread = guest.thread;
    constexpr U32 old = 0x08000000;
    constexpr U32 flags = K_MAP_ANONYMOUS | K_MAP_PRIVATE | K_MAP_FIXED;
    constexpr U32 rw = K_PROT_READ | K_PROT_WRITE;
    constexpr U32 wake = 1; // FUTEX_WAKE
    constexpr U32 size = 2 * K_PAGE_SIZE;
    if (memory->mmap(thread, old, size, rw, flags, -1, 0) != old ||
        memory->mmap(thread, old + size, K_PAGE_SIZE, K_PROT_NONE, flags, -1, 0) != old + size ||
        thread->futex(old, wake, 1, 0, 0, 0, false)) {
        testFail("cannot prepare mremap after FUTEX_WAKE");
        return;
    }

    // Only the first page was used for a futex. Both pages still belong to
    // the same mapping and must be resizable together, even after a move.
    const U32 moved = memory->mremap(thread, old, size, 3 * K_PAGE_SIZE, 1);
    if (moved >= (U32)-4095 || moved == old || memory->isPageMapped(old >> K_PAGE_SHIFT)) {
        testFail("mremap rejected a mapping containing a futex");
        return;
    }
    const U32 page = moved >> K_PAGE_SHIFT;
    if (!(memory->getPageFlags(page) & PAGE_FUTEX) || (memory->getPageFlags(page + 1) & PAGE_FUTEX)) {
        testFail("mremap did not preserve per-page futex tracking");
    }
    if (memory->mremap(thread, moved, 3 * K_PAGE_SIZE, 4 * K_PAGE_SIZE, 0) != moved) {
        testFail("mremap could not grow the moved futex mapping");
    }
    if (memory->mprotect(thread, moved, K_PAGE_SIZE, K_PROT_READ) ||
        memory->mremap(thread, moved, 2 * K_PAGE_SIZE, K_PAGE_SIZE, 0) != (U32)-K_EFAULT) {
        testFail("mremap did not distinguish different page permissions");
    }
}

void testMremapNativeMemory() {
    constexpr U32 size = 16 * K_PAGE_SIZE;
    std::vector<U8> storage(size + K_PAGE_SIZE);
    U8* base = (U8*)(((uintptr_t)storage.data() + K_PAGE_MASK) & ~(uintptr_t)K_PAGE_MASK);
    ScopedTestProcess guest;
    KMemory* memory = guest.memory;
    const U32 old = memory->mapNativeMemory(base, size);
    if (!old) {
        testFail("cannot prepare native mremap");
        return;
    }
    base[0] = 0x12;
    base[size - 1] = 0xab;
    const U32 page = old >> K_PAGE_SHIFT;
    if (memory->mremap(guest.thread, old, size, size - 1, 1) != old ||
        memory->mremap(guest.thread, old, size, size + K_PAGE_SIZE, 1) != (U32)-K_ENOMEM ||
        memory->mremap(guest.thread, old, size, K_PAGE_SIZE, 0) != (U32)-K_ENOMEM ||
        !memory->isPageMapped(page - 1) || !memory->isPageMapped(page + size / K_PAGE_SIZE) ||
        !memory->canRead(old, size) || memory->readb(old) != 0x12 || memory->readb(old + size - 1) != 0xab) {
        testFail("mremap changed a native buffer or its guards before owner cleanup");
        return;
    }

    // The last native page is aligned for an independent allocation if freed early.
    const U32 other = memory->mmap(guest.thread, 0, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE,
        K_MAP_PRIVATE | K_MAP_ANONYMOUS, -1, 0);
    if (other >= (U32)-4095) {
        testFail("cannot allocate alongside native buffer");
        return;
    }
    memory->writed(other, 0x1234abcd);
    memory->unmapNativeMemory(old, size);
    if (!memory->canRead(other, K_PAGE_SIZE) || memory->readd(other) != 0x1234abcd) {
        testFail("native owner cleanup removed an unrelated allocation");
    }
    const RamPage first{(RAM_TYPE)base >> K_PAGE_SHIFT};
    if (ramPageUseCount(first) || ramPageUseCount(RamPage{first.value + size / K_PAGE_SIZE - 1})) {
        testFail("mremap retained native storage after owner cleanup");
    }
    for (U32 i = 0; i < size / K_PAGE_SIZE + 2; ++i) {
        if (memory->isPageMapped(page - 1 + i)) {
            testFail("native owner cleanup left page %u mapped", i);
        }
    }
}

void testMremapNativePageCopy() {
    std::vector<U8> storage(2 * K_PAGE_SIZE);
    U8* native = (U8*)(((uintptr_t)storage.data() + K_PAGE_MASK) & ~(uintptr_t)K_PAGE_MASK);
    ScopedTestProcess guest;
    KMemory* memory = guest.memory;
    constexpr U32 base = 0x18000000;
    constexpr U32 page = base >> K_PAGE_SHIFT;
    // Unlike mapNativeMemory's guarded buffers, mapPages can install a
    // complete native page without binding it to a particular guest address.
    RamPage ram = ramPageAllocNative(native);
    U32 mapped = memory->mapPages(guest.thread, page, {ram}, PAGE_READ | PAGE_WRITE);
    ramPageRelease(ram);
    if (mapped != base || !memory->isPageNative(page) ||
        memory->mmap(guest.thread, base + K_PAGE_SIZE, K_PAGE_SIZE, K_PROT_NONE,
            K_MAP_FIXED | K_MAP_PRIVATE | K_MAP_ANONYMOUS, -1, 0) != base + K_PAGE_SIZE) {
        testFail("cannot prepare unguarded native mremap");
        return;
    }
    native[0] = 0x74;
    native[K_PAGE_MASK] = 0x82;
    U32 moved = memory->mremap(guest.thread, base, K_PAGE_SIZE - 1, 2 * K_PAGE_SIZE, 1);
    native[0] = native[K_PAGE_MASK] = 0;
    if (moved >= (U32)-4095 || moved == base || memory->isPageMapped(page) ||
        ramPageUseCount(ram) || memory->isPageNative(moved >> K_PAGE_SHIFT) ||
        !memory->canRead(moved, 2 * K_PAGE_SIZE) || memory->readb(moved) != 0x74 ||
        memory->readb(moved + K_PAGE_MASK) != 0x82 || memory->readb(moved + K_PAGE_SIZE)) {
        testFail("mremap lost the rounded last byte or retained native storage");
    }
}

void testShmatAllocationFailure() {
    for (bool automatic : {false, true}) {
        ScopedTestProcess guest;
        const U32 id = KSystem::shmget(guest.thread, 0, 2 * K_PAGE_SIZE, 0600);
        const auto shm = guest.process->getSHM(id);
        const U32 page = automatic ? ADDRESS_PROCESS_MMAP_START : 0x18000;
        const U32 base = page << K_PAGE_SHIFT;
        auto* data = getMemData(guest.memory);
        using Table = decltype(data->attachedShm);
        if (automatic) {
            Table::testFailNextRehash();
        } else {
            Table::testFailNewInsertAfter(0);
        }
        U32 output = 0x12345678;
        U32 result = 0;
        try {
            result = KSystem::shmat(guest.thread, id, automatic ? 0 : base, 0, 0, &output);
        } catch (const std::bad_alloc&) {
            testFail("shmat threw on attachment allocation failure (auto=%d)", automatic);
        }
        Table::testClearFailureInjection();
        if (result != (U32)-K_ENOMEM || output != 0x12345678 || !data->attachedShm.isEmpty() ||
            shm->nattch || shm->atime || shm->dtime || shm->lpid ||
            guest.memory->getPageFlags(page) || guest.memory->getPageFlags(page + 1) ||
            ramPageUseCount(shm->pages[0]) != 1 || ramPageUseCount(shm->pages[1]) != 1 ||
            KSystem::shmdt(guest.thread, base) != (U32)-K_EINVAL) {
            testFail("failed shmat changed mapping or attachment state (auto=%d)", automatic);
        }
        if (KSystem::shmat(guest.thread, id, base, 0, 0, &output) || output != base ||
            shm->nattch != 1 || KSystem::shmdt(guest.thread, base) || shm->nattch) {
            testFail("cannot retry shmat at the same address (auto=%d)", automatic);
        }
    }
}

void testMremapShmShrink() {
    ScopedTestProcess guest;
    KMemory* memory = guest.memory;
    KThread* thread = guest.thread;
    constexpr U32 size = 3 * K_PAGE_SIZE;
    const U32 id = KSystem::shmget(thread, 0, size, 0600);
    const auto shm = guest.process->getSHM(id);
    U32 alias = 0;
    if (KSystem::shmat(thread, id, 0, 0, 0, &alias)) {
        testFail("cannot attach System V alias");
        return;
    }
    memory->writed(alias + size - 4, 0x1234abcd);
    for (U32 flags : {0u, 1u}) {
        U32 base = 0;
        if (KSystem::shmat(thread, id, 0, 0, 0, &base)) {
            testFail("cannot prepare System V shrink");
            return;
        }
        const U32 tail = base + 2 * K_PAGE_SIZE;
        if (memory->mremap(thread, base, size, K_PAGE_SIZE + 1, flags) != base ||
            !memory->canRead(base, 2 * K_PAGE_SIZE) || memory->isPageMapped(tail >> K_PAGE_SHIFT) ||
            shm->nattch != 2 || shm->len != size || !memory->canRead(alias, size) ||
            memory->readd(alias + size - 4) != 0x1234abcd) {
            testFail("System V shrink changed the segment or retained the tail (flags=%u)", flags);
            return;
        }
        memory->writed(base + K_PAGE_SIZE, 0x23456789 + flags);
        if (memory->readd(alias + K_PAGE_SIZE) != 0x23456789 + flags ||
            memory->mremap(thread, base, 2 * K_PAGE_SIZE, size, flags) != (U32)-K_ENOMEM ||
            memory->mmap(thread, tail, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE,
                K_MAP_FIXED | K_MAP_SHARED | K_MAP_ANONYMOUS, -1, 0) != tail) {
            testFail("shrunken attachment lost sharing or failed to release its tail");
            return;
        }
        memory->writed(tail, 0xabcdef01);
        // The replacement has identical page flags. An old extent must not
        // authorize shrinking through the replacement a second time.
        if (memory->mremap(thread, base, size, 2 * K_PAGE_SIZE, flags) != (U32)-K_ENOMEM ||
            !memory->canRead(tail, K_PAGE_SIZE) || memory->readd(tail) != 0xabcdef01) {
            testFail("System V shrink accepted a stale extent over a replacement");
            return;
        }
        if (KSystem::shmdt(thread, base) || shm->nattch != 1 ||
            memory->isPageMapped(base >> K_PAGE_SHIFT) || memory->isPageMapped((base >> K_PAGE_SHIFT) + 1) ||
            !memory->canRead(tail, K_PAGE_SIZE) || memory->readd(tail) != 0xabcdef01 ||
            memory->unmap(tail, K_PAGE_SIZE)) {
            testFail("shmdt removed the replacement or left part of the shrunken attachment");
            return;
        }
    }
    if (KSystem::shmdt(thread, alias) || shm->nattch) {
        testFail("System V shrink left an incorrect attachment count");
    }
}

void testMremapShmAttachment() {
    ScopedTestProcess guest;
    KMemory* memory = guest.memory;
    KThread* thread = guest.thread;
    constexpr U32 size = 2 * K_PAGE_SIZE;
    constexpr U32 grow = size + K_PAGE_SIZE;
    const U32 id = KSystem::shmget(thread, 0, size, 0600);
    U32 old = 0, alias = 0;
    if (KSystem::shmat(thread, id, 0, 0, 0, &old) ||
        KSystem::shmat(thread, id, old + size, 0, 0, &alias)) {
        testFail("cannot prepare adjacent System V attachments");
        return;
    }
    memory->writed(old + K_PAGE_SIZE, 0x1234abcd);
    // Reject growth both with a blocking neighbor and with free space after the alias.
    if (memory->mremap(thread, old, size, size, 1) != old ||
        memory->mremap(thread, old, size, grow, 1) != (U32)-K_ENOMEM ||
        memory->mremap(thread, alias, size, grow, 0) != (U32)-K_ENOMEM ||
        memory->isPageMapped((alias + size) >> K_PAGE_SHIFT) ||
        !memory->canRead(old, size) || !memory->canRead(alias, size) ||
        memory->readd(old + K_PAGE_SIZE) != 0x1234abcd || memory->readd(alias + K_PAGE_SIZE) != 0x1234abcd) {
        testFail("mremap changed a System V attachment");
        return;
    }
    if (KSystem::shmdt(thread, old) || memory->isPageMapped(old >> K_PAGE_SHIFT) ||
        memory->isPageMapped((old >> K_PAGE_SHIFT) + 1) || !memory->canRead(alias, size) ||
        memory->readd(alias + K_PAGE_SIZE) != 0x1234abcd) {
        testFail("shmdt did not remove exactly the original attachment");
        return;
    }

    // Reusing those pages for anonymous shared memory must clear the restriction.
    if (memory->mmap(thread, old, size, K_PROT_READ | K_PROT_WRITE,
        K_MAP_SHARED | K_MAP_ANONYMOUS | K_MAP_FIXED, -1, 0) != old) {
        testFail("cannot reuse the detached range");
        return;
    }
    memory->writed(old, 0xabcdef01);
    const U32 moved = memory->mremap(thread, old, size, grow, 1);
    if (moved >= (U32)-4095 || moved == old || KSystem::shmdt(thread, alias) ||
        !memory->canRead(moved, grow) || memory->readd(moved) != 0xabcdef01 ||
        !(memory->getPageFlags(moved >> K_PAGE_SHIFT) & PAGE_SHARED)) {
        testFail("mremap failed to move anonymous shared memory after shmdt");
    }
}

void testShmdtPreservesReplacements() {
    ScopedTestProcess guest;
    KMemory* memory = guest.memory;
    KThread* thread = guest.thread;
    const U32 id = KSystem::shmget(thread, 0, 5 * K_PAGE_SIZE - 1, 0600);
    U32 base = 0;
    if (KSystem::shmat(thread, id, 0, 0, 0, &base)) {
        testFail("cannot prepare System V attachment for partial replacement");
        return;
    }

    // Replace one page directly and reuse another hole for a different
    // attachment. Both replacements have the same permissions as the original.
    const U32 anon = base + K_PAGE_SIZE;
    const U32 other = base + 3 * K_PAGE_SIZE;
    const U32 otherId = KSystem::shmget(thread, 0, K_PAGE_SIZE, 0600);
    U32 attached = 0;
    if (memory->mmap(thread, anon, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE,
            K_MAP_SHARED | K_MAP_ANONYMOUS | K_MAP_FIXED, -1, 0) != anon ||
        memory->unmap(other, K_PAGE_SIZE) ||
        KSystem::shmat(thread, otherId, other, 0, 0, &attached) || attached != other) {
        testFail("cannot replace pages of a System V attachment");
        return;
    }
    memory->writed(anon, 0x1234abcd);
    memory->writed(other, 0xabcdef01);
    if (KSystem::shmdt(thread, base) || KSystem::shmdt(thread, base) != (U32)-K_EINVAL) {
        testFail("shmdt did not retire the original attachment exactly once");
        return;
    }
    const U32 page = base >> K_PAGE_SHIFT;
    if (memory->isPageMapped(page) || memory->isPageMapped(page + 2) || memory->isPageMapped(page + 4)) {
        testFail("shmdt left part of the original attachment mapped");
    }
    if (!memory->canRead(anon, K_PAGE_SIZE) || memory->readd(anon) != 0x1234abcd ||
        !memory->canRead(other, K_PAGE_SIZE) || memory->readd(other) != 0xabcdef01) {
        testFail("shmdt removed or changed a replacement mapping");
    }
    if (KSystem::shmdt(thread, other) || memory->isPageMapped(page + 3)) {
        testFail("cannot detach the replacement System V mapping independently");
    }
}

void testMremapPreservesCallback() {
    ScopedTestProcess guest;
    KMemory* memory = guest.memory;
    KThread* thread = guest.thread;
    constexpr U32 old = CALL_BACK_ADDRESS - 2 * K_PAGE_SIZE;
    constexpr U32 grow = 3 * K_PAGE_SIZE;
    constexpr U32 callbackPage = CALL_BACK_ADDRESS >> K_PAGE_SHIFT;
    const U32 callbackFlags = memory->getPageFlags(callbackPage);
    const U32 callbackData = memory->readd(CALL_BACK_ADDRESS);
    auto callbackIntact = [&]() {
        return memory->getPageFlags(callbackPage) == callbackFlags && memory->readd(CALL_BACK_ADDRESS) == callbackData;
    };
    if (memory->mmap(thread, old, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE,
            K_MAP_PRIVATE | K_MAP_ANONYMOUS | K_MAP_FIXED, -1, 0) != old) {
        testFail("cannot prepare mremap below the callback page");
        return;
    }
    memory->writed(old, 0x1234abcd);
    // The first page of the extension is free, but the second holds the callback.
    if (memory->mremap(thread, old, K_PAGE_SIZE, grow, 0) != (U32)-K_ENOMEM ||
        memory->isPageMapped(callbackPage - 1) || !callbackIntact() ||
        !memory->canRead(old, K_PAGE_SIZE) || memory->readd(old) != 0x1234abcd) {
        testFail("in-place mremap grew over the callback or damaged the source");
        return;
    }
    const U32 moved = memory->mremap(thread, old, K_PAGE_SIZE, grow, 1 /* MREMAP_MAYMOVE */);
    if (moved >= (U32)-4095 || memory->isPageMapped(old >> K_PAGE_SHIFT) ||
        !callbackIntact() || !memory->canRead(moved, grow) || memory->readd(moved) != 0x1234abcd ||
        memory->readd(moved + 2 * K_PAGE_SIZE) != 0) {
        testFail("mremap did not move the mapping intact around the callback");
    }
}

void testMmapFixedPreservesCallback() {
    ScopedTestProcess guest;
    KMemory* memory = guest.memory;
    constexpr U32 before = CALL_BACK_ADDRESS - K_PAGE_SIZE;
    constexpr U32 callbackPage = CALL_BACK_ADDRESS >> K_PAGE_SHIFT;
    constexpr U32 fixed = K_MAP_ANONYMOUS | K_MAP_PRIVATE | K_MAP_FIXED;
    const U32 callbackFlags = memory->getPageFlags(callbackPage);
    const U32 callbackData = memory->readd(CALL_BACK_ADDRESS);
    if (memory->mmap(guest.thread, before, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE, fixed, -1, 0) != before) {
        testFail("cannot map the page before the callback");
        return;
    }
    memory->writed(before, 0x1234abcd);
    // Check the callback at the start and in the middle of a fixed range.
    for (U32 start : {CALL_BACK_ADDRESS, before}) {
        const U32 len = (U32)(0x100000000ULL - start);
        if (memory->mmap(guest.thread, start, len, K_PROT_NONE, fixed, -1, 0) != (U32)-K_EINVAL ||
            memory->getPageFlags(callbackPage) != callbackFlags || memory->readd(CALL_BACK_ADDRESS) != callbackData ||
            !memory->canRead(before, K_PAGE_SIZE) || memory->readd(before) != 0x1234abcd ||
            memory->isPageMapped(K_NUMBER_OF_PAGES - 1)) {
            testFail("fixed mmap at %08x replaced the callback or a neighboring page", start);
        }
    }
}

void testMremapBoxedwineAllocation() {
    ScopedTestProcess guest;
    KMemory* memory = guest.memory;
    KThread* thread = guest.thread;
    constexpr U32 flags = K_MAP_ANONYMOUS | K_MAP_PRIVATE;
    constexpr U32 size = 2 * K_PAGE_SIZE;
    constexpr U32 rw = K_PROT_READ | K_PROT_WRITE;
    const U32 base = memory->mmap(thread, 0, size, rw, flags | K_MAP_BOXEDWINE, -1, 0);
    if (base >= CALL_BACK_ADDRESS - size) {
        testFail("cannot prepare Boxedwine allocation");
        return;
    }
    memory->writed(base, 0x1234abcd);
    // Fill the high area so that a guest mapping would move below 3 GiB.
    const U32 block = base + size;
    const U32 len = CALL_BACK_ADDRESS - block;
    if (memory->mmap(thread, block, len, K_PROT_NONE, flags | K_MAP_FIXED, -1, 0) != block) {
        testFail("cannot block growth of Boxedwine allocation");
        return;
    }
    if (memory->mremap(thread, base, size, 16 * K_PAGE_SIZE, 1) != (U32)-K_ENOMEM ||
        !memory->canRead(base, size) || memory->readd(base) != 0x1234abcd) {
        testFail("mremap relocated a Boxedwine allocation");
        return;
    }
    if (memory->unmap(block, len) ||
        memory->mremap(thread, base, size, size + K_PAGE_SIZE, 0) != (U32)-K_ENOMEM ||
        memory->mremap(thread, base, size, K_PAGE_SIZE, 1) != (U32)-K_ENOMEM ||
        !memory->canRead(base, size) || memory->isPageMapped(block >> K_PAGE_SHIFT)) {
        testFail("mremap resized a Boxedwine allocation in place");
    }
    if (memory->unmap(base, size) || memory->mmap(thread, base, size, rw, flags | K_MAP_FIXED, -1, 0) != base ||
        memory->mremap(thread, base, size, K_PAGE_SIZE, 0) != base) {
        testFail("guest allocation inherited a Boxedwine address restriction");
    }
}

void testMremapKeepsLinearMemory() {
    ScopedTestProcess guest;
    KMemory* memory = guest.memory;
    KThread* thread = guest.thread;
    KMemoryData* data = getMemData(memory);
    constexpr U32 flags = K_MAP_ANONYMOUS | K_MAP_PRIVATE | K_MAP_FIXED;
    constexpr U32 rw = K_PROT_READ | K_PROT_WRITE;
    constexpr U32 pages = 32; // two of the largest host page groups
    constexpr U32 size = pages * K_PAGE_SIZE;
    constexpr U32 old = 0x08000000;
    auto linear = [&](U32 address) {
        for (U32 i = 0; data->useLinearMemoryJit() && i < pages; ++i) {
            if (!data->linearMemoryMappings[(address >> K_PAGE_SHIFT) + i]) {
                return false;
            }
        }
        return true;
    };
    auto intact = [&](KMemory* from, U32 address, U32 value) {
        for (U32 i = 0; i < pages; ++i) {
            if (from->readd(address + i * K_PAGE_SIZE) != value + i) {
                return false;
            }
        }
        return true;
    };
    auto fill = [&](U32 address, U32 value) {
        for (U32 i = 0; i < pages; ++i) {
            memory->writed(address + i * K_PAGE_SIZE, value + i);
        }
    };
    // The page after the source blocks growth in place and forces a move.
    if (memory->mmap(thread, old, size, rw, flags, -1, 0) != old ||
        memory->mmap(thread, old + size, K_PAGE_SIZE, K_PROT_NONE, flags, -1, 0) != old + size) {
        testFail("cannot prepare linear mremap");
        return;
    }
    fill(old, 0x1000);
    if (!linear(old)) {
        testFail("mremap source is not mapped directly");
    }
    const U32 moved = memory->mremap(thread, old, size, 2 * size, 1 /* MREMAP_MAYMOVE */);
    if (moved >= (U32)-4095 || moved == old || !intact(memory, moved, 0x1000) || memory->readd(moved + size)) {
        testFail("mremap lost data while moving");
        return;
    }
    if (!linear(moved)) {
        testFail("mremap lost direct access to the moved pages");
        return;
    }
    // Reuse the old address, which must not alias the moved pages.
    if (memory->mmap(thread, old, size, rw, flags, -1, 0) != old) {
        testFail("cannot reuse the mremap source");
        return;
    }
    fill(old, 0x2000);
    if (!linear(old) || !intact(memory, moved, 0x1000)) {
        testFail("reusing the mremap source changed the moved pages");
    }

    // Moving pages shared with a fork must leave the other process unchanged.
    KMemory* child = KMemory::create(guest.process.get());
    child->clone(memory, false);
    const U32 again = memory->mremap(thread, old, size, 2 * size, 1);
    if (again >= (U32)-4095 || again == old || !intact(memory, again, 0x2000)) {
        testFail("mremap lost copy-on-write data while moving");
    } else {
        fill(again, 0x3000);
        if (!linear(again) || !intact(memory, again, 0x3000)) {
            testFail("moved copy-on-write pages are not mapped directly after a write");
        }
    }
    for (U32 i = 0; i < pages; ++i) {
        const RamPage ram = getMemData(child)->mmu[(old >> K_PAGE_SHIFT) + i].getRamPageIndex();
        if (!ram.value || *(U32*)ramPageGet(ram) != 0x2000 + i) {
            testFail("mremap changed page %u of a forked process", i);
            break;
        }
    }
    delete child;
}

void testLinearMemoryPoolAllocationFailure() {
    const U32 count = ramPageLinearMemoryPageCount();
    if (count <= 1) {
        return;
    }
    // Hold any previously freed blocks so the first attempt must extend the pool.
    std::vector<RamPage> held(ramPageGetLinearStateForTest().freeBlocks * count);
    for (size_t i = 0; i < held.size(); i += count) {
        if (!ramPageAllocLinearMemoryBlock(&held[i], count)) {
            testFail("cannot claim free linear memory block");
            break;
        }
    }
    RamPage pages[16] = {};
    RamPage first;
    for (bool reuse : {false, true}) {
        const auto before = ramPageGetLinearStateForTest();
        bool allocated = false;
        ramPageFailGroupAllocationForTest(count - 1);
        try {
            allocated = ramPageAllocLinearMemoryBlock(pages, count);
        } catch (const std::bad_alloc&) {
            testFail("grouped pool allocation threw (reuse=%d)", reuse);
        }
        ramPageFailGroupAllocationForTest(-1);
        if (allocated || ramPageGetLinearStateForTest() != before || pages[0].value) {
            testFail("failed grouped allocation changed the pool or output (reuse=%d)", reuse);
        }
        if (!allocated && !ramPageAllocLinearMemoryBlock(pages, count)) {
            testFail("cannot retry grouped pool allocation");
            break;
        }
        if (reuse && pages[0].value != first.value) {
            testFail("failed allocation lost the reusable block");
        }
        first = pages[0];
        for (U32 i = 0; i < count; ++i) {
            if (pages[i].value != first.value + i || ramPageUseCount(pages[i]) != 1) {
                testFail("grouped pool retry returned an invalid page");
            }
            ramPageRelease(pages[i]);
            pages[i] = {};
        }
    }
    for (RamPage page : held) {
        ramPageRelease(page);
    }
}

void testMremapLinearMemoryAllocationFailure() {
    const U32 count = ramPageLinearMemoryPageCount();
    if (count <= 1) {
        return;
    }
    ScopedTestProcess guest;
    KMemory* memory = guest.memory;
    KMemoryData* data = getMemData(memory);
    constexpr U32 old = 0x08000000;
    constexpr U32 flags = K_MAP_ANONYMOUS | K_MAP_PRIVATE | K_MAP_FIXED;
    const U32 size = count * K_PAGE_SIZE;
    // Block in-place growth and populate a complete group at the source.
    if (memory->mmap(guest.thread, old, size, K_PROT_READ | K_PROT_WRITE, flags, -1, 0) != old ||
        memory->mmap(guest.thread, old + size, K_PAGE_SIZE, K_PROT_NONE, flags, -1, 0) != old + size) {
        testFail("cannot prepare grouped mremap");
        return;
    }
    for (U32 i = 0; i < count; ++i) {
        memory->writed(old + i * K_PAGE_SIZE, 0x1000 + i);
    }
    if (!data->linearMemoryAdjacent || !data->linearMemoryMappings[old >> K_PAGE_SHIFT]) {
        testFail("grouped mremap source has no direct mapping");
        return;
    }
    const auto before = ramPageGetLinearStateForTest();
    const auto backing = data->linearMemoryBacking;
    U32 moved = 0;
    ramPageFailGroupAllocationForTest(count - 1);
    try {
        moved = memory->mremap(guest.thread, old, size, 2 * size, 1 /* MREMAP_MAYMOVE */);
    } catch (const std::bad_alloc&) {
        testFail("grouped backing allocation threw after mremap removed its source");
    }
    ramPageFailGroupAllocationForTest(-1);
    if (ramPageGetLinearStateForTest() != before) {
        testFail("failed mremap backing allocation leaked pages or reference records");
    }
    if (!moved || moved == old || moved >= (U32)-4095 || memory->isPageMapped(old >> K_PAGE_SHIFT) ||
        !memory->canRead(moved, 2 * size) || !memory->canWrite(moved, 2 * size) ||
        data->linearMemoryMappings[moved >> K_PAGE_SHIFT]) {
        testFail("mremap did not keep the moved pages on the checked MMU path");
        return;
    }
    for (U32 i = 0; i < count; ++i) {
        const U32 address = moved + i * K_PAGE_SIZE;
        if (memory->readd(address) != 0x1000 + i || memory->readd(address + size)) {
            testFail("mremap fallback lost data or did not zero the extension");
        }
        memory->writed(address, 0x2000 + i);
    }
    // A leaked partial group would make this retry switch backing generations.
    {
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(memory->mutex);
        data->rebuildMovedLinearMemory(moved >> K_PAGE_SHIFT, count);
    }
    if (data->linearMemoryBacking != backing || !data->linearMemoryMappings[moved >> K_PAGE_SHIFT]) {
        testFail("cannot retry mremap with the original backing");
    }
    for (U32 i = 0; i < count; ++i) {
        if (memory->readd(moved + i * K_PAGE_SIZE) != 0x2000 + i) {
            testFail("rebuilding the group lost writes made through the checked MMU");
        }
    }
}

void testMunmapPreservesCallback() {
    ScopedTestProcess guest;
    KMemory* memory = guest.memory;
    KThread* thread = guest.thread;
    constexpr U32 before = CALL_BACK_ADDRESS - K_PAGE_SIZE;
    constexpr U32 after = CALL_BACK_ADDRESS + K_PAGE_SIZE;
    constexpr U32 callbackPage = CALL_BACK_ADDRESS >> K_PAGE_SHIFT;
    constexpr U32 fixed = K_MAP_ANONYMOUS | K_MAP_PRIVATE | K_MAP_FIXED;
    constexpr U32 rw = K_PROT_READ | K_PROT_WRITE;
    const U32 callbackFlags = memory->getPageFlags(callbackPage);
    const U32 callbackData = memory->readd(CALL_BACK_ADDRESS);
    // Cover the callback alone, in a wider range, and after it ran as code.
    for (bool code : {false, true}) {
        if (code) {
            getMemData(memory)->getOrCreateCodePage(CALL_BACK_ADDRESS);
        }
        if (memory->mmap(thread, before, K_PAGE_SIZE, rw, fixed, -1, 0) != before ||
            memory->mmap(thread, after, K_PAGE_SIZE, rw, fixed, -1, 0) != after) {
            testFail("cannot map the pages around the callback");
            return;
        }
        if (memory->unmap(CALL_BACK_ADDRESS, K_PAGE_SIZE) || !memory->isPageMapped(callbackPage - 1) ||
            !memory->isPageMapped(callbackPage + 1) || memory->unmap(before, 3 * K_PAGE_SIZE) ||
            memory->isPageMapped(callbackPage - 1) || memory->isPageMapped(callbackPage + 1)) {
            testFail("munmap around the callback did not remove exactly the guest pages");
        }
        if (memory->getPageFlags(callbackPage) != callbackFlags || memory->readd(CALL_BACK_ADDRESS) != callbackData) {
            testFail("munmap removed the callback page");
            return;
        }
    }
}

void testShmdtReusedAddress() {
    ScopedTestProcess guest;
    KMemory* memory = guest.memory;
    KThread* thread = guest.thread;
    const U32 id = KSystem::shmget(thread, 0, 3 * K_PAGE_SIZE, 0600);
    const U32 otherId = KSystem::shmget(thread, 0, K_PAGE_SIZE, 0600);
    // The second attachment is removed by shmdt, then by munmap.
    for (bool detachOther : {true, false}) {
        U32 base = 0, other = 0;
        if (KSystem::shmat(thread, id, 0, 0, 0, &base) || memory->unmap(base, K_PAGE_SIZE) ||
            KSystem::shmat(thread, otherId, base, 0, 0, &other) || other != base) {
            testFail("cannot attach at the start of a split attachment");
            return;
        }
        const U32 page = base >> K_PAGE_SHIFT;
        memory->writed(base + K_PAGE_SIZE, 0x1234abcd);
        if (detachOther ? KSystem::shmdt(thread, base) : memory->unmap(base, K_PAGE_SIZE)) {
            testFail("cannot remove the newer attachment");
        }
        if (memory->isPageMapped(page) || !memory->canRead(base + K_PAGE_SIZE, 2 * K_PAGE_SIZE) ||
            memory->readd(base + K_PAGE_SIZE) != 0x1234abcd) {
            testFail("removing the newer attachment changed the older one");
        }
        if (KSystem::shmdt(thread, base) || memory->isPageMapped(page + 1) || memory->isPageMapped(page + 2)) {
            testFail("shmdt left the older attachment mapped");
        }
        if (KSystem::shmdt(thread, base) != (U32)-K_EINVAL) {
            testFail("shmdt kept a record of a detached segment");
        }
    }
}

void testShmdtUnmappedOlderAttachment() {
    ScopedTestProcess guest;
    KMemory* memory = guest.memory;
    KThread* thread = guest.thread;
    const U32 id = KSystem::shmget(thread, 0, 3 * K_PAGE_SIZE, 0600);
    const U32 otherId = KSystem::shmget(thread, 0, K_PAGE_SIZE, 0600);
    U32 base = 0, other = 0;
    if (KSystem::shmat(thread, id, 0, 0, 0, &base) || memory->unmap(base, K_PAGE_SIZE) ||
        KSystem::shmat(thread, otherId, base, 0, 0, &other) || other != base) {
        testFail("cannot reuse the start of a split attachment");
        return;
    }
    const auto original = guest.process->getSHM(id);
    const auto replacement = guest.process->getSHM(otherId);
    if (original->nattch != 1 || replacement->nattch != 1) {
        testFail("reusing the base lost a live attachment");
    }
    if (memory->unmap(base + K_PAGE_SIZE, 2 * K_PAGE_SIZE)) {
        testFail("cannot unmap the remaining pages of the older attachment");
        return;
    }
    if (original->nattch || replacement->nattch != 1) {
        testFail("munmap did not retire exactly the older attachment");
    }
    if (KSystem::shmdt(thread, base) || memory->isPageMapped(base >> K_PAGE_SHIFT) ||
        original->nattch || replacement->nattch) {
        testFail("detaching the replacement left a mapping or attachment record");
    }
    if (KSystem::shmdt(thread, base) != (U32)-K_EINVAL) {
        testFail("shmdt succeeded for a fully unmapped older attachment");
    }
}

void testShmdtFullyUnmapped() {
    ScopedTestProcess guest;
    KMemory* memory = guest.memory;
    KThread* thread = guest.thread;
    const U32 id = KSystem::shmget(thread, 0, K_PAGE_SIZE, 0600);
    for (bool replace : {false, true}) {
        U32 base = 0;
        if (KSystem::shmat(thread, id, 0, 0, 0, &base)) {
            testFail("cannot attach shared page");
            return;
        }
        if (replace) {
            if (memory->mmap(thread, base, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE,
                    K_MAP_FIXED | K_MAP_PRIVATE | K_MAP_ANONYMOUS, -1, 0) != base) {
                testFail("cannot replace shared page");
                return;
            }
            memory->writed(base, 0x1234abcd);
        } else if (memory->unmap(base, K_PAGE_SIZE)) {
            testFail("cannot unmap shared page");
            return;
        }
        if (guest.process->getSHM(id)->nattch) {
            testFail("removing the last shared page left an attachment (replace=%d)", replace);
        }
        if (KSystem::shmdt(thread, base) != (U32)-K_EINVAL) {
            testFail("shmdt succeeded without a matching page (replace=%d)", replace);
        }
        if (replace && (!memory->canRead(base, K_PAGE_SIZE) || memory->readd(base) != 0x1234abcd)) {
            testFail("shmdt changed the anonymous replacement");
        }
    }
}

void testShmdtCloneSnapshot() {
    ScopedTestProcess parent;
    const U32 id = KSystem::shmget(parent.thread, 0, K_PAGE_SIZE, 0600);
    U32 base = 0;
    if (KSystem::shmat(parent.thread, id, 0, 0, 0, &base)) {
        testFail("cannot attach shared page before clone");
        return;
    }
    const auto shm = parent.process->getSHM(id);
    auto child = std::make_shared<KProcess>(KSystem::getNextThreadId());
    child->memory = KMemory::create(child.get());
    // Unmap in the parent after the page snapshot but before clone returns.
    parent.process->setTestAfterCloneSnapshotLocksReleasedHook([&]() {
        if (parent.memory->unmap(base, K_PAGE_SIZE)) {
            testFail("cannot unmap shared page in parent");
        }
    });
    child->cloneMemoryAndProcessForTest(parent.process, false);
    parent.process->setTestAfterCloneSnapshotLocksReleasedHook(nullptr);
    const U32 page = base >> K_PAGE_SHIFT;
    if (parent.memory->isPageMapped(page) || !child->memory->isPageMapped(page) || shm->nattch != 1) {
        testFail("parent munmap did not leave exactly the child's attachment");
    }
    if (child->shmdt(base) || child->memory->isPageMapped(page) || shm->nattch) {
        testFail("child could not detach the inherited shared page");
    }
}

void testShmdtPreparationFailure() {
    ScopedTestProcess guest;
    KMemory* memory = guest.memory;
    KThread* thread = guest.thread;
    const U32 id = KSystem::shmget(thread, 0, 3 * K_PAGE_SIZE, 0600);
    U32 base = 0;
    if (KSystem::shmat(thread, id, 0, 0, 0, &base)) {
        testFail("cannot prepare split attachment");
        return;
    }
    const U32 middle = base + K_PAGE_SIZE;
    const U32 last = middle + K_PAGE_SIZE;
    if (memory->mmap(thread, middle, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE,
            K_MAP_ANONYMOUS | K_MAP_PRIVATE | K_MAP_FIXED, -1, 0) != middle) {
        testFail("cannot split attachment");
        return;
    }
    memory->writed(base, 0x11);
    memory->writed(middle, 0x22);
    memory->writed(last, 0x33);
    // Only the final fragment needs code invalidation. Failure there must
    // leave the first fragment and the replacement available for retry.
    if (memory->mprotect(thread, last, K_PAGE_SIZE, K_PROT_READ | K_PROT_EXEC)) {
        testFail("cannot protect executable attachment fragment");
        return;
    }
    getMemData(memory)->getOrCreateCodePage(last);
    memory->setTestFailCodeInvalidationPreparation(true);
    U32 result = KSystem::shmdt(thread, base);
    memory->setTestFailCodeInvalidationPreparation(false);
    if (result != (U32)-K_ENOMEM || !memory->canRead(base, 3 * K_PAGE_SIZE) ||
        memory->readd(base) != 0x11 || memory->readd(middle) != 0x22 || memory->readd(last) != 0x33) {
        testFail("failed shmdt changed a fragment or its replacement");
    }
    if (KSystem::shmdt(thread, base) || memory->isPageMapped(base >> K_PAGE_SHIFT) ||
        memory->isPageMapped(last >> K_PAGE_SHIFT) || !memory->canRead(middle, K_PAGE_SIZE) ||
        memory->readd(middle) != 0x22) {
        testFail("shmdt retry did not remove exactly the original fragments");
    }
}

static void checkMremapFallback(U32 firstFree, U32 prot) {
    ScopedTestProcess guest;
    KMemory* memory = guest.memory;
    KThread* thread = guest.thread;
    constexpr U32 old = 0x08000000;
    constexpr U32 oldSize = 2 * K_PAGE_SIZE;
    constexpr U32 newSize = 16 * K_PAGE_SIZE;
    constexpr U32 stack = 0x07000000;
    constexpr U32 high = (U32)ADDRESS_PROCESS_MMAP_START << K_PAGE_SHIFT;
    constexpr U32 low = (U32)ADDRESS_PROCESS_MMAP_LOW_START << K_PAGE_SHIFT;
    constexpr U32 rw = K_PROT_READ | K_PROT_WRITE;
    constexpr U32 word = 0x1234abcd;
    auto map = [&](U32 address, U32 len, U32 permissions) {
        return memory->mmap(thread, address, len, permissions,
            K_MAP_ANONYMOUS | K_MAP_PRIVATE | K_MAP_FIXED, -1, 0) == address;
    };

    // Block in-place growth and leave fewer than 16 pages above the callback.
    if (!map(old, oldSize, rw) || !map(old + oldSize, K_PAGE_SIZE, K_PROT_NONE) ||
        !map(high, CALL_BACK_ADDRESS - high, K_PROT_NONE) ||
        (firstFree > low && !map(low, firstFree - low, K_PROT_NONE)) ||
        !map(stack, 0x10000, rw)) {
        testFail("cannot prepare mremap fallback");
        return;
    }

    // Leave the second page untouched to exercise lazy backing.
    memory->writed(old, word);
    if (memory->mprotect(thread, old, oldSize, prot)) {
        testFail("cannot protect mremap source");
        return;
    }
    // Catch guest faults if moving protected pages uses guest reads or writes.
    thread->cpu->reg[4].u32 = stack + 0x10000;
    thread->cpu->stackMask = 0xffffffffu;
    guest.process->sigActions[K_SIGSEGV].handlerAndSigAction = stack;
    U32 moved;
    try {
        moved = memory->mremap(thread, old, oldSize, newSize, 1 /* MREMAP_MAYMOVE */);
    } catch (int) {
        testFail("prot=%u mremap raised SIGSEGV at %08x", prot, thread->lastPageFaultAddress);
        return;
    }
    if (moved != firstFree || memory->isPageMapped(old >> K_PAGE_SHIFT) ||
        memory->isPageMapped((old >> K_PAGE_SHIFT) + 1)) {
        testFail("prot=%u mremap failed to move from %08x to %08x (returned %08x)", prot, old, firstFree, moved);
        return;
    }
    // Check touched, untouched and newly added pages before growing again.
    for (U32 offset = 0; offset < newSize; offset += K_PAGE_SIZE) {
        const U32 flags = memory->getPageFlags((moved + offset) >> K_PAGE_SHIFT);
        if (!(flags & PAGE_MAPPED) || GET_PAGE_PERMISSIONS(flags) != prot) {
            testFail("mremap changed permissions at offset %x from %x to %x", offset, prot, GET_PAGE_PERMISSIONS(flags));
            return;
        }
    }
    if (memory->mremap(thread, moved, newSize, newSize + K_PAGE_SIZE, 0) != moved ||
        GET_PAGE_PERMISSIONS(memory->getPageFlags((moved + newSize) >> K_PAGE_SHIFT)) != prot) {
        testFail("prot=%u cannot grow the moved mapping with the original permissions", prot);
        return;
    }
    if (memory->mprotect(thread, moved, newSize + K_PAGE_SIZE, K_PROT_READ) ||
        memory->readd(moved) != word || memory->readd(moved + K_PAGE_SIZE) ||
        memory->readd(moved + oldSize) || memory->readd(moved + newSize)) {
        testFail("prot=%u mremap failed to preserve data or zero-fill growth", prot);
    }
}

void testMremapHighAreaExhausted() {
    const U32 savedVersion = KSystem::wineMajorVersion;
    KSystem::wineMajorVersion = 0;
    checkMremapFallback(0x10000000, K_PROT_READ | K_PROT_WRITE);
    checkMremapFallback(0x80000000, K_PROT_READ | K_PROT_WRITE);
    checkMremapFallback(0x10000000, K_PROT_READ);
    checkMremapFallback(0x80000000, K_PROT_WRITE);
    checkMremapFallback(0x10000000, K_PROT_NONE);
    KSystem::wineMajorVersion = savedVersion;
}

void testMmapStackEndAlignment() {
    auto& context = testContext();
    KMemory* memory = context.memory;
    KThread* thread = context.thread;
    KMemoryData* data = getMemData(memory);
    const U32 groupBytes = ramPageLinearMemoryPageCount() * K_PAGE_SIZE;
    const bool grouped = data->useLinearMemoryJit() && groupBytes > K_PAGE_SIZE;
    const bool enabled = grouped && !std::getenv("BOXEDWINE_ALIGN_PTHREAD_STACK_SLOW");
    constexpr U32 flags = K_MAP_PRIVATE | K_MAP_ANONYMOUS | K_MAP_STACK;
    for (U32 guardPages : {1u, 2u, 3u, 4u}) {
        const U32 guardBytes = guardPages * K_PAGE_SIZE;
        const U32 usableBytes = 256 * 1024;
        const U32 bytes = usableBytes + guardBytes;
        const U32 address = memory->mmap(thread, 0, bytes, 0, flags, -1, 0);
        if (address >= (U32)-4095) {
            testFail("anonymous stack mmap failed");
            return;
        }
        if ((enabled && ((address + bytes) & (groupBytes - 1))) ||
            (!enabled && grouped && (address & (groupBytes - 1)))) {
            testFail("anonymous stack mapping has incorrect native alignment");
        }
        if (memory->canRead(address, 1) || memory->canWrite(address + bytes - 1, 1)) {
            testFail("stack placement changed initial PROT_NONE permissions");
        }
        if (memory->mprotect(thread, address + guardBytes, usableBytes, K_PROT_READ | K_PROT_WRITE)) {
            testFail("stack usable range mprotect failed");
        }
        if (memory->canRead(address + guardBytes - 1, 1) || memory->canWrite(address, 1) ||
            !memory->canRead(address + guardBytes, usableBytes) ||
            !memory->canWrite(address + guardBytes, usableBytes)) {
            testFail("stack guard or usable range changed");
        }
        memory->writed(address + bytes - 4, 0x1234abcd);
        if (enabled) {
            if (!data->linearMemoryMappings[(address + bytes - 4) >> K_PAGE_SHIFT] ||
                *(volatile U32*)(data->linearMemoryBase + address + bytes - 4) != 0x1234abcd) {
                testFail("thread stack top has no matching linear alias");
            }
        }
        memory->unmap(address, bytes);
        if (memory->isPageMapped(address >> K_PAGE_SHIFT) ||
            memory->isPageMapped((address + bytes - 1) >> K_PAGE_SHIFT)) {
            testFail("stack unmap did not remove the requested range");
        }
    }
    // A guest-specified address remains authoritative. Fixed mappings may
    // intentionally have a partial native group at either end.
    constexpr U32 fixedAddress = 0x22401000;
    constexpr U32 fixedBytes = 5 * K_PAGE_SIZE;
    for (U32 fixedFlag : {(U32)K_MAP_FIXED, (U32)K_MAP_FIXED_NOREPLACE}) {
        const U32 address = memory->mmap(thread, fixedAddress, fixedBytes,
            K_PROT_READ | K_PROT_WRITE, flags | fixedFlag, -1, 0);
        if (address != fixedAddress) testFail("MAP_STACK changed a fixed guest address");
        if (address < (U32)-4095) memory->unmap(address, fixedBytes);
    }
    constexpr U32 hint = 0x22004000;
    const U32 hinted = memory->mmap(thread, hint, fixedBytes, K_PROT_READ, flags, -1, 0);
    if (hinted != hint) testFail("MAP_STACK changed the existing aligned hint policy");
    if (hinted < (U32)-4095) memory->unmap(hinted, fixedBytes);
    // Non-stack anonymous mappings retain start alignment.
    const U32 ordinary = memory->mmap(thread, 0, fixedBytes, K_PROT_READ,
        K_MAP_PRIVATE | K_MAP_ANONYMOUS, -1, 0);
    if (ordinary >= (U32)-4095 || (grouped && (ordinary & (groupBytes - 1)))) {
        testFail("ordinary anonymous mmap alignment changed");
    }
    if (ordinary < (U32)-4095) memory->unmap(ordinary, fixedBytes);
}


void testMmapAddressSelection() {
    auto& context = testContext();
    KMemory* memory = context.memory;
    KThread* thread = context.thread;
    KMemoryData* data = getMemData(memory);
    constexpr U32 flags = K_MAP_PRIVATE | K_MAP_ANONYMOUS;
    constexpr U32 boundary = (U32)ADDRESS_PROCESS_MMAP_START << K_PAGE_SHIFT;
    const U32 savedWineVersion = KSystem::wineMajorVersion;
    auto failed = [](U32 address) { return address >= (U32)-4095; };

    for (U32 wineVersion : {0u, 11u}) {
        KSystem::wineMajorVersion = wineVersion;

        // A hint that would run into the internal area is ignored, not ENOMEM.
        const U32 crossing = memory->mmap(thread, boundary - K_PAGE_SIZE, 2 * K_PAGE_SIZE, K_PROT_READ, flags, -1, 0);
        if (failed(crossing)) {
            testFail("mmap hint crossing the internal boundary failed instead of falling back");
        } else {
            if (crossing < boundary && crossing + 2 * K_PAGE_SIZE > boundary) {
                testFail("mmap hint fallback crossed the internal boundary");
            }
            memory->unmap(crossing, 2 * K_PAGE_SIZE);
        }

        // An occupied hint with no room above it below the boundary falls
        // back to the default search and leaves the existing mapping alone.
        const U32 fixed = boundary - 4 * K_PAGE_SIZE;
        if (memory->mmap(thread, fixed, 4 * K_PAGE_SIZE, K_PROT_READ, flags | K_MAP_FIXED, -1, 0) != fixed) {
            testFail("fixed mmap below the internal boundary failed");
            continue;
        }
        const U32 hinted = memory->mmap(thread, fixed, 4 * K_PAGE_SIZE, K_PROT_READ, flags, -1, 0);
        if (failed(hinted)) {
            testFail("occupied mmap hint failed instead of falling back");
        } else {
            if (hinted < fixed + 4 * K_PAGE_SIZE && hinted + 4 * K_PAGE_SIZE > fixed) {
                testFail("occupied mmap hint overlapped the existing mapping");
            }
            memory->unmap(hinted, 4 * K_PAGE_SIZE);
        }
        if (!memory->isPageMapped(fixed >> K_PAGE_SHIFT)) {
            testFail("occupied mmap hint removed the existing mapping");
        }
        memory->unmap(fixed, 4 * K_PAGE_SIZE);
    }

    // A range found below the boundary must also end below it.
    U32 result = 0;
    if (data->reserveAddress(ADDRESS_PROCESS_MMAP_START - 1, 2, &result, false, false, PAGE_MAPPED)) {
        testFail("reserveAddress returned a range crossing the internal boundary");
        data->setPagesInvalid(result, 2);
    }

    // When the high area is the default and it is full, guest mappings use
    // the free user address space below it. Boxedwine's own mappings do not.
    KSystem::wineMajorVersion = 0;
    std::vector<U32> filled;
    for (U32 page = ADDRESS_PROCESS_MMAP_START; page < K_NUMBER_OF_PAGES; page++) {
        if (data->mmu[page].flags == 0 && data->reserveAddress(page, 1, &result, false, false, PAGE_MAPPED) && result == page) {
            filled.push_back(page);
        }
    }
    const U32 low = memory->mmap(thread, 0, 16 * K_PAGE_SIZE, K_PROT_READ, flags, -1, 0);
    if (failed(low) || low >= boundary) {
        testFail("mmap did not fall back below a full high area");
    }
    if (!failed(low)) {
        memory->unmap(low, 16 * K_PAGE_SIZE);
    }
    const U32 internal = memory->mmap(thread, 0, K_PAGE_SIZE, K_PROT_READ, flags | K_MAP_BOXEDWINE, -1, 0);
    if (!failed(internal)) {
        testFail("internal mmap fell back into guest address space");
        memory->unmap(internal, K_PAGE_SIZE);
    }
    for (U32 page : filled) {
        data->setPagesInvalid(page, 1);
    }
    KSystem::wineMajorVersion = savedWineVersion;
}

#endif
