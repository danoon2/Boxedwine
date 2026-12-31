/*
 *  Copyright (C) 2012-2026  The BoxedWine Team
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 */

#include "boxedwine.h"
#include "kinotify.h"
#include "kpoll.h"
#include "ksignal.h"
#include "kstat.h"
#include "../../io/fsfilenode.h"
#include "../../io/fsmemnode.h"
#include "../../io/fsmemopennode.h"
#include "../../io/fsvirtualopennode.h"
#include "../../io/discimage.h"
#include "../../emulation/softmmu/kmemory_soft.h"
#include "../../emulation/softmmu/soft_ram.h"
#include "../../util/bnativeheap.h"
#ifdef BOXEDWINE_JIT
#include "../../emulation/cpu/jit/jitCodeGen.h"
#ifdef BOXEDWINE_WASM_JIT
#include "../../emulation/cpu/wasm/jitWasmCodeGen.h"
#include "../../emulation/cpu/wasm/wasmJitBatchPolicy.h"
#endif
#endif

#ifdef __TEST

#include "../cpu/testCPU.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <mutex>
#include <sys/stat.h>
#include <thread>
#include <unordered_set>

#ifdef BOXEDWINE_MSVC
#undef BOOL
#include <windows.h>
#include <winioctl.h>
#define BOOL unsigned int
#undef min
#undef max
#endif

#ifdef BOXEDWINE_ZLIB
#include "../../io/fszip.h"
#include "../../io/fszipnode.h"
#define OF(args) args
extern "C" {
#include "../../../lib/zlib/contrib/minizip/zip.h"
}
#undef OF
#endif

#ifdef __EMSCRIPTEN__
// Emscripten's libc aliases collide with the guest KProcess method names.
#undef ftruncate64
#undef pread64
#undef pwrite64
#endif

#ifdef UTIME_OMIT
#undef UTIME_OMIT
#endif

#ifdef stat64
#undef stat64
#endif

#ifdef fstat64
#undef fstat64
#endif

#ifdef lstat64
#undef lstat64
#endif

#ifdef fstatat64
#undef fstatat64
#endif

namespace {

constexpr U32 STAT_A = TEST_HEAP_ADDRESS + 0x100;
constexpr U32 STAT_B = TEST_HEAP_ADDRESS + 0x200;
constexpr U32 BUFFER = TEST_HEAP_ADDRESS + 0x300;
constexpr U32 TIMES = TEST_HEAP_ADDRESS + 0x400;
constexpr U32 UTIME_OMIT = 0x3ffffffe;
constexpr U32 TEST_CLONE_VM = 0x00000100;

struct NoThrowCodeWriteTestContext {
    U8* address;
    U32 value;
};

// Used by the Windows code-write protection test.
[[maybe_unused]] void writeNoThrowCodeForTest(void* context) noexcept {
    NoThrowCodeWriteTestContext* writeContext =
        static_cast<NoThrowCodeWriteTestContext*>(context);
    memcpy(writeContext->address, &writeContext->value,
        sizeof(writeContext->value));
}

void expectZero(const char* label, U32 value) {
    if (value) {
        testFail("%s expected 0, got %d (0x%X)", label, (S32)value, value);
    }
}

void expectU32(const char* label, U32 actual, U32 expected) {
    if (actual != expected) {
        testFail("%s expected %u (0x%X), got %u (0x%X)", label, expected, expected, actual, actual);
    }
}

void expectBytes(const char* label, const std::vector<U8>& actual, const U8* expected, U32 expectedLen) {
    if (actual.size() != expectedLen || memcmp(actual.data(), expected, expectedLen)) {
        testFail("%s bytes did not match", label);
    }
}

U32 stat64Inode(KMemory* memory, U32 address) {
    return memory->readd(address + 12);
}

U32 stat64LinkCount(KMemory* memory, U32 address) {
    return memory->readd(address + 20);
}

U32 stat64Mode(KMemory* memory, U32 address) {
    return memory->readd(address + 16);
}

U32 statxMode(KMemory* memory, U32 address) {
    return memory->readw(address + 28);
}

U32 stat64AccessSeconds(KMemory* memory, U32 address) {
    return memory->readd(address + 64);
}

U32 stat64AccessNanos(KMemory* memory, U32 address) {
    return memory->readd(address + 68);
}

void cleanupRoot(const BString& root) {
    KSystem::setProcNode(nullptr);
    Fs::shutDown();
    Fs::deleteNativeDirAndAllFilesInDir(root);
}

void initTestFileSystem(const BString& root) {
    std::filesystem::path rootPath(root.c_str());
    std::filesystem::path parentPath = rootPath.parent_path();
    if (!parentPath.empty()) {
        std::error_code error;
        std::filesystem::create_directories(parentPath, error);
        if (error) {
            testFail("native root parent %s could not be created: %s", parentPath.string().c_str(), error.message().c_str());
        }
    }
    Fs::initFileSystem(root);
}

void setTestProcNode() {
    KSystem::setProcNode(
        Fs::getNodeFromLocalPath(B(""), B("/proc"), false));
}

KProcessPtr createProcessWithMemory(KThread** thread) {
    KProcessPtr process = KProcess::create();
    process->memory = KMemory::create(process.get());
    *thread = process->createThread();
    return process;
}

std::shared_ptr<FsNode> addRegularFile(const BString& path) {
    std::shared_ptr<FsNode> parent = Fs::getNodeFromLocalPath(B(""), Fs::getParentPath(path), false);
    if (!parent) {
        return nullptr;
    }
    BString fileName = Fs::getFileNameFromPath(path);
    return Fs::addFileNode(path, B(""), Fs::getNativePathFromParentAndLocalFilename(parent, fileName), false, parent);
}

void expectU64(const char* label, U64 actual, U64 expected) {
    if (actual != expected) {
        testFail("%s expected %llu (0x%llX), got %llu (0x%llX)", label,
            (unsigned long long)expected, (unsigned long long)expected,
            (unsigned long long)actual, (unsigned long long)actual);
    }
}

class TestEvent {
public:
    void signal() {
        std::lock_guard<std::mutex> lock(mutex);
        signaled = true;
        condition.notify_all();
    }

    bool wait(U32 timeoutMs) {
        std::unique_lock<std::mutex> lock(mutex);
        return condition.wait_for(lock, std::chrono::milliseconds(timeoutMs), [this]() { return signaled; });
    }

private:
    std::mutex mutex;
    std::condition_variable condition;
    bool signaled = false;
};

class TestPausePoint {
public:
    void pause() {
        std::unique_lock<std::mutex> lock(mutex);
        reached = true;
        condition.notify_all();
        condition.wait(lock, [this]() { return released; });
    }

    bool waitUntilReached(U32 timeoutMs) {
        std::unique_lock<std::mutex> lock(mutex);
        return condition.wait_for(lock, std::chrono::milliseconds(timeoutMs), [this]() { return reached; });
    }

    void release() {
        std::lock_guard<std::mutex> lock(mutex);
        released = true;
        condition.notify_all();
    }

private:
    std::mutex mutex;
    std::condition_variable condition;
    bool reached = false;
    bool released = false;
};

class TestBarrier {
public:
    bool arriveAndWait(U32 participantCount, U32 timeoutMs) {
        std::unique_lock<std::mutex> lock(mutex);
        ++arrived;
        condition.notify_all();
        return condition.wait_for(lock, std::chrono::milliseconds(timeoutMs),
            [&]() { return arrived >= participantCount; });
    }

private:
    std::mutex mutex;
    std::condition_variable condition;
    U32 arrived = 0;
};

class RehashThrowValue {
public:
    RehashThrowValue() = default;

    explicit RehashThrowValue(U32 value) : value(value) {
    }

    RehashThrowValue(const RehashThrowValue& other) : value(other.value) {
        if (failTransfer) {
            throw std::bad_alloc();
        }
    }

    RehashThrowValue(RehashThrowValue&& other) : value(other.value) {
        if (failTransfer) {
            throw std::bad_alloc();
        }
    }

    RehashThrowValue& operator=(const RehashThrowValue&) = default;
    RehashThrowValue& operator=(RehashThrowValue&&) = default;

    static bool failTransfer;
    U32 value = 0;
};

bool RehashThrowValue::failTransfer = false;

class BHashConstructorThrowValue {
public:
    BHashConstructorThrowValue() {
        if (failConstruction) {
            throw std::bad_alloc();
        }
    }

    static bool failConstruction;
};

bool BHashConstructorThrowValue::failConstruction = false;

class BHashThrowingMoveValue {
public:
    BHashThrowingMoveValue() = default;
    BHashThrowingMoveValue(const BHashThrowingMoveValue&) = default;
    BHashThrowingMoveValue(BHashThrowingMoveValue&&) noexcept(false) {}
    BHashThrowingMoveValue& operator=(const BHashThrowingMoveValue&) = default;
    BHashThrowingMoveValue& operator=(BHashThrowingMoveValue&&) noexcept(false) {
        return *this;
    }
};


// The open-handle registry is also used by unlink/rename to invoke virtual
// methods. Neither construction nor destruction may expose a partial object.
class OpenLifetimeTestNode final : public FsMemNode {
public:
    OpenLifetimeTestNode() : FsMemNode(1, 1, B("/open-lifetime")) {}
    U32 handleCount() {
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(openNodesMutex);
        return openNodes.size();
    }
    void reopenHandles() {
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(openNodesMutex);
        openNodes.for_each([](KListNode<FsOpenNode*>* entry) {
            entry->data->reopen();
        });
    }
private:
    FsOpenNode* openImpl(U32 flags) override;
};

class OpenLifetimeTestHandle final : public FsVirtualOpenNode {
public:
    OpenLifetimeTestHandle(const std::shared_ptr<OpenLifetimeTestNode>& node, U32 flags)
        : FsVirtualOpenNode(node, flags), owner(node) {
        expectU32("handle hidden until construction finishes", owner->handleCount(), 0);
        alive = true;
    }
    ~OpenLifetimeTestHandle() override {
        expectU32("handle hidden before destruction begins", owner->handleCount(), 0);
        alive = false;
    }
    U32 readNative(U8*, U32) override { return 0; }
    U32 writeNative(U8*, U32 len) override { return len; }
    void reopen() override {
        if (!alive) {
            testFail("open-handle callback reached a partially alive object");
        }
    }
private:
    std::shared_ptr<OpenLifetimeTestNode> owner;
    bool alive = false;
};

FsOpenNode* OpenLifetimeTestNode::openImpl(U32 flags) {
    return new OpenLifetimeTestHandle(
        std::static_pointer_cast<OpenLifetimeTestNode>(shared_from_this()), flags);
}

class PositionedReadTestOpenNode final : public FsOpenNode {
public:
    static constexpr S64 HIGH_OFFSET = 0x100000000000LL;

    explicit PositionedReadTestOpenNode(const std::shared_ptr<FsNode>& node)
        : FsOpenNode(node, K_O_RDWR) {}

    S64 length() override { return HIGH_OFFSET + 16; }
    bool setLength(S64) override { return true; }
    S64 getFilePointer() override {
        ++getPositionCalls;
        if (failNextGetFilePointer) {
            failNextGetFilePointer = false;
            return -1;
        }
        return position;
    }
    S64 seek(S64 pos) override {
        ++seekCalls;
        if (failNextSeek) {
            failNextSeek = false;
            return -1;
        }
        if (pos == failSeekPosition) {
            failSeekPosition = std::numeric_limits<S64>::min();
            return -1;
        }
        position = pos;
        return position;
    }
    U32 map(KThread*, U32, U32, S32, S32, U64) override { return 0; }
    bool canMap() override { return true; }
    U32 ioctl(KThread*, U32) override { return -K_EINVAL; }
    void setAsync(bool value) override { async = value; }
    bool isAsync() override { return async; }
    void waitForEvents(BOXEDWINE_CONDITION&, U32) override {}
    bool isWriteReady() override { return true; }
    bool isReadReady() override { return true; }
    U32 readNative(U8* buffer, U32 len) override {
        ++readCalls;
        for (U32 i = 0; i < len; ++i) {
            S64 current = position + i;
            buffer[i] = current >= HIGH_OFFSET && current < HIGH_OFFSET + 4
                ? highBytes[(size_t)(current - HIGH_OFFSET)]
                : priorCursorByte;
        }
        position += len;
        return len;
    }
    U32 writeNative(U8*, U32) override { return -K_EIO; }
    void close() override { open = false; }
    void reopen() override { open = true; }
    bool isOpen() override { return open; }

    S64 position = 0;
    bool failNextSeek = false;
    bool failNextGetFilePointer = false;
    S64 failSeekPosition = std::numeric_limits<S64>::min();
    U32 getPositionCalls = 0;
    U32 seekCalls = 0;
    U32 readCalls = 0;
    U8 priorCursorByte = 0x31;
    U8 highBytes[4] = {0x91, 0x82, 0x73, 0x64};

private:
    bool async = false;
    bool open = true;
};

class RetirementWriteTestOpenNode final : public FsOpenNode {
public:
    enum class FailureMode {
        None,
        Error,
        ShortWrite
    };

    explicit RetirementWriteTestOpenNode(const std::shared_ptr<FsNode>& node)
        : FsOpenNode(node, K_O_RDWR), bytes(K_PAGE_SIZE, 0) {}

    S64 length() override { return (S64)bytes.size(); }
    bool setLength(S64 len) override {
        if (len < 0) {
            return false;
        }
        bytes.resize((size_t)len);
        if (position > len) {
            position = len;
        }
        return true;
    }
    S64 getFilePointer() override { return position; }
    S64 seek(S64 pos) override {
        if (pos < 0) {
            return -1;
        }
        position = pos;
        return position;
    }
    U32 map(KThread*, U32, U32, S32, S32, U64) override { return 0; }
    bool canMap() override { return true; }
    U32 ioctl(KThread*, U32) override { return -K_EINVAL; }
    void setAsync(bool value) override { async = value; }
    bool isAsync() override { return async; }
    void waitForEvents(BOXEDWINE_CONDITION&, U32) override {}
    bool isWriteReady() override { return true; }
    bool isReadReady() override { return true; }
    U32 readNative(U8* buffer, U32 len) override {
        if (position < 0 || (U64)position >= bytes.size()) {
            return 0;
        }
        U32 count = (U32)std::min<U64>(len, bytes.size() - (U64)position);
        memcpy(buffer, bytes.data() + (size_t)position, count);
        position += count;
        return count;
    }
    U32 writeNative(U8* buffer, U32 len) override {
        FsWriteResult result = writeNativeAt(buffer, (U64)position, len);
        position += (S64)result.bytesWritten;
        return result.error ? (U32)result.error : (U32)result.bytesWritten;
    }
    FsWriteResult writeNativeAt(U8* buffer, U64 offset, U32 len) override {
        ++writeCalls;
        FsWriteResult result;
        if (failureMode == FailureMode::Error) {
            result.error = -K_EIO;
            return result;
        }
        if (offset >= bytes.size()) {
            return result;
        }
        U32 available = (U32)std::min<U64>(len, bytes.size() - offset);
        U32 count = available;
        if (failureMode == FailureMode::ShortWrite) {
            count = std::min(count, shortWriteBytes);
        }
        if (count) {
            memcpy(bytes.data() + (size_t)offset, buffer, count);
        }
        result.bytesWritten = count;
        if (beforeWriteReturn) {
            beforeWriteReturn();
        }
        return result;
    }
    void close() override { open = false; }
    void reopen() override { open = true; }
    bool isOpen() override { return open; }

    std::vector<U8> bytes;
    FailureMode failureMode = FailureMode::None;
    U32 shortWriteBytes = 0;
    U32 writeCalls = 0;
    std::function<void()> beforeWriteReturn;

private:
    S64 position = 0;
    bool async = false;
    bool open = true;
};

} // namespace

void testReadOnlyCreatePreservesZipFile() {
#ifdef BOXEDWINE_ZLIB
    const BString root = B("tmp/test-readonly-create-zip-root");
    cleanupRoot(root);
    initTestFileSystem(root);
    const BString archivePath = root.stringByApppendingPath(B("fixture.zip"));
    const char payload[] = "existing map data";
    const char* names[] = {"stored.map", "deflated.map"};
    zipFile archive = zipOpen64(archivePath.c_str(), APPEND_STATUS_CREATE);
    if (!archive) {
        testFail("could not create ZIP open fixture");
        cleanupRoot(root);
        return;
    }
    for (int i = 0; i < 2; ++i) {
        zip_fileinfo info = {};
        info.tmz_date.tm_year = 2003;
        info.tmz_date.tm_mday = 1;
        expectZero("open ZIP fixture member", zipOpenNewFileInZip64(archive,
            names[i], &info, nullptr, 0, nullptr, 0, nullptr,
            i ? Z_DEFLATED : 0, Z_DEFAULT_COMPRESSION, 0));
        expectZero("write ZIP fixture member", zipWriteInFileInZip(archive, payload, sizeof(payload)));
        expectZero("close ZIP fixture member", zipCloseFileInZip(archive));
    }
    expectZero("close ZIP fixture", zipClose(archive, nullptr));

    bool previousCacheReads = KSystem::cacheReads;
    KSystem::cacheReads = false;
    {
        std::shared_ptr<FsZip> zip = std::make_shared<FsZip>();
        if (!zip->init(archivePath, B(""))) {
            testFail("could not mount ZIP open fixture");
        } else {
            for (const char* name : names) {
                std::shared_ptr<FsNode> node = Fs::getNodeFromLocalPath(B("/"), BString::copy(name), false);
                if (!node) {
                    testFail("ZIP fixture member not found: %s", name);
                    continue;
                }
                // Wine uses this for GENERIC_READ + OPEN_ALWAYS, as Halo does
                // for its maps. O_CREAT must preserve existing ZIP contents.
                errno = 0;
                {
                    FsOpenNodePtr exclusive(node->open(K_O_CREAT | K_O_EXCL | K_O_RDONLY));
                    if (exclusive || errno != EEXIST) testFail("exclusive create accepted an existing ZIP entry");
                }
                for (U32 flags : {K_O_RDONLY | K_O_CREAT, K_O_RDONLY}) {
                    FsOpenNodePtr file(node->open(flags));
                    if (!file) {
                        testFail("could not open ZIP fixture member: %s", name);
                        continue;
                    }
                    expectU64("ZIP file length after read-only create", file->length(), sizeof(payload));
                    std::vector<U8> bytes(sizeof(payload));
                    U32 count = file->readNative(bytes.data(), (U32)bytes.size());
                    bytes.resize(count);
                    expectBytes("ZIP data after read-only create", bytes, (const U8*)payload, sizeof(payload));
                    file->close();
                }
            }
        }
    }
    KSystem::cacheReads = previousCacheReads;
    cleanupRoot(root);
#endif
}

#ifdef BOXEDWINE_ZLIB
static void runZipRandomAccess(U64 cacheLimit) {
    const U64 previousCacheLimit = FsZip::inflatedCacheLimit;
    FsZip::inflatedCacheLimit = cacheLimit;
    const BString root = B("tmp/test-zip-random-access-root");
    cleanupRoot(root);
    initTestFileSystem(root);
    const BString archivePath = root.stringByApppendingPath(B("fixture.zip"));
    std::vector<U8> payload(8 * 1024 * 1024 + 123);
    U32 random = 12345;
    for (size_t i = 0; i < payload.size(); ++i) {
        random = random * 1664525 + 1013904223;
        payload[i] = (i % 31 < 20) ? (U8)(i >> 12) : (U8)(random >> 24);
    }
    zipFile archive = zipOpen64(archivePath.c_str(), APPEND_STATUS_CREATE);
    if (!archive) {
        testFail("could not create random-access ZIP fixture");
        FsZip::inflatedCacheLimit = previousCacheLimit;
        cleanupRoot(root);
        return;
    }
    const char* names[] = {"deflated", "other", "stored", "large", "damaged"};
    for (int i = 0; i < 5; ++i) {
        zip_fileinfo info = {};
        info.tmz_date.tm_year = 2026;
        info.tmz_date.tm_mday = 1;
        expectZero("open random-access ZIP member", zipOpenNewFileInZip64(archive,
            names[i], &info, nullptr, 0, nullptr, 0, nullptr,
            i == 2 ? 0 : Z_DEFLATED, Z_DEFAULT_COMPRESSION, 0));
        if (i == 3) {
            // Exceed the index budget without allocating a large fixture in RAM.
            std::vector<U8> chunk(1024 * 1024, 0xAB);
            for (int block = 0; block < 132; ++block) {
                expectZero("write large ZIP member", zipWriteInFileInZip(archive, chunk.data(), (U32)chunk.size()));
            }
        } else {
            expectZero("write random-access ZIP member", zipWriteInFileInZip(archive, payload.data(), (U32)payload.size()));
        }
        expectZero("close random-access ZIP member", zipCloseFileInZip(archive));
    }
    expectZero("close random-access ZIP", zipClose(archive, nullptr));
    // Preserve the ZIP directory but introduce an invalid DEFLATE block type.
    unzFile damageReader = unzOpen64(archivePath.c_str());
    U64 firstEntry = unzGetOffset64(damageReader);
    expectZero("locate damaged member", unzLocateFile(damageReader, "damaged", 1));
    fsZipInfo damagedInfo;
    damagedInfo.offset = unzGetOffset64(damageReader);
    damagedInfo.length = payload.size();
    damagedInfo.compressionMethod = Z_DEFLATED;
    expectZero("open damaged member", unzOpenCurrentFile(damageReader));
    U64 damagedOffset = unzGetCurrentFileZStreamPos64(damageReader);
    unzClose(damageReader);
    FILE* damageWriter = fopen(archivePath.c_str(), "r+b");
    if (!damageWriter) {
        testFail("could not corrupt ZIP fixture");
    } else {
        fseek(damageWriter, (long)damagedOffset, SEEK_SET);
        fputc(7, damageWriter);
        fclose(damageWriter);
    }
    bool previousCacheReads = KSystem::cacheReads;
    KSystem::cacheReads = false;
    {
        auto zip = std::make_shared<FsZip>();
        if (!zip->init(archivePath, B(""))) {
            testFail("could not mount random-access ZIP");
        } else {
            std::vector<FsOpenNodePtr> files;
            for (int i = 0; i < 4; ++i) {
                auto node = Fs::getNodeFromLocalPath(B("/"), BString::copy(names[i]), false);
                files.emplace_back(node->open(K_O_RDONLY));
            }
            // Two independent handles on the same compressed entry plus another
            // entry exercise both cursor changes and snapshot ownership.
            files.emplace_back(files[0]->node->open(K_O_RDONLY));
            auto verify = [&](FsOpenNode* file, U64 offset, U32 count) {
                expectU64("ZIP seek", file->seek(offset), offset);
                U32 expected = offset >= payload.size() ? 0 : (U32)std::min<U64>(count, payload.size() - offset);
                std::vector<U8> bytes(count);
                U32 read = file->readNative(bytes.data(), count);
                expectU32("ZIP random read length", read, expected);
                if (read == expected && expected && memcmp(bytes.data(), payload.data() + offset, expected)) {
                    testFail("ZIP random read mismatch at %llu", (unsigned long long)offset);
                }
                expectU64("ZIP cursor after read", file->getFilePointer(), offset + expected);
            };
            for (U32 round = 0; round < 50; ++round) {
                for (int index : {0, 1, 2, 4}) {
                    verify(files[index].get(), payload.size() - 6000 - round * 17, 4096);
                    verify(files[index].get(), 4096 + round * 7919, 4096);
                    verify(files[index].get(), 3 * 1024 * 1024 - 19, 1024 * 1024 + 71);
                }
            }
#ifdef BOXEDWINE_MULTI_THREADED
            std::atomic<bool> concurrentFailure(false);
            auto concurrentReads = [&](FsOpenNode* file, U32 seed) {
                U8 bytes[4096];
                for (U32 i = 0; i < 100; ++i) {
                    seed = seed * 1664525 + 1013904223;
                    U64 offset = seed % (payload.size() - sizeof(bytes));
                    if (file->seek(offset) != (S64)offset || file->readNative(bytes, sizeof(bytes)) != sizeof(bytes) ||
                        memcmp(bytes, payload.data() + offset, sizeof(bytes))) {
                        concurrentFailure = true;
                    }
                }
            };
            std::thread readerA(concurrentReads, files[0].get(), 123);
            std::thread readerB(concurrentReads, files[4].get(), 456);
            std::thread readerC(concurrentReads, files[1].get(), 789);
            readerA.join();
            readerB.join();
            readerC.join();
            expectZero("concurrent ZIP handles preserve data", concurrentFailure.load());
#endif
            for (int index : {0, 1, 2, 4}) {
                auto& file = files[index];
                verify(file.get(), payload.size() - 10, 4096);
                verify(file.get(), payload.size() + ((U64)1 << 32), 4096);
                S64 before = file->getFilePointer();
                expectU64("reject negative ZIP seek", file->seek(-1), (U64)-K_EINVAL);
                expectU64("negative seek preserves cursor", file->getFilePointer(), before);
                file->close();
                expectZero("ZIP is closed", file->isOpen());
                U8 byte;
                expectU32("read closed ZIP handle", file->readNative(&byte, 1), -K_EBADF);
                expectU64("seek closed ZIP handle", file->seek(0), (U64)-K_EBADF);
                file->reopen();
                expectU32("ZIP reopened", file->isOpen(), 1);
                verify(file.get(), 0, 100);
            }
            U8 byte = 0;
            files[3]->seek(131 * 1024 * 1024);
            expectU32("large ZIP read after index eviction", files[3]->readNative(&byte, 1), 1);
            expectU32("large ZIP byte", byte, 0xAB);
            files[3]->seek(0);
            expectU32("large ZIP rewind after eviction", files[3]->readNative(&byte, 1), 1);
            verify(files[0].get(), 7 * 1024 * 1024, 4096);
            // Every read so far must leave the contents exclusively in the ZIP.
            for (auto& file : files) {
                if (Fs::doesNativePathExist(file->node->nativePath)) {
                    testFail("random ZIP reads extracted a member");
                }
            }
#ifdef __linux__
            auto descriptors = []() {
                return std::distance(std::filesystem::directory_iterator("/proc/self/fd"), std::filesystem::directory_iterator());
            };
            auto before = descriptors();
            for (int i = 0; i < 200; ++i) {
                FsOpenNodePtr file(files[2]->node->open(K_O_RDONLY));
            }
            expectU64("stored ZIP destructor closes descriptor", descriptors(), before);
#endif
            // A position beyond the real deflate stream used to loop forever in
            // setupZipRead. Bypass the open-node EOF clamp to test that path.
            expectU32("unexpected EOF while skipping", zip->readZip(firstEntry, payload.size() + 99, &byte, 1), -K_EIO);
            verify(files[0].get(), 0, 4096);
            auto damaged = std::dynamic_pointer_cast<FsFileNode>(Fs::getNodeFromLocalPath(B("/"), B("damaged"), false));
            FsOpenNodePtr bad(damaged->open(K_O_RDONLY));
            expectU32("invalid deflate read", bad->readNative(&byte, 1), -K_EIO);
            expectU64("failed read preserves cursor", bad->getFilePointer(), 0);
            bad->seek(1024 * 1024);
            expectU32("invalid deflate skip", bad->readNative(&byte, 1), -K_EIO);
            auto damagedZip = std::make_shared<FsZipNode>(damagedInfo, zip);
            expectZero("failed extraction reports failure", damagedZip->moveToFileSystem(damaged));
            expectZero("failed extraction removes partial output", Fs::doesNativePathExist(damaged->nativePath));
            verify(files[1].get(), 2 * 1024 * 1024, 4096);
        }
    }
    KSystem::cacheReads = previousCacheReads;
    FsZip::inflatedCacheLimit = previousCacheLimit;
    cleanupRoot(root);
}
#endif

void testZipRandomAccess() {
#ifdef BOXEDWINE_ZLIB
    runZipRandomAccess(0); // checkpoints alone
    runZipRandomAccess(FsZip::inflatedCacheLimit);
    runZipRandomAccess(192 * 1024); // evict constantly
#endif
}

void testZipInflatedCache() {
#ifdef BOXEDWINE_ZLIB
    const BString root = B("tmp/test-zip-inflated-cache-root");
    cleanupRoot(root);
    initTestFileSystem(root);
    const BString archivePath = root.stringByApppendingPath(B("fixture.zip"));
    // Two library-sized entries, one with a bad CRC, and one larger than the
    // cache.
    const char* names[] = {"a", "b", "corrupt", "pak"};
    const U32 sizes[] = {900 * 1024 + 7, 1300 * 1024 + 11, 700 * 1024, 17 * 1024 * 1024};
    auto byteAt = [](U32 entry, U64 offset) {
        U32 value = (U32)offset * 2654435761u + entry;
        return (U8)((offset % 5) ? (value >> 24) : (offset >> 12));
    };
    zipFile archive = zipOpen64(archivePath.c_str(), APPEND_STATUS_CREATE);
    if (!archive) {
        testFail("could not create inflated-cache ZIP fixture");
        cleanupRoot(root);
        return;
    }
    for (U32 i = 0; i < 4; ++i) {
        std::vector<U8> data(sizes[i]);
        for (U32 j = 0; j < sizes[i]; ++j) {
            data[j] = byteAt(i, j);
        }
        zip_fileinfo info = {};
        info.tmz_date.tm_year = 2026;
        info.tmz_date.tm_mday = 1;
        // A wrong CRC is only noticed when the last byte is inflated.
        expectZero("open cached ZIP member", zipOpenNewFileInZip2_64(archive, names[i], &info, nullptr, 0,
            nullptr, 0, nullptr, Z_DEFLATED, 1, i == 2, 0));
        if (i == 2) {
            uLongf bound = compressBound(sizes[i]);
            std::vector<U8> packed(bound);
            z_stream stream = {};
            deflateInit2(&stream, 1, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY);
            stream.next_in = data.data();
            stream.avail_in = sizes[i];
            stream.next_out = packed.data();
            stream.avail_out = (uInt)bound;
            expectU32("deflate bad-CRC member", deflate(&stream, Z_FINISH), Z_STREAM_END);
            U32 packedSize = (U32)stream.total_out;
            deflateEnd(&stream);
            expectZero("write bad-CRC member", zipWriteInFileInZip(archive, packed.data(), packedSize));
            expectZero("close bad-CRC member", zipCloseFileInZipRaw64(archive, sizes[i], 0x12345678));
        } else {
            expectZero("write cached ZIP member", zipWriteInFileInZip(archive, data.data(), sizes[i]));
            expectZero("close cached ZIP member", zipCloseFileInZip(archive));
        }
    }
    expectZero("close inflated-cache ZIP", zipClose(archive, nullptr));

    const U64 previousCacheLimit = FsZip::inflatedCacheLimit;
    bool previousCacheReads = KSystem::cacheReads;
    KSystem::cacheReads = false;
    for (U64 limit : {(U64)0, (U64)256 * 1024, (U64)8 * 1024 * 1024}) {
        FsZip::inflatedCacheLimit = limit;
        auto zip = std::make_shared<FsZip>();
        if (!zip->init(archivePath, B(""))) {
            testFail("could not mount inflated-cache ZIP");
            break;
        }
        // Mounting again keeps the first mount's nodes, so read by zip offset.
        unzFile directory = unzOpen64(archivePath.c_str());
        U64 offsets[4];
        for (U32 i = 0; i < 4; ++i) {
            expectZero("locate cached ZIP member", unzLocateFile(directory, names[i], 1));
            // unzLocateFile leaves num_file valid, so the offset is too.
            offsets[i] = unzGetOffset64(directory);
        }
        unzClose(directory);
        auto check = [&](U32 entry, U64 offset, U32 count) {
            std::vector<U8> bytes(count);
            count = (U32)std::min<U64>(count, sizes[entry] - offset);
            S32 read = zip->readZip(offsets[entry], offset, bytes.data(), count, sizes[entry]);
            expectU32("cached ZIP read length", (U32)read, count);
            for (U32 i = 0; read == (S32)count && i < count; ++i) {
                if (bytes[i] != byteAt(entry, offset + i)) {
                    testFail("cached ZIP mismatch in %s at %llu", names[entry], (unsigned long long)(offset + i));
                    break;
                }
            }
            if (zip->getInflatedCacheSize() > limit) {
                testFail("inflated cache is over its limit");
            }
        };
        U32 random = 99;
        for (U32 i = 0; i < 300; ++i) {
            random = random * 1664525 + 1013904223;
            U32 entry = i & 1;
            check(entry, (random >> 8) % sizes[entry], (i % 7) ? 4096 : 70 * 1024);
        }
        // An uncached read leaves the shared inflater inside a segment.
        U8 bytes[4096];
        expectU32("uncached read between cached ones", zip->readZip(offsets[1], 1001, bytes, 100), 100);
        check(1, 1200 * 1024, 4096);
        check(1, 0, 4096);
        check(3, 9 * 1024 * 1024 + 5, 4096);
        check(3, 100, 4096);
        check(3, sizes[3] - 10, 4096);
        check(3, 5 * 1024 * 1024 - 30, 4096);
        for (U32 i = 0; i < 2; ++i) {
            // Good bytes stay readable; reaching the end reports the bad CRC.
            check(2, 0, 4096);
            check(2, sizes[2] - 5000, 4096);
            expectU32("bad CRC at the end of a cached ZIP member",
                zip->readZip(offsets[2], sizes[2] - 100, bytes, 100, sizes[2]), -K_EIO);
        }
        check(0, 0, 4096);
    }
    FsZip::inflatedCacheLimit = previousCacheLimit;
    KSystem::cacheReads = previousCacheReads;
    cleanupRoot(root);
#endif
}

void testZipEntryTimes() {
#ifdef BOXEDWINE_ZLIB
    const BString root = B("tmp/test-zip-entry-times-root");
    cleanupRoot(root);
    initTestFileSystem(root);
    const BString archivePath = root.stringByApppendingPath(B("fixture.zip"));
    // extended timestamp mtime 1791929988, 2026-10-13 22:19:48 UTC
    U8 extendedTimestamp[9] = {0x55, 0x54, 5, 0, 1};
    for (int i = 0; i < 4; i++) {
        extendedTimestamp[5 + i] = (U8)(1791929988u >> (i * 8));
    }
    // NTFS mtime 500 ms later, in 100 ns units since 1601
    U64 fileTime = (1791929988500ull + 11644473600000ull) * 10000;
    U8 ntfs[36] = {0x0a, 0, 32, 0, 0, 0, 0, 0, 1, 0, 24, 0};
    for (int i = 0; i < 8; i++) {
        ntfs[12 + i] = (U8)(fileTime >> (i * 8));
    }
    struct Entry {
        const char* name;
        const U8* extra;
        U16 extraLength;
        U32 mday;
        U64 expected;
    } entries[] = {
        // the MS-DOS time 2026-10-13 14:19:48 read as UTC, whatever the timezone
        {"dos", nullptr, 0, 13, 1791901188000ull},
        {"extended", extendedTimestamp, sizeof(extendedTimestamp), 13, 1791929988000ull},
        {"ntfs", ntfs, sizeof(ntfs), 13, 1791929988500ull},
        // day 0 is not a date, so the earliest MS-DOS time, 1980-01-01
        {"invalid", nullptr, 0, 0, 315532800000ull},
    };
    zipFile archive = zipOpen64(archivePath.c_str(), APPEND_STATUS_CREATE);
    if (!archive) {
        testFail("could not create ZIP time fixture");
        cleanupRoot(root);
        return;
    }
    for (const Entry& entry : entries) {
        zip_fileinfo info = {};
        info.tmz_date.tm_year = 2026;
        info.tmz_date.tm_mon = 9;
        info.tmz_date.tm_mday = entry.mday;
        info.tmz_date.tm_hour = 14;
        info.tmz_date.tm_min = 19;
        info.tmz_date.tm_sec = 48;
        expectZero("open ZIP time member", zipOpenNewFileInZip64(archive,
            entry.name, &info, nullptr, 0, entry.extra, entry.extraLength, nullptr, 0, 0, 0));
        expectZero("write ZIP time member", zipWriteInFileInZip(archive, "x", 1));
        expectZero("close ZIP time member", zipCloseFileInZip(archive));
    }
    expectZero("close ZIP time fixture", zipClose(archive, nullptr));
    {
        auto zip = std::make_shared<FsZip>();
        if (!zip->init(archivePath, B(""))) {
            testFail("could not mount ZIP time fixture");
        } else {
            for (const Entry& entry : entries) {
                auto node = Fs::getNodeFromLocalPath(B("/"), BString::copy(entry.name), false);
                if (!node) {
                    testFail("ZIP time member not found: %s", entry.name);
                    continue;
                }
                expectU64(entry.name, node->lastModified(), entry.expected);
            }
        }
    }
    cleanupRoot(root);
#endif
}

void testFileCacheIdentitySurvivesRenameAndHardLink() {
    TestContext& context = testContext();
    const BString root = B("tmp/test-file-cache-identity-root");
    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));

    std::shared_ptr<FsNode> source = addRegularFile(B("/tmp/source"));
    if (!source) {
        testFail("file-cache identity source was not created");
        cleanupRoot(root);
        return;
    }
    FsOpenNode* openNode = source->open(K_O_CREAT | K_O_RDWR);
    if (!openNode) {
        testFail("file-cache identity source could not be opened");
        cleanupRoot(root);
        return;
    }
    FsOpenNode::destroy(openNode);
    std::shared_ptr<FsFileIdentity> identity = source->getFileIdentity();
    expectZero("rename identity source", context.process->rename(B("/tmp/source"), B("/tmp/renamed")));
    source = Fs::getNodeFromLocalPath(B(""), B("/tmp/renamed"), false);
    if (!source || source->getFileIdentity() != identity) {
        testFail("rename changed runtime file identity");
    }

    expectZero("link identity source", context.process->link(B("/tmp/renamed"), B("/tmp/alias")));
    std::shared_ptr<FsNode> alias = Fs::getNodeFromLocalPath(B(""), B("/tmp/alias"), false);
    if (!source || !alias || source->getFileIdentity() != alias->getFileIdentity()) {
        testFail("hard-link aliases did not share runtime file identity");
    }

    std::shared_ptr<FsMemNode> memA = std::make_shared<FsMemNode>(1, 1, B("same-name"));
    std::shared_ptr<FsMemNode> memB = std::make_shared<FsMemNode>(1, 1, B("same-name"));
    if (memA->getFileIdentity() == memB->getFileIdentity()) {
        testFail("distinct memory files shared runtime file identity");
    }
    cleanupRoot(root);
}

void testHostMountPermissions() {
    KProcessPtr process = testContext().process;
    const BString root = B("tmp/test-host-mount-permissions-root");
    cleanupRoot(root);
    initTestFileSystem(root);
    expectZero("create host installer source", Fs::makeLocalDirs(B("/tmp/source/INSTALL")));
    expectZero("create mount parent", Fs::makeLocalDirs(B("/mnt")));
    expectZero("create custom mount parent", Fs::makeLocalDirs(B("/opt")));
    expectZero("create unmounted control", Fs::makeLocalDirs(B("/mnt/installer2/INSTALL")));
    auto source = Fs::getNodeFromLocalPath(B(""), B("/tmp/source"), true);
    auto mountParent = Fs::getNodeFromLocalPath(B(""), B("/mnt"), true);
    auto customParent = Fs::getNodeFromLocalPath(B(""), B("/opt"), true);
    if (!source || !mountParent || !customParent) {
        testFail("host mount fixture directories were not created");
        cleanupRoot(root);
        return;
    }
    Fs::addRootDirectoryNode(B("/mnt/installer"), source->nativePath, mountParent);
    Fs::addRootDirectoryNode(B("/opt/media"), source->nativePath, customParent);

    U32 originalUserId = process->userId;
    U32 originalEffectiveUserId = process->effectiveUserId;
    process->userId = 1000;
    process->effectiveUserId = 1000;
    expectZero("mounted root is writable", process->access(B("/mnt/installer"), 2));
    expectZero("mounted subdirectory is writable", process->access(B("/mnt/installer/INSTALL"), 2));
    expectZero("mkdir in mounted root", process->mkdir(B("/mnt/installer/root-temp"), 0755));
    expectZero("mkdir beside mounted installer", process->mkdir(B("/mnt/installer/INSTALL/_ISTMP0.DIR"), 0755));
    expectZero("mkdir in custom mount", process->mkdir(B("/opt/media/custom-temp"), 0755));
    expectU32("unmounted sibling stays read-only",
        process->mkdir(B("/mnt/installer2/INSTALL/temp"), 0755), (U32)-K_EACCES);
    expectU32("guest root stays read-only", process->access(B("/"), 2), (U32)-K_EACCES);

    const BString tempFile = B("/mnt/installer/INSTALL/_ISTMP0.DIR/setup.tmp");
    U32 fd = process->open(tempFile, K_O_CREAT | K_O_RDWR, 0666);
    if ((S32)fd < 0) {
        testFail("create mounted installer temporary file failed: %d", (S32)fd);
    } else {
        process->close(fd);
        expectZero("chmod mounted file", process->chmod(tempFile, 0444));
        expectU32("mounted file respects explicit read-only mode",
            process->access(tempFile, 2), (U32)-K_EACCES);
    }
    expectZero("chmod mounted directory", process->chmod(B("/mnt/installer/INSTALL"), 0555));
    expectU32("mounted directory respects explicit read-only mode",
        process->mkdir(B("/mnt/installer/INSTALL/denied"), 0755), (U32)-K_EACCES);
    process->userId = originalUserId;
    process->effectiveUserId = originalEffectiveUserId;
    cleanupRoot(root);
}

void testHostFolderSyncUpdatesLoadedChildren() {
    const BString root = B("tmp/test-host-folder-sync-root");
    cleanupRoot(root);
    initTestFileSystem(root);
    expectZero("make host folder", Fs::makeLocalDirs(B("/tmp/hostsync/sub")));
    expectZero("make other folder", Fs::makeLocalDirs(B("/tmp/other")));
    std::shared_ptr<FsNode> dir = Fs::getNodeFromLocalPath(B(""), B("/tmp/hostsync"), false);
    std::shared_ptr<FsNode> other = Fs::getNodeFromLocalPath(B(""), B("/tmp/other"), false);
    if (!dir || !other) {
        testFail("host folder sync directories were not created");
        cleanupRoot(root);
        return;
    }
    auto nativePath = [&](const char* name) {
        return std::filesystem::path(dir->nativePath.stringByApppendingPath(B(name)).c_str());
    };
    auto writeNativeFile = [](const std::filesystem::path& path) {
        FILE* file = fopen(path.string().c_str(), "wb");
        if (file) {
            fputs("host", file);
            fclose(file);
        }
    };
    std::error_code error;

    // Entries created on the host appear in an already loaded directory.
    dir->getChildCount();
    writeNativeFile(nativePath("kept"));
    writeNativeFile(nativePath("removed"));
    dir->syncLoadedChildrenWithFileSystem();
    std::shared_ptr<FsNode> kept = dir->getChildByName(B("kept"));
    if (!kept || !dir->getChildByName(B("removed"))) {
        testFail("host folder sync did not add new host files");
    }
    if (dir->getLoadedChildByNativePath(dir->nativePath.stringByApppendingPath(B("kept"))) != kept) {
        testFail("loaded child lookup by native path did not find the synced file");
    }

    // Removed, added and replaced entries are applied; unchanged nodes stay.
    std::filesystem::remove(nativePath("removed"), error);
    writeNativeFile(nativePath("added"));
    std::filesystem::create_directory(nativePath("newdir"), error);
    writeNativeFile(nativePath("newdir") / "inner");
    std::filesystem::remove_all(nativePath("sub"), error);
    writeNativeFile(nativePath("sub"));
    Fs::addRootDirectoryNode(B("/tmp/hostsync/mounted"), other->nativePath, dir);
    dir->syncLoadedChildrenWithFileSystem();

    if (dir->getChildByName(B("kept")) != kept) {
        testFail("host folder sync replaced an unchanged node");
    }
    if (dir->getChildByName(B("removed"))) {
        testFail("host folder sync kept a file removed on the host");
    }
    std::shared_ptr<FsNode> added = dir->getChildByName(B("added"));
    if (!added || added->isDirectory()) {
        testFail("host folder sync did not add a new host file");
    }
    std::shared_ptr<FsNode> sub = dir->getChildByName(B("sub"));
    if (!sub || sub->isDirectory()) {
        testFail("host folder sync did not replace a directory that became a file");
    }
    if (!dir->getChildByName(B("mounted"))) {
        testFail("host folder sync removed a node backed by another native directory");
    }

    // A directory whose children were never loaded is not loaded by the sync.
    std::shared_ptr<FsNode> newDir = dir->getChildByName(B("newdir"));
    if (!newDir || !newDir->isDirectory()) {
        testFail("host folder sync did not add a new host directory");
    } else {
        BString innerNativePath = newDir->nativePath.stringByApppendingPath(B("inner"));
        newDir->syncLoadedChildrenWithFileSystem();
        if (newDir->getLoadedChildByNativePath(innerNativePath)) {
            testFail("host folder sync loaded children of an unloaded directory");
        }
        newDir->getChildCount();
        if (!newDir->getLoadedChildByNativePath(innerNativePath)) {
            testFail("loaded child lookup missed a child after the directory loaded");
        }
    }
    Fs::watchSharedFolder(dir);
    Fs::refreshSharedFolder(true);
    writeNativeFile(nativePath("newdir") / "live");
    std::filesystem::remove(nativePath("kept"), error);
    Fs::refreshSharedFolder(true);
    if (dir->getChildByName(B("kept")) || !newDir || !newDir->getChildByName(B("live"))) {
        testFail("shared-folder polling missed a nested host addition or deletion");
    }
    cleanupRoot(root);
    if (Fs::hasSharedFolder()) testFail("shared-folder watch survived filesystem shutdown");
}


void testOpenHandlePublicationLifetime() {
    auto node = std::make_shared<OpenLifetimeTestNode>();
#ifdef BOXEDWINE_MULTI_THREADED
    std::atomic<bool> done{false};
    std::thread visitor([&]() {
        while (!done.load()) {
            node->reopenHandles();
            std::this_thread::yield();
        }
    });
#endif
    for (U32 i = 0; i < 1000; ++i) {
        FsOpenNodePtr handle(node->open(K_O_RDWR));
        expectU32("fully constructed handle is registered", node->handleCount(), 1);
        node->reopenHandles();
        handle.reset();
        expectU32("destroyed handle is absent", node->handleCount(), 0);
    }
#ifdef BOXEDWINE_MULTI_THREADED
    done.store(true);
    visitor.join();
#endif
}

void testResolvedFileOpenAfterUnlink() {
    const BString root = B("tmp/test-resolved-open-after-unlink-root");
    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));
    auto retired = addRegularFile(B("/tmp/reused"));
    {
        FsOpenNodePtr file(retired->open(K_O_CREAT | K_O_RDWR));
        if (!file) {
            testFail("could not create stale-open fixture");
        }
    }
    if (!retired->remove()) {
        testFail("could not unlink stale-open fixture");
    }
    auto replacement = addRegularFile(B("/tmp/reused"));
    {
        FsOpenNodePtr file(replacement->open(K_O_CREAT | K_O_RDWR));
        if (!file) {
            testFail("could not create replacement fixture");
        }
        errno = 0;
        FsOpenNodePtr stale(retired->open(K_O_RDONLY));
        if (stale || errno != ENOENT) {
            testFail("resolved unlinked node opened a replacement pathname");
        }
        errno = 0;
        if (retired->remove() || errno != ENOENT ||
                Fs::getNodeFromLocalPath(B(""), B("/tmp/reused"), false) != replacement ||
                !Fs::doesNativePathExist(replacement->nativePath)) {
            testFail("stale unlink removed a replacement pathname");
        }
    }
    cleanupRoot(root);
}

void testCreateFileResolutionAndIdentity() {
    KProcessPtr process = testContext().process;
    const BString root = B("tmp/test-create-file-identity-root");
    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));
    const BString path = B("/tmp/create");
    U32 fds[3];
    for (U32 i = 0; i < 3; ++i) {
        fds[i] = process->open(path, K_O_CREAT | K_O_RDWR, 0600);
        if ((S32)fds[i] < 0) {
            testFail("create identity open failed: %d", (S32)fds[i]);
        }
    }
    auto node = Fs::getNodeFromLocalPath(B(""), path, false);
    if (!node) {
        testFail("created file missing from namespace");
    }
    U8 expected[] = {0xa1, 0xa2, 0xa3};
    for (U32 i = 0; i < 3; ++i) {
        if ((S32)fds[i] >= 0) {
            auto file = std::static_pointer_cast<KFile>(process->getFileDescriptor(fds[i])->kobject);
            if (file->openFile->node != node) testFail("same filename opened with different identity");
            expectU32("create identity write", file->pwriteNative(expected + i, i, 1), 1);
        }
    }
    expectU32("exclusive create rejects existing file",
        process->open(path, K_O_CREAT | K_O_EXCL | K_O_RDWR, 0600), (U32)-K_EEXIST);
    U32 mixed = process->open(B("/tmp/Create"), K_O_CREAT | K_O_RDWR, 0600);
    if ((S32)mixed < 0) {
        testFail("case-distinct create failed: %d", (S32)mixed);
    } else {
        auto file = std::static_pointer_cast<KFile>(process->getFileDescriptor(mixed)->kobject);
        if (file->openFile->node == node) testFail("case-distinct filenames share identity");
        U8 other = 0x55;
        expectU32("case-distinct write", file->pwriteNative(&other, 0, 1), 1);
        process->close(mixed);
    }
    for (U32 i = 0; i < 3; ++i) {
        if ((S32)fds[i] >= 0) {
            auto file = std::static_pointer_cast<KFile>(process->getFileDescriptor(fds[i])->kobject);
            U8 bytes[3] = {};
            expectU32("shared created contents length", file->preadNative(bytes, 0, 3), 3);
            if (memcmp(bytes, expected, 3)) testFail("same filename has inconsistent contents");
            process->close(fds[i]);
        }
    }
    expectZero("create dangling link", process->symlink(B("/tmp/target"), B("/tmp/link")));
    U32 linked = process->open(B("/tmp/link"), K_O_CREAT | K_O_RDWR, 0600);
    if ((S32)linked < 0) {
        testFail("create through dangling link failed: %d", (S32)linked);
    } else {
        auto link = Fs::getNodeFromLocalPath(B(""), B("/tmp/link"), false);
        auto target = Fs::getNodeFromLocalPath(B(""), B("/tmp/target"), false);
        auto file = std::static_pointer_cast<KFile>(process->getFileDescriptor(linked)->kobject);
        if (!link || !link->isLink() || !target || target != file->openFile->node) {
            testFail("create replaced dangling symlink instead of creating its target");
        }
        process->close(linked);
    }
    expectU32("create with missing intermediate directory",
        process->open(B("/tmp/missing/child"), K_O_CREAT | K_O_RDWR, 0600), (U32)-K_ENOENT);
    cleanupRoot(root);
}

void testCreateFileWinnerInitializesMode() {
    KProcessPtr process = testContext().process;
    const BString root = B("tmp/test-create-file-mode-root");
    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));
    auto parent = Fs::getNodeFromLocalPath(B(""), B("/tmp"), true);

    for (U32 flags : {K_O_RDWR, K_O_RDONLY}) {
        // Pause caller A after namespace publication and before host open.
        // Caller B wins actual creation with a different requested mode.
        const BString name = flags == K_O_RDWR ? B("race-rw") : B("race-ro");
        const BString path = B("/tmp/") + name;
        bool published = false;
        auto node = parent->getOrCreateFileChild(name, published);
        if (!published) testFail("mode race did not publish a fresh filename");
        U32 winner = process->open(path, K_O_CREAT | K_O_EXCL | flags, 0600);
        if ((S32)winner < 0) {
            testFail("mode race winner failed: %d", (S32)winner);
            continue;
        }
        expectU32("actual creator's mode", node->getMode() & 0777, 0600);
        expectU32("exclusive late creator", process->open(path, K_O_CREAT | K_O_EXCL | flags, 0777), -K_EEXIST);
        // Resume caller A through the same node it published. A successful
        // nonexclusive open must not replace B's permissions either.
        {
            FsOpenNodePtr late(node->open(K_O_CREAT | flags, 0777));
            if (!late) testFail("late nonexclusive open failed");
            expectU32("late creator preserves mode", node->getMode() & 0777, 0600);
        }
        node->setMode(0400);
        U32 existing = process->open(path, K_O_CREAT | K_O_RDONLY, 0666);
        if ((S32)existing < 0) testFail("open existing readonly file failed");
        else process->close(existing);
        expectU32("O_CREAT preserves chmod", node->getMode() & 0777, 0400);
        process->close(winner);
    }
    U32 savedUmask = process->umask(0027);
    for (U32 mode : {06767U, 0xFFFFFFFFU}) {
        U32 mask = mode == 06767 ? 0027 : 0;
        process->umask(mask);
        const BString path = mode == 06767 ? B("/tmp/masked-special") : B("/tmp/masked-high-bits");
        U32 fd = process->open(path, K_O_CREAT | K_O_EXCL | K_O_RDWR, mode);
        if ((S32)fd < 0) testFail("masked create failed");
        else {
            auto node = Fs::getNodeFromLocalPath(B(""), path, true);
            expectU32("creation masks only rwx bits", node->getMode() & 07777, (mode & 07777) & ~mask);
            process->close(fd);
        }
    }
    process->umask(savedUmask);
    cleanupRoot(root);
}

void testHardLinksShareIdentityDataAndXattrs() {
    TestContext& context = testContext();
    KProcessPtr process = context.process;
    KMemory* memory = context.memory;

    BString root = B("tmp/test-hardlinks-root");
    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));

    const char original[] = "source";
    std::shared_ptr<FsNode> nodeA = addRegularFile(B("/tmp/hardlink-a"));
    if (!nodeA) {
        testFail("source node was not created");
        cleanupRoot(root);
        return;
    }
    FsOpenNode* openNode = nodeA->open(K_O_CREAT | K_O_RDWR);
    if (!openNode) {
        testFail("source file could not be opened");
        cleanupRoot(root);
        return;
    }
    expectU32("write source", openNode->writeNative((U8*)original, sizeof(original) - 1), sizeof(original) - 1);
    FsOpenNode::destroy(openNode);

    const U8 reparseData[] = { 0x11, 0x22, 0x00, 0x33, 0x44 };
    expectZero("set source xattr", Fs::setXAttr(nodeA, B("user.WINEREPARSE"), reparseData, sizeof(reparseData)));
    FsOpenNode* heldSourceOpen = nodeA->open(K_O_RDONLY);
    if (!heldSourceOpen) {
        testFail("source file could not be held open before link");
        cleanupRoot(root);
        return;
    }
    expectZero("link source", process->link(B("/tmp/hardlink-a"), B("/tmp/hardlink-b")));

    expectZero("stat source", process->stat64(B("/tmp/hardlink-a"), STAT_A));
    expectZero("stat link", process->stat64(B("/tmp/hardlink-b"), STAT_B));
    expectU32("source link count", stat64LinkCount(memory, STAT_A), 2);
    expectU32("link link count", stat64LinkCount(memory, STAT_B), 2);
    expectU32("shared inode", stat64Inode(memory, STAT_B), stat64Inode(memory, STAT_A));

    std::shared_ptr<FsNode> nodeB = Fs::getNodeFromLocalPath(B(""), B("/tmp/hardlink-b"), false);
    if (!nodeB) {
        testFail("link node was not created");
        cleanupRoot(root);
        return;
    }

    std::vector<U8> value;
    expectZero("get link xattr", Fs::getXAttr(nodeB, B("user.WINEREPARSE"), value));
    expectBytes("shared xattr", value, reparseData, sizeof(reparseData));
    char heldData[sizeof(original) - 1];
    memset(heldData, 0, sizeof(heldData));
    expectU32("read held source after link", heldSourceOpen->readNative((U8*)heldData, sizeof(heldData)), sizeof(heldData));
    if (memcmp(heldData, original, sizeof(heldData))) {
        testFail("held source handle did not survive hard link conversion");
    }
    FsOpenNode::destroy(heldSourceOpen);

    nodeA = nullptr;
    nodeB = nullptr;
    Fs::shutDown();
    initTestFileSystem(root);

    nodeA = Fs::getNodeFromLocalPath(B(""), B("/tmp/hardlink-a"), false);
    nodeB = Fs::getNodeFromLocalPath(B(""), B("/tmp/hardlink-b"), false);
    if (!nodeA || !nodeB) {
        testFail("hard links did not reload from hidden metadata");
        cleanupRoot(root);
        return;
    }
    std::shared_ptr<FsNode> tmpDir = Fs::getNodeFromLocalPath(B(""), B("/tmp"), false);
    if (tmpDir) {
        std::vector<std::shared_ptr<FsNode> > children;
        tmpDir->getAllChildren(children);
        expectU32("hidden hard link metadata child count", (U32)children.size(), 2);
    }
    expectZero("stat reloaded source", process->stat64(B("/tmp/hardlink-a"), STAT_A));
    expectZero("stat reloaded link", process->stat64(B("/tmp/hardlink-b"), STAT_B));
    expectU32("reloaded source link count", stat64LinkCount(memory, STAT_A), 2);
    expectU32("reloaded link link count", stat64LinkCount(memory, STAT_B), 2);
    expectU32("reloaded shared inode", stat64Inode(memory, STAT_B), stat64Inode(memory, STAT_A));
    value.clear();
    expectZero("get reloaded link xattr", Fs::getXAttr(nodeB, B("user.WINEREPARSE"), value));
    expectBytes("reloaded shared xattr", value, reparseData, sizeof(reparseData));

    const char replacement[] = "target";
    openNode = nodeB->open(K_O_RDWR | K_O_TRUNC);
    if (!openNode) {
        testFail("link file could not be opened");
        cleanupRoot(root);
        return;
    }
    expectU32("write link", openNode->writeNative((U8*)replacement, sizeof(replacement) - 1), sizeof(replacement) - 1);
    FsOpenNode::destroy(openNode);

    openNode = nodeA->open(K_O_RDONLY);
    if (!openNode) {
        testFail("source file could not be reopened");
        cleanupRoot(root);
        return;
    }
    char actual[sizeof(replacement) - 1];
    memset(actual, 0, sizeof(actual));
    expectU32("read source through link data", openNode->readNative((U8*)actual, sizeof(actual)), sizeof(actual));
    if (memcmp(actual, replacement, sizeof(actual))) {
        testFail("source did not read data written through link");
    }
    FsOpenNode::destroy(openNode);

    expectZero("unlink reloaded link", process->unlinkFile(B("/tmp/hardlink-b")));
    if (Fs::getNodeFromLocalPath(B(""), B("/tmp/hardlink-b"), false)) {
        testFail("unlinked hard link was still visible");
    }
    expectZero("stat source after unlink", process->stat64(B("/tmp/hardlink-a"), STAT_A));
    expectU32("source link count after unlink", stat64LinkCount(memory, STAT_A), 1);
    value.clear();
    expectZero("get source xattr after unlink", Fs::getXAttr(nodeA, B("user.WINEREPARSE"), value));
    expectBytes("source xattr after unlink", value, reparseData, sizeof(reparseData));

    cleanupRoot(root);
}

void testSharedFileMappingGrowthKeepsPagesShared() {
    TestContext& context = testContext();
    constexpr U32 INITIAL_SIZE = 0x10000;
    constexpr U32 GROWN_SIZE = 0x200000;
    constexpr U32 GROWN_OFFSET = 0x140000;
    constexpr U32 CACHE_PRIME_ADDRESS = 0x02000000;
    constexpr U32 WRITER_ADDRESS = 0x02100000;
    constexpr U32 READER_ADDRESS = 0x02200000;
    constexpr U32 EXPECTED = 0x13579bdf;
    const BString path = B("/tmp/shared-map-growth");
    const BString root = B("tmp/test-shared-map-growth-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();
    KSystem::eraseFileCache(path);

    KThread* writerThread = nullptr;
    KThread* readerThread = nullptr;
    KProcessPtr writer = createProcessWithMemory(&writerThread);
    KProcessPtr reader = createProcessWithMemory(&readerThread);
    U32 actual = 0;

    U32 writerFd = writer->open(path, K_O_CREAT | K_O_TRUNC | K_O_RDWR, 0666);
    U32 readerFd = reader->open(path, K_O_RDWR, 0666);
    if ((S32)writerFd < 0 || (S32)readerFd < 0) {
        testFail("shared-map-growth open failed writer=%d reader=%d", (S32)writerFd, (S32)readerFd);
        goto done;
    }

    if (writer->ftruncate64(writerFd, INITIAL_SIZE)) {
        testFail("shared-map-growth initial truncate failed");
        goto done;
    }

    KThread::setCurrentThread(writerThread);
    if (writer->memory->mmap(writerThread, CACHE_PRIME_ADDRESS, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE,
        K_MAP_SHARED | K_MAP_FIXED, writerFd, 0) != CACHE_PRIME_ADDRESS) {
        testFail("shared-map-growth initial map failed");
        goto done;
    }

    if (writer->ftruncate64(writerFd, GROWN_SIZE)) {
        testFail("shared-map-growth grow truncate failed");
        goto done;
    }

    if (writer->memory->mmap(writerThread, WRITER_ADDRESS, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE,
        K_MAP_SHARED | K_MAP_FIXED, writerFd, GROWN_OFFSET) != WRITER_ADDRESS) {
        testFail("shared-map-growth writer map failed");
        goto done;
    }

    KThread::setCurrentThread(readerThread);
    if (reader->memory->mmap(readerThread, READER_ADDRESS, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE,
        K_MAP_SHARED | K_MAP_FIXED, readerFd, GROWN_OFFSET) != READER_ADDRESS) {
        testFail("shared-map-growth reader map failed");
        goto done;
    }

    KThread::setCurrentThread(writerThread);
    writer->memory->writed(WRITER_ADDRESS, EXPECTED);

    KThread::setCurrentThread(readerThread);
    actual = reader->memory->readd(READER_ADDRESS);
    if (actual != EXPECTED) {
        testFail("shared-map-growth reader expected 0x%X, got 0x%X", EXPECTED, actual);
    }

done:
    KThread::setCurrentThread(context.thread);
    if (writer) {
        if ((S32)writerFd >= 0) writer->close(writerFd);
        KSystem::eraseProcess(writer->id);
        writer = nullptr;
    }
    if (reader) {
        if ((S32)readerFd >= 0) reader->close(readerFd);
        KSystem::eraseProcess(reader->id);
        reader = nullptr;
    }
    KSystem::eraseFileCache(path);
    cleanupRoot(root);
}

void testSharedFileMappingTruncateClearsResidentBytes() {
    TestContext& context = testContext();
    constexpr U32 WRITER_ADDRESS = 0x02b00000;
    constexpr U32 OBSERVER_ADDRESS = 0x02c00000;
    constexpr U32 FILE_SIZE = K_PAGE_SIZE * 2;
    constexpr U32 SHRUNK_SIZE = K_PAGE_SIZE / 2;
    constexpr U32 SECOND_PAGE_OFFSET = K_PAGE_SIZE + 0x180;
    constexpr U32 FIRST_PAGE_OFFSET = 0x240;
    constexpr U32 SECOND_PAGE_VALUE = 0x89abcdef;
    constexpr U32 FIRST_PAGE_VALUE = 0x76543210;
    const BString path = B("/tmp/shared-map-truncate");
    const BString root = B("tmp/test-shared-map-truncate-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KThread* writerThread = nullptr;
    KThread* observerThread = nullptr;
    KProcessPtr writer = createProcessWithMemory(&writerThread);
    KProcessPtr observer = createProcessWithMemory(&observerThread);
    U32 writerFd = writer->open(path, K_O_CREAT | K_O_TRUNC | K_O_RDWR, 0666);
    U32 observerFd = observer->open(path, K_O_RDWR, 0666);
    U32 truncateFd = (U32)-1;
    if ((S32)writerFd < 0 || (S32)observerFd < 0) {
        testFail("shared map truncate open failed writer=%d observer=%d", (S32)writerFd, (S32)observerFd);
        goto done;
    }
    if (writer->ftruncate64(writerFd, FILE_SIZE)) {
        testFail("shared map truncate initial growth failed");
        goto done;
    }

    KThread::setCurrentThread(writerThread);
    if (writer->memory->mmap(writerThread, WRITER_ADDRESS, FILE_SIZE, K_PROT_READ | K_PROT_WRITE,
        K_MAP_SHARED | K_MAP_FIXED, writerFd, 0) != WRITER_ADDRESS) {
        testFail("shared map truncate writer mapping failed");
        goto done;
    }

    KThread::setCurrentThread(observerThread);
    if (observer->memory->mmap(observerThread, OBSERVER_ADDRESS, FILE_SIZE, K_PROT_READ | K_PROT_WRITE,
        K_MAP_SHARED | K_MAP_FIXED, observerFd, 0) != OBSERVER_ADDRESS) {
        testFail("shared map truncate observer mapping failed");
        goto done;
    }

    KThread::setCurrentThread(writerThread);
    writer->memory->writed(WRITER_ADDRESS + SECOND_PAGE_OFFSET, SECOND_PAGE_VALUE);
    KThread::setCurrentThread(observerThread);
    expectU32("shared map value before shrink",
        observer->memory->readd(OBSERVER_ADDRESS + SECOND_PAGE_OFFSET), SECOND_PAGE_VALUE);
    expectZero("shared map shrink", writer->ftruncate64(writerFd, SHRUNK_SIZE));
    expectZero("shared map regrow", writer->ftruncate64(writerFd, FILE_SIZE));
    expectU32("shared map stale second-page bytes after shrink and regrow",
        observer->memory->readd(OBSERVER_ADDRESS + SECOND_PAGE_OFFSET), 0);

    KThread::setCurrentThread(writerThread);
    writer->memory->writed(WRITER_ADDRESS + FIRST_PAGE_OFFSET, FIRST_PAGE_VALUE);
    KThread::setCurrentThread(observerThread);
    expectU32("shared map first-page value before O_TRUNC",
        observer->memory->readd(OBSERVER_ADDRESS + FIRST_PAGE_OFFSET), FIRST_PAGE_VALUE);
    KThread::setCurrentThread(writerThread);
    truncateFd = writer->open(path, K_O_RDWR | K_O_TRUNC, 0666);
    if ((S32)truncateFd < 0) {
        testFail("shared map O_TRUNC open failed fd=%d", (S32)truncateFd);
        goto done;
    }
    expectZero("shared map growth after O_TRUNC", writer->ftruncate64(truncateFd, FILE_SIZE));
    KThread::setCurrentThread(observerThread);
    expectU32("shared map stale first-page bytes after O_TRUNC and regrow",
        observer->memory->readd(OBSERVER_ADDRESS + FIRST_PAGE_OFFSET), 0);

done:
    KThread::setCurrentThread(context.thread);
    if (writer) {
        if ((S32)truncateFd >= 0) writer->close(truncateFd);
        if ((S32)writerFd >= 0) writer->close(writerFd);
        KSystem::eraseProcess(writer->id);
        writer = nullptr;
    }
    if (observer) {
        if ((S32)observerFd >= 0) observer->close(observerFd);
        KSystem::eraseProcess(observer->id);
        observer = nullptr;
    }
    cleanupRoot(root);
}

void testSharedMappedWriteIsVisibleToPread() {
    TestContext& context = testContext();
    constexpr U32 MAP_ADDRESS = 0x02300000;
    constexpr U32 BUFFER_ADDRESS = 0x02400000;
    constexpr U32 FILE_SIZE = K_PAGE_SIZE;
    constexpr U32 FILE_OFFSET = 0x180;
    constexpr U32 EXPECTED = 0x78563412;
    const BString path = B("/tmp/mapped-pread");
    const BString root = B("tmp/test-mapped-pread-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KThread* thread = nullptr;
    KProcessPtr process = createProcessWithMemory(&thread);
    U32 fd = process->open(path, K_O_CREAT | K_O_TRUNC | K_O_RDWR, 0666);
    if ((S32)fd < 0) {
        testFail("shared map pread open failed fd=%d", (S32)fd);
        goto done;
    }
    if (process->ftruncate64(fd, FILE_SIZE)) {
        testFail("shared map pread truncate failed");
        goto done;
    }

    KThread::setCurrentThread(thread);
    if (process->memory->mmap(thread, BUFFER_ADDRESS, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE,
        K_MAP_PRIVATE | K_MAP_ANONYMOUS | K_MAP_FIXED, -1, 0) != BUFFER_ADDRESS) {
        testFail("shared map pread buffer map failed");
        goto done;
    }
    if (process->memory->mmap(thread, MAP_ADDRESS, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE,
        K_MAP_SHARED | K_MAP_FIXED, fd, 0) != MAP_ADDRESS) {
        testFail("shared map pread file map failed");
        goto done;
    }

    process->memory->writed(MAP_ADDRESS + FILE_OFFSET, EXPECTED);
    expectU32("shared map pread before unmap count",
        process->pread64(thread, fd, BUFFER_ADDRESS, sizeof(U32), FILE_OFFSET), sizeof(U32));
    expectU32("shared map pread before unmap value", process->memory->readd(BUFFER_ADDRESS), EXPECTED);
    process->memory->unmap(MAP_ADDRESS, K_PAGE_SIZE);
    process->memory->writed(BUFFER_ADDRESS, 0);
    expectU32("shared map pread after unmap count",
        process->pread64(thread, fd, BUFFER_ADDRESS, sizeof(U32), FILE_OFFSET), sizeof(U32));
    expectU32("shared map pread after unmap value", process->memory->readd(BUFFER_ADDRESS), EXPECTED);

done:
    KThread::setCurrentThread(context.thread);
    if (process) {
        if ((S32)fd >= 0) process->close(fd);
        KSystem::eraseProcess(process->id);
        process = nullptr;
    }
    cleanupRoot(root);
}

void testMappedFileCacheLinearBlockAlignment() {
    if (!ramPageUseLinearMemoryFileCacheBlock()) {
        return;
    }
    TestContext& context = testContext();
    const U32 groupPageCount = ramPageLinearMemoryPageCount();
    const U32 firstFilePage = 1;
    const U32 mappingPageCount = groupPageCount * 2 - firstFilePage;
    const U32 filePageCount = firstFilePage + mappingPageCount;
    const BString path = B("/tmp/mapped-linear-cache-block");
    const BString root = B("tmp/test-mapped-linear-cache-block-root");
    KThread* thread = nullptr;
    KProcessPtr process;
    std::shared_ptr<KFile> file;
    U32 fd = (U32)-1;
    U32 mappedAddress = 0;

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    process = createProcessWithMemory(&thread);
    fd = process->open(path, K_O_CREAT | K_O_TRUNC | K_O_RDWR, 0666);
    if ((S32)fd < 0) {
        testFail("linear cache block open failed fd=%d", (S32)fd);
        goto done;
    }
    if (process->ftruncate64(fd, (U64)filePageCount << K_PAGE_SHIFT)) {
        testFail("linear cache block truncate failed");
        goto done;
    }
    file = std::dynamic_pointer_cast<KFile>(process->getFileDescriptor(fd)->kobject);
    for (U32 page = 0; page < filePageCount; page++) {
        U32 value = 0x51000000U | page;
        if (file->pwriteNative((U8*)&value, (U64)page << K_PAGE_SHIFT,
                sizeof(value)) != sizeof(value)) {
            testFail("linear cache block page %u initialization failed", page);
            goto done;
        }
    }

    KThread::setCurrentThread(thread);
    mappedAddress = process->memory->mmap(thread, 0,
        mappingPageCount << K_PAGE_SHIFT, K_PROT_READ | K_PROT_WRITE,
        K_MAP_SHARED, fd, (U64)firstFilePage << K_PAGE_SHIFT);
    if (mappedAddress >= (U32)-4095) {
        testFail("linear cache block mmap failed: %x", mappedAddress);
        mappedAddress = 0;
        goto done;
    }
    if (((mappedAddress >> K_PAGE_SHIFT) & (groupPageCount - 1)) != firstFilePage) {
        testFail("linear cache block mmap phase did not match the file offset: %x",
            mappedAddress);
    }

    {
        U32 fullGroupAddress = mappedAddress +
            (groupPageCount - firstFilePage) * K_PAGE_SIZE;
        U32 fullGroupFilePage = groupPageCount;
        for (U32 i = 0; i < groupPageCount; i++) {
            expectU32("linear cache block mapped value",
                process->memory->readd(fullGroupAddress + i * K_PAGE_SIZE),
                0x51000000U | (fullGroupFilePage + i));
        }

        KMemoryData* memoryData = getMemData(process->memory);
        U32 guestPage = fullGroupAddress >> K_PAGE_SHIFT;
        RamPage firstRamPage = memoryData->mmu[guestPage].getRamPageIndex();
        if (!memoryData->linearMemoryMappings[guestPage]) {
            testFail("linear cache block was not installed in the aperture");
        }
        for (U32 i = 0; i < groupPageCount; i++) {
            RamPage ramPage = memoryData->mmu[guestPage + i].getRamPageIndex();
            if (ramPageGet(ramPage) !=
                    ramPageGet(firstRamPage) + ((U64)i << K_PAGE_SHIFT)) {
                testFail("linear cache block was not contiguous at page %u", i);
                break;
            }
        }
        if (memoryData->linearMemoryMappings[guestPage]) {
            for (U32 i = 0; i < groupPageCount; i++) {
                U32 aliasValue = *(volatile U32*)(memoryData->linearMemoryBase +
                    fullGroupAddress + i * K_PAGE_SIZE);
                expectU32("linear cache block alias value", aliasValue,
                    0x51000000U | (fullGroupFilePage + i));
            }
            U32 updatedValue = 0x76543210;
            if (file->pwriteNative((U8*)&updatedValue,
                    (U64)(fullGroupFilePage + 1) << K_PAGE_SHIFT,
                    sizeof(updatedValue)) != sizeof(updatedValue)) {
                testFail("linear cache block coherent update failed");
            } else {
                expectU32("linear cache block coherent mapped update",
                    process->memory->readd(fullGroupAddress + K_PAGE_SIZE), updatedValue);
                expectU32("linear cache block coherent alias update",
                    *(volatile U32*)(memoryData->linearMemoryBase +
                        fullGroupAddress + K_PAGE_SIZE), updatedValue);
            }
        }
    }

done:
    if (process && mappedAddress) {
        KThread::setCurrentThread(thread);
        process->memory->unmap(mappedAddress,
            mappingPageCount << K_PAGE_SHIFT);
    }
    KThread::setCurrentThread(context.thread);
    if (process) {
        if ((S32)fd >= 0) {
            process->close(fd);
        }
        KSystem::eraseProcess(process->id);
        process = nullptr;
    }
    cleanupRoot(root);
}

void testPwriteUpdatesResidentSharedMapping() {
    TestContext& context = testContext();
    constexpr U32 MAP_ADDRESS = 0x02500000;
    constexpr U32 BUFFER_ADDRESS = 0x02600000;
    constexpr U32 FILE_OFFSET = 0x240;
    constexpr U32 EXPECTED = 0xa1b2c3d4;
    const BString path = B("/tmp/pwrite-updates-shared-map");
    const BString root = B("tmp/test-pwrite-updates-shared-map-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KThread* thread = nullptr;
    KProcessPtr process = createProcessWithMemory(&thread);
    U32 fd = process->open(path, K_O_CREAT | K_O_TRUNC | K_O_RDWR, 0666);
    if ((S32)fd < 0) {
        testFail("pwrite shared map open failed fd=%d", (S32)fd);
        goto done;
    }
    if (process->ftruncate64(fd, K_PAGE_SIZE)) {
        testFail("pwrite shared map truncate failed");
        goto done;
    }

    KThread::setCurrentThread(thread);
    if (process->memory->mmap(thread, BUFFER_ADDRESS, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE,
        K_MAP_PRIVATE | K_MAP_ANONYMOUS | K_MAP_FIXED, -1, 0) != BUFFER_ADDRESS) {
        testFail("pwrite shared map buffer map failed");
        goto done;
    }
    if (process->memory->mmap(thread, MAP_ADDRESS, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE,
        K_MAP_SHARED | K_MAP_FIXED, fd, 0) != MAP_ADDRESS) {
        testFail("pwrite shared map file map failed");
        goto done;
    }

    process->memory->readd(MAP_ADDRESS + FILE_OFFSET);
    process->memory->writed(BUFFER_ADDRESS, EXPECTED);
    expectU32("pwrite shared map count",
        process->pwrite64(thread, fd, BUFFER_ADDRESS, sizeof(U32), FILE_OFFSET), sizeof(U32));
    expectU32("pwrite updated resident shared mapping", process->memory->readd(MAP_ADDRESS + FILE_OFFSET), EXPECTED);

done:
    KThread::setCurrentThread(context.thread);
    if (process) {
        if ((S32)fd >= 0) process->close(fd);
        KSystem::eraseProcess(process->id);
        process = nullptr;
    }
    cleanupRoot(root);
}

void testExtendingPwriteAdvancesMappedFileCacheLength() {
    TestContext& context = testContext();
    constexpr U32 MAP_ADDRESS = 0x02d00000;
    constexpr U32 BUFFER_ADDRESS = 0x02e00000;
    constexpr U32 WRITER_ADDRESS = 0x02f00000;
    constexpr U32 INITIAL_SIZE = 0x100;
    constexpr U32 HOLE_OFFSET = 0x180;
    constexpr U32 WRITE_OFFSET = 0x200;
    constexpr U32 EXTENDED_SIZE = WRITE_OFFSET + sizeof(U32);
    constexpr U32 STALE_HOLE_VALUE = 0x55667788;
    constexpr U32 EXPECTED = 0xc1d2e3f4;
    const BString path = B("/tmp/extending-pwrite-cache-length");
    const BString root = B("tmp/test-extending-pwrite-cache-length-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KThread* thread = nullptr;
    KThread* mappedWriterThread = nullptr;
    KProcessPtr process = createProcessWithMemory(&thread);
    KProcessPtr mappedWriter = createProcessWithMemory(&mappedWriterThread);
    U32 fd = process->open(path, K_O_CREAT | K_O_TRUNC | K_O_RDWR, 0666);
    U32 mappedWriterFd = mappedWriter->open(path, K_O_RDWR, 0666);
    if ((S32)fd < 0 || (S32)mappedWriterFd < 0) {
        testFail("extending pwrite cache length open failed fd=%d writer=%d", (S32)fd, (S32)mappedWriterFd);
        goto done;
    }
    if (process->ftruncate64(fd, INITIAL_SIZE)) {
        testFail("extending pwrite cache length initial truncate failed");
        goto done;
    }

    KThread::setCurrentThread(thread);
    if (process->memory->mmap(thread, BUFFER_ADDRESS, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE,
        K_MAP_PRIVATE | K_MAP_ANONYMOUS | K_MAP_FIXED, -1, 0) != BUFFER_ADDRESS) {
        testFail("extending pwrite cache length buffer map failed");
        goto done;
    }
    if (process->memory->mmap(thread, MAP_ADDRESS, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE,
        K_MAP_SHARED | K_MAP_FIXED, fd, 0) != MAP_ADDRESS) {
        testFail("extending pwrite cache length file map failed");
        goto done;
    }

    KThread::setCurrentThread(mappedWriterThread);
    if (mappedWriter->memory->mmap(mappedWriterThread, WRITER_ADDRESS, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE,
        K_MAP_SHARED | K_MAP_FIXED, mappedWriterFd, 0) != WRITER_ADDRESS) {
        testFail("extending pwrite cache length writer map failed");
        goto done;
    }
    mappedWriter->memory->writed(WRITER_ADDRESS + HOLE_OFFSET, STALE_HOLE_VALUE);

    KThread::setCurrentThread(thread);
    expectU32("stale resident sparse-hole value before extending pwrite",
        process->memory->readd(MAP_ADDRESS + HOLE_OFFSET), STALE_HOLE_VALUE);
    process->memory->readd(MAP_ADDRESS + WRITE_OFFSET);
    process->memory->writed(BUFFER_ADDRESS, EXPECTED);
    expectU32("extending pwrite cache length count",
        process->pwrite64(thread, fd, BUFFER_ADDRESS, sizeof(U32), WRITE_OFFSET), sizeof(U32));
    expectU32("extending pwrite visible before same-length truncate",
        process->memory->readd(MAP_ADDRESS + WRITE_OFFSET), EXPECTED);
    expectU32("extending pwrite clears resident sparse hole",
        process->memory->readd(MAP_ADDRESS + HOLE_OFFSET), 0);
    expectZero("same-length truncate after extending pwrite", process->ftruncate64(fd, EXTENDED_SIZE));
    expectU32("extending pwrite survives same-length truncate",
        process->memory->readd(MAP_ADDRESS + WRITE_OFFSET), EXPECTED);

done:
    KThread::setCurrentThread(context.thread);
    if (process) {
        if ((S32)fd >= 0) process->close(fd);
        KSystem::eraseProcess(process->id);
        process = nullptr;
    }
    if (mappedWriter) {
        if ((S32)mappedWriterFd >= 0) mappedWriter->close(mappedWriterFd);
        KSystem::eraseProcess(mappedWriter->id);
        mappedWriter = nullptr;
    }
    cleanupRoot(root);
}

void testMappedFileMutationOperationOrdering() {
#if !defined(BOXEDWINE_MULTI_THREADED)
    return;
#else
    TestContext& context = testContext();
    constexpr U32 MAP_ADDRESS = 0x03500000;
    constexpr U32 FILE_OFFSET = 0x280;
    constexpr U32 FIRST_VALUE = 0x11223344;
    constexpr U32 SECOND_VALUE = 0xaabbccdd;
    const BString path = B("/tmp/mapped-mutation-operation-ordering");
    const BString root = B("tmp/test-mapped-mutation-operation-ordering-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KThread* thread = nullptr;
    KProcessPtr process = createProcessWithMemory(&thread);
    U32 firstFd = process->open(path, K_O_CREAT | K_O_TRUNC | K_O_RDWR, 0666);
    U32 secondFd = process->open(path, K_O_RDWR, 0666);
    std::shared_ptr<KFile> firstFile;
    std::shared_ptr<KFile> secondFile;
    std::shared_ptr<FsFileIdentity> identity;
    std::thread firstWorker;
    std::thread secondWorker;
    std::atomic<U32> hookCalls(0);
    std::atomic<U32> firstResult((U32)-1);
    std::atomic<U32> secondResult((U32)-1);
    TestPausePoint firstCallbackPause;
    TestEvent secondStarted;
    TestEvent secondDone;

    if ((S32)firstFd < 0 || (S32)secondFd < 0) {
        testFail("mapped mutation ordering open failed first=%d second=%d", (S32)firstFd, (S32)secondFd);
        goto done;
    }
    expectZero("mapped mutation ordering initial truncate", process->ftruncate64(firstFd, K_PAGE_SIZE));

    KThread::setCurrentThread(thread);
    if (process->memory->mmap(thread, MAP_ADDRESS, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE,
        K_MAP_SHARED | K_MAP_FIXED, firstFd, 0) != MAP_ADDRESS) {
        testFail("mapped mutation ordering map failed");
        goto done;
    }
    process->memory->readd(MAP_ADDRESS + FILE_OFFSET);

    firstFile = std::dynamic_pointer_cast<KFile>(process->getFileDescriptor(firstFd)->kobject);
    secondFile = std::dynamic_pointer_cast<KFile>(process->getFileDescriptor(secondFd)->kobject);
    identity = firstFile->openFile->node->getFileIdentity();
    identity->testAfterBackingMutationBeforeCacheNotification = [&]() {
        if (hookCalls.fetch_add(1, std::memory_order_acq_rel) == 0) {
            firstCallbackPause.pause();
        }
    };

    firstWorker = std::thread([&]() {
        U32 value = FIRST_VALUE;
        firstResult.store(firstFile->pwriteNative((U8*)&value, FILE_OFFSET, sizeof(value)), std::memory_order_release);
    });
    if (!firstCallbackPause.waitUntilReached(2000)) {
        testFail("first mutation did not reach delayed cache callback");
        firstCallbackPause.release();
        goto done;
    }

    secondWorker = std::thread([&]() {
        U32 value = SECOND_VALUE;
        secondStarted.signal();
        secondResult.store(secondFile->pwriteNative((U8*)&value, FILE_OFFSET, sizeof(value)), std::memory_order_release);
        secondDone.signal();
    });
    if (!secondStarted.wait(2000)) {
        testFail("later mutation worker did not start");
    }
    if (secondDone.wait(250)) {
        testFail("later backing mutation completed while an earlier same-identity callback was delayed");
    }
    firstCallbackPause.release();
    firstWorker.join();
    secondWorker.join();
    identity->testAfterBackingMutationBeforeCacheNotification = nullptr;

    expectU32("first ordered mutation count", firstResult.load(std::memory_order_acquire), sizeof(U32));
    expectU32("second ordered mutation count", secondResult.load(std::memory_order_acquire), sizeof(U32));
    expectU32("ordered mutation final mapped value", process->memory->readd(MAP_ADDRESS + FILE_OFFSET), SECOND_VALUE);
    {
        U32 hostValue = 0;
        expectU32("ordered mutation final host read count",
            firstFile->preadNativeUncached((U8*)&hostValue, FILE_OFFSET, sizeof(hostValue)), sizeof(hostValue));
        expectU32("ordered mutation final host value", hostValue, SECOND_VALUE);
    }

done:
    firstCallbackPause.release();
    if (firstWorker.joinable()) firstWorker.join();
    if (secondWorker.joinable()) secondWorker.join();
    if (identity) identity->testAfterBackingMutationBeforeCacheNotification = nullptr;
    KThread::setCurrentThread(context.thread);
    if (process) {
        if ((S32)secondFd >= 0) process->close(secondFd);
        if ((S32)firstFd >= 0) process->close(firstFd);
        KSystem::eraseProcess(process->id);
        process = nullptr;
    }
    cleanupRoot(root);
#endif
}

void testMmapLengthReconcileOrdersWithFileMutation() {
#if !defined(BOXEDWINE_MULTI_THREADED)
    return;
#else
    TestContext& context = testContext();
    constexpr U32 FIRST_MAP_ADDRESS = 0x03700000;
    constexpr U32 SECOND_MAP_ADDRESS = 0x03800000;
    constexpr U32 INITIAL_SIZE = 0x100;
    constexpr U32 WRITE_OFFSET = 0x200;
    constexpr U32 UPDATED_VALUE = 0x89abcdef;
    const BString path = B("/tmp/mmap-length-reconcile-ordering");
    const BString root = B("tmp/test-mmap-length-reconcile-ordering-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KThread* thread = nullptr;
    KProcessPtr process = createProcessWithMemory(&thread);
    KThread* mapperThread = process->createThread();
    U32 mapFd = process->open(path, K_O_CREAT | K_O_TRUNC | K_O_RDWR, 0666);
    U32 writeFd = process->open(path, K_O_RDWR, 0666);
    std::shared_ptr<KFile> writeFile;
    std::shared_ptr<FsFileIdentity> identity;
    std::thread mapper;
    std::thread writer;
    std::atomic<U32> mapResult((U32)-1);
    std::atomic<U32> writeResult((U32)-1);
    TestPausePoint lengthReadPause;
    TestEvent writerStarted;
    TestEvent writerDone;

    if ((S32)mapFd < 0 || (S32)writeFd < 0) {
        testFail("mmap reconcile ordering open failed map=%d write=%d", (S32)mapFd, (S32)writeFd);
        goto done;
    }
    expectZero("mmap reconcile ordering initial truncate", process->ftruncate64(mapFd, INITIAL_SIZE));
    KThread::setCurrentThread(thread);
    if (process->memory->mmap(thread, FIRST_MAP_ADDRESS, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE,
        K_MAP_SHARED | K_MAP_FIXED, mapFd, 0) != FIRST_MAP_ADDRESS) {
        testFail("mmap reconcile ordering initial map failed");
        goto done;
    }
    process->memory->readd(FIRST_MAP_ADDRESS + WRITE_OFFSET);

    writeFile = std::dynamic_pointer_cast<KFile>(process->getFileDescriptor(writeFd)->kobject);
    identity = writeFile->openFile->node->getFileIdentity();
    identity->testAfterMappedLengthReadBeforeCacheReconcile = [&]() { lengthReadPause.pause(); };

    mapper = std::thread([&]() {
        KThread::setCurrentThread(mapperThread);
        mapResult.store(process->memory->mmap(mapperThread, SECOND_MAP_ADDRESS, K_PAGE_SIZE,
            K_PROT_READ | K_PROT_WRITE, K_MAP_SHARED | K_MAP_FIXED, mapFd, 0), std::memory_order_release);
        KThread::setCurrentThread(nullptr);
    });
    if (!lengthReadPause.waitUntilReached(2000)) {
        testFail("mmap reconcile ordering did not pause after backing-length read");
        lengthReadPause.release();
        goto done;
    }
    writer = std::thread([&]() {
        U32 value = UPDATED_VALUE;
        writerStarted.signal();
        writeResult.store(writeFile->pwriteNative((U8*)&value, WRITE_OFFSET, sizeof(value)), std::memory_order_release);
        writerDone.signal();
    });
    if (!writerStarted.wait(2000)) {
        testFail("mmap reconcile ordering writer did not start");
    }
    if (writerDone.wait(250)) {
        testFail("descriptor mutation completed while mmap held a stale backing length");
    }
    lengthReadPause.release();
    mapper.join();
    writer.join();
    identity->testAfterMappedLengthReadBeforeCacheReconcile = nullptr;

    expectU32("mmap reconcile ordering second map result", mapResult.load(std::memory_order_acquire), SECOND_MAP_ADDRESS);
    expectU32("mmap reconcile ordering write count", writeResult.load(std::memory_order_acquire), sizeof(U32));
    expectU32("mmap stale length did not erase completed write",
        process->memory->readd(FIRST_MAP_ADDRESS + WRITE_OFFSET), UPDATED_VALUE);

done:
    lengthReadPause.release();
    if (mapper.joinable()) mapper.join();
    if (writer.joinable()) writer.join();
    if (identity) identity->testAfterMappedLengthReadBeforeCacheReconcile = nullptr;
    KThread::setCurrentThread(context.thread);
    if (process) {
        if ((S32)writeFd >= 0) process->close(writeFd);
        if ((S32)mapFd >= 0) process->close(mapFd);
        process->deleteThread(mapperThread);
        KSystem::eraseProcess(process->id);
        process = nullptr;
    }
    cleanupRoot(root);
#endif
}

void testWritebackPreparationOrdersWithFileMutation() {
#if !defined(BOXEDWINE_MULTI_THREADED)
    return;
#else
    TestContext& context = testContext();
    constexpr U32 MAP_ADDRESS = 0x03900000;
    constexpr U32 FILE_OFFSET = 0x340;
    constexpr U32 PREPARED_VALUE = 0x11223344;
    constexpr U32 DESCRIPTOR_VALUE = 0xaabbccdd;
    const BString path = B("/tmp/writeback-preparation-ordering");
    const BString root = B("tmp/test-writeback-preparation-ordering-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KThread* thread = nullptr;
    KProcessPtr process = createProcessWithMemory(&thread);
    U32 mapFd = process->open(path, K_O_CREAT | K_O_TRUNC | K_O_RDWR, 0666);
    U32 writeFd = process->open(path, K_O_RDWR, 0666);
    std::shared_ptr<KFile> mapFile;
    std::shared_ptr<KFile> writeFile;
    std::shared_ptr<MappedFileCache> cache;
    std::thread writeback;
    std::thread writer;
    std::atomic<S32> writebackPreparationError(-1);
    std::atomic<S32> writebackIoError(-1);
    std::atomic<U64> writebackBytes((U64)-1);
    std::atomic<U32> writeResult((U32)-1);
    TestPausePoint preparationPause;
    TestEvent writerStarted;
    TestEvent writerDone;

    if ((S32)mapFd < 0 || (S32)writeFd < 0) {
        testFail("writeback ordering open failed map=%d write=%d", (S32)mapFd, (S32)writeFd);
        goto done;
    }
    expectZero("writeback ordering initial truncate", process->ftruncate64(mapFd, K_PAGE_SIZE));
    KThread::setCurrentThread(thread);
    if (process->memory->mmap(thread, MAP_ADDRESS, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE,
        K_MAP_SHARED | K_MAP_FIXED, mapFd, 0) != MAP_ADDRESS) {
        testFail("writeback ordering map failed");
        goto done;
    }
    process->memory->readd(MAP_ADDRESS + FILE_OFFSET);
    mapFile = std::dynamic_pointer_cast<KFile>(process->getFileDescriptor(mapFd)->kobject);
    writeFile = std::dynamic_pointer_cast<KFile>(process->getFileDescriptor(writeFd)->kobject);
    cache = KSystem::getFileCache(mapFile->openFile->node->getFileIdentity());
    if (!cache) {
        testFail("writeback ordering cache was not created");
        goto done;
    }

    writeback = std::thread([&]() {
        U32 value = PREPARED_VALUE;
        KWritebackResult result = cache->testWritebackPreparedBytes(FILE_OFFSET, (U8*)&value, sizeof(value),
            [&]() { preparationPause.pause(); });
        writebackPreparationError.store(result.preparationError, std::memory_order_release);
        writebackIoError.store(result.ioError, std::memory_order_release);
        writebackBytes.store(result.bytesWritten, std::memory_order_release);
    });
    if (!preparationPause.waitUntilReached(2000)) {
        testFail("writeback ordering did not pause after preparation");
        preparationPause.release();
        goto done;
    }
    writer = std::thread([&]() {
        U32 value = DESCRIPTOR_VALUE;
        writerStarted.signal();
        writeResult.store(writeFile->pwriteNative((U8*)&value, FILE_OFFSET, sizeof(value)), std::memory_order_release);
        writerDone.signal();
    });
    if (!writerStarted.wait(2000)) {
        testFail("writeback ordering descriptor writer did not start");
    }
    if (writerDone.wait(250)) {
        testFail("descriptor mutation completed after stale writeback preparation and before its backing write");
    }
    preparationPause.release();
    writeback.join();
    writer.join();

    expectU32("writeback ordering preparation status",
        (U32)writebackPreparationError.load(std::memory_order_acquire), 0);
    expectU32("writeback ordering I/O status",
        (U32)writebackIoError.load(std::memory_order_acquire), 0);
    expectU64("writeback ordering prepared write count",
        writebackBytes.load(std::memory_order_acquire), sizeof(U32));
    expectU32("writeback ordering descriptor write count", writeResult.load(std::memory_order_acquire), sizeof(U32));
    {
        U32 hostValue = 0;
        expectU32("writeback ordering host read count",
            mapFile->preadNativeUncached((U8*)&hostValue, FILE_OFFSET, sizeof(hostValue)), sizeof(hostValue));
        expectU32("stale writeback did not overwrite later descriptor mutation", hostValue, DESCRIPTOR_VALUE);
    }
    expectU32("writeback ordering mapped cache value",
        process->memory->readd(MAP_ADDRESS + FILE_OFFSET), DESCRIPTOR_VALUE);

done:
    preparationPause.release();
    if (writeback.joinable()) writeback.join();
    if (writer.joinable()) writer.join();
    KThread::setCurrentThread(context.thread);
    if (process) {
        if ((S32)writeFd >= 0) process->close(writeFd);
        if ((S32)mapFd >= 0) process->close(mapFd);
        KSystem::eraseProcess(process->id);
        process = nullptr;
    }
    cleanupRoot(root);
#endif
}

void testMappedAppendDescriptorWritebackIsPositioned() {
    TestContext& context = testContext();
    constexpr U32 MAP_ADDRESS = 0x03a00000;
    constexpr U32 FILE_OFFSET = 0x240;
    constexpr U32 GUEST_OFFSET = 0x80;
    constexpr U32 WRITEBACK_VALUE = 0x12345678;
    constexpr U32 APPEND_VALUE = 0xa1b2c3d4;
    const BString path = B("/tmp/mapped-append-writeback");
    const BString root = B("tmp/test-mapped-append-writeback-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KThread* thread = nullptr;
    KProcessPtr process = createProcessWithMemory(&thread);
    U32 fd = process->open(path, K_O_CREAT | K_O_TRUNC | K_O_RDWR | K_O_APPEND, 0666);
    std::shared_ptr<KFile> file;
    std::shared_ptr<MappedFileCache> cache;

    if ((S32)fd < 0) {
        testFail("mapped append writeback open failed fd=%d", (S32)fd);
        goto done;
    }
    expectZero("mapped append writeback initial truncate", process->ftruncate64(fd, K_PAGE_SIZE));
    // Invalidate any pathname reopen while keeping the already-open descriptor
    // writable, matching unlink/rename/permission-change lifetime semantics.
    expectZero("mapped append writeback invalidates pathname reopen",
        process->fchmod(fd, K__S_IREAD));
    KThread::setCurrentThread(thread);
    if (process->memory->mmap(thread, MAP_ADDRESS, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE,
        K_MAP_SHARED | K_MAP_FIXED, fd, 0) != MAP_ADDRESS) {
        testFail("mapped append writeback map failed");
        goto done;
    }
    process->memory->writed(MAP_ADDRESS + FILE_OFFSET, WRITEBACK_VALUE);
    file = std::dynamic_pointer_cast<KFile>(process->getFileDescriptor(fd)->kobject);
    cache = KSystem::getFileCache(file->openFile->node->getFileIdentity());
    if (!cache) {
        testFail("mapped append writeback cache was not created");
        goto done;
    }
    expectU64("mapped append writeback establishes guest offset", (U64)file->seek(GUEST_OFFSET), GUEST_OFFSET);
    {
        KWritebackResult result = cache->testWritebackPreparedBytes(FILE_OFFSET,
            (const U8*)&WRITEBACK_VALUE, sizeof(WRITEBACK_VALUE), []() {});
        expectU32("mapped append writeback preparation status", (U32)result.preparationError, 0);
        expectU32("mapped append writeback I/O status", (U32)result.ioError, 0);
        expectU64("mapped append positioned write count", result.bytesWritten, sizeof(WRITEBACK_VALUE));
    }
    expectU64("mapped append writeback preserves file length", (U64)file->length(), K_PAGE_SIZE);
    expectU64("mapped append writeback preserves guest descriptor offset", (U64)file->getPos(), GUEST_OFFSET);
    {
        U32 hostValue = 0;
        expectU32("mapped append positioned read count",
            file->preadNativeUncached((U8*)&hostValue, FILE_OFFSET, sizeof(hostValue)), sizeof(hostValue));
        expectU32("mapped append writeback replaced mapped offset", hostValue, WRITEBACK_VALUE);
    }

    expectU32("mapped append guest append count",
        file->writeNative((U8*)&APPEND_VALUE, sizeof(APPEND_VALUE)), sizeof(APPEND_VALUE));
    expectU64("mapped append guest write advances to appended end",
        (U64)file->getPos(), K_PAGE_SIZE + sizeof(APPEND_VALUE));
    expectU64("mapped append guest write grows file",
        (U64)file->length(), K_PAGE_SIZE + sizeof(APPEND_VALUE));
    {
        U32 hostValue = 0;
        expectU32("mapped append guest value read count",
            file->preadNativeUncached((U8*)&hostValue, K_PAGE_SIZE, sizeof(hostValue)), sizeof(hostValue));
        expectU32("mapped append guest behavior remains append", hostValue, APPEND_VALUE);
    }

done:
    KThread::setCurrentThread(context.thread);
    if (process) {
        if ((S32)fd >= 0) process->close(fd);
        KSystem::eraseProcess(process->id);
        process = nullptr;
    }
    cleanupRoot(root);
}

void testMappedWritebackResultSemantics() {
    KWritebackResult overFourGiB;
    overFourGiB.recordIo(std::numeric_limits<U32>::max(), 0);
    overFourGiB.recordIo(2, 0);
    expectU64("writeback result keeps U64 progress",
        overFourGiB.bytesWritten, 0x100000001ULL);
    expectU32("writeback result U64 progress has no I/O error",
        (U32)overFourGiB.ioError, 0);

    KWritebackResult errorBeforeProgress;
    errorBeforeProgress.recordIo(0, -K_EIO);
    expectU64("writeback error before progress keeps zero bytes",
        errorBeforeProgress.bytesWritten, 0);
    expectU32("writeback error before progress remains separate",
        (U32)errorBeforeProgress.ioError, -K_EIO);

    KWritebackResult errorAfterProgress;
    errorAfterProgress.recordIo(7, 0);
    errorAfterProgress.recordIo(3, -K_ENOSPC);
    expectU64("writeback error after progress keeps partial bytes",
        errorAfterProgress.bytesWritten, 10);
    expectU32("writeback error after progress remains separate",
        (U32)errorAfterProgress.ioError, -K_ENOSPC);

    KWritebackResult preparationFailure;
    preparationFailure.preparationError = -K_ENOMEM;
    expectU32("writeback preparation error remains separate",
        (U32)preparationFailure.preparationError, -K_ENOMEM);
    expectU32("writeback preparation failure has no I/O error",
        (U32)preparationFailure.ioError, 0);
    expectU64("writeback preparation failure has no progress",
        preparationFailure.bytesWritten, 0);
}

void testMappedAppendWithoutPositionedWriteTargetFailsCleanly() {
    TestContext& context = testContext();
    constexpr U32 MAP_ADDRESS = 0x03b00000;
    const BString path = B("/tmp/mapped-append-no-positioned-target");
    const BString root = B("tmp/test-mapped-append-no-positioned-target-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KThread* thread = nullptr;
    KProcessPtr process = createProcessWithMemory(&thread);
    U32 fd = process->open(path, K_O_CREAT | K_O_TRUNC | K_O_RDWR | K_O_APPEND, 0666);
    std::shared_ptr<KFile> file;

    if ((S32)fd < 0) {
        testFail("mapped append unavailable target open failed fd=%d", (S32)fd);
        goto done;
    }
    expectZero("mapped append unavailable target initial truncate", process->ftruncate64(fd, K_PAGE_SIZE));
    file = std::dynamic_pointer_cast<KFile>(process->getFileDescriptor(fd)->kobject);
    file->openFile->testForceWriteNativeAtUnavailable = true;
    KThread::setCurrentThread(thread);
    expectU32("mapped append unavailable target mmap error",
        process->memory->mmap(thread, MAP_ADDRESS, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE,
            K_MAP_SHARED | K_MAP_FIXED, fd, 0), -K_EIO);
    expectU32("mapped append unavailable target installs no mapped page",
        process->memory->isPageMapped(MAP_ADDRESS >> K_PAGE_SHIFT), 0);
    expectU32("mapped append unavailable target creates no system cache",
        KSystem::getFileCache(file->openFile->node->getFileIdentity()) ? 1 : 0, 0);

done:
    KThread::setCurrentThread(context.thread);
    if (process) {
        if ((S32)fd >= 0) process->close(fd);
        KSystem::eraseProcess(process->id);
        process = nullptr;
    }
    cleanupRoot(root);
}

void testExactEndMsyncPersistsSharedMappedBytes() {
    TestContext& context = testContext();
    constexpr U32 MAP_ADDRESS = 0x03c00000;
    constexpr U32 FILE_OFFSET = K_PAGE_SIZE - sizeof(U32);
    constexpr U32 EXPECTED = 0x13579bdf;
    const BString path = B("/tmp/exact-end-msync");
    const BString root = B("tmp/test-exact-end-msync-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KThread* thread = nullptr;
    KProcessPtr process = createProcessWithMemory(&thread);
    U32 fd = process->open(path, K_O_CREAT | K_O_TRUNC | K_O_RDWR, 0666);
    std::shared_ptr<KFile> file;

    if ((S32)fd < 0) {
        testFail("exact-end msync open failed fd=%d", (S32)fd);
        goto done;
    }
    expectZero("exact-end msync initial truncate", process->ftruncate64(fd, K_PAGE_SIZE));
    KThread::setCurrentThread(thread);
    if (process->memory->mmap(thread, MAP_ADDRESS, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE,
        K_MAP_SHARED | K_MAP_FIXED, fd, 0) != MAP_ADDRESS) {
        testFail("exact-end msync map failed");
        goto done;
    }
    process->memory->writed(MAP_ADDRESS + FILE_OFFSET, EXPECTED);
    expectZero("exact-end msync result", process->msync(thread, MAP_ADDRESS, K_PAGE_SIZE, 0));

    file = std::dynamic_pointer_cast<KFile>(process->getFileDescriptor(fd)->kobject);
    {
        U32 hostValue = 0;
        expectU32("exact-end msync uncached backing read count",
            file->preadNativeUncached((U8*)&hostValue, FILE_OFFSET, sizeof(hostValue)), sizeof(hostValue));
        expectU32("exact-end msync persisted mapped bytes", hostValue, EXPECTED);
    }

done:
    KThread::setCurrentThread(context.thread);
    if (process) {
        if ((S32)fd >= 0) process->close(fd);
        KSystem::eraseProcess(process->id);
        process = nullptr;
    }
    cleanupRoot(root);
}

void testPrivateMsyncDoesNotPersistCowBytes() {
    TestContext& context = testContext();
    constexpr U32 MAP_ADDRESS = 0x03d00000;
    constexpr U32 FILE_OFFSET = 0x280;
    constexpr U32 ORIGINAL = 0x10203040;
    constexpr U32 PRIVATE_VALUE = 0xa1b2c3d4;
    const BString path = B("/tmp/private-msync");
    const BString root = B("tmp/test-private-msync-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KThread* thread = nullptr;
    KProcessPtr process = createProcessWithMemory(&thread);
    U32 fd = process->open(path, K_O_CREAT | K_O_TRUNC | K_O_RDWR, 0666);
    std::shared_ptr<KFile> file;

    if ((S32)fd < 0) {
        testFail("private msync open failed fd=%d", (S32)fd);
        goto done;
    }
    expectZero("private msync initial truncate", process->ftruncate64(fd, K_PAGE_SIZE));
    file = std::dynamic_pointer_cast<KFile>(process->getFileDescriptor(fd)->kobject);
    expectU32("private msync initial backing write count",
        file->pwriteNative((U8*)&ORIGINAL, FILE_OFFSET, sizeof(ORIGINAL)), sizeof(ORIGINAL));

    KThread::setCurrentThread(thread);
    if (process->memory->mmap(thread, MAP_ADDRESS, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE,
        K_MAP_PRIVATE | K_MAP_FIXED, fd, 0) != MAP_ADDRESS) {
        testFail("private msync map failed");
        goto done;
    }
    expectU32("private msync initial mapped value", process->memory->readd(MAP_ADDRESS + FILE_OFFSET), ORIGINAL);
    process->memory->writed(MAP_ADDRESS + FILE_OFFSET, PRIVATE_VALUE);
    expectZero("private msync result", process->msync(thread, MAP_ADDRESS, K_PAGE_SIZE, 0));
    expectU32("private msync preserves private value", process->memory->readd(MAP_ADDRESS + FILE_OFFSET), PRIVATE_VALUE);
    {
        U32 hostValue = 0;
        expectU32("private msync uncached backing read count",
            file->preadNativeUncached((U8*)&hostValue, FILE_OFFSET, sizeof(hostValue)), sizeof(hostValue));
        expectU32("private msync did not persist COW bytes", hostValue, ORIGINAL);
    }

done:
    KThread::setCurrentThread(context.thread);
    if (process) {
        if ((S32)fd >= 0) process->close(fd);
        KSystem::eraseProcess(process->id);
        process = nullptr;
    }
    cleanupRoot(root);
}

void testMappedCacheTeardownPersistsSharedBytes() {
    TestContext& context = testContext();
    constexpr U32 MAP_ADDRESS = 0x03e00000;
    constexpr U32 FILE_OFFSET = 0x380;
    constexpr U32 EXPECTED = 0x89abcdef;
    const BString path = B("/tmp/mapped-cache-teardown");
    const BString root = B("tmp/test-mapped-cache-teardown-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KThread* thread = nullptr;
    KProcessPtr process = createProcessWithMemory(&thread);
    U32 fd = process->open(path, K_O_CREAT | K_O_TRUNC | K_O_RDWR, 0666);
    U32 processId = process->id;
    std::shared_ptr<FsNode> node;
    std::shared_ptr<FsFileIdentity> identity;

    if ((S32)fd < 0) {
        testFail("mapped cache teardown open failed fd=%d", (S32)fd);
        goto done;
    }
    expectZero("mapped cache teardown initial truncate", process->ftruncate64(fd, K_PAGE_SIZE));
    node = std::dynamic_pointer_cast<KFile>(process->getFileDescriptor(fd)->kobject)->openFile->node;
    identity = node->getFileIdentity();
    KThread::setCurrentThread(thread);
    if (process->memory->mmap(thread, MAP_ADDRESS, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE,
        K_MAP_SHARED | K_MAP_FIXED, fd, 0) != MAP_ADDRESS) {
        testFail("mapped cache teardown map failed");
        goto done;
    }
    process->memory->writed(MAP_ADDRESS + FILE_OFFSET, EXPECTED);
    process->close(fd);
    fd = (U32)-1;

    KThread::setCurrentThread(context.thread);
    process->deleteThread(thread);
    thread = nullptr;
    KSystem::eraseProcess(processId);
    process = nullptr;
    if (KSystem::getFileCache(identity)) {
        testFail("mapped cache teardown left a live cache owner");
        goto done;
    }
    {
        FsOpenNode* reader = node->open(K_O_RDONLY);
        if (!reader) {
            testFail("mapped cache teardown backing reopen failed");
        } else {
            U32 hostValue = 0;
            expectU64("mapped cache teardown backing seek", (U64)reader->seek(FILE_OFFSET), FILE_OFFSET);
            expectU32("mapped cache teardown backing read count",
                reader->readNative((U8*)&hostValue, sizeof(hostValue)), sizeof(hostValue));
            expectU32("mapped cache teardown persisted mapped bytes", hostValue, EXPECTED);
            FsOpenNode::destroy(reader);
        }
    }

done:
    KThread::setCurrentThread(context.thread);
    if (process) {
        if ((S32)fd >= 0) process->close(fd);
        if (thread) {
            process->deleteThread(thread);
            thread = nullptr;
        }
        KSystem::eraseProcess(processId);
        process = nullptr;
    }
    cleanupRoot(root);
}

void testFinalMappedRetirementOrdersWithDescriptorMutation() {
#if !defined(BOXEDWINE_MULTI_THREADED)
    return;
#else
    TestContext& context = testContext();
    constexpr U32 MAP_ADDRESS = 0x03f00000;
    constexpr U32 FILE_OFFSET = 0x340;
    constexpr U32 MAPPED_VALUE = 0x11223344;
    constexpr U32 DESCRIPTOR_VALUE = 0xaabbccdd;
    const BString path = B("/tmp/final-mapped-retirement-ordering");
    const BString root = B("tmp/test-final-mapped-retirement-ordering-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KThread* thread = nullptr;
    KProcessPtr process = createProcessWithMemory(&thread);
    U32 mapFd = process->open(path, K_O_CREAT | K_O_TRUNC | K_O_RDWR, 0666);
    U32 writeFd = process->open(path, K_O_RDWR, 0666);
    std::shared_ptr<KFile> mapFile;
    std::shared_ptr<KFile> writeFile;
    std::shared_ptr<MappedFileCache> cache;
    std::thread unmapper;
    std::thread writer;
    std::atomic<U32> unmapResult((U32)-1);
    std::atomic<U32> writeResult((U32)-1);
    TestPausePoint retirementPause;
    TestEvent writerStarted;
    TestEvent writerDone;

    if ((S32)mapFd < 0 || (S32)writeFd < 0) {
        testFail("final retirement ordering open failed map=%d write=%d", (S32)mapFd, (S32)writeFd);
        goto done;
    }
    expectZero("final retirement ordering truncate", process->ftruncate64(mapFd, K_PAGE_SIZE));
    KThread::setCurrentThread(thread);
    if (process->memory->mmap(thread, MAP_ADDRESS, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE,
        K_MAP_SHARED | K_MAP_FIXED, mapFd, 0) != MAP_ADDRESS) {
        testFail("final retirement ordering map failed");
        goto done;
    }
    process->memory->writed(MAP_ADDRESS + FILE_OFFSET, MAPPED_VALUE);
    mapFile = std::dynamic_pointer_cast<KFile>(process->getFileDescriptor(mapFd)->kobject);
    writeFile = std::dynamic_pointer_cast<KFile>(process->getFileDescriptor(writeFd)->kobject);
    cache = KSystem::getFileCache(mapFile->openFile->node->getFileIdentity());
    if (!cache) {
        testFail("final retirement ordering cache was not created");
        goto done;
    }
    cache->setTestAfterFinalRetirementPreparationHook([&]() { retirementPause.pause(); });

    unmapper = std::thread([&]() {
        unmapResult.store(process->memory->unmap(MAP_ADDRESS, K_PAGE_SIZE), std::memory_order_release);
    });
    if (!retirementPause.waitUntilReached(2000)) {
        testFail("final retirement did not pause after writeback preparation");
        retirementPause.release();
        goto done;
    }
    writer = std::thread([&]() {
        writerStarted.signal();
        U32 value = DESCRIPTOR_VALUE;
        writeResult.store(writeFile->pwriteNative((U8*)&value, FILE_OFFSET, sizeof(value)), std::memory_order_release);
        writerDone.signal();
    });
    if (!writerStarted.wait(2000)) {
        testFail("final retirement descriptor writer did not start");
    }
    if (writerDone.wait(250)) {
        testFail("descriptor mutation overtook paused final retirement writeback");
    }
    retirementPause.release();
    unmapper.join();
    writer.join();

    expectZero("final retirement unmap result", unmapResult.load(std::memory_order_acquire));
    expectU32("final retirement descriptor write count", writeResult.load(std::memory_order_acquire), sizeof(U32));
    {
        U32 hostValue = 0;
        expectU32("final retirement host read count",
            mapFile->preadNativeUncached((U8*)&hostValue, FILE_OFFSET, sizeof(hostValue)), sizeof(hostValue));
        expectU32("descriptor mutation remains newer than final retirement", hostValue, DESCRIPTOR_VALUE);
    }

done:
    retirementPause.release();
    if (unmapper.joinable()) unmapper.join();
    if (writer.joinable()) writer.join();
    if (cache) cache->setTestAfterFinalRetirementPreparationHook(nullptr);
    KThread::setCurrentThread(context.thread);
    if (process) {
        if ((S32)writeFd >= 0) process->close(writeFd);
        if ((S32)mapFd >= 0) process->close(mapFd);
        KSystem::eraseProcess(process->id);
        process = nullptr;
    }
    cleanupRoot(root);
#endif
}

void testMappedWritebackPreparationAllocationFailure() {
    TestContext& context = testContext();
    constexpr U32 MAP_ADDRESS = 0x04000000;
    constexpr U32 RETRY_ADDRESS = 0x04010000;
    constexpr U32 FILE_OFFSET = 0x220;
    constexpr U32 EXPECTED = 0x55667788;
    constexpr U32 RETRY_VALUE = 0x99aabbcc;
    const BString path = B("/tmp/mapped-writeback-allocation-failure");
    const BString root = B("tmp/test-mapped-writeback-allocation-failure-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KThread* thread = nullptr;
    KProcessPtr process = createProcessWithMemory(&thread);
    U32 fd = process->open(path, K_O_CREAT | K_O_TRUNC | K_O_RDWR, 0666);
    std::shared_ptr<KFile> file;
    std::shared_ptr<MappedFileCache> cache;

    if ((S32)fd < 0) {
        testFail("mapped writeback allocation open failed fd=%d", (S32)fd);
        goto done;
    }
    expectZero("mapped writeback allocation truncate", process->ftruncate64(fd, K_PAGE_SIZE));
    KThread::setCurrentThread(thread);
    if (process->memory->mmap(thread, MAP_ADDRESS, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE,
        K_MAP_SHARED | K_MAP_FIXED, fd, 0) != MAP_ADDRESS) {
        testFail("mapped writeback allocation map failed");
        goto done;
    }
    process->memory->writed(MAP_ADDRESS + FILE_OFFSET, EXPECTED);
    file = std::dynamic_pointer_cast<KFile>(process->getFileDescriptor(fd)->kobject);
    cache = KSystem::getFileCache(file->openFile->node->getFileIdentity());
    if (!cache) {
        testFail("mapped writeback allocation cache was not created");
        goto done;
    }
    cache->setTestFailWritebackPreparationAllocation(true);
    expectU32("mapped writeback allocation failure result",
        process->msync(thread, MAP_ADDRESS, K_PAGE_SIZE, 0), -K_ENOMEM);
    {
        U32 hostValue = 0;
        expectU32("mapped writeback allocation failed host read count",
            file->preadNativeUncached((U8*)&hostValue, FILE_OFFSET, sizeof(hostValue)), sizeof(hostValue));
        expectU32("mapped writeback allocation failure performed no I/O", hostValue, 0);
    }
    cache->setTestFailWritebackPreparationAllocation(false);
    expectZero("mapped writeback allocation retry result",
        process->msync(thread, MAP_ADDRESS, K_PAGE_SIZE, 0));
    {
        U32 hostValue = 0;
        expectU32("mapped writeback allocation retry host read count",
            file->preadNativeUncached((U8*)&hostValue, FILE_OFFSET, sizeof(hostValue)), sizeof(hostValue));
        expectU32("mapped writeback allocation retry persisted bytes", hostValue, EXPECTED);
    }
    process->memory->writed(MAP_ADDRESS + FILE_OFFSET, RETRY_VALUE);
    cache->setTestFailWritebackPreparationAllocation(true);
    expectZero("mapped writeback allocation final retirement containment",
        process->memory->unmap(MAP_ADDRESS, K_PAGE_SIZE));
    expectU32("mapped writeback allocation failed retirement remains retryable",
        cache->getMappingLeaseCountForTest(), 1);
    {
        U32 hostValue = 0;
        expectU32("mapped writeback allocation failed retirement host read",
            file->preadNativeUncached((U8*)&hostValue, FILE_OFFSET, sizeof(hostValue)),
            sizeof(hostValue));
        expectU32("mapped writeback allocation failed retirement performed no I/O",
            hostValue, EXPECTED);
    }
    cache->setTestFailWritebackPreparationAllocation(false);
    if (process->memory->mmap(thread, RETRY_ADDRESS, K_PAGE_SIZE,
        K_PROT_READ | K_PROT_WRITE, K_MAP_PRIVATE | K_MAP_ANONYMOUS | K_MAP_FIXED,
        -1, 0) != RETRY_ADDRESS) {
        testFail("mapped writeback allocation retry trigger map failed");
        goto done;
    }
    expectZero("mapped writeback allocation retry trigger unmap",
        process->memory->unmap(RETRY_ADDRESS, K_PAGE_SIZE));
    expectU32("mapped writeback allocation retried retirement lease count",
        cache->getMappingLeaseCountForTest(), 0);
    {
        U32 hostValue = 0;
        expectU32("mapped writeback allocation retried retirement host read",
            file->preadNativeUncached((U8*)&hostValue, FILE_OFFSET, sizeof(hostValue)),
            sizeof(hostValue));
        expectU32("mapped writeback allocation retried retirement persisted bytes",
            hostValue, RETRY_VALUE);
    }

done:
    if (cache) cache->setTestFailWritebackPreparationAllocation(false);
    KThread::setCurrentThread(context.thread);
    if (process) {
        if ((S32)fd >= 0) process->close(fd);
        KSystem::eraseProcess(process->id);
        process = nullptr;
    }
    cleanupRoot(root);
}

void testMappedRetirementSurvivesProcessDestruction() {
    TestContext& context = testContext();
    constexpr U32 MAP_ADDRESS = 0x04080000;
    constexpr U32 RETRY_ADDRESS = 0x04090000;
    constexpr U32 FILE_OFFSET = 0x180;
    constexpr U32 EXPECTED = 0x46a8ce13;
    const BString path = B("/tmp/mapped-retirement-process-destruction");
    const BString root = B("tmp/test-mapped-retirement-process-destruction-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KThread* thread = nullptr;
    KProcessPtr process = createProcessWithMemory(&thread);
    U32 fd = process->open(path, K_O_CREAT | K_O_TRUNC | K_O_RDWR, 0666);
    std::shared_ptr<KFile> file;
    std::shared_ptr<MappedFileCache> cache;

    if ((S32)fd < 0) {
        testFail("mapped retirement process destruction open failed fd=%d", (S32)fd);
        goto done;
    }
    expectZero("mapped retirement process destruction truncate",
        process->ftruncate64(fd, K_PAGE_SIZE));
    KThread::setCurrentThread(thread);
    if (process->memory->mmap(thread, MAP_ADDRESS, K_PAGE_SIZE,
        K_PROT_READ | K_PROT_WRITE, K_MAP_SHARED | K_MAP_FIXED, fd, 0) != MAP_ADDRESS) {
        testFail("mapped retirement process destruction map failed");
        goto done;
    }
    process->memory->writed(MAP_ADDRESS + FILE_OFFSET, EXPECTED);
    file = std::dynamic_pointer_cast<KFile>(process->getFileDescriptor(fd)->kobject);
    cache = KSystem::getFileCache(file->openFile->node->getFileIdentity());
    if (!cache) {
        testFail("mapped retirement process destruction cache was not created");
        goto done;
    }

    cache->setTestFailWritebackPreparationAllocation(true);
    expectZero("mapped retirement process destruction unmap",
        process->memory->unmap(MAP_ADDRESS, K_PAGE_SIZE));
    expectU32("mapped retirement process destruction queued lease",
        cache->getMappingLeaseCountForTest(), 1);

    KThread::setCurrentThread(context.thread);
    process->close(fd);
    fd = (U32)-1;
    KSystem::eraseProcess(process->id);
    process = nullptr;

    cache->setTestFailWritebackPreparationAllocation(false);
    {
        KThread* retryThread = nullptr;
        KProcessPtr retryProcess = createProcessWithMemory(&retryThread);
        KThread::setCurrentThread(retryThread);
        if (retryProcess->memory->mmap(retryThread, RETRY_ADDRESS, K_PAGE_SIZE,
            K_PROT_READ | K_PROT_WRITE, K_MAP_PRIVATE | K_MAP_ANONYMOUS | K_MAP_FIXED,
            -1, 0) != RETRY_ADDRESS) {
            testFail("mapped retirement process destruction retry trigger map failed");
        } else {
            expectZero("mapped retirement process destruction retry trigger unmap",
                retryProcess->memory->unmap(RETRY_ADDRESS, K_PAGE_SIZE));
        }
        KThread::setCurrentThread(context.thread);
        KSystem::eraseProcess(retryProcess->id);
        retryProcess = nullptr;
    }

    expectU32("mapped retirement process destruction retried lease",
        cache->getMappingLeaseCountForTest(), 0);
    {
        U32 hostValue = 0;
        expectU32("mapped retirement process destruction host read count",
            file->preadNativeUncached((U8*)&hostValue, FILE_OFFSET, sizeof(hostValue)),
            sizeof(hostValue));
        expectU32("mapped retirement process destruction persisted bytes",
            hostValue, EXPECTED);
    }

done:
    if (cache) {
        cache->setTestFailWritebackPreparationAllocation(false);
    }
    KThread::setCurrentThread(context.thread);
    if (process) {
        if ((S32)fd >= 0) {
            process->close(fd);
        }
        KSystem::eraseProcess(process->id);
        process = nullptr;
    }
    cleanupRoot(root);
}

void testFinalMappedRetirementIoErrorIsRetryable() {
    TestContext& context = testContext();
    constexpr U32 MAP_ADDRESS = 0x040a0000;
    constexpr U32 RETRY_ADDRESS = 0x040b0000;
    constexpr U32 FILE_OFFSET = 0x180;
    constexpr U32 EXPECTED = 0x7b5d3917;
    const BString root = B("tmp/test-final-retirement-io-error-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KThread* thread = nullptr;
    KProcessPtr process = createProcessWithMemory(&thread);
    auto node = std::make_shared<FsMemNode>(1, 1, B("final-retirement-io-error"));
    auto* open = new RetirementWriteTestOpenNode(node);
    auto file = std::make_shared<KFile>(open);
    KFileDescriptorPtr descriptor =
        process->allocFileDescriptor(file, K_O_RDWR, 0, -1, 0);
    std::shared_ptr<MappedFileCache> cache;
    MappedFilePtr mapping;

    KThread::setCurrentThread(thread);
    if (process->memory->mmap(thread, MAP_ADDRESS, K_PAGE_SIZE,
        K_PROT_READ | K_PROT_WRITE, K_MAP_SHARED | K_MAP_FIXED,
        descriptor->handle, 0) != MAP_ADDRESS) {
        testFail("final retirement I/O error map failed");
        goto done;
    }
    process->memory->writed(MAP_ADDRESS + FILE_OFFSET, EXPECTED);
    mapping = process->getMappedFileForRange(MAP_ADDRESS, K_PAGE_SIZE);
    cache = KSystem::getFileCache(node->getFileIdentity());
    if (!mapping || !cache) {
        testFail("final retirement I/O error did not create mapping state");
        goto done;
    }

    open->failureMode = RetirementWriteTestOpenNode::FailureMode::Error;
    expectZero("final retirement I/O error unmap",
        process->memory->unmap(MAP_ADDRESS, K_PAGE_SIZE));
    expectU32("final retirement I/O error keeps live cache lease",
        cache->getMappingLeaseCountForTest(), 1);
    expectU32("final retirement I/O error did not finalize accounting",
        cache->getRetirementAccountingFinalizeCountForTest(), 0);
    if (mapping->lease->isRetired()) {
        testFail("final retirement I/O error retired the failed lease");
    }
    expectU32("final retirement I/O error stores per-entry error",
        (U32)mapping->getPendingRetirementErrorForTest(), -K_EIO);
    expectU32("final retirement I/O error logs repeated error once",
        mapping->getPendingRetirementErrorReportCountForTest(), 1);
    if (mapping->file->openFile->node->path !=
            B("final-retirement-io-error")) {
        testFail("final retirement I/O error lost queued entry identity");
    }
    {
        U32 backing = 0;
        memcpy(&backing, open->bytes.data() + FILE_OFFSET, sizeof(backing));
        expectU32("final retirement I/O error leaves backing unchanged",
            backing, 0);
    }

    open->failureMode = RetirementWriteTestOpenNode::FailureMode::None;
    {
        U32 writesBeforeRetry = open->writeCalls;
        if (process->memory->mmap(thread, RETRY_ADDRESS, K_PAGE_SIZE,
            K_PROT_READ | K_PROT_WRITE,
            K_MAP_PRIVATE | K_MAP_ANONYMOUS | K_MAP_FIXED,
            -1, 0) != RETRY_ADDRESS) {
            testFail("final retirement I/O error retry trigger map failed");
            goto done;
        }
        expectZero("final retirement I/O error retry trigger unmap",
            process->memory->unmap(RETRY_ADDRESS, K_PAGE_SIZE));
        if (open->writeCalls != writesBeforeRetry + 1) {
            testFail("final retirement I/O error retry did not perform one full writeback");
        }
    }
    expectU32("final retirement I/O error retry commits cache lease",
        cache->getMappingLeaseCountForTest(), 0);
    expectU32("final retirement I/O error retry finalized accounting once",
        cache->getRetirementAccountingFinalizeCountForTest(), 1);
    if (!mapping->lease->isRetired()) {
        testFail("final retirement I/O error retry did not retire the lease");
    }
    expectU32("final retirement I/O error success clears pending error",
        (U32)mapping->getPendingRetirementErrorForTest(), 0);
    {
        U32 backing = 0;
        memcpy(&backing, open->bytes.data() + FILE_OFFSET, sizeof(backing));
        expectU32("final retirement I/O error retry persists complete bytes",
            backing, EXPECTED);
    }
    {
        U32 writesAfterCommit = open->writeCalls;
        if (process->memory->mmap(thread, RETRY_ADDRESS, K_PAGE_SIZE,
            K_PROT_READ | K_PROT_WRITE,
            K_MAP_PRIVATE | K_MAP_ANONYMOUS | K_MAP_FIXED,
            -1, 0) == RETRY_ADDRESS) {
            process->memory->unmap(RETRY_ADDRESS, K_PAGE_SIZE);
        }
        expectU32("final retirement I/O error commits exactly once",
            open->writeCalls, writesAfterCommit);
    }

done:
    open->failureMode = RetirementWriteTestOpenNode::FailureMode::None;
    KThread::setCurrentThread(context.thread);
    if (process) {
        if (descriptor) {
            process->close(descriptor->handle);
        }
        KSystem::eraseProcess(process->id);
        process = nullptr;
    }
    cleanupRoot(root);
}

void testFinalMappedRetirementShortWriteIsRetryable() {
    TestContext& context = testContext();
    constexpr U32 MAP_ADDRESS = 0x040c0000;
    constexpr U32 RETRY_ADDRESS = 0x040d0000;
    constexpr U32 FILE_OFFSET = 0;
    constexpr U64 EXPECTED = 0x1032547698badcfeULL;
    constexpr U32 SHORT_BYTES = 3;
    const BString root = B("tmp/test-final-retirement-short-write-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KThread* thread = nullptr;
    KProcessPtr process = createProcessWithMemory(&thread);
    auto node = std::make_shared<FsMemNode>(1, 1, B("final-retirement-short-write"));
    auto* open = new RetirementWriteTestOpenNode(node);
    auto file = std::make_shared<KFile>(open);
    KFileDescriptorPtr descriptor =
        process->allocFileDescriptor(file, K_O_RDWR, 0, -1, 0);
    std::shared_ptr<MappedFileCache> cache;
    MappedFilePtr mapping;

    KThread::setCurrentThread(thread);
    if (process->memory->mmap(thread, MAP_ADDRESS, K_PAGE_SIZE,
        K_PROT_READ | K_PROT_WRITE, K_MAP_SHARED | K_MAP_FIXED,
        descriptor->handle, 0) != MAP_ADDRESS) {
        testFail("final retirement short-write map failed");
        goto done;
    }
    process->memory->writeq(MAP_ADDRESS + FILE_OFFSET, EXPECTED);
    mapping = process->getMappedFileForRange(MAP_ADDRESS, K_PAGE_SIZE);
    cache = KSystem::getFileCache(node->getFileIdentity());
    if (!mapping || !cache) {
        testFail("final retirement short-write did not create mapping state");
        goto done;
    }

    open->failureMode = RetirementWriteTestOpenNode::FailureMode::ShortWrite;
    open->shortWriteBytes = SHORT_BYTES;
    expectZero("final retirement short-write unmap",
        process->memory->unmap(MAP_ADDRESS, K_PAGE_SIZE));
    expectU32("final retirement short-write keeps live cache lease",
        cache->getMappingLeaseCountForTest(), 1);
    expectU32("final retirement short-write did not finalize accounting",
        cache->getRetirementAccountingFinalizeCountForTest(), 0);
    if (mapping->lease->isRetired()) {
        testFail("final retirement short-write retired the failed lease");
    }
    expectU32("final retirement short-write stores per-entry error",
        (U32)mapping->getPendingRetirementErrorForTest(), -K_EIO);
    expectU32("final retirement short-write logs repeated error once",
        mapping->getPendingRetirementErrorReportCountForTest(), 1);
    if (mapping->file->openFile->node->path !=
            B("final-retirement-short-write")) {
        testFail("final retirement short-write lost queued entry identity");
    }
    if (memcmp(open->bytes.data() + FILE_OFFSET, &EXPECTED, SHORT_BYTES)) {
        testFail("final retirement short-write did not preserve partial backing prefix");
    }
    for (U32 i = SHORT_BYTES; i < sizeof(EXPECTED); ++i) {
        if (open->bytes[FILE_OFFSET + i]) {
            testFail("final retirement short-write changed backing past partial prefix");
            break;
        }
    }

    open->failureMode = RetirementWriteTestOpenNode::FailureMode::None;
    {
        U32 writesBeforeRetry = open->writeCalls;
        if (process->memory->mmap(thread, RETRY_ADDRESS, K_PAGE_SIZE,
            K_PROT_READ | K_PROT_WRITE,
            K_MAP_PRIVATE | K_MAP_ANONYMOUS | K_MAP_FIXED,
            -1, 0) != RETRY_ADDRESS) {
            testFail("final retirement short-write retry trigger map failed");
            goto done;
        }
        expectZero("final retirement short-write retry trigger unmap",
            process->memory->unmap(RETRY_ADDRESS, K_PAGE_SIZE));
        if (open->writeCalls != writesBeforeRetry + 1) {
            testFail("final retirement short-write retry did not perform one full writeback");
        }
    }
    expectU32("final retirement short-write retry commits cache lease",
        cache->getMappingLeaseCountForTest(), 0);
    expectU32("final retirement short-write retry finalized accounting once",
        cache->getRetirementAccountingFinalizeCountForTest(), 1);
    if (!mapping->lease->isRetired()) {
        testFail("final retirement short-write retry did not retire the lease");
    }
    expectU32("final retirement short-write success clears pending error",
        (U32)mapping->getPendingRetirementErrorForTest(), 0);
    if (memcmp(open->bytes.data() + FILE_OFFSET, &EXPECTED, sizeof(EXPECTED))) {
        testFail("final retirement short-write retry did not persist complete bytes");
    }

done:
    open->failureMode = RetirementWriteTestOpenNode::FailureMode::None;
    KThread::setCurrentThread(context.thread);
    if (process) {
        if (descriptor) {
            process->close(descriptor->handle);
        }
        KSystem::eraseProcess(process->id);
        process = nullptr;
    }
    cleanupRoot(root);
}

void testFinalMappedRetirementSerializesNewRetain() {
#if !defined(BOXEDWINE_MULTI_THREADED)
    return;
#else
    TestContext& context = testContext();
    constexpr U32 FIRST_ADDRESS = 0x040e0000;
    constexpr U32 SECOND_ADDRESS = 0x040f0000;
    const BString root = B("tmp/test-final-retirement-retain-order-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KThread* thread = nullptr;
    KProcessPtr process = createProcessWithMemory(&thread);
    KThread* mapperThread = process->createThread();
    auto node = std::make_shared<FsMemNode>(1, 1, B("final-retirement-retain-order"));
    auto* open = new RetirementWriteTestOpenNode(node);
    auto file = std::make_shared<KFile>(open);
    KFileDescriptorPtr descriptor =
        process->allocFileDescriptor(file, K_O_RDWR, 0, -1, 0);
    std::shared_ptr<MappedFileCache> cache;
    MappedFilePtr firstMapping;
    std::thread unmapper;
    std::thread mapper;
    TestPausePoint beforeFinalize;
    TestEvent mapperStarted;
    TestEvent mapperDone;
    std::atomic<U32> unmapResult((U32)-K_EINTR);
    std::atomic<U32> mapResult(0);

    KThread::setCurrentThread(thread);
    if (process->memory->mmap(thread, FIRST_ADDRESS, K_PAGE_SIZE,
        K_PROT_READ | K_PROT_WRITE, K_MAP_SHARED | K_MAP_FIXED,
        descriptor->handle, 0) != FIRST_ADDRESS) {
        testFail("final retirement retain ordering first map failed");
        goto done;
    }
    process->memory->writed(FIRST_ADDRESS, 0x12345678);
    firstMapping = process->getMappedFileForRange(FIRST_ADDRESS, K_PAGE_SIZE);
    cache = KSystem::getFileCache(node->getFileIdentity());
    if (!firstMapping || !cache) {
        testFail("final retirement retain ordering did not create mapping state");
        goto done;
    }

    open->beforeWriteReturn = [&]() { beforeFinalize.pause(); };
    unmapper = std::thread([&]() {
        unmapResult.store(process->memory->unmap(FIRST_ADDRESS, K_PAGE_SIZE),
            std::memory_order_release);
    });
    if (!beforeFinalize.waitUntilReached(2000)) {
        testFail("final retirement retain ordering did not pause before finalize");
        beforeFinalize.release();
        goto done;
    }
    expectU32("final retirement retain ordering did not finalize while paused",
        cache->getRetirementAccountingFinalizeCountForTest(), 0);
    mapper = std::thread([&]() {
        mapperStarted.signal();
        mapResult.store(process->memory->mmap(mapperThread, SECOND_ADDRESS,
            K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE,
            K_MAP_SHARED | K_MAP_FIXED, descriptor->handle, 0),
            std::memory_order_release);
        mapperDone.signal();
    });
    if (!mapperStarted.wait(2000)) {
        testFail("final retirement retain ordering mapper did not start");
        beforeFinalize.release();
        goto done;
    }
    if (mapperDone.wait(100)) {
        testFail("new retain overtook final retirement I/O transaction");
    }
    beforeFinalize.release();
    unmapper.join();
    mapper.join();
    open->beforeWriteReturn = nullptr;

    expectZero("final retirement retain ordering first unmap",
        unmapResult.load(std::memory_order_acquire));
    expectU32("final retirement retain ordering second map",
        mapResult.load(std::memory_order_acquire), SECOND_ADDRESS);
    if (!firstMapping->lease->isRetired()) {
        testFail("final retirement retain ordering old lease did not retire");
    }
    expectU32("final retirement retain ordering new lease is live",
        cache->getMappingLeaseCountForTest(), 1);
    expectU32("final retirement retain ordering first lease finalized once",
        cache->getRetirementAccountingFinalizeCountForTest(), 1);
    expectZero("final retirement retain ordering second unmap",
        process->memory->unmap(SECOND_ADDRESS, K_PAGE_SIZE));
    expectU32("final retirement retain ordering final lease count",
        cache->getMappingLeaseCountForTest(), 0);
    expectU32("final retirement retain ordering each final lease finalized",
        cache->getRetirementAccountingFinalizeCountForTest(), 2);

done:
    beforeFinalize.release();
    if (unmapper.joinable()) {
        unmapper.join();
    }
    if (mapper.joinable()) {
        mapper.join();
    }
    open->beforeWriteReturn = nullptr;
    KThread::setCurrentThread(context.thread);
    if (process) {
        if (descriptor) {
            process->close(descriptor->handle);
        }
        process->deleteThread(mapperThread);
        KSystem::eraseProcess(process->id);
        process = nullptr;
    }
    cleanupRoot(root);
#endif
}

void testMmapRejectsFileOffsetOverflowBeforeReplacement() {
    TestContext& context = testContext();
    constexpr U32 MAP_ADDRESS = 0x04100000;
    constexpr U64 FILE_OFFSET = std::numeric_limits<U64>::max() - K_PAGE_MASK;
    constexpr U32 SENTINEL = 0x3a5c7e91;
    const BString path = B("/tmp/msync-file-offset-overflow");
    const BString root = B("tmp/test-msync-file-offset-overflow-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KThread* thread = nullptr;
    KProcessPtr process = createProcessWithMemory(&thread);
    U32 fd = process->open(path, K_O_CREAT | K_O_TRUNC | K_O_RDWR, 0666);

    if ((S32)fd < 0) {
        testFail("mmap offset overflow open failed fd=%d", (S32)fd);
        goto done;
    }
    KThread::setCurrentThread(thread);
    if (process->memory->mmap(thread, MAP_ADDRESS, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE,
        K_MAP_PRIVATE | K_MAP_ANONYMOUS | K_MAP_FIXED, -1, 0) != MAP_ADDRESS) {
        testFail("mmap offset overflow sentinel map failed");
        goto done;
    }
    process->memory->writed(MAP_ADDRESS, SENTINEL);
    expectU32("mmap file offset overflow result",
        process->memory->mmap(thread, MAP_ADDRESS, K_PAGE_SIZE * 2, K_PROT_READ | K_PROT_WRITE,
            K_MAP_SHARED | K_MAP_FIXED, fd, FILE_OFFSET), -K_EINVAL);
    expectU32("mmap file offset overflow preserved existing page",
        process->memory->readd(MAP_ADDRESS), SENTINEL);
    if (process->getMappedFileForRange(MAP_ADDRESS, K_PAGE_SIZE)) {
        testFail("mmap file offset overflow published a mapped-file record");
    }

done:
    KThread::setCurrentThread(context.thread);
    if (process) {
        if ((S32)fd >= 0) process->close(fd);
        KSystem::eraseProcess(process->id);
        process = nullptr;
    }
    cleanupRoot(root);
}

void testMsyncRejectsUnmappedFileRange() {
    TestContext& context = testContext();
    constexpr U32 MAP_ADDRESS = 0x04300000;
    const BString path = B("/tmp/msync-unmapped-range");
    const BString root = B("tmp/test-msync-unmapped-range-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KThread* thread = nullptr;
    KProcessPtr process = createProcessWithMemory(&thread);
    U32 fd = process->open(path, K_O_CREAT | K_O_TRUNC | K_O_RDWR, 0666);

    if ((S32)fd < 0) {
        testFail("msync unmapped range open failed fd=%d", (S32)fd);
        goto done;
    }
    expectZero("msync unmapped range truncate", process->ftruncate64(fd, K_PAGE_SIZE));
    KThread::setCurrentThread(thread);
    if (process->memory->mmap(thread, MAP_ADDRESS, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE,
        K_MAP_SHARED | K_MAP_FIXED, fd, 0) != MAP_ADDRESS) {
        testFail("msync unmapped range map failed");
        goto done;
    }
    expectZero("msync unmapped range unmap", process->memory->unmap(MAP_ADDRESS, K_PAGE_SIZE));
    expectU32("msync rejects unmapped former file range",
        process->msync(thread, MAP_ADDRESS, K_PAGE_SIZE, 0), -K_ENOMEM);

done:
    KThread::setCurrentThread(context.thread);
    if (process) {
        if ((S32)fd >= 0) process->close(fd);
        KSystem::eraseProcess(process->id);
        process = nullptr;
    }
    cleanupRoot(root);
}

void testMsyncFlushesRangeAcrossFixedFileOverlay() {
    TestContext& context = testContext();
    constexpr U32 MAP_ADDRESS = 0x04400000;
    constexpr U32 FIRST_VALUE = 0x12345678;
    constexpr U32 SECOND_VALUE = 0x89abcdef;
    const BString firstPath = B("/tmp/msync-overlay-first");
    const BString secondPath = B("/tmp/msync-overlay-second");
    const BString root = B("tmp/test-msync-overlay-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KThread* thread = nullptr;
    KProcessPtr process = createProcessWithMemory(&thread);
    U32 firstFd = process->open(firstPath, K_O_CREAT | K_O_TRUNC | K_O_RDWR, 0666);
    U32 secondFd = process->open(secondPath, K_O_CREAT | K_O_TRUNC | K_O_RDWR, 0666);
    std::shared_ptr<KFile> firstFile;
    std::shared_ptr<KFile> secondFile;

    if ((S32)firstFd < 0 || (S32)secondFd < 0) {
        testFail("msync overlay open failed first=%d second=%d", (S32)firstFd, (S32)secondFd);
        goto done;
    }
    expectZero("msync overlay first truncate", process->ftruncate64(firstFd, K_PAGE_SIZE * 2));
    expectZero("msync overlay second truncate", process->ftruncate64(secondFd, K_PAGE_SIZE));
    KThread::setCurrentThread(thread);
    if (process->memory->mmap(thread, MAP_ADDRESS, K_PAGE_SIZE * 2, K_PROT_READ | K_PROT_WRITE,
        K_MAP_SHARED | K_MAP_FIXED, firstFd, 0) != MAP_ADDRESS) {
        testFail("msync overlay first map failed");
        goto done;
    }
    if (process->memory->mmap(thread, MAP_ADDRESS + K_PAGE_SIZE, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE,
        K_MAP_SHARED | K_MAP_FIXED, secondFd, 0) != MAP_ADDRESS + K_PAGE_SIZE) {
        testFail("msync overlay second map failed");
        goto done;
    }
    process->memory->writed(MAP_ADDRESS, FIRST_VALUE);
    process->memory->writed(MAP_ADDRESS + K_PAGE_SIZE, SECOND_VALUE);
    expectZero("msync flushes range spanning fixed file overlay",
        process->msync(thread, MAP_ADDRESS, K_PAGE_SIZE * 2, 0));

    firstFile = std::dynamic_pointer_cast<KFile>(process->getFileDescriptor(firstFd)->kobject);
    secondFile = std::dynamic_pointer_cast<KFile>(process->getFileDescriptor(secondFd)->kobject);
    {
        U32 value = 0;
        expectU32("msync overlay first backing read count",
            firstFile->preadNativeUncached((U8*)&value, 0, sizeof(value)), sizeof(value));
        expectU32("msync overlay first backing value", value, FIRST_VALUE);
    }
    {
        U32 value = 0;
        expectU32("msync overlay second backing read count",
            secondFile->preadNativeUncached((U8*)&value, 0, sizeof(value)), sizeof(value));
        expectU32("msync overlay second backing value", value, SECOND_VALUE);
    }

done:
    KThread::setCurrentThread(context.thread);
    if (process) {
        if ((S32)secondFd >= 0) process->close(secondFd);
        if ((S32)firstFd >= 0) process->close(firstFd);
        KSystem::eraseProcess(process->id);
        process = nullptr;
    }
    cleanupRoot(root);
}

void testMsyncValidatesArgumentsAndAcceptsAnonymousRanges() {
    TestContext& context = testContext();
    constexpr U32 MAP_ADDRESS = 0x04500000;
    constexpr U32 TEST_MS_ASYNC = 1;
    constexpr U32 TEST_MS_INVALIDATE = 2;
    constexpr U32 TEST_MS_SYNC = 4;
    constexpr U32 UNKNOWN_FLAG = 8;
    const BString root = B("tmp/test-msync-argument-validation-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KThread* thread = nullptr;
    KProcessPtr process = createProcessWithMemory(&thread);

    KThread::setCurrentThread(thread);
    if (process->memory->mmap(thread, MAP_ADDRESS, K_PAGE_SIZE,
        K_PROT_READ | K_PROT_WRITE,
        K_MAP_PRIVATE | K_MAP_ANONYMOUS | K_MAP_FIXED, -1, 0) !=
            MAP_ADDRESS) {
        testFail("msync validation anonymous map failed");
        goto done;
    }

    expectU32("msync rejects unaligned address",
        process->msync(thread, MAP_ADDRESS + 1, 1, 0), -K_EINVAL);
    expectU32("msync rejects unknown flags",
        process->msync(thread, MAP_ADDRESS, 1, UNKNOWN_FLAG), -K_EINVAL);
    expectU32("msync rejects contradictory sync flags",
        process->msync(thread, MAP_ADDRESS, 1,
            TEST_MS_ASYNC | TEST_MS_SYNC), -K_EINVAL);
    expectZero("msync accepts Linux flags zero",
        process->msync(thread, MAP_ADDRESS, 1, 0));
    expectZero("msync accepts asynchronous anonymous range",
        process->msync(thread, MAP_ADDRESS, 1, TEST_MS_ASYNC));
    expectZero("msync accepts synchronous invalidate anonymous range",
        process->msync(thread, MAP_ADDRESS, 1,
            TEST_MS_SYNC | TEST_MS_INVALIDATE));
    expectZero("msync accepts zero length",
        process->msync(thread, MAP_ADDRESS, 0, 0));

done:
    KThread::setCurrentThread(context.thread);
    if (process) {
        KSystem::eraseProcess(process->id);
        process = nullptr;
    }
    cleanupRoot(root);
}

void testMsyncSnapshotSurvivesConcurrentPrefixTrim() {
#if !defined(BOXEDWINE_MULTI_THREADED)
    return;
#else
    TestContext& context = testContext();
    constexpr U32 MAP_ADDRESS = 0x04d00000;
    constexpr U32 EXPECTED = 0x6a7b8c9d;
    const BString path = B("/tmp/msync-snapshot-prefix-trim");
    const BString root = B("tmp/test-msync-snapshot-prefix-trim-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KThread* thread = nullptr;
    KProcessPtr process = createProcessWithMemory(&thread);
    U32 fd = process->open(path, K_O_CREAT | K_O_TRUNC | K_O_RDWR, 0666);
    TestPausePoint snapshotPause;
    std::thread syncThread;
    std::atomic<U32> syncResult((U32)-K_EIO);
    std::shared_ptr<KFile> file;

    if ((S32)fd < 0) {
        testFail("msync snapshot open failed fd=%d", (S32)fd);
        goto done;
    }
    expectZero("msync snapshot truncate", process->ftruncate64(fd, K_PAGE_SIZE * 2));
    KThread::setCurrentThread(thread);
    if (process->memory->mmap(thread, MAP_ADDRESS, K_PAGE_SIZE * 2, K_PROT_READ | K_PROT_WRITE,
        K_MAP_SHARED | K_MAP_FIXED, fd, 0) != MAP_ADDRESS) {
        testFail("msync snapshot map failed");
        goto done;
    }
    process->memory->writed(MAP_ADDRESS + 0x120, EXPECTED);
    file = std::dynamic_pointer_cast<KFile>(process->getFileDescriptor(fd)->kobject);
    process->setTestAfterMappedFileRangeSnapshotHook([&]() { snapshotPause.pause(); });

    syncThread = std::thread([&]() {
        syncResult.store(process->msync(thread, MAP_ADDRESS, K_PAGE_SIZE, 0), std::memory_order_release);
    });
    if (!snapshotPause.waitUntilReached(2000)) {
        testFail("msync snapshot did not pause after mapped-range selection");
        snapshotPause.release();
        goto done;
    }
    expectZero("msync snapshot concurrent prefix trim",
        process->memory->unmap(MAP_ADDRESS, K_PAGE_SIZE));
    snapshotPause.release();
    syncThread.join();

    expectZero("msync snapshot result after prefix trim", syncResult.load(std::memory_order_acquire));
    {
        U32 value = 0;
        expectU32("msync snapshot backing read count",
            file->preadNativeUncached((U8*)&value, 0x120, sizeof(value)), sizeof(value));
        expectU32("msync snapshot persisted original range", value, EXPECTED);
    }

done:
    snapshotPause.release();
    if (syncThread.joinable()) syncThread.join();
    if (process) process->setTestAfterMappedFileRangeSnapshotHook(nullptr);
    KThread::setCurrentThread(context.thread);
    if (process) {
        if ((S32)fd >= 0) process->close(fd);
        KSystem::eraseProcess(process->id);
        process = nullptr;
    }
    cleanupRoot(root);
#endif
}

void testShmatPreservesFileMapping() {
    constexpr U32 address = 0x04e00000;
    constexpr U32 value = 0x1234abcd;
    const BString root = B("tmp/test-shmat-file-root");
    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();
    {
        ScopedTestProcess guest;
        KMemory* memory = guest.memory;
        KThread* thread = guest.thread;
        U32 fd = guest.process->open(B("/tmp/shmat-file"), K_O_CREAT | K_O_TRUNC | K_O_RDWR, 0666);
        if ((S32)fd < 0 || guest.process->ftruncate64(fd, K_PAGE_SIZE) ||
            memory->mmap(thread, address, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE,
                K_MAP_SHARED | K_MAP_FIXED, fd, 0) != address) {
            testFail("cannot set up shared file for shmat");
        } else {
            memory->writed(address, value);
            MappedFilePtr mapping = guest.process->getMappedFileForRange(address, K_PAGE_SIZE);
            // The requested first page is free. The second page is dirty.
            const U32 id = KSystem::shmget(thread, 0, 2 * K_PAGE_SIZE, 0600);
            U32 attached = 0;
            U32 result = KSystem::shmat(thread, id, address - K_PAGE_SIZE, 0, 0, &attached);
            expectU32("shmat rejects partial overlap", result, -K_EINVAL);
            if (!result) {
                KSystem::shmdt(thread, attached);
            }
            MappedFilePtr after = guest.process->getMappedFileForRange(address, K_PAGE_SIZE);
            if (memory->isPageMapped((address >> K_PAGE_SHIFT) - 1) ||
                !memory->canRead(address, K_PAGE_SIZE) || memory->readd(address) != value ||
                !mapping || !after || after->key != mapping->key || after->lease != mapping->lease) {
                testFail("rejected shmat changed the requested range");
            }
            expectZero("unmap original dirty file", memory->unmap(address, K_PAGE_SIZE));
            if (mapping) {
                expectZero("file leases after unmap", mapping->systemCacheEntry->getMappingLeaseCountForTest());
                U32 actual = 0;
                expectU32("read file after rejected shmat",
                    mapping->file->preadNativeUncached((U8*)&actual, 0, sizeof(actual)), sizeof(actual));
                expectU32("file contents after rejected shmat", actual, value);
            }
        }
        if ((S32)fd >= 0) guest.process->close(fd);
    }
    cleanupRoot(root);
}

void testMremapRoundsNonAlignedShrink() {
    TestContext& context = testContext();
    constexpr U32 MAP_ADDRESS = 0x04e00000;
    constexpr U32 OLD_SIZE = K_PAGE_SIZE * 3 - 17;
    constexpr U32 NEW_SIZE = K_PAGE_SIZE + 7;
    const BString path = B("/tmp/mremap-rounded-shrink");
    const BString root = B("tmp/test-mremap-rounded-shrink-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KThread* thread = nullptr;
    KProcessPtr process = createProcessWithMemory(&thread);
    U32 fd = process->open(path, K_O_CREAT | K_O_TRUNC | K_O_RDWR, 0666);

    if ((S32)fd < 0) {
        testFail("mremap rounded shrink open failed fd=%d", (S32)fd);
        goto done;
    }
    expectZero("mremap rounded shrink truncate", process->ftruncate64(fd, K_PAGE_SIZE * 3));
    KThread::setCurrentThread(thread);
    if (process->memory->mmap(thread, MAP_ADDRESS, K_PAGE_SIZE * 3, K_PROT_READ | K_PROT_WRITE,
        K_MAP_SHARED | K_MAP_FIXED, fd, 0) != MAP_ADDRESS) {
        testFail("mremap rounded shrink map failed");
        goto done;
    }

    expectU32("mremap rounded shrink result",
        process->memory->mremap(thread, MAP_ADDRESS, OLD_SIZE, NEW_SIZE, 0), MAP_ADDRESS);
    if (!(process->memory->getPageFlags(MAP_ADDRESS >> K_PAGE_SHIFT) & PAGE_MAPPED) ||
        !(process->memory->getPageFlags((MAP_ADDRESS >> K_PAGE_SHIFT) + 1) & PAGE_MAPPED)) {
        testFail("mremap rounded shrink removed a retained rounded page");
    }
    expectU32("mremap rounded shrink removed trailing page flags",
        process->memory->getPageFlags((MAP_ADDRESS >> K_PAGE_SHIFT) + 2), 0);
    if (!process->getMappedFileForRange(MAP_ADDRESS, K_PAGE_SIZE * 2)) {
        testFail("mremap rounded shrink lost retained file record");
    }
    if (process->getMappedFileForRange(MAP_ADDRESS + K_PAGE_SIZE * 2, K_PAGE_SIZE)) {
        testFail("mremap rounded shrink kept removed file record range");
    }

done:
    KThread::setCurrentThread(context.thread);
    if (process) {
        if ((S32)fd >= 0) process->close(fd);
        KSystem::eraseProcess(process->id);
        process = nullptr;
    }
    cleanupRoot(root);
}

void testFileBackedMremapGrowthIsRejected() {
    TestContext& context = testContext();
    constexpr U32 IN_PLACE_ADDRESS = 0x04f00000;
    constexpr U32 MOVE_ADDRESS = 0x05000000;
    constexpr U32 MREMAP_MAYMOVE = 1;
    const BString path = B("/tmp/mremap-file-growth");
    const BString root = B("tmp/test-mremap-file-growth-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KThread* thread = nullptr;
    KProcessPtr process = createProcessWithMemory(&thread);
    U32 fd = process->open(path, K_O_CREAT | K_O_TRUNC | K_O_RDWR, 0666);

    if ((S32)fd < 0) {
        testFail("file mremap growth open failed fd=%d", (S32)fd);
        goto done;
    }
    expectZero("file mremap growth truncate",
        process->ftruncate64(fd, K_PAGE_SIZE * 2));
    KThread::setCurrentThread(thread);

    if (process->memory->mmap(thread, IN_PLACE_ADDRESS, K_PAGE_SIZE,
        K_PROT_READ | K_PROT_WRITE, K_MAP_SHARED | K_MAP_FIXED, fd, 0) !=
            IN_PLACE_ADDRESS) {
        testFail("file mremap in-place source map failed");
        goto done;
    }
    expectU32("file mremap rejects in-place growth",
        process->memory->mremap(thread, IN_PLACE_ADDRESS, K_PAGE_SIZE,
            K_PAGE_SIZE * 2, 0), -K_ENOMEM);
    if (!process->getMappedFileForRange(IN_PLACE_ADDRESS, K_PAGE_SIZE)) {
        testFail("file mremap in-place rejection lost source record");
    }
    expectU32("file mremap in-place rejection leaves growth page unmapped",
        process->memory->isPageMapped(
            (IN_PLACE_ADDRESS + K_PAGE_SIZE) >> K_PAGE_SHIFT), 0);

    if (process->memory->mmap(thread, MOVE_ADDRESS, K_PAGE_SIZE,
        K_PROT_READ | K_PROT_WRITE, K_MAP_SHARED | K_MAP_FIXED, fd, 0) !=
            MOVE_ADDRESS) {
        testFail("file mremap movable source map failed");
        goto done;
    }
    if (process->memory->mmap(thread, MOVE_ADDRESS + K_PAGE_SIZE, K_PAGE_SIZE,
        K_PROT_READ | K_PROT_WRITE,
        K_MAP_PRIVATE | K_MAP_ANONYMOUS | K_MAP_FIXED, -1, 0) !=
            MOVE_ADDRESS + K_PAGE_SIZE) {
        testFail("file mremap movable blocker map failed");
        goto done;
    }
    expectU32("file mremap rejects anonymous move fallback",
        process->memory->mremap(thread, MOVE_ADDRESS, K_PAGE_SIZE,
            K_PAGE_SIZE * 2, MREMAP_MAYMOVE), -K_ENOMEM);
    if (!process->getMappedFileForRange(MOVE_ADDRESS, K_PAGE_SIZE)) {
        testFail("file mremap move rejection lost source record");
    }
    expectU32("file mremap move rejection preserves blocker",
        process->memory->isPageMapped(
            (MOVE_ADDRESS + K_PAGE_SIZE) >> K_PAGE_SHIFT), 1);

done:
    KThread::setCurrentThread(context.thread);
    if (process) {
        if ((S32)fd >= 0) process->close(fd);
        KSystem::eraseProcess(process->id);
        process = nullptr;
    }
    cleanupRoot(root);
}

void testMprotectRejectsWriteAcrossReadOnlySharedMapping() {
    TestContext& context = testContext();
    constexpr U32 ANONYMOUS_ADDRESS = 0x05100000;
    constexpr U32 SHARED_ADDRESS = ANONYMOUS_ADDRESS + K_PAGE_SIZE;
    constexpr U32 PRIVATE_ADDRESS = 0x05200000;
    const BString path = B("/tmp/mprotect-read-only-shared");
    const BString root = B("tmp/test-mprotect-read-only-shared-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KThread* thread = nullptr;
    KProcessPtr process = createProcessWithMemory(&thread);
    U32 writableFd =
        process->open(path, K_O_CREAT | K_O_TRUNC | K_O_RDWR, 0666);
    U32 readOnlyFd = (U32)-1;

    if ((S32)writableFd < 0) {
        testFail("mprotect read-only shared create failed fd=%d",
            (S32)writableFd);
        goto done;
    }
    expectZero("mprotect read-only shared truncate",
        process->ftruncate64(writableFd, K_PAGE_SIZE));
    expectZero("mprotect read-only shared close writable descriptor",
        process->close(writableFd));
    writableFd = (U32)-1;
    readOnlyFd = process->open(path, K_O_RDONLY, 0);
    if ((S32)readOnlyFd < 0) {
        testFail("mprotect read-only shared open failed fd=%d",
            (S32)readOnlyFd);
        goto done;
    }

    KThread::setCurrentThread(thread);
    if (process->memory->mmap(thread, ANONYMOUS_ADDRESS, K_PAGE_SIZE,
        K_PROT_READ, K_MAP_PRIVATE | K_MAP_ANONYMOUS | K_MAP_FIXED,
        -1, 0) != ANONYMOUS_ADDRESS) {
        testFail("mprotect read-only shared anonymous map failed");
        goto done;
    }
    if (process->memory->mmap(thread, SHARED_ADDRESS, K_PAGE_SIZE,
        K_PROT_READ, K_MAP_SHARED | K_MAP_FIXED, readOnlyFd, 0) !=
            SHARED_ADDRESS) {
        testFail("mprotect read-only shared file map failed");
        goto done;
    }

    expectU32("mprotect rejects range containing read-only shared file",
        process->memory->mprotect(thread, ANONYMOUS_ADDRESS,
            K_PAGE_SIZE * 2, K_PROT_READ | K_PROT_WRITE), -K_EACCES);
    expectU32("mprotect rejection leaves anonymous page read-only",
        process->memory->getPageFlags(
            ANONYMOUS_ADDRESS >> K_PAGE_SHIFT) & PAGE_WRITE, 0);
    expectU32("mprotect rejection leaves shared file page read-only",
        process->memory->getPageFlags(
            SHARED_ADDRESS >> K_PAGE_SHIFT) & PAGE_WRITE, 0);

    if (process->memory->mmap(thread, PRIVATE_ADDRESS, K_PAGE_SIZE,
        K_PROT_READ, K_MAP_PRIVATE | K_MAP_FIXED, readOnlyFd, 0) !=
            PRIVATE_ADDRESS) {
        testFail("mprotect read-only private file map failed");
        goto done;
    }
    expectZero("mprotect permits private write on read-only file",
        process->memory->mprotect(thread, PRIVATE_ADDRESS, K_PAGE_SIZE,
            K_PROT_READ | K_PROT_WRITE));
    expectU32("mprotect private mapping becomes writable",
        process->memory->getPageFlags(
            PRIVATE_ADDRESS >> K_PAGE_SHIFT) & PAGE_WRITE, PAGE_WRITE);

done:
    KThread::setCurrentThread(context.thread);
    if (process) {
        if ((S32)readOnlyFd >= 0) process->close(readOnlyFd);
        if ((S32)writableFd >= 0) process->close(writableFd);
        KSystem::eraseProcess(process->id);
        process = nullptr;
    }
    cleanupRoot(root);
}

void testUnmapNativeMemoryRemovesOffsetReservation() {
    TestContext& context = testContext();
    constexpr U32 HOST_OFFSET = 137;
    constexpr U32 SIZE = K_PAGE_SIZE + 211;
    const BString root = B("tmp/test-native-offset-unmap-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KThread* thread = nullptr;
    KProcessPtr process = createProcessWithMemory(&thread);
    std::vector<U8> host(K_PAGE_SIZE * 4);
    uintptr_t raw = reinterpret_cast<uintptr_t>(host.data());
    uintptr_t aligned = (raw + K_PAGE_MASK) & ~(uintptr_t)K_PAGE_MASK;
    U8* hostAddress = reinterpret_cast<U8*>(aligned + HOST_OFFSET);
    U32 guestAddress = process->memory->mapNativeMemory(hostAddress, SIZE);

    if (!guestAddress) {
        testFail("native offset map failed");
        goto done;
    }
    expectU32("native offset preserved in guest address", guestAddress & K_PAGE_MASK, HOST_OFFSET);
    {
        U32 dataPage = guestAddress >> K_PAGE_SHIFT;
        U32 guardPage = dataPage - 1;
        U32 dataPageCount = (HOST_OFFSET + SIZE + K_PAGE_MASK) >> K_PAGE_SHIFT;
        expectU32("native offset leading guard reserved",
            process->memory->getPageFlags(guardPage), PAGE_MAPPED);
        for (U32 i = 0; i < dataPageCount; ++i) {
            if (!process->memory->isPageNative(dataPage + i)) {
                testFail("native offset data page %u was not native", i);
            }
        }
        expectU32("native offset trailing guard reserved",
            process->memory->getPageFlags(dataPage + dataPageCount), PAGE_MAPPED);

        process->memory->unmapNativeMemory(guestAddress, SIZE);
        for (U32 i = 0; i < dataPageCount + 2; ++i) {
            U32 page = guardPage + i;
            expectU32("native offset unmap cleared reservation",
                process->memory->getPageFlags(page), 0);
            if (process->memory->isPageNative(page)) {
                testFail("native offset unmap retained native page %u", page);
            }
        }
    }

done:
    KThread::setCurrentThread(context.thread);
    if (process) {
        KSystem::eraseProcess(process->id);
        process = nullptr;
    }
    cleanupRoot(root);
}

void testMappedFileOffsetPageIndexBoundary() {
    TestContext& context = testContext();
    constexpr U32 MAP_ADDRESS = 0x04f00000;
    constexpr U64 LAST_REPRESENTABLE_OFFSET =
        ((U64)std::numeric_limits<U32>::max() - 1) << K_PAGE_SHIFT;
    constexpr U64 FIRST_UNREPRESENTABLE_OFFSET =
        (U64)std::numeric_limits<U32>::max() << K_PAGE_SHIFT;
    constexpr U32 LOW_VALUE = 0x13572468;
    const BString path = B("/tmp/mapped-file-offset-boundary");
    const BString root = B("tmp/test-mapped-file-offset-boundary-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KThread* thread = nullptr;
    KProcessPtr process = createProcessWithMemory(&thread);
    U32 fd = process->open(path, K_O_CREAT | K_O_TRUNC | K_O_RDWR, 0666);
    std::shared_ptr<KFile> file;

    if ((S32)fd < 0) {
        testFail("mapped offset boundary open failed fd=%d", (S32)fd);
        goto done;
    }
    file = std::dynamic_pointer_cast<KFile>(process->getFileDescriptor(fd)->kobject);
    {
        U32 value = LOW_VALUE;
        expectU32("mapped offset boundary low write count",
            file->pwriteNative((U8*)&value, 0, sizeof(value)), sizeof(value));
    }
    {
        U32 value = 0xa5a5a5a5;
        expectU32("mapped offset boundary high descriptor read count",
            file->preadNativeUncached((U8*)&value, FIRST_UNREPRESENTABLE_OFFSET, sizeof(value)), 0);
        expectU32("mapped offset boundary high descriptor read did not alias low bytes",
            value, 0xa5a5a5a5);
    }

    KThread::setCurrentThread(thread);
    if (process->memory->mmap(thread, MAP_ADDRESS, K_PAGE_SIZE, K_PROT_READ,
        K_MAP_PRIVATE | K_MAP_FIXED, fd, LAST_REPRESENTABLE_OFFSET) != MAP_ADDRESS) {
        testFail("mapped offset boundary last representable page was rejected");
        goto done;
    }
    {
        MappedFilePtr mapping = process->getMappedFileForRange(MAP_ADDRESS, K_PAGE_SIZE);
        if (!mapping) {
            testFail("mapped offset boundary did not publish the valid record");
        } else {
            expectU64("mapped offset boundary preserved exact file offset",
                mapping->offset, LAST_REPRESENTABLE_OFFSET);
        }
    }
    expectZero("mapped offset boundary valid cleanup",
        process->memory->unmap(MAP_ADDRESS, K_PAGE_SIZE));
    expectU32("mapped offset boundary rejected first unrepresentable page",
        process->memory->mmap(thread, MAP_ADDRESS, K_PAGE_SIZE, K_PROT_READ,
            K_MAP_PRIVATE | K_MAP_FIXED, fd, FIRST_UNREPRESENTABLE_OFFSET), -K_EINVAL);
    expectU32("mapped offset boundary rejected mapping left page unmapped",
        process->memory->getPageFlags(MAP_ADDRESS >> K_PAGE_SHIFT), 0);

done:
    KThread::setCurrentThread(context.thread);
    if (process) {
        if ((S32)fd >= 0) process->close(fd);
        KSystem::eraseProcess(process->id);
        process = nullptr;
    }
    cleanupRoot(root);
}

void testMiddleFixedOverlayRekeysRightFileMapping() {
    TestContext& context = testContext();
    constexpr U32 MAP_ADDRESS = 0x05000000;
    constexpr U32 VALUE_OFFSET = 0x88;
    constexpr U32 RIGHT_VALUE = 0x24681357;
    constexpr U32 UPDATED_RIGHT_VALUE = 0xfedcba98;
    constexpr U32 MIDDLE_VALUE = 0x10293847;
    const BString firstPath = B("/tmp/middle-overlay-first");
    const BString secondPath = B("/tmp/middle-overlay-second");
    const BString root = B("tmp/test-middle-overlay-rekey-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KThread* thread = nullptr;
    KProcessPtr process = createProcessWithMemory(&thread);
    U32 firstFd = process->open(firstPath, K_O_CREAT | K_O_TRUNC | K_O_RDWR, 0666);
    U32 secondFd = process->open(secondPath, K_O_CREAT | K_O_TRUNC | K_O_RDWR, 0666);
    std::shared_ptr<KFile> firstFile;
    std::shared_ptr<KFile> secondFile;

    if ((S32)firstFd < 0 || (S32)secondFd < 0) {
        testFail("middle overlay open failed first=%d second=%d", (S32)firstFd, (S32)secondFd);
        goto done;
    }
    expectZero("middle overlay first truncate", process->ftruncate64(firstFd, K_PAGE_SIZE * 3));
    expectZero("middle overlay second truncate", process->ftruncate64(secondFd, K_PAGE_SIZE));
    firstFile = std::dynamic_pointer_cast<KFile>(process->getFileDescriptor(firstFd)->kobject);
    secondFile = std::dynamic_pointer_cast<KFile>(process->getFileDescriptor(secondFd)->kobject);
    {
        U32 value = RIGHT_VALUE;
        expectU32("middle overlay right backing write count",
            firstFile->pwriteNative((U8*)&value, K_PAGE_SIZE * 2 + VALUE_OFFSET, sizeof(value)), sizeof(value));
        value = MIDDLE_VALUE;
        expectU32("middle overlay middle backing write count",
            secondFile->pwriteNative((U8*)&value, VALUE_OFFSET, sizeof(value)), sizeof(value));
    }

    KThread::setCurrentThread(thread);
    if (process->memory->mmap(thread, MAP_ADDRESS, K_PAGE_SIZE * 3, K_PROT_READ | K_PROT_WRITE,
        K_MAP_SHARED | K_MAP_FIXED, firstFd, 0) != MAP_ADDRESS) {
        testFail("middle overlay first map failed");
        goto done;
    }
    if (process->memory->mmap(thread, MAP_ADDRESS + K_PAGE_SIZE, K_PAGE_SIZE,
        K_PROT_READ | K_PROT_WRITE, K_MAP_SHARED | K_MAP_FIXED, secondFd, 0) != MAP_ADDRESS + K_PAGE_SIZE) {
        testFail("middle overlay replacement map failed");
        goto done;
    }

    {
        MappedFilePtr left = process->getMappedFileForRange(MAP_ADDRESS, K_PAGE_SIZE);
        MappedFilePtr middle = process->getMappedFileForRange(MAP_ADDRESS + K_PAGE_SIZE, K_PAGE_SIZE);
        MappedFilePtr right = process->getMappedFileForRange(MAP_ADDRESS + K_PAGE_SIZE * 2, K_PAGE_SIZE);
        if (!left || !middle || !right) {
            testFail("middle overlay did not retain three records");
        } else {
            if (left->key == right->key) testFail("middle overlay right record was not rekeyed");
            if (left->file != firstFile || right->file != firstFile || middle->file != secondFile) {
                testFail("middle overlay selected the wrong backing file");
            }
            expectU64("middle overlay right adjusted offset", right->offset, K_PAGE_SIZE * 2);
        }
    }
    expectU32("middle overlay faulted right file value",
        process->memory->readd(MAP_ADDRESS + K_PAGE_SIZE * 2 + VALUE_OFFSET), RIGHT_VALUE);
    expectU32("middle overlay faulted replacement value",
        process->memory->readd(MAP_ADDRESS + K_PAGE_SIZE + VALUE_OFFSET), MIDDLE_VALUE);
    process->memory->writed(MAP_ADDRESS + K_PAGE_SIZE * 2 + VALUE_OFFSET, UPDATED_RIGHT_VALUE);
    expectZero("middle overlay spanning msync",
        process->msync(thread, MAP_ADDRESS, K_PAGE_SIZE * 3, 0));
    {
        U32 value = 0;
        expectU32("middle overlay right backing read count",
            firstFile->preadNativeUncached((U8*)&value, K_PAGE_SIZE * 2 + VALUE_OFFSET, sizeof(value)), sizeof(value));
        expectU32("middle overlay right persisted adjusted offset", value, UPDATED_RIGHT_VALUE);
    }
    {
        U32 value = 0;
        expectU32("middle overlay replacement backing read count",
            secondFile->preadNativeUncached((U8*)&value, VALUE_OFFSET,
                sizeof(value)), sizeof(value));
        expectU32("middle overlay replacement persisted value",
            value, MIDDLE_VALUE);
    }

done:
    KThread::setCurrentThread(context.thread);
    if (process) {
        if ((S32)secondFd >= 0) process->close(secondFd);
        if ((S32)firstFd >= 0) process->close(firstFd);
        KSystem::eraseProcess(process->id);
        process = nullptr;
    }
    cleanupRoot(root);
}

void testClonePreservesMappedLeasePieceGrouping() {
    TestContext& context = testContext();
    constexpr U32 MAP_ADDRESS = 0x05100000;
    const BString path = B("/tmp/clone-mapped-lease-grouping");
    const BString root = B("tmp/test-clone-mapped-lease-grouping-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KThread* sourceThread = nullptr;
    KThread* cloneThread = nullptr;
    KProcessPtr source = createProcessWithMemory(&sourceThread);
    KProcessPtr clone = createProcessWithMemory(&cloneThread);
    U32 fd = source->open(path, K_O_CREAT | K_O_TRUNC | K_O_RDWR, 0666);
    std::shared_ptr<MappedFileCache> cache;
    bool sourceCleaned = false;
    bool cloneCleaned = false;

    if ((S32)fd < 0) {
        testFail("clone lease grouping open failed fd=%d", (S32)fd);
        goto done;
    }
    expectZero("clone lease grouping truncate", source->ftruncate64(fd, K_PAGE_SIZE * 3));
    KThread::setCurrentThread(sourceThread);
    if (source->memory->mmap(sourceThread, MAP_ADDRESS, K_PAGE_SIZE * 3, K_PROT_READ | K_PROT_WRITE,
        K_MAP_SHARED | K_MAP_FIXED, fd, 0) != MAP_ADDRESS) {
        testFail("clone lease grouping map failed");
        goto done;
    }
    expectZero("clone lease grouping split",
        source->memory->unmap(MAP_ADDRESS + K_PAGE_SIZE, K_PAGE_SIZE));
    {
        MappedFilePtr sourceLeft = source->getMappedFileForRange(MAP_ADDRESS, K_PAGE_SIZE);
        MappedFilePtr sourceRight = source->getMappedFileForRange(MAP_ADDRESS + K_PAGE_SIZE * 2, K_PAGE_SIZE);
        if (!sourceLeft || !sourceRight) {
            testFail("clone lease grouping source fragments missing");
            goto done;
        }
        cache = sourceLeft->systemCacheEntry;
        if (sourceLeft->lease != sourceRight->lease) {
            testFail("clone lease grouping source fragments did not share a lease");
        }
        if (sourceLeft->retirementDiagnostic != sourceRight->retirementDiagnostic) {
            testFail("clone lease grouping source fragments did not share retirement diagnostics");
        }
        expectU32("clone lease grouping source piece count",
            sourceLeft->lease->getPieceCountForTest(), 2);

        clone->clone(source);
        MappedFilePtr cloneLeft = clone->getMappedFileForRange(MAP_ADDRESS, K_PAGE_SIZE);
        MappedFilePtr cloneRight = clone->getMappedFileForRange(MAP_ADDRESS + K_PAGE_SIZE * 2, K_PAGE_SIZE);
        if (!cloneLeft || !cloneRight) {
            testFail("clone lease grouping clone fragments missing");
            goto done;
        }
        if (cloneLeft->lease != cloneRight->lease) {
            testFail("clone lease grouping clone fragments did not share a lease");
        }
        if (cloneLeft->retirementDiagnostic != cloneRight->retirementDiagnostic) {
            testFail("clone lease grouping clone fragments did not share retirement diagnostics");
        }
        if (cloneLeft->lease == sourceLeft->lease) {
            testFail("clone lease grouping reused the source lease");
        }
        if (cloneLeft->retirementDiagnostic == sourceLeft->retirementDiagnostic) {
            testFail("clone lease grouping reused the source retirement diagnostic");
        }
        expectU32("clone lease grouping clone piece count",
            cloneLeft->lease->getPieceCountForTest(), 2);
        expectU32("clone lease grouping live cache lease count",
            cache->getMappingLeaseCountForTest(), 2);
    }

    clone->cleanupProcess();
    cloneCleaned = true;
    expectU32("clone lease grouping count after clone retirement",
        cache->getMappingLeaseCountForTest(), 1);
    source->cleanupProcess();
    sourceCleaned = true;
    expectU32("clone lease grouping count after source retirement",
        cache->getMappingLeaseCountForTest(), 0);

done:
    KThread::setCurrentThread(context.thread);
    if (clone) {
        if (!cloneCleaned) clone->cleanupProcess();
        KSystem::eraseProcess(clone->id);
        clone = nullptr;
    }
    if (source) {
        if (!sourceCleaned) source->cleanupProcess();
        KSystem::eraseProcess(source->id);
        source = nullptr;
    }
    cleanupRoot(root);
}

void testCloneRetirementDiagnosticsAreIndependent() {
    TestContext& context = testContext();
    constexpr U32 SOURCE_A_ADDRESS = 0x04700000;
    constexpr U32 SOURCE_B_ADDRESS = 0x04710000;
    constexpr U32 EXPECTED_A = 0x31415926;
    constexpr U32 EXPECTED_B = 0x27182818;
    const BString root = B("tmp/test-clone-retirement-diagnostic-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KThread* sourceThread = nullptr;
    KThread* cloneThread = nullptr;
    KProcessPtr source = createProcessWithMemory(&sourceThread);
    KProcessPtr clone = createProcessWithMemory(&cloneThread);
    auto nodeA = std::make_shared<FsMemNode>(
        1, 1, B("clone-retirement-diagnostic-source-a"));
    auto nodeB = std::make_shared<FsMemNode>(
        2, 1, B("clone-retirement-diagnostic-clone-b"));
    auto* openA = new RetirementWriteTestOpenNode(nodeA);
    auto* openB = new RetirementWriteTestOpenNode(nodeB);
    auto fileA = std::make_shared<KFile>(openA);
    auto fileB = std::make_shared<KFile>(openB);
    KFileDescriptorPtr descriptorA =
        source->allocFileDescriptor(fileA, K_O_RDWR, 0, -1, 0);
    KFileDescriptorPtr descriptorB =
        source->allocFileDescriptor(fileB, K_O_RDWR, 0, -1, 0);
    std::shared_ptr<MappedFileCache> cacheA;
    std::shared_ptr<MappedFileCache> cacheB;
    MappedFilePtr sourceA;
    MappedFilePtr sourceB;
    MappedFilePtr cloneA;
    MappedFilePtr cloneB;

    KThread::setCurrentThread(sourceThread);
    if (source->memory->mmap(sourceThread, SOURCE_A_ADDRESS, K_PAGE_SIZE,
            K_PROT_READ | K_PROT_WRITE, K_MAP_SHARED | K_MAP_FIXED,
            descriptorA->handle, 0) != SOURCE_A_ADDRESS ||
        source->memory->mmap(sourceThread, SOURCE_B_ADDRESS, K_PAGE_SIZE,
            K_PROT_READ | K_PROT_WRITE, K_MAP_SHARED | K_MAP_FIXED,
            descriptorB->handle, 0) != SOURCE_B_ADDRESS) {
        testFail("clone retirement diagnostic source mapping setup failed");
        goto done;
    }
    source->memory->writed(SOURCE_A_ADDRESS, EXPECTED_A);
    source->memory->writed(SOURCE_B_ADDRESS, EXPECTED_B);
    clone->cloneMemoryAndProcessForTest(source, false);
    sourceA = source->getMappedFileForRange(SOURCE_A_ADDRESS, K_PAGE_SIZE);
    sourceB = source->getMappedFileForRange(SOURCE_B_ADDRESS, K_PAGE_SIZE);
    cloneA = clone->getMappedFileForRange(SOURCE_A_ADDRESS, K_PAGE_SIZE);
    cloneB = clone->getMappedFileForRange(SOURCE_B_ADDRESS, K_PAGE_SIZE);
    cacheA = KSystem::getFileCache(nodeA->getFileIdentity());
    cacheB = KSystem::getFileCache(nodeB->getFileIdentity());
    if (!sourceA || !sourceB || !cloneA || !cloneB || !cacheA || !cacheB) {
        testFail("clone retirement diagnostic clone setup failed");
        goto done;
    }
    if (sourceA->retirementDiagnostic == cloneA->retirementDiagnostic ||
        sourceB->retirementDiagnostic == cloneB->retirementDiagnostic) {
        testFail("clone retirement diagnostic reused a source diagnostic");
        goto done;
    }

    KThread::setCurrentThread(cloneThread);
    expectZero("clone retirement diagnostic clone A nonfinal unmap",
        clone->memory->unmap(SOURCE_A_ADDRESS, K_PAGE_SIZE));
    KThread::setCurrentThread(sourceThread);
    expectZero("clone retirement diagnostic source B nonfinal unmap",
        source->memory->unmap(SOURCE_B_ADDRESS, K_PAGE_SIZE));
    expectU32("clone retirement diagnostic source A remaining lease",
        cacheA->getMappingLeaseCountForTest(), 1);
    expectU32("clone retirement diagnostic clone B remaining lease",
        cacheB->getMappingLeaseCountForTest(), 1);

    openA->failureMode = RetirementWriteTestOpenNode::FailureMode::Error;
    expectZero("clone retirement diagnostic source A failing unmap",
        source->memory->unmap(SOURCE_A_ADDRESS, K_PAGE_SIZE));
    cacheB->setTestFailWritebackPreparationAllocation(true);
    KThread::setCurrentThread(cloneThread);
    expectZero("clone retirement diagnostic clone B failing unmap",
        clone->memory->unmap(SOURCE_B_ADDRESS, K_PAGE_SIZE));

    expectU32("clone retirement diagnostic source A error",
        (U32)sourceA->getPendingRetirementErrorForTest(), -K_EIO);
    expectU32("clone retirement diagnostic clone B error",
        (U32)cloneB->getPendingRetirementErrorForTest(), -K_ENOMEM);
    expectU32("clone retirement diagnostic source A report count",
        sourceA->getPendingRetirementErrorReportCountForTest(), 1);
    expectU32("clone retirement diagnostic clone B report count",
        cloneB->getPendingRetirementErrorReportCountForTest(), 1);
    if (sourceA->file->openFile->node->path ==
        cloneB->file->openFile->node->path) {
        testFail("clone retirement diagnostic pending identities were not distinct");
    }

    openA->failureMode = RetirementWriteTestOpenNode::FailureMode::None;
    KProcess::retryPendingMappedFileRetirementsForTest();
    expectU32("clone retirement diagnostic source A success cleared only A",
        (U32)sourceA->getPendingRetirementErrorForTest(), 0);
    expectU32("clone retirement diagnostic clone B remained pending",
        (U32)cloneB->getPendingRetirementErrorForTest(), -K_ENOMEM);
    expectU32("clone retirement diagnostic clone B remained deduplicated",
        cloneB->getPendingRetirementErrorReportCountForTest(), 1);

    cacheB->setTestFailWritebackPreparationAllocation(false);
    KProcess::retryPendingMappedFileRetirementsForTest();
    expectU32("clone retirement diagnostic clone B success cleared B",
        (U32)cloneB->getPendingRetirementErrorForTest(), 0);
    expectU32("clone retirement diagnostic source A report stayed independent",
        sourceA->getPendingRetirementErrorReportCountForTest(), 1);
    expectU32("clone retirement diagnostic clone B report stayed independent",
        cloneB->getPendingRetirementErrorReportCountForTest(), 1);

done:
    openA->failureMode = RetirementWriteTestOpenNode::FailureMode::None;
    if (cacheB) {
        cacheB->setTestFailWritebackPreparationAllocation(false);
    }
    KProcess::retryPendingMappedFileRetirementsForTest();
    KThread::setCurrentThread(context.thread);
    if (clone) {
        KSystem::eraseProcess(clone->id);
        clone = nullptr;
    }
    if (source) {
        KSystem::eraseProcess(source->id);
        source = nullptr;
    }
    cleanupRoot(root);
}

static void runCloneMappedLeaseFailureCase(bool reusedLeaseInsertion) {
    TestContext& context = testContext();
    constexpr U32 MAP_ADDRESS = 0x05300000;
    constexpr U32 VALUE_OFFSET = 0x160;
    constexpr U32 DIRTY_VALUE = 0x7a6b5c4d;
    const BString path = reusedLeaseInsertion
        ? B("/tmp/clone-reused-lease-insert-failure")
        : B("/tmp/clone-new-lease-rehash-failure");
    const BString root = reusedLeaseInsertion
        ? B("tmp/test-clone-reused-lease-insert-failure-root")
        : B("tmp/test-clone-new-lease-rehash-failure-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KThread* sourceThread = nullptr;
    KThread* cloneThread = nullptr;
    KProcessPtr source = createProcessWithMemory(&sourceThread);
    KProcessPtr clone = createProcessWithMemory(&cloneThread);
    U32 fd = source->open(path, K_O_CREAT | K_O_TRUNC | K_O_RDWR, 0666);
    std::shared_ptr<KFile> file;
    std::shared_ptr<MappedFileCache> cache;
    bool sourceCleaned = false;
    bool cloneCleaned = false;

    if ((S32)fd < 0) {
        testFail("clone allocation failure open failed fd=%d", (S32)fd);
        goto done;
    }
    expectZero("clone allocation failure truncate",
        source->ftruncate64(fd, K_PAGE_SIZE * 3));
    KThread::setCurrentThread(sourceThread);
    if (source->memory->mmap(sourceThread, MAP_ADDRESS, K_PAGE_SIZE * 3,
        K_PROT_READ | K_PROT_WRITE, K_MAP_SHARED | K_MAP_FIXED, fd, 0) != MAP_ADDRESS) {
        testFail("clone allocation failure map failed");
        goto done;
    }
    expectZero("clone allocation failure split",
        source->memory->unmap(MAP_ADDRESS + K_PAGE_SIZE, K_PAGE_SIZE));
    source->memory->writed(MAP_ADDRESS + VALUE_OFFSET, DIRTY_VALUE);
    {
        MappedFilePtr left = source->getMappedFileForRange(MAP_ADDRESS, K_PAGE_SIZE);
        MappedFilePtr right = source->getMappedFileForRange(
            MAP_ADDRESS + K_PAGE_SIZE * 2, K_PAGE_SIZE);
        if (!left || !right || left->lease != right->lease) {
            testFail("clone allocation failure source lease setup failed");
            goto done;
        }
        cache = left->systemCacheEntry;
        file = left->file;
    }
    expectU32("clone allocation failure initial cache count",
        cache->getMappingLeaseCountForTest(), 1);

    if (reusedLeaseInsertion) {
        BHashTable<U32, MappedFilePtr>::testFailNewInsertAfter(1);
    } else {
        BHashTable<U32, MappedFilePtr>::testFailNextRehash();
    }
    {
        bool allocationFailed = false;
        try {
            clone->clone(source);
        } catch (const std::bad_alloc&) {
            allocationFailed = true;
        } catch (...) {
            BHashTable<U32, MappedFilePtr>::testClearFailureInjection();
            testFail("clone allocation failure threw unexpected exception");
        }
        BHashTable<U32, MappedFilePtr>::testClearFailureInjection();
        if (!allocationFailed) {
            testFail("clone allocation failure injection did not throw");
        }
    }
    expectU32("clone allocation failure preserved cache count",
        cache->getMappingLeaseCountForTest(), 1);
    if (clone->getMappedFileForRange(MAP_ADDRESS, K_PAGE_SIZE) ||
        clone->getMappedFileForRange(MAP_ADDRESS + K_PAGE_SIZE * 2, K_PAGE_SIZE)) {
        testFail("clone allocation failure published a partial mapped-file table");
    }

    clone->cleanupProcess();
    cloneCleaned = true;
    expectU32("clone allocation failure cleanup preserved cache count",
        cache->getMappingLeaseCountForTest(), 1);
    expectZero("clone allocation failure unmap left",
        source->memory->unmap(MAP_ADDRESS, K_PAGE_SIZE));
    expectZero("clone allocation failure unmap right",
        source->memory->unmap(MAP_ADDRESS + K_PAGE_SIZE * 2, K_PAGE_SIZE));
    expectU32("clone allocation failure source cleanup reached zero",
        cache->getMappingLeaseCountForTest(), 0);
    {
        U32 hostValue = 0;
        expectU32("clone allocation failure final host read",
            file->preadNativeUncached((U8*)&hostValue, VALUE_OFFSET, sizeof(hostValue)),
            sizeof(hostValue));
        expectU32("clone allocation failure retained final writeback",
            hostValue, DIRTY_VALUE);
    }

done:
    BHashTable<U32, MappedFilePtr>::testClearFailureInjection();
    KThread::setCurrentThread(context.thread);
    if (clone) {
        if (!cloneCleaned) clone->cleanupProcess();
        KSystem::eraseProcess(clone->id);
        clone = nullptr;
    }
    if (source) {
        if (!sourceCleaned) source->cleanupProcess();
        KSystem::eraseProcess(source->id);
        source = nullptr;
    }
    cleanupRoot(root);
}

void testCloneNewLeaseRehashFailureIsTransactional() {
    runCloneMappedLeaseFailureCase(false);
}

void testCloneReusedLeaseInsertionFailureIsTransactional() {
    runCloneMappedLeaseFailureCase(true);
}

void testClonePostLeaseFailureDoesNotPublishProcess() {
    TestContext& context = testContext();
    constexpr U32 MAP_ADDRESS = 0x05380000;
    const BString path = B("/tmp/clone-post-lease-failure");
    const BString root = B("tmp/test-clone-post-lease-failure-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KThread* sourceThread = nullptr;
    KProcessPtr source = createProcessWithMemory(&sourceThread);
    U32 fd = source->open(path, K_O_CREAT | K_O_TRUNC | K_O_RDWR, 0666);
    std::shared_ptr<KFile> file;
    std::shared_ptr<MappedFileCache> cache;

    if ((S32)fd < 0) {
        testFail("clone post-lease failure open failed fd=%d", (S32)fd);
        goto done;
    }
    expectZero("clone post-lease failure truncate",
        source->ftruncate64(fd, K_PAGE_SIZE));
    KThread::setCurrentThread(sourceThread);
    if (source->memory->mmap(sourceThread, MAP_ADDRESS, K_PAGE_SIZE,
        K_PROT_READ | K_PROT_WRITE, K_MAP_SHARED | K_MAP_FIXED, fd, 0) != MAP_ADDRESS) {
        testFail("clone post-lease failure map failed");
        goto done;
    }
    file = std::dynamic_pointer_cast<KFile>(source->getFileDescriptor(fd)->kobject);
    cache = KSystem::getFileCache(file->openFile->node->getFileIdentity());
    if (!cache) {
        testFail("clone post-lease failure cache was not created");
        goto done;
    }
    {
        U32 processCount = KSystem::getProcessCount();
        U32 cloneResult = 0;
        bool threw = false;
        KProcess::setTestFailCloneAfterMappedLeaseRetention(true);
        try {
            cloneResult = source->clone(sourceThread, 0, 0, 0, 0, 0);
        } catch (const std::bad_alloc&) {
            threw = true;
        } catch (...) {
            threw = true;
            testFail("clone post-lease failure threw unexpected exception");
        }
        KProcess::setTestFailCloneAfterMappedLeaseRetention(false);
        if (threw) {
            testFail("clone post-lease failure escaped the clone syscall");
        } else {
            expectU32("clone post-lease failure errno", cloneResult, -K_ENOMEM);
        }
        expectU32("clone post-lease failure process count",
            KSystem::getProcessCount(), processCount);
        expectU32("clone post-lease failure cache lease count",
            cache->getMappingLeaseCountForTest(), 1);
    }

done:
    KProcess::setTestFailCloneAfterMappedLeaseRetention(false);
    KThread::setCurrentThread(context.thread);
    if (source) {
        if ((S32)fd >= 0) {
            source->close(fd);
        }
        KSystem::eraseProcess(source->id);
        source = nullptr;
    }
    cleanupRoot(root);
}

void testCloneMemoryAndMappedSnapshotIsAtomic() {
#if !defined(BOXEDWINE_MULTI_THREADED)
    return;
#else
    TestContext& context = testContext();
    constexpr U32 MAP_ADDRESS = 0x05390000;
    const BString path = B("/tmp/clone-memory-mapped-atomic");
    const BString root = B("tmp/test-clone-memory-mapped-atomic-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KThread* sourceThread = nullptr;
    KThread* cloneThread = nullptr;
    KProcessPtr source = createProcessWithMemory(&sourceThread);
    KProcessPtr clone = createProcessWithMemory(&cloneThread);
    U32 fd = source->open(path, K_O_CREAT | K_O_TRUNC | K_O_RDWR, 0666);
    TestPausePoint snapshotPause;
    TestEvent unmapStarted;
    TestEvent unmapDone;
    std::atomic<U32> unmapResult{(U32)-K_EINTR};
    bool sourceCleaned = false;
    bool cloneCleaned = false;

    if ((S32)fd < 0) {
        testFail("clone atomic snapshot open failed fd=%d", (S32)fd);
        goto done;
    }
    expectZero("clone atomic snapshot truncate",
        source->ftruncate64(fd, K_PAGE_SIZE));
    KThread::setCurrentThread(sourceThread);
    if (source->memory->mmap(sourceThread, MAP_ADDRESS, K_PAGE_SIZE,
        K_PROT_READ | K_PROT_WRITE, K_MAP_SHARED | K_MAP_FIXED, fd, 0) != MAP_ADDRESS) {
        testFail("clone atomic snapshot map failed");
        goto done;
    }

    source->setTestAfterCloneMemorySnapshotHook([&]() { snapshotPause.pause(); });
    {
        std::thread cloneWorker([&]() {
            clone->cloneMemoryAndProcessForTest(source, false);
        });
        if (!snapshotPause.waitUntilReached(2000)) {
            testFail("clone atomic snapshot did not pause after memory copy");
            snapshotPause.release();
            cloneWorker.join();
            goto done;
        }
        std::thread unmapWorker([&]() {
            unmapStarted.signal();
            unmapResult.store(source->memory->unmap(MAP_ADDRESS, K_PAGE_SIZE),
                std::memory_order_release);
            unmapDone.signal();
        });
        if (!unmapStarted.wait(2000)) {
            testFail("clone atomic snapshot unmap worker did not start");
        }
        if (unmapDone.wait(100)) {
            testFail("clone atomic snapshot allowed unmap between memory and mapped-file copies");
        }
        snapshotPause.release();
        cloneWorker.join();
        unmapWorker.join();
    }

    expectZero("clone atomic snapshot unmap result",
        unmapResult.load(std::memory_order_acquire));
    if (!clone->getMappedFileForRange(MAP_ADDRESS, K_PAGE_SIZE)) {
        testFail("clone atomic snapshot copied mapped memory without its file record");
    }
    if (!(clone->memory->getPageFlags(MAP_ADDRESS >> K_PAGE_SHIFT) & PAGE_MAPPED)) {
        testFail("clone atomic snapshot did not copy the mapped memory page");
    }

done:
    source->setTestAfterCloneMemorySnapshotHook(nullptr);
    KThread::setCurrentThread(context.thread);
    if (clone) {
        if (!cloneCleaned) {
            clone->cleanupProcess();
            cloneCleaned = true;
        }
        KSystem::eraseProcess(clone->id);
        clone = nullptr;
    }
    if (source) {
        if (!sourceCleaned) {
            source->cleanupProcess();
            sourceCleaned = true;
        }
        if ((S32)fd >= 0) {
            source->close(fd);
        }
        KSystem::eraseProcess(source->id);
        source = nullptr;
    }
    cleanupRoot(root);
#endif
}

void testCloneReservationDefersFinalRetirement() {
#if !defined(BOXEDWINE_MULTI_THREADED)
    return;
#else
    TestContext& context = testContext();
    constexpr U32 MAP_ADDRESS = 0x053a0000;
    constexpr U32 VALUE_OFFSET = 0x2a0;
    constexpr U32 DIRTY_VALUE = 0x6e4c2a18;
    const BString path = B("/tmp/clone-reservation-retirement");
    const BString root = B("tmp/test-clone-reservation-retirement-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KThread* sourceThread = nullptr;
    KThread* cloneThread = nullptr;
    KProcessPtr source = createProcessWithMemory(&sourceThread);
    KProcessPtr clone = createProcessWithMemory(&cloneThread);
    U32 fd = source->open(path, K_O_CREAT | K_O_TRUNC | K_O_RDWR, 0666);
    std::shared_ptr<KFile> file;
    std::shared_ptr<MappedFileCache> cache;
    TestPausePoint afterSnapshotPause;
    TestEvent unmapDone;
    std::atomic<U32> unmapResult{(U32)-K_EINTR};
    bool sourceCleaned = false;
    bool cloneCleaned = false;

    if ((S32)fd < 0) {
        testFail("clone reservation retirement open failed fd=%d", (S32)fd);
        goto done;
    }
    expectZero("clone reservation retirement truncate",
        source->ftruncate64(fd, K_PAGE_SIZE));
    KThread::setCurrentThread(sourceThread);
    if (source->memory->mmap(sourceThread, MAP_ADDRESS, K_PAGE_SIZE,
        K_PROT_READ | K_PROT_WRITE, K_MAP_SHARED | K_MAP_FIXED, fd, 0) != MAP_ADDRESS) {
        testFail("clone reservation retirement map failed");
        goto done;
    }
    source->memory->writed(MAP_ADDRESS + VALUE_OFFSET, DIRTY_VALUE);
    file = std::dynamic_pointer_cast<KFile>(source->getFileDescriptor(fd)->kobject);
    cache = KSystem::getFileCache(file->openFile->node->getFileIdentity());
    if (!cache) {
        testFail("clone reservation retirement cache was not created");
        goto done;
    }

    source->setTestAfterCloneSnapshotLocksReleasedHook(
        [&]() { afterSnapshotPause.pause(); });
    {
        std::thread cloneWorker([&]() {
            clone->cloneMemoryAndProcessForTest(source, false);
        });
        if (!afterSnapshotPause.waitUntilReached(2000)) {
            testFail("clone reservation retirement did not pause after snapshot locks");
            afterSnapshotPause.release();
            cloneWorker.join();
            goto done;
        }
        std::thread unmapWorker([&]() {
            unmapResult.store(source->memory->unmap(MAP_ADDRESS, K_PAGE_SIZE),
                std::memory_order_release);
            unmapDone.signal();
        });
        if (!unmapDone.wait(2000)) {
            testFail("clone reservation retirement kept source locks during cache acquisition gap");
        }
        expectZero("clone reservation retirement source unmap result",
            unmapResult.load(std::memory_order_acquire));
        expectU32("clone reservation retirement deferred cache lease",
            cache->getMappingLeaseCountForTest(), 1);
        {
            U32 hostValue = 0;
            expectU32("clone reservation retirement deferred host read count",
                file->preadNativeUncached((U8*)&hostValue, VALUE_OFFSET, sizeof(hostValue)),
                sizeof(hostValue));
            expectU32("clone reservation retirement deferred final writeback",
                hostValue, 0);
        }
        afterSnapshotPause.release();
        cloneWorker.join();
        unmapWorker.join();
    }

    if (!clone->getMappedFileForRange(MAP_ADDRESS, K_PAGE_SIZE)) {
        testFail("clone reservation retirement lost child mapped-file record");
    }
    expectU32("clone reservation retirement child cache lease",
        cache->getMappingLeaseCountForTest(), 1);
    clone->cleanupProcess();
    cloneCleaned = true;
    expectU32("clone reservation retirement final cache lease",
        cache->getMappingLeaseCountForTest(), 0);
    {
        U32 hostValue = 0;
        expectU32("clone reservation retirement final host read count",
            file->preadNativeUncached((U8*)&hostValue, VALUE_OFFSET, sizeof(hostValue)),
            sizeof(hostValue));
        expectU32("clone reservation retirement final persisted bytes",
            hostValue, DIRTY_VALUE);
    }

done:
    source->setTestAfterCloneSnapshotLocksReleasedHook(nullptr);
    KThread::setCurrentThread(context.thread);
    if (clone) {
        if (!cloneCleaned) {
            clone->cleanupProcess();
            cloneCleaned = true;
        }
        KSystem::eraseProcess(clone->id);
        clone = nullptr;
    }
    if (source) {
        if (!sourceCleaned) {
            source->cleanupProcess();
            sourceCleaned = true;
        }
        if ((S32)fd >= 0) {
            source->close(fd);
        }
        KSystem::eraseProcess(source->id);
        source = nullptr;
    }
    cleanupRoot(root);
#endif
}

void testConcurrentMappedLeaseDetachRetiresExactlyOnce() {
#if !defined(BOXEDWINE_MULTI_THREADED)
    return;
#else
    TestContext& context = testContext();
    constexpr U32 MAP_ADDRESS = 0x053c0000;
    constexpr U32 VALUE_OFFSET = 0x2c0;
    constexpr U32 DIRTY_VALUE = 0x7193b5d7;
    const BString path = B("/tmp/concurrent-mapped-lease-detach");
    const BString root = B("tmp/test-concurrent-mapped-lease-detach-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KThread* sourceThread = nullptr;
    KThread* cloneThread = nullptr;
    KProcessPtr source = createProcessWithMemory(&sourceThread);
    KProcessPtr clone = createProcessWithMemory(&cloneThread);
    U32 fd = source->open(path, K_O_CREAT | K_O_TRUNC | K_O_RDWR, 0666);
    std::shared_ptr<KFile> file;
    std::shared_ptr<MappedFileCache> cache;
    std::shared_ptr<MappedFileLease> sourceLease;
    std::shared_ptr<MappedFileLease> cloneLease;
    std::shared_ptr<std::function<void()>> detachHook;
    std::atomic<bool> barrierTimedOut{false};
    std::atomic<U32> finalRetirementCount{0};
    TestBarrier detachBarrier;

    if ((S32)fd < 0) {
        testFail("concurrent mapped detach open failed fd=%d", (S32)fd);
        goto done;
    }
    expectZero("concurrent mapped detach truncate",
        source->ftruncate64(fd, K_PAGE_SIZE));
    KThread::setCurrentThread(sourceThread);
    if (source->memory->mmap(sourceThread, MAP_ADDRESS, K_PAGE_SIZE,
        K_PROT_READ | K_PROT_WRITE, K_MAP_SHARED | K_MAP_FIXED, fd, 0) != MAP_ADDRESS) {
        testFail("concurrent mapped detach map failed");
        goto done;
    }
    source->memory->writed(MAP_ADDRESS + VALUE_OFFSET, DIRTY_VALUE);
    file = std::dynamic_pointer_cast<KFile>(source->getFileDescriptor(fd)->kobject);
    cache = KSystem::getFileCache(file->openFile->node->getFileIdentity());
    if (!cache) {
        testFail("concurrent mapped detach cache was not created");
        goto done;
    }
    clone->cloneMemoryAndProcessForTest(source, false);
    {
        MappedFilePtr sourceMapping =
            source->getMappedFileForRange(MAP_ADDRESS, K_PAGE_SIZE);
        MappedFilePtr cloneMapping =
            clone->getMappedFileForRange(MAP_ADDRESS, K_PAGE_SIZE);
        if (!sourceMapping || !cloneMapping ||
            sourceMapping->lease == cloneMapping->lease) {
            testFail("concurrent mapped detach clone did not create an independent lease");
            goto done;
        }
        sourceLease = sourceMapping->lease;
        cloneLease = cloneMapping->lease;
    }
    expectU32("concurrent mapped detach source initial piece count",
        sourceLease->getPieceCountForTest(), 1);
    expectU32("concurrent mapped detach clone initial piece count",
        cloneLease->getPieceCountForTest(), 1);
    expectU32("concurrent mapped detach initial cache leases",
        cache->getMappingLeaseCountForTest(), 2);
    cache->setTestAfterFinalRetirementPreparationHook([&]() {
        finalRetirementCount.fetch_add(1, std::memory_order_relaxed);
    });
    detachHook = std::make_shared<std::function<void()>>([&]() {
        if (!detachBarrier.arriveAndWait(2, 2000)) {
            barrierTimedOut.store(true, std::memory_order_release);
        }
    });
    sourceLease->setTestBeforePieceRemovalHook(detachHook);
    cloneLease->setTestBeforePieceRemovalHook(detachHook);
    {
        std::atomic<U32> sourceResult{(U32)-K_EINTR};
        std::atomic<U32> cloneResult{(U32)-K_EINTR};
        std::thread sourceDetach([&]() {
            sourceResult.store(source->memory->unmap(MAP_ADDRESS, K_PAGE_SIZE),
                std::memory_order_release);
        });
        std::thread cloneDetach([&]() {
            cloneResult.store(clone->memory->unmap(MAP_ADDRESS, K_PAGE_SIZE),
                std::memory_order_release);
        });
        sourceDetach.join();
        cloneDetach.join();
        sourceLease->setTestBeforePieceRemovalHook(nullptr);
        cloneLease->setTestBeforePieceRemovalHook(nullptr);
        if (barrierTimedOut.load(std::memory_order_acquire)) {
            testFail("concurrent mapped detach did not reach both decrements");
        }
        expectZero("concurrent mapped detach source result",
            sourceResult.load(std::memory_order_acquire));
        expectZero("concurrent mapped detach clone result",
            cloneResult.load(std::memory_order_acquire));
    }
    expectU32("concurrent mapped detach source final piece count",
        sourceLease->getPieceCountForTest(), 0);
    expectU32("concurrent mapped detach clone final piece count",
        cloneLease->getPieceCountForTest(), 0);
    expectU32("concurrent mapped detach final cache lease",
        cache->getMappingLeaseCountForTest(), 0);
    expectU32("concurrent mapped detach final retirement count",
        finalRetirementCount.load(std::memory_order_relaxed), 1);
    {
        U32 hostValue = 0;
        expectU32("concurrent mapped detach host read count",
            file->preadNativeUncached((U8*)&hostValue, VALUE_OFFSET, sizeof(hostValue)),
            sizeof(hostValue));
        expectU32("concurrent mapped detach persisted bytes", hostValue, DIRTY_VALUE);
    }

done:
    if (cache) cache->setTestAfterFinalRetirementPreparationHook(nullptr);
    if (sourceLease) sourceLease->setTestBeforePieceRemovalHook(nullptr);
    if (cloneLease) cloneLease->setTestBeforePieceRemovalHook(nullptr);
    KThread::setCurrentThread(context.thread);
    if (clone) {
        KSystem::eraseProcess(clone->id);
        clone = nullptr;
    }
    if (source) {
        if ((S32)fd >= 0) {
            source->close(fd);
        }
        KSystem::eraseProcess(source->id);
        source = nullptr;
    }
    cleanupRoot(root);
#endif
}

void testConcurrentProcessCleanupRunsOnce() {
#if !defined(BOXEDWINE_MULTI_THREADED)
    return;
#else
    TestContext& context = testContext();
    const BString root = B("tmp/test-concurrent-process-cleanup-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KThread* thread = nullptr;
    KProcessPtr process = createProcessWithMemory(&thread);
    std::atomic<U32> hookCalls{0};
    TestPausePoint firstCleanupPaused;
    TestEvent secondCleanupEntered;

    process->setTestBeforeCleanupProcessHook([&]() {
        if (hookCalls.fetch_add(1, std::memory_order_acq_rel) == 0) {
            firstCleanupPaused.pause();
        } else {
            secondCleanupEntered.signal();
        }
    });

    std::thread firstCleanup([&]() {
        KThread::setCurrentThread(thread);
        process->cleanupProcess();
    });
    if (!firstCleanupPaused.waitUntilReached(2000)) {
        testFail("first process cleanup did not reach the entry hook");
        firstCleanupPaused.release();
        firstCleanup.join();
        process->setTestBeforeCleanupProcessHook(nullptr);
        KThread::setCurrentThread(context.thread);
        KSystem::eraseProcess(process->id);
        cleanupRoot(root);
        return;
    }

    std::thread secondCleanup([&]() {
        KThread::setCurrentThread(thread);
        process->cleanupProcess();
    });
    bool cleanupOverlapped = secondCleanupEntered.wait(250);
    firstCleanupPaused.release();
    firstCleanup.join();
    secondCleanup.join();
    process->setTestBeforeCleanupProcessHook(nullptr);

    if (cleanupOverlapped ||
        hookCalls.load(std::memory_order_acquire) != 1) {
        testFail("concurrent process cleanup entered more than once");
    }

    KThread::setCurrentThread(context.thread);
    KSystem::eraseProcess(process->id);
    process = nullptr;
    cleanupRoot(root);
#endif
}

void testCloneVmFailureDoesNotDestroySourceMemory() {
    TestContext& context = testContext();
    constexpr U32 MAP_ADDRESS = 0x053b0000;
    constexpr U32 SENTINEL = 0x5d7f91b3;
    const BString root = B("tmp/test-clone-vm-failure-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KThread* sourceThread = nullptr;
    KProcessPtr source = createProcessWithMemory(&sourceThread);
    KThread::setCurrentThread(sourceThread);
    if (source->memory->mmap(sourceThread, MAP_ADDRESS, K_PAGE_SIZE,
        K_PROT_READ | K_PROT_WRITE, K_MAP_PRIVATE | K_MAP_ANONYMOUS | K_MAP_FIXED,
        -1, 0) != MAP_ADDRESS) {
        testFail("clone VM failure source map failed");
        goto done;
    }
    source->memory->writed(MAP_ADDRESS, SENTINEL);
    {
        U32 processCount = KSystem::getProcessCount();
        KProcess::setTestFailCloneAfterMappedLeaseRetention(true);
        expectU32("clone VM failure errno",
            source->clone(sourceThread, TEST_CLONE_VM, 0, 0, 0, 0), -K_ENOMEM);
        KProcess::setTestFailCloneAfterMappedLeaseRetention(false);
        expectU32("clone VM failure process count",
            KSystem::getProcessCount(), processCount);
        expectU32("clone VM failure preserved source memory",
            source->memory->readd(MAP_ADDRESS), SENTINEL);
    }

done:
    KProcess::setTestFailCloneAfterMappedLeaseRetention(false);
    KThread::setCurrentThread(context.thread);
    if (source) {
        KSystem::eraseProcess(source->id);
        source = nullptr;
    }
    cleanupRoot(root);
}

void testProcessPublicationIsFinal() {
#if !defined(BOXEDWINE_MULTI_THREADED)
    return;
#else
    TestContext& context = testContext();
    const BString root = B("tmp/test-process-publication-final-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    bool hookCalled = false;
    bool observedEarlyProcess = false;
    bool observedEarlyProcPath = false;
    bool observedEarlyProcList = false;
    KProcess::setTestDuringProcessPublicationHook([&](U32 id) {
        hookCalled = true;
        std::thread observer([&]() {
            observedEarlyProcess = KSystem::getProcess(id) != nullptr;
            observedEarlyProcPath = Fs::getNodeFromLocalPath(
                B(""), B("/proc/") + BString::valueOf(id), false) != nullptr;
            std::vector<std::shared_ptr<FsNode>> children;
            KSystem::procNode->getAllChildren(children);
            for (const std::shared_ptr<FsNode>& child : children) {
                if (child->name == BString::valueOf(id)) {
                    observedEarlyProcList = true;
                    break;
                }
            }
        });
        observer.join();
    });
    KProcessPtr process;
    try {
        process = KProcess::create();
    } catch (...) {
        testFail("process final publication unexpectedly threw");
    }
    KProcess::setTestDuringProcessPublicationHook(nullptr);

    if (!hookCalled) {
        testFail("process final publication hook was not called");
    }
    if (observedEarlyProcess) {
        testFail("process lookup observed child before final publication");
    }
    if (observedEarlyProcPath) {
        testFail("proc path lookup observed child before final publication");
    }
    if (observedEarlyProcList) {
        testFail("proc directory listing observed child before final publication");
    }
    if (!process || KSystem::getProcess(process->id) != process) {
        testFail("process final publication did not publish the completed process");
    }
    if (!process || !Fs::getNodeFromLocalPath(
        B(""), B("/proc/") + BString::valueOf(process->id), false)) {
        testFail("process final publication did not publish the completed proc tree");
    }

    if (process) {
        KSystem::eraseProcess(process->id);
        process = nullptr;
    }

    U32 failedId = 0;
    bool failureHookCalled = false;
    KProcess::setTestDuringProcessPublicationHook([&](U32 id) {
        failedId = id;
        failureHookCalled = true;
        throw std::bad_alloc();
    });
    try {
        KProcess::create();
        testFail("process publication failure injection did not throw");
    } catch (const std::bad_alloc&) {
    } catch (...) {
        testFail("process publication failure injection threw wrong exception");
    }
    KProcess::setTestDuringProcessPublicationHook(nullptr);
    if (!failureHookCalled) {
        testFail("process publication failure hook was not called");
    }
    if (failedId && KSystem::getProcess(failedId)) {
        testFail("failed process publication left a process-table entry");
    }
    if (failedId && Fs::getNodeFromLocalPath(
        B(""), B("/proc/") + BString::valueOf(failedId), false)) {
        testFail("failed process publication left a proc path");
    }
    if (failedId) {
        std::vector<std::shared_ptr<FsNode>> children;
        KSystem::procNode->getAllChildren(children);
        for (const std::shared_ptr<FsNode>& child : children) {
            if (child->name == BString::valueOf(failedId)) {
                testFail("failed process publication left a proc directory entry");
                break;
            }
        }
    }

    KThread::setCurrentThread(context.thread);
    if (process) {
        KSystem::eraseProcess(process->id);
        process = nullptr;
    }
    cleanupRoot(root);
#endif
}

void testChildrenVisibilityMutexBindsOnce() {
#if !defined(BOXEDWINE_MULTI_THREADED)
    return;
#else
    const BString root = B("tmp/test-children-visibility-binding-root");
    cleanupRoot(root);
    initTestFileSystem(root);
    std::shared_ptr<FsNode> fsRoot =
        Fs::getNodeFromLocalPath(B(""), B("/"), false);
    std::shared_ptr<FsNode> node = Fs::createFileNode(
        B("/visibility"), B(""), B(""), true, fsRoot);
    std::shared_ptr<FsNode> child = Fs::createFileNode(
        B("/visibility/child"), B(""), B(""), false, node);
    BOXEDWINE_MUTEX firstMutex;
    BOXEDWINE_MUTEX differentMutex;
    std::atomic<bool> start{false};
    std::atomic<bool> bindFailed{false};

    std::thread binder([&]() {
        while (!start.load(std::memory_order_acquire)) {
            std::this_thread::yield();
        }
        if (!node->trySetChildrenVisibilityMutexForTest(&firstMutex)) {
            bindFailed.store(true, std::memory_order_release);
        }
    });
    std::thread lookup([&]() {
        while (!start.load(std::memory_order_acquire)) {
            std::this_thread::yield();
        }
        for (U32 i = 0; i < 1000; ++i) {
            node->getChildByName(B("child"));
            node->getChildByNameIgnoreCase(B("CHILD"));
        }
    });
    std::thread listAndCount([&]() {
        while (!start.load(std::memory_order_acquire)) {
            std::this_thread::yield();
        }
        for (U32 i = 0; i < 1000; ++i) {
            std::vector<std::shared_ptr<FsNode>> children;
            node->getAllChildren(children);
            node->getChildCount();
        }
    });
    std::thread writer([&]() {
        while (!start.load(std::memory_order_acquire)) {
            std::this_thread::yield();
        }
        for (U32 i = 0; i < 1000; ++i) {
            node->addChild(child);
            node->removeChildByName(B("child"));
        }
    });
    start.store(true, std::memory_order_release);
    binder.join();
    lookup.join();
    listAndCount.join();
    writer.join();

    if (bindFailed.load(std::memory_order_acquire) ||
        node->getChildrenVisibilityMutexForTest() != &firstMutex) {
        testFail("children visibility mutex first binding was not published");
    }
    if (!node->trySetChildrenVisibilityMutexForTest(&firstMutex)) {
        testFail("children visibility mutex rejected identical rebinding");
    }
    if (node->trySetChildrenVisibilityMutexForTest(&differentMutex) ||
        node->getChildrenVisibilityMutexForTest() != &firstMutex) {
        testFail("children visibility mutex allowed runtime switching");
    }
    cleanupRoot(root);
#endif
}

void testWindowsNoThrowCodeWriteFlushesInstructionCache() {
#if !defined(BOXEDWINE_MSVC)
    return;
#else
    U8* code = Platform::alloc64kBlock(1, true);
    NoThrowCodeWriteTestContext context{code, 0x12345678};
    Platform::resetTestInstructionCacheClearCount();
    Platform::writeCodeToMemory(code, sizeof(context.value),
        writeNoThrowCodeForTest, &context);
    expectU32("Windows no-throw code write value",
        *reinterpret_cast<U32*>(code), context.value);
    expectU32("Windows no-throw code write instruction-cache clear count",
        Platform::getTestInstructionCacheClearCount(), 1);
    Platform::releaseNativeMemory(code, 64 * 1024);
#endif
}

void testMappedRecordAllocationFailureContainment() {
    TestContext& context = testContext();
    constexpr U32 MAP_ADDRESS = 0x05200000;
    constexpr U32 VALUE_OFFSET = 0x180;
    constexpr U32 MAPPED_VALUE = 0x4a5b6c7d;
    const BString path = B("/tmp/mapped-record-allocation-failure");
    const BString replacementPath = B("/tmp/mapped-record-allocation-replacement");
    const BString root = B("tmp/test-mapped-record-allocation-failure-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KThread* thread = nullptr;
    KProcessPtr process = createProcessWithMemory(&thread);
    U32 fd = process->open(path, K_O_CREAT | K_O_TRUNC | K_O_RDWR, 0666);
    U32 replacementFd = process->open(replacementPath, K_O_CREAT | K_O_TRUNC | K_O_RDWR, 0666);
    MappedFilePtr before;
    std::shared_ptr<MappedFileCache> oldCache;
    U32 beforeFlags = 0;

    if ((S32)fd < 0 || (S32)replacementFd < 0) {
        testFail("mapped record allocation open failed fd=%d replacement=%d",
            (S32)fd, (S32)replacementFd);
        goto done;
    }
    expectZero("mapped record allocation truncate", process->ftruncate64(fd, K_PAGE_SIZE * 3));
    expectZero("mapped record allocation replacement truncate",
        process->ftruncate64(replacementFd, K_PAGE_SIZE));
    KThread::setCurrentThread(thread);

    process->memory->setTestFailMappedFileRecordAllocation(true);
    expectU32("mapped record mmap allocation failure result",
        process->memory->mmap(thread, MAP_ADDRESS, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE,
            K_MAP_SHARED | K_MAP_FIXED, fd, 0), -K_ENOMEM);
    process->memory->setTestFailMappedFileRecordAllocation(false);
    expectU32("mapped record mmap allocation failure left page",
        process->memory->getPageFlags(MAP_ADDRESS >> K_PAGE_SHIFT), 0);
    if (process->getMappedFileForRange(MAP_ADDRESS, K_PAGE_SIZE)) {
        testFail("mapped record mmap allocation failure left a record");
        process->memory->unmap(MAP_ADDRESS, K_PAGE_SIZE);
    }

    if (process->memory->mmap(thread, MAP_ADDRESS, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE,
        K_MAP_SHARED | K_MAP_FIXED, fd, 0) != MAP_ADDRESS) {
        testFail("mapped record occupied replacement initial map failed");
        goto done;
    }
    process->memory->writed(MAP_ADDRESS + VALUE_OFFSET, MAPPED_VALUE);
    before = process->getMappedFileForRange(MAP_ADDRESS, K_PAGE_SIZE);
    if (!before) {
        testFail("mapped record occupied replacement initial record missing");
        goto done;
    }
    oldCache = before->systemCacheEntry;
    beforeFlags = process->memory->getPageFlags(MAP_ADDRESS >> K_PAGE_SHIFT);
    expectU32("mapped record occupied replacement initial piece count",
        before->lease->getPieceCountForTest(), 1);
    expectU32("mapped record occupied replacement initial cache count",
        oldCache->getMappingLeaseCountForTest(), 1);

    process->memory->setTestFailMappedFileRecordAllocation(true);
    expectU32("mapped record occupied replacement allocation failure result",
        process->memory->mmap(thread, MAP_ADDRESS, K_PAGE_SIZE,
            K_PROT_READ | K_PROT_WRITE, K_MAP_SHARED | K_MAP_FIXED,
            replacementFd, 0), -K_ENOMEM);
    process->memory->setTestFailMappedFileRecordAllocation(false);
    expectU32("mapped record occupied replacement preserved flags",
        process->memory->getPageFlags(MAP_ADDRESS >> K_PAGE_SHIFT), beforeFlags);
    {
        MappedFilePtr after = process->getMappedFileForRange(MAP_ADDRESS, K_PAGE_SIZE);
        if (!after || after->key != before->key || after->lease != before->lease) {
            testFail("mapped record occupied replacement changed the original record");
        }
    }
    expectU32("mapped record occupied replacement preserved piece count",
        before->lease->getPieceCountForTest(), 1);
    expectU32("mapped record occupied replacement preserved cache count",
        oldCache->getMappingLeaseCountForTest(), 1);
    if (process->memory->getPageFlags(MAP_ADDRESS >> K_PAGE_SHIFT) & PAGE_MAPPED) {
        expectU32("mapped record occupied replacement preserved bytes",
            process->memory->readd(MAP_ADDRESS + VALUE_OFFSET), MAPPED_VALUE);
    } else {
        testFail("mapped record occupied replacement removed page bytes");
    }
    expectZero("mapped record occupied replacement cleanup",
        process->memory->unmap(MAP_ADDRESS, K_PAGE_SIZE));

    if (process->memory->mmap(thread, MAP_ADDRESS, K_PAGE_SIZE * 3, K_PROT_READ | K_PROT_WRITE,
        K_MAP_SHARED | K_MAP_FIXED, fd, 0) != MAP_ADDRESS) {
        testFail("mapped record split allocation map failed");
        goto done;
    }
    before = process->getMappedFileForRange(MAP_ADDRESS, K_PAGE_SIZE * 3);
    if (!before) {
        testFail("mapped record split allocation initial record missing");
        goto done;
    }
    process->memory->setTestFailMappedFileRecordAllocation(true);
    expectU32("mapped record split allocation failure result",
        process->memory->unmap(MAP_ADDRESS + K_PAGE_SIZE, K_PAGE_SIZE), -K_ENOMEM);
    process->memory->setTestFailMappedFileRecordAllocation(false);
    for (U32 i = 0; i < 3; ++i) {
        if (!(process->memory->getPageFlags((MAP_ADDRESS >> K_PAGE_SHIFT) + i) & PAGE_MAPPED)) {
            testFail("mapped record split allocation failure removed page %u", i);
        }
    }
    {
        MappedFilePtr after = process->getMappedFileForRange(MAP_ADDRESS, K_PAGE_SIZE * 3);
        if (!after || after->key != before->key || after->lease != before->lease) {
            testFail("mapped record split allocation failure changed the original record");
        }
        expectU32("mapped record split allocation failure piece count",
            before->lease->getPieceCountForTest(), 1);
    }

done:
    if (process) process->memory->setTestFailMappedFileRecordAllocation(false);
    KThread::setCurrentThread(context.thread);
    if (process) {
        if ((S32)replacementFd >= 0) process->close(replacementFd);
        if ((S32)fd >= 0) process->close(fd);
        KSystem::eraseProcess(process->id);
        process = nullptr;
    }
    cleanupRoot(root);
}

void testBHashTableRehashFailurePreservesEntries() {
    static_assert(!noexcept(BHashTable<U32, BHashConstructorThrowValue>(1)),
        "capacity construction allocates and must be allowed to throw");
    using NoThrowTable = BHashTable<U32, U32>;
    static_assert(noexcept(NoThrowTable()));
    static_assert(noexcept(NoThrowTable(std::declval<NoThrowTable&&>())));
    static_assert(noexcept(swap(
        std::declval<NoThrowTable&>(), std::declval<NoThrowTable&>())));
    static_assert(NoThrowTable::testSlotMoveIsNoexcept());
    static_assert(NoThrowTable::testSlotSwapIsNoexcept());
    using ThrowingSlotTable = BHashTable<U32, BHashThrowingMoveValue>;
    static_assert(!ThrowingSlotTable::testSlotMoveIsNoexcept());
    static_assert(!ThrowingSlotTable::testSlotSwapIsNoexcept());
    // Table moves and swaps transfer only the vector allocation and remain
    // non-throwing even when moving an individual slot can throw.
    static_assert(noexcept(
        ThrowingSlotTable(std::declval<ThrowingSlotTable&&>())));
    static_assert(noexcept(swap(
        std::declval<ThrowingSlotTable&>(), std::declval<ThrowingSlotTable&>())));
    if (!NoThrowTable::testSlotMoveAndSwap()) {
        testFail("bhash slot default/move/swap state transitions");
    }

    bool lengthFailed = false;
    try {
        NoThrowTable impossible(std::numeric_limits<size_t>::max());
    } catch (const std::length_error&) {
        lengthFailed = true;
    } catch (...) {
        testFail("bhash oversized capacity threw an unexpected exception");
    }
    if (!lengthFailed) {
        testFail("bhash oversized capacity was not rejected");
    }

    expectU64("bhash empty organic growth starts at eight slots",
        NoThrowTable::testCheckedGrowthSize(0), 8);
    expectU64("bhash organic growth doubles its current slots",
        NoThrowTable::testCheckedGrowthSize(8), 16);
    bool organicGrowthFailed = false;
    try {
        NoThrowTable::testCheckedGrowthSize(
            std::numeric_limits<size_t>::max() / 2 + 1);
    } catch (const std::length_error&) {
        organicGrowthFailed = true;
    } catch (...) {
        testFail("bhash organic growth overflow threw an unexpected exception");
    }
    if (!organicGrowthFailed) {
        testFail("bhash organic growth overflow was not rejected");
    }

    bool constructionFailed = false;
    BHashConstructorThrowValue::failConstruction = true;
    try {
        BHashTable<U32, BHashConstructorThrowValue> throwingTable(1);
    } catch (const std::bad_alloc&) {
        constructionFailed = true;
    } catch (...) {
        BHashConstructorThrowValue::failConstruction = false;
        testFail("bhash construction threw an unexpected exception");
        return;
    }
    BHashConstructorThrowValue::failConstruction = false;
    if (!constructionFailed) {
        testFail("bhash construction failure was not propagated");
    }

    BHashTable<U32, RehashThrowValue> table;
    constexpr U32 ENTRY_COUNT = 6;

    for (U32 i = 0; i < ENTRY_COUNT; ++i) {
        table.set(i, RehashThrowValue(0x100 + i));
    }
    expectU32("bhash rehash initial size", (U32)table.size(), ENTRY_COUNT);

    bool allocationFailed = false;
    RehashThrowValue::failTransfer = true;
    try {
        table.set(ENTRY_COUNT, RehashThrowValue(0x200));
    } catch (const std::bad_alloc&) {
        allocationFailed = true;
    } catch (...) {
        RehashThrowValue::failTransfer = false;
        testFail("bhash rehash threw an unexpected exception");
        return;
    }
    RehashThrowValue::failTransfer = false;

    if (!allocationFailed) {
        testFail("bhash rehash injection did not throw");
    }
    expectU32("bhash rehash preserved size", (U32)table.size(), ENTRY_COUNT);
    for (U32 i = 0; i < ENTRY_COUNT; ++i) {
        RehashThrowValue value(0);
        if (!table.get(i, value)) {
            testFail("bhash rehash lost key %u", i);
        } else {
            expectU32("bhash rehash preserved value", value.value, 0x100 + i);
        }
    }
}

void testMappedFilePageLoadRetriesAfterMutation() {
#if !defined(BOXEDWINE_MULTI_THREADED)
    return;
#else
    TestContext& context = testContext();
    constexpr U32 MAP_ADDRESS = 0x03600000;
    constexpr U32 FILE_OFFSET = 0x300;
    constexpr U32 ORIGINAL_VALUE = 0x10203040;
    constexpr U32 UPDATED_VALUE = 0x50607080;
    const BString path = B("/tmp/mapped-page-load-mutation");
    const BString root = B("tmp/test-mapped-page-load-mutation-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KThread* thread = nullptr;
    KProcessPtr process = createProcessWithMemory(&thread);
    U32 fd = process->open(path, K_O_CREAT | K_O_TRUNC | K_O_RDWR, 0666);
    std::shared_ptr<KFile> file;
    std::shared_ptr<MappedFileCache> cache;
    RamPage loaded;
    std::thread loader;
    std::atomic<U32> hookCalls(0);
    TestPausePoint pageReadPause;

    if ((S32)fd < 0) {
        testFail("mapped page-load mutation open failed fd=%d", (S32)fd);
        goto done;
    }
    expectZero("mapped page-load mutation initial truncate", process->ftruncate64(fd, K_PAGE_SIZE));
    file = std::dynamic_pointer_cast<KFile>(process->getFileDescriptor(fd)->kobject);
    {
        U32 value = ORIGINAL_VALUE;
        expectU32("mapped page-load original write count",
            file->pwriteNative((U8*)&value, FILE_OFFSET, sizeof(value)), sizeof(value));
    }

    KThread::setCurrentThread(thread);
    if (process->memory->mmap(thread, MAP_ADDRESS, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE,
        K_MAP_SHARED | K_MAP_FIXED, fd, 0) != MAP_ADDRESS) {
        testFail("mapped page-load mutation map failed");
        goto done;
    }
    cache = KSystem::getFileCache(file->openFile->node->getFileIdentity());
    if (!cache) {
        testFail("mapped page-load mutation cache was not created");
        goto done;
    }
    cache->setTestAfterPageReadHook([&]() {
        if (hookCalls.fetch_add(1, std::memory_order_acq_rel) == 0) {
            pageReadPause.pause();
        }
    });

    loader = std::thread([&]() { loaded = cache->getOrCreatePage(0, true); });
    if (!pageReadPause.waitUntilReached(2000)) {
        testFail("mapped page loader did not reach post-read pause");
        pageReadPause.release();
        goto done;
    }
    {
        U32 value = UPDATED_VALUE;
        expectU32("mapped page-load concurrent write count",
            file->pwriteNative((U8*)&value, FILE_OFFSET, sizeof(value)), sizeof(value));
    }
    pageReadPause.release();
    loader.join();
    cache->setTestAfterPageReadHook(nullptr);
    if (!loaded.value) {
        testFail("mapped page loader returned an empty page");
        goto done;
    }
    {
        U32 loadedValue = 0;
        memcpy(&loadedValue, ramPageGet(loaded) + FILE_OFFSET, sizeof(loadedValue));
        expectU32("mapped page loader retried stale backing read", loadedValue, UPDATED_VALUE);
    }
done:
    pageReadPause.release();
    if (loader.joinable()) loader.join();
    if (cache) cache->setTestAfterPageReadHook(nullptr);
    if (loaded.value) ramPageRelease(loaded);
    KThread::setCurrentThread(context.thread);
    if (process) {
        if ((S32)fd >= 0) process->close(fd);
        KSystem::eraseProcess(process->id);
        process = nullptr;
    }
    cleanupRoot(root);
#endif
}

void testMmapCacheAcquireDoesNotHoldMemoryLock() {
#if !defined(BOXEDWINE_MULTI_THREADED)
    return;
#else
    TestContext& context = testContext();
    constexpr U32 MAP_ADDRESS = 0x03700000;
    constexpr U32 BUFFER_ADDRESS = 0x03710000;
    const BString path = B("/tmp/mmap-cache-lock-order");
    const BString root = B("tmp/test-mmap-cache-lock-order-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KThread* mapperThread = nullptr;
    KProcessPtr process = createProcessWithMemory(&mapperThread);
    KThread* writerThread = process->createThread();
    U32 fd = process->open(path, K_O_CREAT | K_O_TRUNC | K_O_RDWR, 0666);
    std::shared_ptr<FsFileIdentity> identity;
    std::thread writer;
    std::thread mapper;
    TestEvent writerHasFileLocks;
    TestEvent mapperReachedCacheAcquire;
    std::atomic<bool> writerTimedOut(false);
    std::atomic<bool> memoryLockWasAvailable(false);
    std::atomic<U32> writerResult((U32)-K_EIO);
    std::atomic<U32> mapperResult((U32)-K_EIO);

    if ((S32)fd < 0) {
        testFail("mmap cache lock-order open failed fd=%d", (S32)fd);
        goto done;
    }
    expectZero("mmap cache lock-order truncate", process->ftruncate64(fd, K_PAGE_SIZE));
    KThread::setCurrentThread(mapperThread);
    if (process->memory->mmap(mapperThread, BUFFER_ADDRESS, K_PAGE_SIZE,
        K_PROT_READ | K_PROT_WRITE,
        K_MAP_PRIVATE | K_MAP_ANONYMOUS | K_MAP_FIXED, -1, 0) != BUFFER_ADDRESS) {
        testFail("mmap cache lock-order buffer map failed");
        goto done;
    }
    process->memory->writed(BUFFER_ADDRESS, 0x11223344);

    identity = std::dynamic_pointer_cast<KFile>(
        process->getFileDescriptor(fd)->kobject)->openFile->node->getFileIdentity();
    identity->testBeforeGuestMemoryAccess = [&]() {
        writerHasFileLocks.signal();
        if (!mapperReachedCacheAcquire.wait(2000)) {
            writerTimedOut.store(true, std::memory_order_release);
        }
        std::unique_lock<std::recursive_mutex> probe(process->memory->mutex, std::try_to_lock);
        memoryLockWasAvailable.store(probe.owns_lock(), std::memory_order_release);
        // Abort the synthetic write so the descriptor locks are released and
        // the mapper can always finish, even when this test exposes the old
        // inverted order.
        return false;
    };
    identity->testBeforeMappedCacheFileLock = [&]() {
        mapperReachedCacheAcquire.signal();
    };

    writer = std::thread([&]() {
        KThread::setCurrentThread(writerThread);
        writerResult.store(process->write(writerThread, fd, BUFFER_ADDRESS, sizeof(U32)),
            std::memory_order_release);
    });
    if (!writerHasFileLocks.wait(2000)) {
        testFail("mmap cache lock-order writer did not acquire file locks");
        mapperReachedCacheAcquire.signal();
    }
    mapper = std::thread([&]() {
        KThread::setCurrentThread(mapperThread);
        mapperResult.store(process->memory->mmap(mapperThread, MAP_ADDRESS, K_PAGE_SIZE,
            K_PROT_READ, K_MAP_PRIVATE | K_MAP_FIXED, fd, 0), std::memory_order_release);
    });
    writer.join();
    mapper.join();

    if (writerTimedOut.load(std::memory_order_acquire)) {
        testFail("mmap cache lock-order writer timed out waiting for mapper");
    }
    if (!memoryLockWasAvailable.load(std::memory_order_acquire)) {
        testFail("mmap cache acquisition held the guest memory lock while waiting for file locks");
    }
    expectU32("mmap cache lock-order synthetic writer result",
        writerResult.load(std::memory_order_acquire), -K_EINTR);
    expectU32("mmap cache lock-order mapping result",
        mapperResult.load(std::memory_order_acquire), MAP_ADDRESS);

done:
    if (identity) {
        identity->testBeforeGuestMemoryAccess = nullptr;
        identity->testBeforeMappedCacheFileLock = nullptr;
    }
    mapperReachedCacheAcquire.signal();
    if (writer.joinable()) writer.join();
    if (mapper.joinable()) mapper.join();
    KThread::setCurrentThread(context.thread);
    if (process) {
        if ((S32)fd >= 0) process->close(fd);
        KSystem::eraseProcess(process->id);
        process = nullptr;
    }
    cleanupRoot(root);
#endif
}

void testExecutableFixedReplacementPreparationFailurePreservesState() {
#if defined(BOXEDWINE_JIT)
    TestContext& context = testContext();
    constexpr U32 MAP_ADDRESS = 0x03800000;
    constexpr U32 MAPPING_LENGTH = K_PAGE_SIZE * 3;
    constexpr U32 CODE_FILE_OFFSET = K_PAGE_SIZE;
    constexpr U32 CODE_ADDRESS = MAP_ADDRESS + CODE_FILE_OFFSET;
    constexpr U32 REPLACEMENT_ADDRESS = CODE_ADDRESS;
    constexpr U32 CODE_VALUE = 0x44332211;
    constexpr U32 PEER_OFFSET = 0x20;
    constexpr U32 PEER_FILE_OFFSET = CODE_FILE_OFFSET + PEER_OFFSET;
    constexpr U32 PEER_ADDRESS = CODE_ADDRESS + PEER_OFFSET;
    constexpr U32 PEER_CODE_VALUE = 0x88776655;
    const BString firstPath = B("/tmp/executable-fixed-preparation-first");
    const BString secondPath = B("/tmp/executable-fixed-preparation-second");
    const BString root = B("tmp/test-executable-fixed-preparation-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KThread* thread = nullptr;
    KProcessPtr process = createProcessWithMemory(&thread);
    CPU* cpu = thread->cpu;
    U32 firstFd = process->open(firstPath, K_O_CREAT | K_O_TRUNC | K_O_RDWR, 0666);
    U32 secondFd = process->open(secondPath, K_O_CREAT | K_O_TRUNC | K_O_RDWR, 0666);
    std::shared_ptr<KFile> firstFile;
    std::shared_ptr<KFile> secondFile;
    std::shared_ptr<MappedFileCache> sourceCache;
    std::shared_ptr<MappedFileCache> replacementCache;
    MappedFilePtr originalMapping;
    DecodedOp* originalOp = nullptr;
    DecodedOp* originalPeerOp = nullptr;
    DecodedOp* originalBlockStart = nullptr;
    DecodedOp* originalPeerBlockStart = nullptr;
    void* originalJitCode = nullptr;
    void* originalPeerJitCode = nullptr;
    U32 originalOpFlags = 0;
    U32 originalPeerOpFlags = 0;
    U32 originalLeftPageFlags = 0;
    U32 originalMiddlePageFlags = 0;
    U32 originalRightPageFlags = 0;
    U32 originalMappedRecordCount = 0;
    U32 originalSourceLeaseCount = 0;
    U32 originalReplacementLeaseCount = 0;
    U32 originalSourcePieceCount = 0;
    U32 originalMappingAddress = 0;
    U64 originalMappingLength = 0;
    U64 originalMappingOffset = 0;
    U32 originalMappingKey = 0;
#ifdef BOXEDWINE_WASM_JIT
#ifdef BOXEDWINE_MULTI_THREADED
    WasmJitMtBrokerModuleRef originalBrokerRef;
    WasmJitMtBrokerModuleRef originalPeerBrokerRef;
    WasmJitMtRetirementStateSnapshot originalRetirementState;
    bool originalSlotMetadata = false;
    bool originalPeerSlotMetadata = false;
    U32 originalGroupOwner = 0;
    U32 originalRuntimeGroupCount = 0;
    U32 originalRuntimeModuleCount = 0;
#else
    U32 originalPendingCount = 0;
    U32 originalSealedCount = 0;
    U32 originalGroupOwner = 0;
    U32 originalPeerGroupOwner = 0;
    U32 originalRuntimeGroupCount = 0;
    U32 originalRuntimeModuleCount = 0;
    U32 originalRuntimeGroupReleaseCount = 0;
    bool originalCompilationPaused = false;
#endif
#endif

    if ((S32)firstFd < 0 || (S32)secondFd < 0) {
        testFail("executable fixed preparation open failed first=%d second=%d",
            (S32)firstFd, (S32)secondFd);
        goto done;
    }
    expectZero("executable fixed preparation first truncate",
        process->ftruncate64(firstFd, MAPPING_LENGTH));
    expectZero("executable fixed preparation second truncate",
        process->ftruncate64(secondFd, K_PAGE_SIZE));
    firstFile = std::dynamic_pointer_cast<KFile>(
        process->getFileDescriptor(firstFd)->kobject);
    secondFile = std::dynamic_pointer_cast<KFile>(
        process->getFileDescriptor(secondFd)->kobject);
    replacementCache = secondFile->getOrCreateMappedFileCacheForTest(
        secondPath, false);
    if (!replacementCache) {
        testFail("executable fixed preparation replacement cache setup failed");
        goto done;
    }
    {
        const U8 firstCode[] = {
            0xb8, (U8)CODE_VALUE, (U8)(CODE_VALUE >> 8),
            (U8)(CODE_VALUE >> 16), (U8)(CODE_VALUE >> 24), 0xc3
        };
        const U8 firstPeerCode[] = {
            0xb9, (U8)PEER_CODE_VALUE, (U8)(PEER_CODE_VALUE >> 8),
            (U8)(PEER_CODE_VALUE >> 16), (U8)(PEER_CODE_VALUE >> 24), 0xc3
        };
        const U8 secondCode[] = {0x31, 0xc0, 0xc3};
        expectU32("executable fixed preparation first code write",
            firstFile->pwriteNative((U8*)firstCode, CODE_FILE_OFFSET,
                sizeof(firstCode)), sizeof(firstCode));
        expectU32("executable fixed preparation peer code write",
            firstFile->pwriteNative((U8*)firstPeerCode, PEER_FILE_OFFSET,
                sizeof(firstPeerCode)), sizeof(firstPeerCode));
        expectU32("executable fixed preparation second code write",
            secondFile->pwriteNative((U8*)secondCode, 0, sizeof(secondCode)), sizeof(secondCode));
    }

    KThread::setCurrentThread(thread);
    process->memory->clearOpCache();
    if (process->memory->mmap(thread, MAP_ADDRESS, MAPPING_LENGTH,
        K_PROT_READ | K_PROT_EXEC, K_MAP_PRIVATE | K_MAP_FIXED, firstFd, 0) != MAP_ADDRESS) {
        testFail("executable fixed preparation first map failed");
        goto done;
    }
    cpu->big = 1;
    cpu->seg[CS].address = 0;
    cpu->eip.u32 = CODE_ADDRESS;
    cpu->nextOp = nullptr;
#ifdef BOXEDWINE_WASM_JIT
    {
        WasmJitBatchLimits limits;
        limits.maxBlocks = 2;
        limits.maxBatchBytes = 1024 * 1024;
        limits.urgentPendingHits = 8;
        limits.maxProcessOpenBytes = 4 * 1024 * 1024;
#ifdef BOXEDWINE_MULTI_THREADED
        wasmJitTestResetMtRuntimeBatching();
        wasmJitTestSetMtBatchLimits(limits);
        wasmJitTestEnableMtRuntimeBatching(true);
#else
        wasmJitTestResetRuntimeBatching();
        wasmJitTestSetBatchLimits(limits);
        wasmJitTestEnableRuntimeBatching(true);
#endif
    }
#endif
    originalOp = cpu->getOp(CODE_ADDRESS, 0);
    startNewJIT(cpu, CODE_ADDRESS, originalOp);
#ifdef BOXEDWINE_WASM_JIT
    if (!(originalOp->flags2 & OP_FLAG2_WASM_JIT_PENDING) ||
            originalOp->pfnJitCode) {
        testFail("executable fixed preparation first grouped block did not remain pending");
        goto done;
    }
    originalPeerOp = cpu->getOp(PEER_ADDRESS, 0);
    startNewJIT(cpu, PEER_ADDRESS, originalPeerOp);
#else
    originalPeerOp = cpu->getOp(PEER_ADDRESS, 0);
    startNewJIT(cpu, PEER_ADDRESS, originalPeerOp);
#endif
    if (!originalOp || !originalPeerOp ||
        !originalOp->blockStart || !originalPeerOp->blockStart ||
        !originalOp->pfnJitCode || !originalPeerOp->pfnJitCode ||
        !(originalOp->flags & OP_FLAG_JIT)) {
        testFail("executable fixed preparation did not compile both original file blocks");
        goto done;
    }
    originalMapping =
        process->getMappedFileForRange(MAP_ADDRESS, MAPPING_LENGTH);
    if (!originalMapping) {
        testFail("executable fixed preparation original mapping record missing");
        goto done;
    }
    if (originalMapping->address != MAP_ADDRESS ||
            originalMapping->len != MAPPING_LENGTH ||
            originalMapping->offset != 0) {
        testFail("executable fixed preparation setup was not one three-page mapping");
    }
    originalBlockStart = originalOp->blockStart;
    originalPeerBlockStart = originalPeerOp->blockStart;
    originalJitCode = originalOp->pfnJitCode;
    originalPeerJitCode = originalPeerOp->pfnJitCode;
    originalOpFlags = originalOp->flags;
    originalPeerOpFlags = originalPeerOp->flags;
    originalLeftPageFlags =
        process->memory->getPageFlags(MAP_ADDRESS >> K_PAGE_SHIFT);
    originalMiddlePageFlags =
        process->memory->getPageFlags(REPLACEMENT_ADDRESS >> K_PAGE_SHIFT);
    originalRightPageFlags = process->memory->getPageFlags(
        (MAP_ADDRESS + K_PAGE_SIZE * 2) >> K_PAGE_SHIFT);
    originalMappedRecordCount = process->getMappedFileCountForTest();
    sourceCache = originalMapping->systemCacheEntry;
    originalSourceLeaseCount = sourceCache->getMappingLeaseCountForTest();
    originalReplacementLeaseCount =
        replacementCache->getMappingLeaseCountForTest();
    originalSourcePieceCount = originalMapping->lease->getPieceCountForTest();
    originalMappingAddress = originalMapping->address;
    originalMappingLength = originalMapping->len;
    originalMappingOffset = originalMapping->offset;
    originalMappingKey = originalMapping->key;
    expectU32("executable fixed preparation setup mapped record count",
        originalMappedRecordCount, 1);
    expectU32("executable fixed preparation setup source lease pieces",
        originalSourcePieceCount, 1);
#ifdef BOXEDWINE_WASM_JIT
#ifdef BOXEDWINE_MULTI_THREADED
    originalBrokerRef = wasmJitTestGetMtBrokerSlotRef(
        (int)(uintptr_t)originalJitCode);
    originalPeerBrokerRef = wasmJitTestGetMtBrokerSlotRef(
        (int)(uintptr_t)originalPeerJitCode);
    originalSlotMetadata = wasmJitTestHasMtSlotMetadata(
        (int)(uintptr_t)originalJitCode);
    originalPeerSlotMetadata = wasmJitTestHasMtSlotMetadata(
        (int)(uintptr_t)originalPeerJitCode);
    originalGroupOwner = wasmJitTestGetMtGroupIndexForSlot(
        (int)(uintptr_t)originalJitCode);
    originalRetirementState = wasmJitTestGetMtRetirementState(cpu);
    originalRuntimeGroupCount = wasmJitTestMtRuntimeGroupCount();
    originalRuntimeModuleCount = wasmJitTestMtRuntimeModuleCount();
    if (!originalGroupOwner ||
            originalGroupOwner != wasmJitTestGetMtGroupIndexForSlot(
                (int)(uintptr_t)originalPeerJitCode) ||
            !originalBrokerRef.moduleId ||
            originalBrokerRef.moduleId != originalPeerBrokerRef.moduleId ||
            originalBrokerRef.memoryId != originalPeerBrokerRef.memoryId ||
            originalBrokerRef.memoryIncarnation !=
                originalPeerBrokerRef.memoryIncarnation) {
        testFail("MT WASM fixed preparation setup did not publish one two-block owner");
        goto done;
    }
#else
    originalPendingCount = wasmJitTestPendingCount();
    originalSealedCount = wasmJitTestSealedCount();
    originalGroupOwner = wasmJitTestRuntimeGroupIdForSlot(
        (int)(uintptr_t)originalJitCode);
    originalPeerGroupOwner = wasmJitTestRuntimeGroupIdForSlot(
        (int)(uintptr_t)originalPeerJitCode);
    originalRuntimeGroupCount = wasmJitTestRuntimeGroupCount();
    originalRuntimeModuleCount = wasmJitTestRuntimeModuleCount();
    originalRuntimeGroupReleaseCount = wasmJitTestRuntimeGroupReleaseCount();
    originalCompilationPaused = wasmJitCompilationPaused();
    if (!originalGroupOwner || originalGroupOwner != originalPeerGroupOwner) {
        testFail("WASM fixed preparation setup did not publish one two-block group");
        goto done;
    }
#endif
#endif

#ifdef BOXEDWINE_WASM_JIT
    wasmJitTestSetFailInvalidationPreparation(true);
#else
    process->memory->setTestFailCodeInvalidationPreparation(true);
#endif
    {
        U32 result;
        try {
            result = process->memory->mmap(thread, REPLACEMENT_ADDRESS,
                K_PAGE_SIZE,
                K_PROT_READ | K_PROT_EXEC, K_MAP_PRIVATE | K_MAP_FIXED, secondFd, 0);
        } catch (const std::bad_alloc&) {
            result = -K_ENOMEM;
        }
        expectU32("executable fixed preparation failure result", result, -K_ENOMEM);
    }
#ifdef BOXEDWINE_WASM_JIT
    wasmJitTestSetFailInvalidationPreparation(false);
#else
    process->memory->setTestFailCodeInvalidationPreparation(false);
#endif

    {
        MappedFilePtr afterFailure =
            process->getMappedFileForRange(MAP_ADDRESS, MAPPING_LENGTH);
        if (!afterFailure ||
            afterFailure->address != originalMappingAddress ||
            afterFailure->len != originalMappingLength ||
            afterFailure->offset != originalMappingOffset ||
            afterFailure->key != originalMappingKey ||
            afterFailure->lease != originalMapping->lease ||
            afterFailure->systemCacheEntry != originalMapping->systemCacheEntry) {
            testFail("executable fixed preparation failure changed the mapping record");
        }
        MappedFilePtr left =
            process->getMappedFileForRange(MAP_ADDRESS, K_PAGE_SIZE);
        MappedFilePtr middle = process->getMappedFileForRange(
            REPLACEMENT_ADDRESS, K_PAGE_SIZE);
        MappedFilePtr right = process->getMappedFileForRange(
            MAP_ADDRESS + K_PAGE_SIZE * 2, K_PAGE_SIZE);
        auto isOriginalWholeMapping = [&](const MappedFilePtr& mapping) {
            return mapping &&
                mapping->address == originalMappingAddress &&
                mapping->len == originalMappingLength &&
                mapping->offset == originalMappingOffset &&
                mapping->key == originalMappingKey &&
                mapping->lease == originalMapping->lease &&
                mapping->systemCacheEntry ==
                    originalMapping->systemCacheEntry;
        };
        if (!isOriginalWholeMapping(left) ||
                !isOriginalWholeMapping(middle) ||
                !isOriginalWholeMapping(right)) {
            testFail("executable fixed preparation failure split the source mapping");
        }
    }
    expectU32("executable fixed preparation failure preserved left page flags",
        process->memory->getPageFlags(MAP_ADDRESS >> K_PAGE_SHIFT),
        originalLeftPageFlags);
    expectU32("executable fixed preparation failure preserved middle page flags",
        process->memory->getPageFlags(REPLACEMENT_ADDRESS >> K_PAGE_SHIFT),
        originalMiddlePageFlags);
    expectU32("executable fixed preparation failure preserved right page flags",
        process->memory->getPageFlags(
            (MAP_ADDRESS + K_PAGE_SIZE * 2) >> K_PAGE_SHIFT),
        originalRightPageFlags);
    expectU32("executable fixed preparation failure preserved mapped record count",
        process->getMappedFileCountForTest(), originalMappedRecordCount);
    expectU32("executable fixed preparation failure preserved source cache lease",
        sourceCache->getMappingLeaseCountForTest(), originalSourceLeaseCount);
    expectU32("executable fixed preparation failure retired replacement cache lease",
        replacementCache->getMappingLeaseCountForTest(),
        originalReplacementLeaseCount);
    expectU32("executable fixed preparation failure preserved source lease pieces",
        originalMapping->lease->getPieceCountForTest(),
        originalSourcePieceCount);
    if (process->memory->getDecodedOp(CODE_ADDRESS) != originalOp ||
        originalOp->blockStart != originalBlockStart ||
        originalOp->pfnJitCode != originalJitCode ||
        originalOp->flags != originalOpFlags ||
        process->memory->getDecodedOp(PEER_ADDRESS) != originalPeerOp ||
        originalPeerOp->blockStart != originalPeerBlockStart ||
        originalPeerOp->pfnJitCode != originalPeerJitCode ||
        originalPeerOp->flags != originalPeerOpFlags) {
        testFail("executable fixed preparation failure changed decoded/JIT state");
    }
#ifdef BOXEDWINE_WASM_JIT
#ifdef BOXEDWINE_MULTI_THREADED
    {
        WasmJitMtBrokerModuleRef afterBrokerRef =
            wasmJitTestGetMtBrokerSlotRef((int)(uintptr_t)originalJitCode);
        WasmJitMtBrokerModuleRef afterPeerBrokerRef =
            wasmJitTestGetMtBrokerSlotRef((int)(uintptr_t)originalPeerJitCode);
        WasmJitMtRetirementStateSnapshot afterRetirementState =
            wasmJitTestGetMtRetirementState(cpu);
        if (afterBrokerRef.moduleId != originalBrokerRef.moduleId ||
                afterBrokerRef.memoryId != originalBrokerRef.memoryId ||
                afterBrokerRef.memoryIncarnation !=
                    originalBrokerRef.memoryIncarnation ||
                afterPeerBrokerRef.moduleId != originalPeerBrokerRef.moduleId ||
                afterPeerBrokerRef.memoryId != originalPeerBrokerRef.memoryId ||
                afterPeerBrokerRef.memoryIncarnation !=
                    originalPeerBrokerRef.memoryIncarnation ||
                wasmJitTestHasMtSlotMetadata(
                    (int)(uintptr_t)originalJitCode) != originalSlotMetadata ||
                wasmJitTestHasMtSlotMetadata(
                    (int)(uintptr_t)originalPeerJitCode) !=
                    originalPeerSlotMetadata ||
                wasmJitTestGetMtGroupIndexForSlot(
                    (int)(uintptr_t)originalJitCode) != originalGroupOwner ||
                wasmJitTestGetMtGroupIndexForSlot(
                    (int)(uintptr_t)originalPeerJitCode) !=
                    originalGroupOwner ||
                afterRetirementState != originalRetirementState ||
                wasmJitTestMtRuntimeGroupCount() !=
                    originalRuntimeGroupCount ||
                wasmJitTestMtRuntimeModuleCount() !=
                    originalRuntimeModuleCount) {
            testFail("MT WASM fixed preparation failure changed broker or slot ownership");
        }
    }
#else
    if (wasmJitTestPendingCount() != originalPendingCount ||
            wasmJitTestSealedCount() != originalSealedCount ||
            wasmJitTestRuntimeGroupIdForSlot(
                (int)(uintptr_t)originalJitCode) != originalGroupOwner ||
            wasmJitTestRuntimeGroupIdForSlot(
                (int)(uintptr_t)originalPeerJitCode) != originalPeerGroupOwner ||
            wasmJitTestRuntimeGroupCount() != originalRuntimeGroupCount ||
            wasmJitTestRuntimeModuleCount() != originalRuntimeModuleCount ||
            wasmJitTestRuntimeGroupReleaseCount() !=
                originalRuntimeGroupReleaseCount ||
            wasmJitCompilationPaused() != originalCompilationPaused) {
        testFail("WASM fixed preparation failure changed pending or table ownership");
    }
#endif
#endif

done:
    if (process) {
#ifdef BOXEDWINE_WASM_JIT
        wasmJitTestSetFailInvalidationPreparation(false);
#else
        process->memory->setTestFailCodeInvalidationPreparation(false);
#endif
        KThread::setCurrentThread(thread);
        process->memory->mmap(thread, MAP_ADDRESS, MAPPING_LENGTH,
            K_PROT_READ | K_PROT_WRITE | K_PROT_EXEC,
            K_MAP_PRIVATE | K_MAP_ANONYMOUS | K_MAP_FIXED, -1, 0);
        process->memory->clearOpCache();
#ifdef BOXEDWINE_WASM_JIT
#ifdef BOXEDWINE_MULTI_THREADED
        wasmJitTestReapMtRetiredSlots(process->memory);
        wasmJitTestResetMtRuntimeBatching();
#else
        wasmJitTestResetRuntimeBatching();
#endif
#endif
        if ((S32)secondFd >= 0) process->close(secondFd);
        if ((S32)firstFd >= 0) process->close(firstFd);
        KSystem::eraseProcess(process->id);
        process = nullptr;
    }
    KThread::setCurrentThread(context.thread);
    cleanupRoot(root);
#endif
}

void testNativeHeapSmallFreeQueueFailureIsRetryable() {
    BNativeHeap heap;
    heap.delayedFree = 60000;
    constexpr U32 ALLOCATION_SIZE = 32760;
    void* first = heap.alloc(ALLOCATION_SIZE);
    void* second = heap.alloc(ALLOCATION_SIZE);
    U32 originalHeader = *(((U32*)first) - 1);

    heap.setTestFailNextSmallFreeQueue(true);
    bool caught = false;
    try {
        heap.free(first);
    } catch (const std::bad_alloc&) {
        caught = true;
    }
    if (!caught) {
        testFail("native heap small free queue injection did not throw");
    }
    expectU32("native heap failed free preserves size-class header",
        *(((U32*)first) - 1), originalHeader);

    heap.free(first);
    heap.delayedFree = 0;
    void* reused = heap.alloc(ALLOCATION_SIZE);
    if (reused != first) {
        testFail("native heap retry did not make the freed block reusable");
    }
    heap.free(reused);
    heap.free(second);
}

void testNativeHeapConcurrentAllocFree() {
    BNativeHeap heap;
    constexpr U32 THREAD_COUNT = 4;
    constexpr U32 ITERATION_COUNT = 20000;
    std::atomic<bool> start = false;
    std::atomic<bool> duplicateAllocation = false;
    std::mutex activeAllocationsMutex;
    std::unordered_set<void*> activeAllocations;
    std::vector<std::thread> threads;

    for (U32 threadIndex = 0; threadIndex < THREAD_COUNT; threadIndex++) {
        threads.emplace_back([&]() {
            while (!start.load(std::memory_order_acquire)) {
                std::this_thread::yield();
            }
            for (U32 i = 0; i < ITERATION_COUNT; i++) {
                void* allocation = heap.alloc(64);
                {
                    std::lock_guard<std::mutex> lock(activeAllocationsMutex);
                    if (!activeAllocations.insert(allocation).second) {
                        duplicateAllocation.store(true, std::memory_order_relaxed);
                    }
                }
                memset(allocation, (int)(i & 0xff), 64);
                if ((i & 7) == 0) {
                    std::this_thread::yield();
                }
                {
                    std::lock_guard<std::mutex> lock(activeAllocationsMutex);
                    activeAllocations.erase(allocation);
                }
                heap.free(allocation);
            }
        });
    }
    start.store(true, std::memory_order_release);
    for (auto& thread : threads) {
        thread.join();
    }
    if (duplicateAllocation.load(std::memory_order_relaxed)) {
        testFail("native heap returned one allocation to multiple threads");
    }
    if (!activeAllocations.empty()) {
        testFail("native heap concurrent allocation tracking was not empty");
    }
}

void testCachedPositionedReadUsesCheckedOffsetAndSeek() {
    TestContext& context = testContext();
    constexpr U32 GUEST_BUFFER = TEST_HEAP_ADDRESS + 0x1800;
    auto node = std::make_shared<FsMemNode>(
        1, 1, B("positioned-read-checked-offset"));
    auto* open = new PositionedReadTestOpenNode(node);
    auto file = std::make_shared<KFile>(open);
    std::shared_ptr<MappedFileCache> cache =
        file->getOrCreateMappedFileCacheForTest(
            B("positioned-read-checked-offset"), true);
    RamPage lowPage = cache->getOrCreatePage(0, true);
    const U8 lowDirty[4] = {0x11, 0x22, 0x33, 0x44};
    memcpy(ramPageGet(lowPage), lowDirty, sizeof(lowDirty));
    ramPageRelease(lowPage);

    U8 buffer[4] = {};
    expectU32("cached high positioned read byte count",
        file->preadNative(buffer, PositionedReadTestOpenNode::HIGH_OFFSET,
            sizeof(buffer)), sizeof(buffer));
    if (memcmp(buffer, open->highBytes, sizeof(buffer))) {
        testFail("cached high positioned read aliased a low dirty cache page");
    }

    constexpr S64 PRIOR_POSITION = 123;
    open->position = PRIOR_POSITION;
    open->failNextSeek = true;
    U32 readsBefore = open->readCalls;
    expectU32("cached positioned read seek failure",
        file->preadNative(buffer, PositionedReadTestOpenNode::HIGH_OFFSET,
            sizeof(buffer)), -K_EINVAL);
    expectU32("cached positioned read seek failure performs no read",
        open->readCalls, readsBefore);
    expectU64("cached positioned read seek failure preserves cursor",
        (U64)open->position, PRIOR_POSITION);

    open->position = PRIOR_POSITION;
    open->failNextSeek = true;
    readsBefore = open->readCalls;
    expectU32("uncached positioned read seek failure",
        file->preadNativeUncached(
            buffer, PositionedReadTestOpenNode::HIGH_OFFSET, sizeof(buffer)),
        -K_EINVAL);
    expectU32("uncached positioned read seek failure performs no read",
        open->readCalls, readsBefore);
    expectU64("uncached positioned read seek failure preserves cursor",
        (U64)open->position, PRIOR_POSITION);

    auto expectSavedPositionFailure = [&](const char* label,
        const std::function<U32()>& read) {
        open->position = PRIOR_POSITION;
        open->failNextGetFilePointer = true;
        U32 readsBeforeFailure = open->readCalls;
        U32 seeksBeforeFailure = open->seekCalls;
        expectU32(label, read(), -K_EIO);
        expectU32("saved-position failure performs no read",
            open->readCalls, readsBeforeFailure);
        expectU32("saved-position failure performs no seek",
            open->seekCalls, seeksBeforeFailure);
        expectU64("saved-position failure preserves cursor",
            (U64)open->position, PRIOR_POSITION);
    };
    expectSavedPositionFailure("guest positioned read saved-position failure",
        [&]() {
            return file->pread(context.thread, GUEST_BUFFER,
                PositionedReadTestOpenNode::HIGH_OFFSET, sizeof(buffer));
        });
    expectSavedPositionFailure("cached positioned read saved-position failure",
        [&]() {
            return file->preadNative(buffer,
                PositionedReadTestOpenNode::HIGH_OFFSET, sizeof(buffer));
        });
    expectSavedPositionFailure("uncached positioned read saved-position failure",
        [&]() {
            return file->preadNativeUncached(buffer,
                PositionedReadTestOpenNode::HIGH_OFFSET, sizeof(buffer));
        });

    open->position = PRIOR_POSITION;
    open->failSeekPosition = PRIOR_POSITION;
    U32 readsBeforeRestoreFailure = open->readCalls;
    expectU32("guest positioned read restore failure",
        file->pread(context.thread, GUEST_BUFFER, 0, sizeof(buffer)), -K_EIO);
    expectU32("guest positioned read restore failure performs read",
        open->readCalls, readsBeforeRestoreFailure + 1);
    expectU64("guest positioned read restore failure exposes changed cursor",
        (U64)open->position, sizeof(buffer));
    U8 guestBuffer[sizeof(buffer)] = {};
    context.memory->memcpy(guestBuffer, GUEST_BUFFER, sizeof(guestBuffer));
    if (memcmp(guestBuffer, lowDirty, sizeof(guestBuffer))) {
        testFail("guest positioned read restore failure did not overlay cached bytes");
    }

    open->position = PRIOR_POSITION;
    open->failSeekPosition = PRIOR_POSITION;
    readsBeforeRestoreFailure = open->readCalls;
    memset(buffer, 0, sizeof(buffer));
    expectU32("cached positioned read restore failure",
        file->preadNative(buffer, 0, sizeof(buffer)), -K_EIO);
    expectU32("cached positioned read restore failure performs read",
        open->readCalls, readsBeforeRestoreFailure + 1);
    expectU64("cached positioned read restore failure exposes changed cursor",
        (U64)open->position, sizeof(buffer));
    if (memcmp(buffer, lowDirty, sizeof(buffer))) {
        testFail("cached positioned read restore failure did not overlay cached bytes");
    }

    open->position = PRIOR_POSITION;
    open->failSeekPosition = PRIOR_POSITION;
    readsBeforeRestoreFailure = open->readCalls;
    memset(buffer, 0, sizeof(buffer));
    expectU32("uncached positioned read restore failure",
        file->preadNativeUncached(buffer,
            PositionedReadTestOpenNode::HIGH_OFFSET, sizeof(buffer)), -K_EIO);
    expectU32("uncached positioned read restore failure performs read",
        open->readCalls, readsBeforeRestoreFailure + 1);
    expectU64("uncached positioned read restore failure exposes changed cursor",
        (U64)open->position,
        PositionedReadTestOpenNode::HIGH_OFFSET + sizeof(buffer));
    if (memcmp(buffer, open->highBytes, sizeof(buffer))) {
        testFail("uncached positioned read restore failure lost read bytes");
    }
}

#ifdef BOXEDWINE_MSVC
// Windows otherwise reserves the entire 4 GiB extent when we extend the file.
static bool markTruncateFixtureSparse(const BString& path) {
    HANDLE file = CreateFileW(Platform::nativeFilePath(path.c_str()).c_str(), GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        testFail("could not open truncate fixture to mark it sparse (Windows error %lu)", GetLastError());
        return false;
    }
    DWORD returned = 0;
    bool sparse = DeviceIoControl(file, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &returned, nullptr) != 0;
    if (!sparse) {
        testFail("could not mark truncate fixture sparse (Windows error %lu)", GetLastError());
    }
    CloseHandle(file);
    return sparse;
}
#endif

void testFtruncateBackendLengthBoundaries() {
#ifdef __EMSCRIPTEN__
    // MEMFS materializes file contents and cannot represent a sparse file
    // larger than its WebAssembly address space.
    constexpr U64 REGULAR_LENGTH = 0x2000;
#else
    constexpr U64 REGULAR_LENGTH = 0x100001000ULL;
#endif
    constexpr U64 MEM_INITIAL_LENGTH = 0x1000;
    constexpr U64 MEM_UNSUPPORTED_LENGTH = 0x100000000ULL;
    const BString path = B("/tmp/ftruncate-backend-boundaries");
    const BString root = B("tmp/test-ftruncate-backend-boundaries-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));

    std::shared_ptr<FsNode> regularNode = addRegularFile(path);
    FsOpenNode* regularOpen = regularNode ? regularNode->open(K_O_CREAT | K_O_RDWR) : nullptr;
    if (!regularOpen) {
        testFail("ftruncate boundary regular backend open failed");
#ifdef BOXEDWINE_MSVC
    } else if (!markTruncateFixtureSparse(regularNode->getNativePathForData())) {
        FsOpenNode::destroy(regularOpen);
#endif
    } else {
        constexpr S64 PRESERVED_OFFSET = 0x321;
        if (regularOpen->seek(PRESERVED_OFFSET) != PRESERVED_OFFSET) {
            testFail("regular backend could not establish file offset before truncate");
        }
        if (!regularOpen->setLength(REGULAR_LENGTH)) {
#ifdef __EMSCRIPTEN__
            testFail("regular backend rejected supported length");
#else
            testFail("regular backend rejected signed 64-bit sparse length");
#endif
        }
#ifdef __EMSCRIPTEN__
        expectU64("regular backend committed supported length",
            (U64)regularOpen->length(), REGULAR_LENGTH);
#else
        expectU64("regular backend committed signed 64-bit sparse length", (U64)regularOpen->length(), REGULAR_LENGTH);
#endif
        expectU64("regular backend ftruncate preserves file offset", (U64)regularOpen->getFilePointer(), PRESERVED_OFFSET);
        if (!regularOpen->setLength(0)) {
            testFail("regular backend boundary cleanup truncate failed");
        }
        FsOpenNode::destroy(regularOpen);
    }

    {
        std::shared_ptr<FsMemNode> memNode = std::make_shared<FsMemNode>(1, 1, B("ftruncate-boundary-memfd"));
        FsMemOpenNode memOpen(K_O_RDWR, memNode);
        memNode->openNode = &memOpen;
        if (!memOpen.setLength(MEM_INITIAL_LENGTH)) {
            testFail("memory backend rejected supported ftruncate length");
        }
        if (memOpen.setLength(MEM_UNSUPPORTED_LENGTH)) {
            testFail("memory backend accepted greater than U32 ftruncate length");
        }
        expectU64("memory backend rejection preserves committed length", (U64)memOpen.length(), MEM_INITIAL_LENGTH);
        memNode->openNode = nullptr;
    }

    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();
    KProcessPtr process = KProcess::create();
    process->memory = testContext().memory;
    U32 fd = process->open(path, K_O_RDWR, 0666);
    if ((S32)fd < 0) {
        testFail("fallocate regular backend open failed");
    } else {
        expectZero("fallocate initial length", process->ftruncate64(fd, 4));
        expectZero("fallocate existing range", process->fallocate(fd, 0, 0, 4));
        expectU64("fallocate existing range preserves length",
            (U64)process->getFileDescriptor(fd)->kobject->length(), 4);
        expectZero("fallocate extending range", process->fallocate(fd, 0, 4, 4));
        expectU64("fallocate extending range grows file",
            (U64)process->getFileDescriptor(fd)->kobject->length(), 8);
        expectU32("fallocate rejects unsupported mode",
            process->fallocate(fd, 1, 0, 4), (U32)-K_EOPNOTSUPP);
        expectU32("fallocate rejects zero length",
            process->fallocate(fd, 0, 0, 0), (U32)-K_EINVAL);
        process->close(fd);
    }
    KSystem::eraseProcess(process->id);
    process->memory = nullptr;
    process = nullptr;

    cleanupRoot(root);
}

void testPrivateMappedWriteDoesNotChangePread() {
    TestContext& context = testContext();
    constexpr U32 MAP_ADDRESS = 0x02700000;
    constexpr U32 BUFFER_ADDRESS = 0x02800000;
    constexpr U32 FILE_OFFSET = 0x240;
    constexpr U32 PRIVATE_VALUE = 0x55667788;
    const BString path = B("/tmp/private-map-pread");
    const BString root = B("tmp/test-private-map-pread-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KThread* thread = nullptr;
    KProcessPtr process = createProcessWithMemory(&thread);
    U32 fd = process->open(path, K_O_CREAT | K_O_TRUNC | K_O_RDWR, 0666);
    if ((S32)fd < 0) {
        testFail("private map pread open failed fd=%d", (S32)fd);
        goto done;
    }
    if (process->ftruncate64(fd, K_PAGE_SIZE)) {
        testFail("private map pread truncate failed");
        goto done;
    }

    KThread::setCurrentThread(thread);
    if (process->memory->mmap(thread, BUFFER_ADDRESS, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE,
        K_MAP_PRIVATE | K_MAP_ANONYMOUS | K_MAP_FIXED, -1, 0) != BUFFER_ADDRESS) {
        testFail("private map pread buffer map failed");
        goto done;
    }
    if (process->memory->mmap(thread, MAP_ADDRESS, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE,
        K_MAP_PRIVATE | K_MAP_FIXED, fd, 0) != MAP_ADDRESS) {
        testFail("private map pread file map failed");
        goto done;
    }

    process->memory->writed(MAP_ADDRESS + FILE_OFFSET, PRIVATE_VALUE);
    expectU32("private map pread count",
        process->pread64(thread, fd, BUFFER_ADDRESS, sizeof(U32), FILE_OFFSET), sizeof(U32));
    expectU32("private mapped write left pread unchanged", process->memory->readd(BUFFER_ADDRESS), 0);
    expectU32("private mapped write remained in private mapping", process->memory->readd(MAP_ADDRESS + FILE_OFFSET), PRIVATE_VALUE);

done:
    KThread::setCurrentThread(context.thread);
    if (process) {
        if ((S32)fd >= 0) process->close(fd);
        KSystem::eraseProcess(process->id);
        process = nullptr;
    }
    cleanupRoot(root);
}

void testMemfdPwriteUpdatesResidentSharedMapping() {
    TestContext& context = testContext();
    constexpr U32 MAP_ADDRESS = 0x02900000;
    constexpr U32 BUFFER_ADDRESS = 0x02a00000;
    constexpr U32 FILE_OFFSET = 0x240;
    constexpr U32 EXPECTED = 0x11223344;
    const BString root = B("tmp/test-mapped-memfd-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KThread* thread = nullptr;
    KProcessPtr process = createProcessWithMemory(&thread);
    U32 fd = process->memfd_create(B("mapped-memfd"), 0);
    if ((S32)fd < 0) {
        testFail("mapped memfd create failed fd=%d", (S32)fd);
        goto done;
    }
    if (process->ftruncate64(fd, K_PAGE_SIZE)) {
        testFail("mapped memfd truncate failed");
        goto done;
    }
    expectU32("mapped memfd rejects greater than U32 ftruncate length",
        process->ftruncate64(fd, 0x100000000ULL), -K_EFBIG);
    expectU32("mapped memfd rejects greater than signed 64-bit ftruncate length",
        process->ftruncate64(fd, (U64)std::numeric_limits<S64>::max() + 1), -K_EINVAL);
    expectU64("mapped memfd rejected truncates preserve length",
        (U64)std::dynamic_pointer_cast<KFile>(process->getFileDescriptor(fd)->kobject)->length(), K_PAGE_SIZE);

    KThread::setCurrentThread(thread);
    if (process->memory->mmap(thread, BUFFER_ADDRESS, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE,
        K_MAP_PRIVATE | K_MAP_ANONYMOUS | K_MAP_FIXED, -1, 0) != BUFFER_ADDRESS) {
        testFail("mapped memfd buffer map failed");
        goto done;
    }
    if (process->memory->mmap(thread, MAP_ADDRESS, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE,
        K_MAP_SHARED | K_MAP_FIXED, fd, 0) != MAP_ADDRESS) {
        testFail("mapped memfd file map failed");
        goto done;
    }

    process->memory->readd(MAP_ADDRESS + FILE_OFFSET);
    process->memory->writed(BUFFER_ADDRESS, EXPECTED);
    expectU32("mapped memfd pwrite count",
        process->pwrite64(thread, fd, BUFFER_ADDRESS, sizeof(U32), FILE_OFFSET), sizeof(U32));
    expectU32("mapped memfd pwrite updated resident mapping", process->memory->readd(MAP_ADDRESS + FILE_OFFSET), EXPECTED);

done:
    KThread::setCurrentThread(context.thread);
    if (process) {
        if ((S32)fd >= 0) process->close(fd);
        KSystem::eraseProcess(process->id);
        process = nullptr;
    }
    cleanupRoot(root);
}

void testMemfdPwriteRejectsUnrepresentableOffset() {
    TestContext& context = testContext();
    constexpr U32 BUFFER_ADDRESS = 0x02b00000;
    constexpr S64 PRESERVED_OFFSET = 17;
    const BString root = B("tmp/test-memfd-pwrite-boundary-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KThread* thread = nullptr;
    KProcessPtr process = createProcessWithMemory(&thread);
    U32 fd = process->memfd_create(B("memfd-pwrite-boundary"), 0);
    std::shared_ptr<KFile> file;

    if ((S32)fd < 0) {
        testFail("memfd pwrite boundary create failed fd=%d", (S32)fd);
        goto done;
    }
    file =
        std::dynamic_pointer_cast<KFile>(process->getFileDescriptor(fd)->kobject);
    if (!file) {
        testFail("memfd pwrite boundary file lookup failed");
        goto done;
    }

    KThread::setCurrentThread(thread);
    if (process->memory->mmap(thread, BUFFER_ADDRESS, K_PAGE_SIZE,
        K_PROT_READ | K_PROT_WRITE,
        K_MAP_PRIVATE | K_MAP_ANONYMOUS | K_MAP_FIXED, -1, 0) !=
            BUFFER_ADDRESS) {
        testFail("memfd pwrite boundary buffer map failed");
        goto done;
    }
    process->memory->writeb(BUFFER_ADDRESS, 0x5a);
    expectU64("memfd pwrite boundary set preserved offset",
        (U64)file->seek(PRESERVED_OFFSET), PRESERVED_OFFSET);
    {
        U32 result = (U32)-K_EIO;
        try {
            result = process->pwrite64(thread, fd, BUFFER_ADDRESS, 1,
                (U64)std::numeric_limits<S64>::max());
        } catch (const std::exception& error) {
            testFail("memfd pwrite boundary escaped host exception: %s",
                error.what());
        } catch (...) {
            testFail("memfd pwrite boundary escaped unknown host exception");
        }
        expectU32("memfd pwrite boundary returns EFBIG",
            result, -K_EFBIG);
    }
    expectU64("memfd pwrite boundary preserves length",
        (U64)file->length(), 0);
    expectU64("memfd pwrite boundary restores file offset",
        (U64)file->openFile->getFilePointer(), PRESERVED_OFFSET);

done:
    KThread::setCurrentThread(context.thread);
    if (process) {
        if ((S32)fd >= 0) process->close(fd);
        KSystem::eraseProcess(process->id);
        process = nullptr;
    }
    cleanupRoot(root);
}

void testProcessVmReadvUsesRemoteFileMappingContext() {
    TestContext& context = testContext();
    constexpr U32 TARGET_ADDRESS = 0x03000000;
    constexpr U32 CALLER_IOV_PAGE = 0x03100000;
    constexpr U32 LOCAL_IOV = CALLER_IOV_PAGE;
    constexpr U32 REMOTE_IOV = CALLER_IOV_PAGE + 0x20;
    constexpr U32 LOCAL_BUFFER = CALLER_IOV_PAGE + 0x40;
    constexpr U32 K_SYSCALL_PROCESS_VM_READV = 347;
    constexpr U32 EXPECTED = 0x12345678;
    const U8 fileBytes[] = { 0x78, 0x56, 0x34, 0x12 };
    const BString path = B("/tmp/process-vm-map");
    const BString root = B("tmp/test-process-vm-map-root");

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();
    KSystem::eraseFileCache(path);

    std::shared_ptr<FsNode> node = addRegularFile(path);
    if (!node) {
        testFail("process-vm map source node was not created");
        cleanupRoot(root);
        return;
    }
    FsOpenNode* openNode = node->open(K_O_CREAT | K_O_RDWR);
    if (!openNode) {
        testFail("process-vm map source file could not be opened");
        cleanupRoot(root);
        return;
    }
    expectU32("write process-vm source", openNode->writeNative((U8*)fileBytes, sizeof(fileBytes)), sizeof(fileBytes));
    FsOpenNode::destroy(openNode);

    KThread* targetThread = nullptr;
    KThread* callerThread = nullptr;
    KProcessPtr target = createProcessWithMemory(&targetThread);
    KProcessPtr caller = createProcessWithMemory(&callerThread);
    U32 targetFd = target->open(path, K_O_RDWR, 0666);
    if ((S32)targetFd < 0) {
        testFail("process-vm map open failed target=%d", (S32)targetFd);
        goto done;
    }

    KThread::setCurrentThread(targetThread);
    if (target->memory->mmap(targetThread, TARGET_ADDRESS, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE,
        K_MAP_SHARED | K_MAP_FIXED, targetFd, 0) != TARGET_ADDRESS) {
        testFail("process-vm target map failed");
        goto done;
    }

    KThread::setCurrentThread(callerThread);
    if (caller->memory->mmap(callerThread, CALLER_IOV_PAGE, K_PAGE_SIZE, K_PROT_READ | K_PROT_WRITE,
        K_MAP_PRIVATE | K_MAP_ANONYMOUS | K_MAP_FIXED, -1, 0) != CALLER_IOV_PAGE) {
        testFail("process-vm caller iov map failed");
        goto done;
    }

    caller->memory->writed(LOCAL_IOV, LOCAL_BUFFER);
    caller->memory->writed(LOCAL_IOV + 4, sizeof(fileBytes));
    caller->memory->writed(REMOTE_IOV, TARGET_ADDRESS);
    caller->memory->writed(REMOTE_IOV + 4, sizeof(fileBytes));
    callerThread->cpu->reg[0].u32 = K_SYSCALL_PROCESS_VM_READV;
    callerThread->cpu->reg[3].u32 = target->id;
    callerThread->cpu->reg[1].u32 = LOCAL_IOV;
    callerThread->cpu->reg[2].u32 = 1;
    callerThread->cpu->reg[6].u32 = REMOTE_IOV;
    callerThread->cpu->reg[7].u32 = 1;
    callerThread->cpu->reg[5].u32 = 0;
    callerThread->cpu->eip.u32 = 0;
    ksyscall(callerThread->cpu, 2);

    expectU32("process-vm readv copied lazy file mapping", callerThread->cpu->reg[0].u32, sizeof(fileBytes));
    expectU32("process-vm readv copied value", caller->memory->readd(LOCAL_BUFFER), EXPECTED);

done:
    KThread::setCurrentThread(context.thread);
    if (target) {
        if ((S32)targetFd >= 0) target->close(targetFd);
        KSystem::eraseProcess(target->id);
        target = nullptr;
    }
    if (caller) {
        KSystem::eraseProcess(caller->id);
        caller = nullptr;
    }
    cleanupRoot(root);
}

void testReadDirectoryReturnsIsDir() {
    TestContext& context = testContext();

    BString root = B("tmp/test-read-directory-root");
    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));

    std::shared_ptr<FsNode> node = Fs::getNodeFromLocalPath(B(""), B("/tmp"), false);
    if (!node) {
        testFail("directory node was not found");
        cleanupRoot(root);
        return;
    }
    FsOpenNode* openNode = node->open(K_O_RDONLY);
    if (!openNode) {
        testFail("directory could not be opened");
        cleanupRoot(root);
        return;
    }
    expectU32("read directory", openNode->read(context.thread, BUFFER, 8), (U32)-K_EISDIR);
    FsOpenNode::destroy(openNode);

    cleanupRoot(root);
}

void testUtimensatPreservesAccessTimeInStat() {
    TestContext& context = testContext();
    KProcessPtr process = context.process;
    KMemory* memory = context.memory;

    BString root = B("tmp/test-file-times-root");
    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));

    std::shared_ptr<FsNode> node = addRegularFile(B("/tmp/time-file"));
    if (!node) {
        testFail("time file node was not created");
        cleanupRoot(root);
        return;
    }
    FsOpenNode* openNode = node->open(K_O_CREAT | K_O_RDWR);
    if (!openNode) {
        testFail("time file could not be opened");
        cleanupRoot(root);
        return;
    }
    FsOpenNode::destroy(openNode);

    memory->writed(TIMES, 2791529009U);
    memory->writed(TIMES + 4, 225700700U);
    memory->writed(TIMES + 8, 0);
    memory->writed(TIMES + 12, UTIME_OMIT);

    expectZero("set access time", process->utimesat(-100, B("/tmp/time-file"), TIMES, 0, false));
    expectZero("stat time file", process->stat64(B("/tmp/time-file"), STAT_A));
    expectU32("stat access seconds", stat64AccessSeconds(memory, STAT_A), 2791529009U);
    expectU32("stat access nanos", stat64AccessNanos(memory, STAT_A), 225700700U);

    memory->writed(TIMES, 0);
    memory->writed(TIMES + 4, UTIME_OMIT);
    memory->writed(TIMES + 8, 1234567890U);
    memory->writed(TIMES + 12, 123456789U);
    expectZero("set modification time", process->utimesat(-100, B("/tmp/time-file"), TIMES, 0, false));
    U64 explicitModificationTime = node->lastModified();

    U32 fd = process->open(B("/tmp/time-file"), K_O_WRONLY, 0);
    if ((S32)fd < 0) {
        testFail("time file could not be reopened for writing, got %d (0x%X)", (S32)fd, fd);
    } else {
        memory->writeb(BUFFER, 0x5a);
        expectU32("write time file", process->write(context.thread, fd, BUFFER, 1), 1);
        process->close(fd);
        if (node->lastModified() == explicitModificationTime) {
            testFail("file write did not replace explicit modification time");
        }
#ifndef BOXEDWINE_MSVC
        Platform::Stat hostStat;
        if (Platform::stat(node->getNativePathForData().c_str(), &hostStat) != 0) {
            testFail("could not stat time file after write");
        } else {
#ifdef __APPLE__
            U32 hostModifiedNanos = (U32)(hostStat.st_mtime == 0 ?
                hostStat.st_ctimespec.tv_nsec : hostStat.st_mtimespec.tv_nsec);
#else
            U32 hostModifiedNanos = (U32)(hostStat.st_mtime == 0 ?
                hostStat.st_ctim.tv_nsec : hostStat.st_mtim.tv_nsec);
#endif
            expectU32("stat modification nanos match host",
                node->lastModifiedNano(), hostModifiedNanos);
        }
#endif
    }

    cleanupRoot(root);
}

void testFutimensPreservesAccessTimeInFstat() {
    TestContext& context = testContext();
    KMemory* memory = context.memory;

    BString root = B("tmp/test-file-futimens-root");
    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KProcessPtr process = KProcess::create();
    process->memory = memory;
    U32 fd = process->open(B("/tmp/time-file"), K_O_CREAT | K_O_RDWR, 0666);
    if ((S32)fd < 0) {
        testFail("time file could not be opened, got %d (0x%X)", (S32)fd, fd);
        cleanupRoot(root);
        return;
    }

    memory->writeq(TIMES, 2791529009ULL);
    memory->writed(TIMES + 8, 225700700U);
    memory->writed(TIMES + 12, 0);
    memory->writeq(TIMES + 16, 0);
    memory->writed(TIMES + 24, UTIME_OMIT);
    memory->writed(TIMES + 28, 0);

    expectZero("set fd access time", process->utimesat(fd, B(""), TIMES, 0, true));
    expectZero("fstat time file", process->fstat64(fd, STAT_A));
    expectU32("fstat access seconds", stat64AccessSeconds(memory, STAT_A), 2791529009U);
    expectU32("fstat access nanos", stat64AccessNanos(memory, STAT_A), 225700700U);

    process->close(fd);
    KSystem::eraseProcess(process->id);
    process->memory = nullptr;
    process = nullptr;
    cleanupRoot(root);
}

void testFutimensTime64SignExtendedSecondsPreservesAccessTimeInFstat() {
    TestContext& context = testContext();
    KMemory* memory = context.memory;

    BString root = B("tmp/test-file-futimens-sign-extended-root");
    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KProcessPtr process = KProcess::create();
    process->memory = memory;
    U32 fd = process->open(B("/tmp/time-file"), K_O_CREAT | K_O_RDWR, 0666);
    if ((S32)fd < 0) {
        testFail("time file could not be opened, got %d (0x%X)", (S32)fd, fd);
        cleanupRoot(root);
        return;
    }

    memory->writeq(TIMES, 0xffffffffa6635a31ULL);
    memory->writed(TIMES + 8, 225700700U);
    memory->writed(TIMES + 12, 0);
    memory->writeq(TIMES + 16, 0);
    memory->writed(TIMES + 24, UTIME_OMIT);
    memory->writed(TIMES + 28, 0);

    expectZero("set sign-extended fd access time", process->utimesat(fd, B(""), TIMES, 0, true));
    expectZero("fstat sign-extended time file", process->fstat64(fd, STAT_A));
    expectU32("fstat sign-extended access seconds", stat64AccessSeconds(memory, STAT_A), 2791529009U);
    expectU32("fstat sign-extended access nanos", stat64AccessNanos(memory, STAT_A), 225700700U);

    process->close(fd);
    KSystem::eraseProcess(process->id);
    process->memory = nullptr;
    process = nullptr;
    cleanupRoot(root);
}

void testDirectoryReparseSidecarReplacedAfterRemoveAndRecreate() {
    TestContext& context = testContext();
    KProcessPtr process = context.process;

    BString root = B("tmp/test-directory-reparse-sidecar-root");
    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp/link"));

    std::shared_ptr<FsNode> node = Fs::getNodeFromLocalPath(B(""), B("/tmp/link"), false);
    if (!node) {
        testFail("link directory node was not created");
        cleanupRoot(root);
        return;
    }

    const U8 staleReparseData[] = { 0x11, 0x22, 0x33, 0x44 };
    expectZero("set stale directory reparse xattr", Fs::setXAttr(node, B("user.WINEREPARSE"), staleReparseData, sizeof(staleReparseData)));
    expectZero("rename stale directory reparse marker", process->rename(B("/tmp/link"), B("/tmp/link?")));
    expectZero("remove stale directory reparse marker", process->rmdir(B("/tmp/link?")));

    Fs::makeLocalDirs(B("/tmp/link"));
    node = Fs::getNodeFromLocalPath(B(""), B("/tmp/link"), false);
    if (!node) {
        testFail("recreated link directory node was not found");
        cleanupRoot(root);
        return;
    }

    const U8 freshReparseData[] = { 0xaa, 0xbb, 0xcc };
    expectZero("set fresh directory reparse xattr", Fs::setXAttr(node, B("user.WINEREPARSE"), freshReparseData, sizeof(freshReparseData)));
    expectZero("rename fresh directory reparse marker", process->rename(B("/tmp/link"), B("/tmp/link?")));

    node = Fs::getNodeFromLocalPath(B(""), B("/tmp/link?"), false);
    if (!node) {
        testFail("fresh reparse marker node was not found");
        cleanupRoot(root);
        return;
    }

    std::vector<U8> value;
    expectZero("get fresh directory reparse xattr", Fs::getXAttr(node, B("user.WINEREPARSE"), value));
    expectBytes("fresh directory reparse xattr", value, freshReparseData, sizeof(freshReparseData));

    cleanupRoot(root);
}

void testDotDotAfterDotResolvesToParentDirectory() {
    BString root = B("tmp/test-dot-dot-after-dot-root");
    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp/parent/child"));

    std::shared_ptr<FsNode> parent = Fs::getNodeFromLocalPath(B(""), B("/tmp/parent"), false);
    std::shared_ptr<FsNode> child = Fs::getNodeFromLocalPath(B(""), B("/tmp/parent/child"), false);
    std::shared_ptr<FsNode> resolved = Fs::getNodeFromLocalPath(B("/tmp/parent/child"), B("./.."), false);

    if (!parent || !child || !resolved) {
        testFail("./.. test nodes were not created or resolved");
        cleanupRoot(root);
        return;
    }

    expectU32("./.. parent id", resolved->getId(), parent->getId());
    if (resolved->getId() == child->getId()) {
        testFail("./.. resolved to the child directory");
    }

    cleanupRoot(root);
}

void testLinuxPathResolutionSemantics() {
    TestContext& context = testContext();
    KProcessPtr process = context.process;
    KMemory* memory = context.memory;

    BString root = B("tmp/test-linux-path-resolution-root");
    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp/real/child"));
    expectZero("make directories with trailing slash", Fs::makeLocalDirs(B("/tmp/trailing/")));
    std::shared_ptr<FsNode> trailingDirectory = Fs::getNodeFromLocalPath(B(""), B("/tmp/trailing"), true);
    if (!trailingDirectory || !trailingDirectory->isDirectory()) {
        testFail("directory created through trailing slash was not found");
    }

    std::shared_ptr<FsNode> file = addRegularFile(B("/tmp/file"));
    if (!file) {
        testFail("regular file node was not created");
        cleanupRoot(root);
        return;
    }

    expectZero("create directory symlink", process->symlink(B("/tmp/real/child"), B("/tmp/dir-link")));
    expectZero("create file symlink", process->symlink(B("/tmp/file"), B("/tmp/file-link")));
    expectZero("create first loop symlink", process->symlink(B("/tmp/loop-b"), B("/tmp/loop-a")));
    expectZero("create second loop symlink", process->symlink(B("/tmp/loop-a"), B("/tmp/loop-b")));
    expectZero("create dangling symlink", process->symlink(B("/tmp/missing"), B("/tmp/dangling")));

    expectZero("lstat directory symlink", process->lstat64(B("/tmp/dir-link"), STAT_A));
    expectU32("lstat directory symlink mode", stat64Mode(memory, STAT_A) & K_S_IFMT, K__S_IFLNK);

    expectZero("lstat directory symlink with trailing slash", process->lstat64(B("/tmp/dir-link/"), STAT_A));
    expectU32("lstat trailing slash follows directory symlink", stat64Mode(memory, STAT_A) & K_S_IFMT, K__S_IFDIR);

    expectU32("lstat trailing slash rejects file symlink", process->lstat64(B("/tmp/file-link/"), STAT_A), (U32)-K_ENOTDIR);
    expectU32("stat rejects regular intermediate component", process->stat64(B("/tmp/file/child"), STAT_A), (U32)-K_ENOTDIR);
    expectU32("stat detects symbolic link loop", process->stat64(B("/tmp/loop-a"), STAT_A), (U32)-K_ELOOP);
    expectZero("lstat accepts dangling symlink", process->lstat64(B("/tmp/dangling"), STAT_A));
    expectU32("lstat dangling symlink mode", stat64Mode(memory, STAT_A) & K_S_IFMT, K__S_IFLNK);
    expectU32("stat follows dangling symlink", process->stat64(B("/tmp/dangling"), STAT_A), (U32)-K_ENOENT);
    expectU32("readlink reports missing path", process->readlink(B("/tmp/missing"), BUFFER, 32), (U32)-K_ENOENT);
    expectU32("unlink trailing directory symlink is ENOTDIR", process->unlinkFile(B("/tmp/dir-link/")), (U32)-K_ENOTDIR);
    expectU32("rmdir trailing directory symlink is ENOTDIR", process->rmdir(B("/tmp/dir-link/")), (U32)-K_ENOTDIR);
    expectU32("access propagates intermediate ENOTDIR", process->access(B("/tmp/file/child"), 0), (U32)-K_ENOTDIR);
    KFileDescriptorPtr openedFile;
    expectU32("open O_DIRECTORY rejects regular file",
        process->openFile(B(""), B("/tmp/file"), K_O_RDONLY | K_O_DIRECTORY, openedFile), (U32)-K_ENOTDIR);
    expectU32("open propagates intermediate ENOTDIR",
        process->openFile(B(""), B("/tmp/file/child"), K_O_RDONLY, openedFile), (U32)-K_ENOTDIR);

    expectZero("create read-only parent directory", process->mkdir(B("/tmp/read-only-parent"), 0555));
    std::shared_ptr<FsNode> readOnlyParent = Fs::getNodeFromLocalPath(B(""), B("/tmp/read-only-parent"), true);
    if (!readOnlyParent) {
        testFail("read-only parent directory was not found");
    } else {
        expectU32("mkdir preserves requested permissions", readOnlyParent->getMode() & 0777, 0555);
        U32 originalEffectiveUserId = process->effectiveUserId;
        process->effectiveUserId = 1000;
        U32 deniedFd = process->open(B("/tmp/read-only-parent/child"), K_O_CREAT | K_O_RDWR, 0666);
        U32 deniedMkdir = process->mkdir(B("/tmp/read-only-parent/grandchild"), 0755);
        process->effectiveUserId = originalEffectiveUserId;
        expectU32("open cannot create in read-only parent", deniedFd, (U32)-K_EACCES);
        expectU32("mkdir cannot create in read-only parent", deniedMkdir, (U32)-K_EACCES);
        if ((S32)deniedFd >= 0) {
            process->close(deniedFd);
        }
    }

    expectZero("create automation output directory",
        Fs::makeLocalDirs(B("/files/cb_ranking")));
    expectZero("create similarly named control directory",
        Fs::makeLocalDirs(B("/files2/cb_ranking")));

    U32 originalUserId = process->userId;
    U32 originalEffectiveUserId = process->effectiveUserId;
    process->userId = 1000;
    process->effectiveUserId = 1000;
    U32 automationFd = process->open(
        B("/files/cb_ranking/result.txt"), K_O_CREAT | K_O_RDWR, 0666);
    U32 prefixControlFd = process->open(
        B("/files2/cb_ranking/result.txt"), K_O_CREAT | K_O_RDWR, 0666);
    process->userId = originalUserId;
    process->effectiveUserId = originalEffectiveUserId;

    if ((S32)automationFd < 0) {
        testFail("create result in /files as non-root failed, got %d (0x%X)",
            (S32)automationFd, automationFd);
    } else {
        process->close(automationFd);
    }
    expectU32("similarly named path remains read-only",
        prefixControlFd, (U32)-K_EACCES);
    if ((S32)prefixControlFd >= 0) {
        process->close(prefixControlFd);
    }

    expectZero("stat symlink dot-dot", process->stat64(B("/tmp/dir-link/.."), STAT_A));
    expectZero("stat symlink target parent", process->stat64(B("/tmp/real"), STAT_B));
    expectU32("dot-dot is evaluated after following symlink", stat64Inode(memory, STAT_A), stat64Inode(memory, STAT_B));
    expectZero("chdir follows symlink before dot-dot", process->chdir(B("/tmp/dir-link/..")));
    if (process->currentDirectory != B("/tmp/real")) {
        testFail("chdir symlink/.. expected /tmp/real, got %s", process->currentDirectory.c_str());
    }
    expectZero("restore test current directory", process->chdir(B("/")));

    expectZero("stat root parent", process->stat64(B("/.."), STAT_A));
    expectZero("stat root", process->stat64(B("/"), STAT_B));
    expectU32("root parent remains root", stat64Inode(memory, STAT_A), stat64Inode(memory, STAT_B));

    expectZero("fstatat follows directory symlink", process->fstatat64(-100, B("/tmp/dir-link"), STAT_A, 0));
    expectU32("fstatat followed directory symlink mode", stat64Mode(memory, STAT_A) & K_S_IFMT, K__S_IFDIR);
    expectZero("fstatat nofollow preserves directory symlink", process->fstatat64(-100, B("/tmp/dir-link"), STAT_A, 0x100));
    expectU32("fstatat nofollow directory symlink mode", stat64Mode(memory, STAT_A) & K_S_IFMT, K__S_IFLNK);
    expectZero("fstatat trailing slash overrides nofollow", process->fstatat64(-100, B("/tmp/dir-link/"), STAT_A, 0x100));
    expectU32("fstatat trailing slash directory mode", stat64Mode(memory, STAT_A) & K_S_IFMT, K__S_IFDIR);

    expectZero("statx follows directory symlink", process->statx(-100, B("/tmp/dir-link"), 0, 0, STAT_A));
    expectU32("statx followed directory symlink mode", statxMode(memory, STAT_A) & K_S_IFMT, K__S_IFDIR);
    expectZero("statx nofollow preserves directory symlink", process->statx(-100, B("/tmp/dir-link"), 0x100, 0, STAT_A));
    expectU32("statx nofollow directory symlink mode", statxMode(memory, STAT_A) & K_S_IFMT, K__S_IFLNK);
    expectZero("statx trailing slash overrides nofollow", process->statx(-100, B("/tmp/dir-link/"), 0x100, 0, STAT_A));
    expectU32("statx trailing slash directory mode", statxMode(memory, STAT_A) & K_S_IFMT, K__S_IFDIR);

    cleanupRoot(root);
}

void testStatxEmptyPathUsesOpenFile() {
    TestContext& context = testContext();
    KProcessPtr process = context.process;
    KMemory* memory = context.memory;
    const BString root = B("tmp/test-statx-open-file-root");
    const BString path = B("/tmp/statx-file");
    const U32 emptyPath = 0x1000; // AT_EMPTY_PATH

    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));
    U32 fd = process->open(path, K_O_CREAT | K_O_RDWR, 0600);
    if ((S32)fd < 0) {
        testFail("statx test file could not be opened");
        cleanupRoot(root);
        return;
    }
    expectZero("size original file", process->ftruncate64(fd, 8192));
    expectZero("statx open file", process->statx(fd, B(""), emptyPath, 0x7ff, STAT_A));
    U64 inode = memory->readq(STAT_A + 32);
    expectZero("unlink open file", process->unlinkFile(path));
    expectZero("statx unlinked open file", process->statx(fd, B(""), emptyPath, 0x7ff, STAT_A));
    expectU64("unlinked file size", memory->readq(STAT_A + 40), 8192);
    expectU64("unlinked file inode", memory->readq(STAT_A + 32), inode);
    expectU32("unlinked file link count", memory->readd(STAT_A + 16), 0);

    U32 replacement = process->open(path, K_O_CREAT | K_O_RDWR, 0600);
    if ((S32)replacement < 0) {
        testFail("statx replacement file could not be opened");
    } else {
        expectZero("size replacement file", process->ftruncate64(replacement, 123));
        expectZero("grow unlinked original", process->ftruncate64(fd, 16384));
        expectZero("statx descriptor after replacement", process->statx(fd, B(""), emptyPath, 0x7ff, STAT_A));
        expectU64("descriptor keeps original inode", memory->readq(STAT_A + 32), inode);
        expectU64("descriptor uses current open-file size", memory->readq(STAT_A + 40), 16384);
        expectU32("original remains unlinked", memory->readd(STAT_A + 16), 0);
        expectZero("absolute statx ignores invalid dirfd", process->statx(-1, path, 0, 0x7ff, STAT_A));
        expectU64("absolute statx replacement size", memory->readq(STAT_A + 40), 123);
        expectZero("nonempty absolute path with AT_EMPTY_PATH", process->statx(fd, path, emptyPath, 0x7ff, STAT_A));
        expectU64("AT_EMPTY_PATH does not override a pathname", memory->readq(STAT_A + 40), 123);
        process->close(replacement);
    }
    U32 directory = process->open(B("/tmp"), K_O_RDONLY | K_O_DIRECTORY, 0);
    if ((S32)directory < 0) {
        testFail("statx directory could not be opened");
    } else {
        expectZero("relative path with AT_EMPTY_PATH", process->statx(directory, B("statx-file"), emptyPath, 0x7ff, STAT_A));
        expectU64("relative path selects child file", memory->readq(STAT_A + 40), 123);
        process->close(directory);
    }
    expectU32("empty path requires AT_EMPTY_PATH", process->statx(fd, B(""), 0, 0x7ff, STAT_A), (U32)-K_ENOENT);
    expectU32("invalid empty-path descriptor", process->statx(-1, B(""), emptyPath, 0x7ff, STAT_A), (U32)-K_EBADF);
    BString previousDirectory = process->currentDirectory;
    expectZero("set statx test current directory", process->chdir(B("/tmp")));
    expectZero("statx current directory", process->statx(-100, B(""), emptyPath, 0x7ff, STAT_A));
    expectU32("current directory type", statxMode(memory, STAT_A) & K_S_IFMT, K__S_IFDIR);
    process->currentDirectory = previousDirectory;
    process->close(fd);
    expectU32("closed empty-path descriptor", process->statx(fd, B(""), emptyPath, 0x7ff, STAT_A), (U32)-K_EBADF);
    cleanupRoot(root);
}

void testLongNativeFilePaths() {
    // A relative root with dot components also checks normalization before
    // Windows' extended-length prefix disables normal path processing.
    BString base = B("tmp/test-long-native-file-path-root");
    cleanupRoot(base);
    initTestFileSystem(base);
    BString root = base + "/./";
    Fs::initFileSystem(root);
    // After removing the leaf, cleanup must still traverse ancestors beyond
    // MAX_PATH even when the test starts in a short working directory.
    BString directory = B("/") + BString(100, 'a') + "/" + BString(100, 'b') + "/" + BString(100, 'c') + "/" + BString(100, 'd');
    U32 result = Fs::makeLocalDirs(directory);
    expectZero("create directories beyond MAX_PATH", result);
    if (result) {
        cleanupRoot(base);
        return;
    }
    BString path = directory + "/file";
    std::shared_ptr<FsNode> node = addRegularFile(path);
    FsOpenNodePtr file(node->open(K_O_CREAT | K_O_RDWR));
    if (!file) {
        testFail("long-path file could not be created");
        cleanupRoot(base);
        return;
    }
    U8 payload[] = {1, 2, 3, 4};
    expectU32("write long-path file", file->writeNative(payload, sizeof(payload)), sizeof(payload));
    file->close();
    file->reopen();
    U8 actual[sizeof(payload)] = {};
    expectU32("read reopened long-path file", file->readNative(actual, sizeof(actual)), sizeof(actual));
    if (memcmp(actual, payload, sizeof(payload))) {
        testFail("long-path file contents changed");
    }
    file.reset();
    expectZero("set long-path timestamp", node->setTimes(1600000000, 0, 1600000000, 0));
    expectZero("write long-path metadata", Fs::setXAttr(node, B("user.WINEREPARSE"), payload, sizeof(payload)));
    BString renamed = directory + "/renamed";
    expectZero("rename long-path file and metadata", node->rename(renamed));

    // Reload so the checks exercise directory enumeration, native stat, and
    // metadata reads, rather than the cached FsNode state.
    node.reset();
    Fs::shutDown();
    Fs::initFileSystem(root);
    node = Fs::getNodeFromLocalPath(B(""), renamed, false);
    if (!node) {
        testFail("long-path file was not found after filesystem reload");
        cleanupRoot(base);
        return;
    }
    expectU64("stat long-path file size", node->length(), sizeof(payload));
    expectU64("stat long-path timestamp", node->lastModified(), 1600000000000ULL);
    std::vector<U8> metadata;
    expectZero("read long-path metadata", Fs::getXAttr(node, B("user.WINEREPARSE"), metadata));
    expectBytes("long-path metadata survived rename", metadata, payload, sizeof(payload));
    if (!Fs::doesNativePathExist(node->nativePath) || !node->remove()) {
        testFail("long-path file could not be accessed or deleted");
    }
    std::shared_ptr<FsNode> dir = Fs::getNodeFromLocalPath(B(""), directory, false);
    expectZero("remove long-path directory and metadata", dir->removeDir());
    cleanupRoot(base);
    if (Fs::doesNativePathExist(base)) {
        testFail("long-path test tree could not be removed");
    }
}

void testUtf8NamesSurviveNativeFilesystemReload() {
    BString root = B("tmp/test-utf8-native-file-name-root");
    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));

    BString utf8Name = BString::copy("\xC3\xA9" "a.tmp");
    BString path = B("/tmp/") + utf8Name;
    std::shared_ptr<FsNode> node = addRegularFile(path);
    if (!node) {
        testFail("UTF-8 file node was not created");
        cleanupRoot(root);
        return;
    }
    FsOpenNode* openNode = node->open(K_O_CREAT | K_O_RDWR);
    if (!openNode) {
        testFail("UTF-8 file could not be opened");
        cleanupRoot(root);
        return;
    }
    FsOpenNode::destroy(openNode);

    Fs::shutDown();
    initTestFileSystem(root);
    if (!Fs::getNodeFromLocalPath(B(""), path, false)) {
        testFail("UTF-8 file was not found after native filesystem reload");
    }

    cleanupRoot(root);
}

void testTrailingDotNamesCanBeUnlinked() {
    BString root = B("tmp/test-trailing-dot-file-name-root");
    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp"));

    std::shared_ptr<FsNode> node = addRegularFile(B("/tmp/a.."));
    if (!node) {
        testFail("trailing-dot file node was not created");
        cleanupRoot(root);
        return;
    }
    FsOpenNode* openNode = node->open(K_O_CREAT | K_O_RDWR);
    if (!openNode) {
        testFail("trailing-dot file could not be opened");
        cleanupRoot(root);
        return;
    }
    FsOpenNode::destroy(openNode);

    if (!node->remove()) {
        testFail("trailing-dot file could not be removed");
    }
    Fs::shutDown();
    initTestFileSystem(root);
    if (Fs::getNodeFromLocalPath(B(""), B("/tmp/a.."), false)) {
        testFail("trailing-dot file was found after removal and reload");
    }

    cleanupRoot(root);
}

void testDirectorySeekCanStoreOpaquePosition() {
    BString root = B("tmp/test-directory-opaque-position-root");
    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp/dir"));

    std::shared_ptr<FsNode> node = Fs::getNodeFromLocalPath(B(""), B("/tmp/dir"), false);
    if (!node) {
        testFail("directory node was not found");
        cleanupRoot(root);
        return;
    }

    FsOpenNode* openNode = node->open(K_O_RDONLY);
    if (!openNode) {
        testFail("directory could not be opened");
        cleanupRoot(root);
        return;
    }

    expectU32("seek directory opaque position", (U32)openNode->seek(0xbeef), 0xbeef);
    expectU32("get directory opaque position", (U32)openNode->getFilePointer(), 0xbeef);
    FsOpenNode::destroy(openNode);

    cleanupRoot(root);
}

void testInotifyReportsChildDirectoryCreate() {
    TestContext& context = testContext();
    KMemory* memory = context.memory;

    BString root = B("tmp/test-inotify-directory-create-root");
    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp/watch"));
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KProcessPtr process = KProcess::create();
    process->memory = memory;
    KThread* thread = process->createThread();
    ChangeThread current(thread);

    U32 fd = KInotifyObject::create(thread, 0);
    if ((S32)fd < 0) {
        testFail("inotify fd was not created, got %d (0x%X)", (S32)fd, fd);
        cleanupRoot(root);
        return;
    }

    U32 wd = KInotifyObject::addWatch(thread, fd, B("/tmp/watch"), K_IN_CREATE);
    if ((S32)wd < 0) {
        testFail("inotify watch was not added, got %d (0x%X)", (S32)wd, wd);
        cleanupRoot(root);
        return;
    }

    expectZero("mkdir watched child", process->mkdir(B("/tmp/watch/child"), 0777));
    if (!process->getFileDescriptor(fd)->kobject->isReadReady()) {
        testFail("inotify fd was not readable after watched mkdir");
    }

    U32 read = process->read(thread, fd, BUFFER, 64);
    expectU32("read inotify event length", read, 24);
    expectU32("event watch descriptor", memory->readd(BUFFER), wd);
    expectU32("event mask", memory->readd(BUFFER + 4), K_IN_CREATE | K_IN_ISDIR);
    expectU32("event cookie", memory->readd(BUFFER + 8), 0);
    expectU32("event name length", memory->readd(BUFFER + 12), 8);
    if (strcmp(memory->readString(BUFFER + 16).c_str(), "child")) {
        testFail("event name expected child, got %s", memory->readString(BUFFER + 16).c_str());
    }

    process->close(fd);
    process->removeThread(thread);
    delete thread;
    KSystem::eraseProcess(process->id);
    process->memory = nullptr;
    cleanupRoot(root);
}

void testInotifyReportsChildFileCreate() {
    TestContext& context = testContext();
    KMemory* memory = context.memory;

    BString root = B("tmp/test-inotify-file-create-root");
    cleanupRoot(root);
    Fs::initFileSystem(root);
    Fs::makeLocalDirs(B("/tmp/watch"));
    Fs::makeLocalDirs(B("/proc"));
    KSystem::procNode = Fs::getNodeFromLocalPath(B(""), B("/proc"), false);

    KProcessPtr process = KProcess::create();
    process->memory = memory;
    KThread* thread = process->createThread();
    ChangeThread current(thread);

    U32 fd = KInotifyObject::create(thread, 0);
    if ((S32)fd < 0) {
        testFail("inotify fd was not created, got %d (0x%X)", (S32)fd, fd);
        cleanupRoot(root);
        return;
    }

    U32 wd = KInotifyObject::addWatch(thread, fd, B("/tmp/watch"), K_IN_CREATE);
    if ((S32)wd < 0) {
        testFail("inotify watch was not added, got %d (0x%X)", (S32)wd, wd);
        cleanupRoot(root);
        return;
    }

    U32 fileFd = process->open(B("/tmp/watch/file"), K_O_CREAT | K_O_RDWR, 0666);
    if ((S32)fileFd < 0) {
        testFail("watched file was not created, got %d (0x%X)", (S32)fileFd, fileFd);
        cleanupRoot(root);
        return;
    }
    process->close(fileFd);

    if (!process->getFileDescriptor(fd)->kobject->isReadReady()) {
        testFail("inotify fd was not readable after watched file create");
    } else {
        U32 read = process->read(thread, fd, BUFFER, 64);
        expectU32("read file create inotify event length", read, 24);
        expectU32("file create event watch descriptor", memory->readd(BUFFER), wd);
        expectU32("file create event mask", memory->readd(BUFFER + 4), K_IN_CREATE);
        expectU32("file create event cookie", memory->readd(BUFFER + 8), 0);
        expectU32("file create event name length", memory->readd(BUFFER + 12), 8);
        if (strcmp(memory->readString(BUFFER + 16).c_str(), "file")) {
            testFail("file create event name expected file, got %s", memory->readString(BUFFER + 16).c_str());
        }
    }

    process->close(fd);
    process->removeThread(thread);
    delete thread;
    KSystem::eraseProcess(process->id);
    process->memory = nullptr;
    cleanupRoot(root);
}

void testInotifyReportsFileRenamePair() {
    TestContext& context = testContext();
    KMemory* memory = context.memory;

    BString root = B("tmp/test-inotify-file-rename-root");
    cleanupRoot(root);
    Fs::initFileSystem(root);
    Fs::makeLocalDirs(B("/tmp/watch"));
    Fs::makeLocalDirs(B("/proc"));
    KSystem::procNode = Fs::getNodeFromLocalPath(B(""), B("/proc"), false);

    KProcessPtr process = KProcess::create();
    process->memory = memory;
    KThread* thread = process->createThread();
    ChangeThread current(thread);

    U32 fileFd = process->open(B("/tmp/watch/old"), K_O_CREAT | K_O_RDWR, 0666);
    if ((S32)fileFd < 0) {
        testFail("file to rename was not created, got %d (0x%X)", (S32)fileFd, fileFd);
        cleanupRoot(root);
        return;
    }
    process->close(fileFd);

    U32 fd = KInotifyObject::create(thread, 0);
    U32 wd = KInotifyObject::addWatch(thread, fd, B("/tmp/watch"), K_IN_MOVED_FROM | K_IN_MOVED_TO);
    if ((S32)fd < 0 || (S32)wd < 0) {
        testFail("inotify file rename watch setup failed, fd=%d wd=%d", (S32)fd, (S32)wd);
        cleanupRoot(root);
        return;
    }

    expectZero("rename watched file", process->rename(B("/tmp/watch/old"), B("/tmp/watch/new")));
    if (!process->getFileDescriptor(fd)->kobject->isReadReady()) {
        testFail("inotify fd was not readable after watched file rename");
    } else {
        U32 read = process->read(thread, fd, BUFFER, 64);
        expectU32("read file rename inotify event length", read, 40);
        expectU32("file rename old watch descriptor", memory->readd(BUFFER), wd);
        expectU32("file rename old event mask", memory->readd(BUFFER + 4), K_IN_MOVED_FROM);
        U32 cookie = memory->readd(BUFFER + 8);
        if (!cookie) {
            testFail("file rename event cookie was zero");
        }
        expectU32("file rename old name length", memory->readd(BUFFER + 12), 4);
        if (strcmp(memory->readString(BUFFER + 16).c_str(), "old")) {
            testFail("file rename old event name expected old, got %s", memory->readString(BUFFER + 16).c_str());
        }

        U32 second = BUFFER + 20;
        expectU32("file rename new watch descriptor", memory->readd(second), wd);
        expectU32("file rename new event mask", memory->readd(second + 4), K_IN_MOVED_TO);
        expectU32("file rename new event cookie", memory->readd(second + 8), cookie);
        expectU32("file rename new name length", memory->readd(second + 12), 4);
        if (strcmp(memory->readString(second + 16).c_str(), "new")) {
            testFail("file rename new event name expected new, got %s", memory->readString(second + 16).c_str());
        }
    }

    process->close(fd);
    process->removeThread(thread);
    delete thread;
    KSystem::eraseProcess(process->id);
    process->memory = nullptr;
    cleanupRoot(root);
}

void testInotifyReportsRenameAtPair() {
    TestContext& context = testContext();
    KMemory* memory = context.memory;

    BString root = B("tmp/test-inotify-renameat-root");
    cleanupRoot(root);
    Fs::initFileSystem(root);
    Fs::makeLocalDirs(B("/tmp/watch"));
    Fs::makeLocalDirs(B("/proc"));
    KSystem::procNode = Fs::getNodeFromLocalPath(B(""), B("/proc"), false);

    KProcessPtr process = KProcess::create();
    process->memory = memory;
    process->currentDirectory = B("/tmp/watch");
    KThread* thread = process->createThread();
    ChangeThread current(thread);

    U32 fileFd = process->open(B("old"), K_O_CREAT | K_O_RDWR, 0666);
    if ((S32)fileFd < 0) {
        testFail("renameat file was not created, got %d (0x%X)", (S32)fileFd, fileFd);
        cleanupRoot(root);
        return;
    }
    process->close(fileFd);

    U32 fd = KInotifyObject::create(thread, 0);
    U32 wd = KInotifyObject::addWatch(thread, fd, B("."), K_IN_MOVED_FROM | K_IN_MOVED_TO);
    if ((S32)fd < 0 || (S32)wd < 0) {
        testFail("inotify renameat watch setup failed, fd=%d wd=%d", (S32)fd, (S32)wd);
        cleanupRoot(root);
        return;
    }

    expectZero("renameat watched file", process->renameat(-100, B("old"), -100, B("new")));
    if (!process->getFileDescriptor(fd)->kobject->isReadReady()) {
        testFail("inotify fd was not readable after watched renameat");
    } else {
        U32 read = process->read(thread, fd, BUFFER, 64);
        expectU32("read renameat inotify event length", read, 40);
        expectU32("renameat old watch descriptor", memory->readd(BUFFER), wd);
        expectU32("renameat old event mask", memory->readd(BUFFER + 4), K_IN_MOVED_FROM);
        U32 cookie = memory->readd(BUFFER + 8);
        if (!cookie) {
            testFail("renameat event cookie was zero");
        }

        U32 second = BUFFER + 20;
        expectU32("renameat new watch descriptor", memory->readd(second), wd);
        expectU32("renameat new event mask", memory->readd(second + 4), K_IN_MOVED_TO);
        expectU32("renameat new event cookie", memory->readd(second + 8), cookie);
    }

    process->close(fd);
    process->removeThread(thread);
    delete thread;
    KSystem::eraseProcess(process->id);
    process->memory = nullptr;
    cleanupRoot(root);
}

void testInotifyReportsFchmodAttrib() {
    TestContext& context = testContext();
    KMemory* memory = context.memory;

    BString root = B("tmp/test-inotify-fchmod-attrib-root");
    cleanupRoot(root);
    Fs::initFileSystem(root);
    Fs::makeLocalDirs(B("/tmp/watch"));
    Fs::makeLocalDirs(B("/proc"));
    KSystem::procNode = Fs::getNodeFromLocalPath(B(""), B("/proc"), false);

    KProcessPtr process = KProcess::create();
    process->memory = memory;
    KThread* thread = process->createThread();
    ChangeThread current(thread);

    U32 fileFd = process->open(B("/tmp/watch/file"), K_O_CREAT | K_O_RDWR, 0666);
    if ((S32)fileFd < 0) {
        testFail("fchmod file was not created, got %d (0x%X)", (S32)fileFd, fileFd);
        cleanupRoot(root);
        return;
    }

    U32 fd = KInotifyObject::create(thread, 0);
    U32 wd = KInotifyObject::addWatch(thread, fd, B("/tmp/watch"), K_IN_ATTRIB);
    if ((S32)fd < 0 || (S32)wd < 0) {
        testFail("inotify fchmod watch setup failed, fd=%d wd=%d", (S32)fd, (S32)wd);
        cleanupRoot(root);
        return;
    }

    expectZero("fchmod watched file", process->fchmod(fileFd, 0400));
    if (!process->getFileDescriptor(fd)->kobject->isReadReady()) {
        testFail("inotify fd was not readable after watched fchmod");
    } else {
        U32 read = process->read(thread, fd, BUFFER, 64);
        expectU32("read fchmod inotify event length", read, 24);
        expectU32("fchmod event watch descriptor", memory->readd(BUFFER), wd);
        expectU32("fchmod event mask", memory->readd(BUFFER + 4), K_IN_ATTRIB);
        expectU32("fchmod event cookie", memory->readd(BUFFER + 8), 0);
        if (strcmp(memory->readString(BUFFER + 16).c_str(), "file")) {
            testFail("fchmod event name expected file, got %s", memory->readString(BUFFER + 16).c_str());
        }
    }

    process->close(fd);
    process->close(fileFd);
    process->removeThread(thread);
    delete thread;
    KSystem::eraseProcess(process->id);
    process->memory = nullptr;
    cleanupRoot(root);
}

void testInotifyReportsFileWriteModify() {
    TestContext& context = testContext();
    KMemory* memory = context.memory;

    BString root = B("tmp/test-inotify-file-write-modify-root");
    cleanupRoot(root);
    Fs::initFileSystem(root);
    Fs::makeLocalDirs(B("/tmp/watch"));
    Fs::makeLocalDirs(B("/proc"));
    KSystem::procNode = Fs::getNodeFromLocalPath(B(""), B("/proc"), false);

    KProcessPtr process = KProcess::create();
    process->memory = memory;
    KThread* thread = process->createThread();
    ChangeThread current(thread);

    U32 fileFd = process->open(B("/tmp/watch/file"), K_O_CREAT | K_O_RDWR, 0666);
    if ((S32)fileFd < 0) {
        testFail("file to write was not created, got %d (0x%X)", (S32)fileFd, fileFd);
        cleanupRoot(root);
        return;
    }

    U32 fd = KInotifyObject::create(thread, 0);
    U32 wd = KInotifyObject::addWatch(thread, fd, B("/tmp/watch"), K_IN_MODIFY);
    if ((S32)fd < 0 || (S32)wd < 0) {
        testFail("inotify file write watch setup failed, fd=%d wd=%d", (S32)fd, (S32)wd);
        cleanupRoot(root);
        return;
    }

    memory->writeb(BUFFER, 0x5a);
    expectU32("write watched file", process->write(thread, fileFd, BUFFER, 1), 1);
    if (!process->getFileDescriptor(fd)->kobject->isReadReady()) {
        testFail("inotify fd was not readable after watched file write");
    } else {
        U32 read = process->read(thread, fd, BUFFER, 64);
        expectU32("read file write inotify event length", read, 24);
        expectU32("file write event watch descriptor", memory->readd(BUFFER), wd);
        expectU32("file write event mask", memory->readd(BUFFER + 4), K_IN_MODIFY);
        expectU32("file write event cookie", memory->readd(BUFFER + 8), 0);
        if (strcmp(memory->readString(BUFFER + 16).c_str(), "file")) {
            testFail("file write event name expected file, got %s", memory->readString(BUFFER + 16).c_str());
        }
    }

    process->close(fd);
    process->close(fileFd);
    process->removeThread(thread);
    delete thread;
    KSystem::eraseProcess(process->id);
    process->memory = nullptr;
    cleanupRoot(root);
}

void testInotifyReportsCrossDirectoryMoveSides() {
    TestContext& context = testContext();
    KMemory* memory = context.memory;

    BString root = B("tmp/test-inotify-cross-directory-move-root");
    cleanupRoot(root);
    Fs::initFileSystem(root);
    Fs::makeLocalDirs(B("/tmp/watch/sub"));
    Fs::makeLocalDirs(B("/proc"));
    KSystem::procNode = Fs::getNodeFromLocalPath(B(""), B("/proc"), false);

    KProcessPtr process = KProcess::create();
    process->memory = memory;
    KThread* thread = process->createThread();
    ChangeThread current(thread);

    U32 fileFd = process->open(B("/tmp/watch/file"), K_O_CREAT | K_O_RDWR, 0666);
    if ((S32)fileFd < 0) {
        testFail("cross-directory move file was not created, got %d (0x%X)", (S32)fileFd, fileFd);
        cleanupRoot(root);
        return;
    }
    process->close(fileFd);

    U32 fd = KInotifyObject::create(thread, 0);
    U32 wd = KInotifyObject::addWatch(thread, fd, B("/tmp/watch"), K_IN_MOVED_FROM | K_IN_MOVED_TO);
    if ((S32)fd < 0 || (S32)wd < 0) {
        testFail("inotify cross-directory move watch setup failed, fd=%d wd=%d", (S32)fd, (S32)wd);
        cleanupRoot(root);
        return;
    }

    expectZero("move watched file out", process->rename(B("/tmp/watch/file"), B("/tmp/watch/sub/file")));
    if (!process->getFileDescriptor(fd)->kobject->isReadReady()) {
        testFail("inotify fd was not readable after moving watched file out");
    } else {
        U32 read = process->read(thread, fd, BUFFER, 64);
        expectU32("read move-out inotify event length", read, 24);
        expectU32("move-out event watch descriptor", memory->readd(BUFFER), wd);
        expectU32("move-out event mask", memory->readd(BUFFER + 4), K_IN_MOVED_FROM);
        if (strcmp(memory->readString(BUFFER + 16).c_str(), "file")) {
            testFail("move-out event name expected file, got %s", memory->readString(BUFFER + 16).c_str());
        }
    }

    expectZero("move watched file in", process->rename(B("/tmp/watch/sub/file"), B("/tmp/watch/file")));
    if (!process->getFileDescriptor(fd)->kobject->isReadReady()) {
        testFail("inotify fd was not readable after moving watched file in");
    } else {
        U32 read = process->read(thread, fd, BUFFER, 64);
        expectU32("read move-in inotify event length", read, 24);
        expectU32("move-in event watch descriptor", memory->readd(BUFFER), wd);
        expectU32("move-in event mask", memory->readd(BUFFER + 4), K_IN_MOVED_TO);
        if (strcmp(memory->readString(BUFFER + 16).c_str(), "file")) {
            testFail("move-in event name expected file, got %s", memory->readString(BUFFER + 16).c_str());
        }
    }

    process->close(fd);
    process->removeThread(thread);
    delete thread;
    KSystem::eraseProcess(process->id);
    process->memory = nullptr;
    cleanupRoot(root);
}

void testInotifyReportsLinkCreate() {
    TestContext& context = testContext();
    KMemory* memory = context.memory;

    BString root = B("tmp/test-inotify-link-create-root");
    cleanupRoot(root);
    Fs::initFileSystem(root);
    Fs::makeLocalDirs(B("/tmp/watch"));
    Fs::makeLocalDirs(B("/proc"));
    KSystem::procNode = Fs::getNodeFromLocalPath(B(""), B("/proc"), false);

    KProcessPtr process = KProcess::create();
    process->memory = memory;
    KThread* thread = process->createThread();
    ChangeThread current(thread);

    U32 fileFd = process->open(B("/tmp/source"), K_O_CREAT | K_O_RDWR, 0666);
    if ((S32)fileFd < 0) {
        testFail("hard-link source was not created, got %d (0x%X)", (S32)fileFd, fileFd);
        cleanupRoot(root);
        return;
    }
    process->close(fileFd);

    U32 fd = KInotifyObject::create(thread, 0);
    U32 wd = KInotifyObject::addWatch(thread, fd, B("/tmp/watch"), K_IN_CREATE);
    if ((S32)fd < 0 || (S32)wd < 0) {
        testFail("inotify hard-link watch setup failed, fd=%d wd=%d", (S32)fd, (S32)wd);
        cleanupRoot(root);
        return;
    }

    expectZero("create watched hard link", process->link(B("/tmp/source"), B("/tmp/watch/link")));
    if (!process->getFileDescriptor(fd)->kobject->isReadReady()) {
        testFail("inotify fd was not readable after watched hard-link create");
    } else {
        U32 read = process->read(thread, fd, BUFFER, 64);
        expectU32("read hard-link create inotify event length", read, 24);
        expectU32("hard-link create event watch descriptor", memory->readd(BUFFER), wd);
        expectU32("hard-link create event mask", memory->readd(BUFFER + 4), K_IN_CREATE);
        if (strcmp(memory->readString(BUFFER + 16).c_str(), "link")) {
            testFail("hard-link create event name expected link, got %s", memory->readString(BUFFER + 16).c_str());
        }
    }

    process->close(fd);
    process->removeThread(thread);
    delete thread;
    KSystem::eraseProcess(process->id);
    process->memory = nullptr;
    cleanupRoot(root);
}

void testInotifyReportsUnlinkAtDelete() {
    TestContext& context = testContext();
    KMemory* memory = context.memory;

    BString root = B("tmp/test-inotify-unlinkat-delete-root");
    cleanupRoot(root);
    Fs::initFileSystem(root);
    Fs::makeLocalDirs(B("/tmp/watch/dir"));
    Fs::makeLocalDirs(B("/proc"));
    KSystem::procNode = Fs::getNodeFromLocalPath(B(""), B("/proc"), false);

    KProcessPtr process = KProcess::create();
    process->memory = memory;
    KThread* thread = process->createThread();
    ChangeThread current(thread);

    U32 fileFd = process->open(B("/tmp/watch/file"), K_O_CREAT | K_O_RDWR, 0666);
    if ((S32)fileFd < 0) {
        testFail("unlinkat file was not created, got %d (0x%X)", (S32)fileFd, fileFd);
        cleanupRoot(root);
        return;
    }
    process->close(fileFd);

    U32 fd = KInotifyObject::create(thread, 0);
    U32 wd = KInotifyObject::addWatch(thread, fd, B("/tmp/watch"), K_IN_DELETE);
    if ((S32)fd < 0 || (S32)wd < 0) {
        testFail("inotify unlinkat watch setup failed, fd=%d wd=%d", (S32)fd, (S32)wd);
        cleanupRoot(root);
        return;
    }

    expectZero("unlinkat watched file", process->unlinkat(-100, B("/tmp/watch/file"), 0));
    if (!process->getFileDescriptor(fd)->kobject->isReadReady()) {
        testFail("inotify fd was not readable after watched file unlinkat");
    } else {
        U32 read = process->read(thread, fd, BUFFER, 64);
        expectU32("read file unlinkat inotify event length", read, 24);
        expectU32("file unlinkat event watch descriptor", memory->readd(BUFFER), wd);
        expectU32("file unlinkat event mask", memory->readd(BUFFER + 4), K_IN_DELETE);
        if (strcmp(memory->readString(BUFFER + 16).c_str(), "file")) {
            testFail("file unlinkat event name expected file, got %s", memory->readString(BUFFER + 16).c_str());
        }
    }

    expectZero("unlinkat watched directory", process->unlinkat(-100, B("/tmp/watch/dir"), 0x200));
    if (!process->getFileDescriptor(fd)->kobject->isReadReady()) {
        testFail("inotify fd was not readable after watched directory unlinkat");
    } else {
        U32 read = process->read(thread, fd, BUFFER, 64);
        expectU32("read directory unlinkat inotify event length", read, 20);
        expectU32("directory unlinkat event watch descriptor", memory->readd(BUFFER), wd);
        expectU32("directory unlinkat event mask", memory->readd(BUFFER + 4), K_IN_DELETE | K_IN_ISDIR);
        if (strcmp(memory->readString(BUFFER + 16).c_str(), "dir")) {
            testFail("directory unlinkat event name expected dir, got %s", memory->readString(BUFFER + 16).c_str());
        }
    }

    process->close(fd);
    process->removeThread(thread);
    delete thread;
    KSystem::eraseProcess(process->id);
    process->memory = nullptr;
    cleanupRoot(root);
}

void testInotifyFollowsWatchedSymlinkTarget() {
    TestContext& context = testContext();
    KMemory* memory = context.memory;

    BString root = B("tmp/test-inotify-symlink-watch-root");
    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp/watch-target"));
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KProcessPtr process = KProcess::create();
    process->memory = memory;
    KThread* thread = process->createThread();
    ChangeThread current(thread);

    expectZero("symlink watched directory", process->symlink(B("/tmp/watch-target"), B("/tmp/watch-link")));

    U32 fd = KInotifyObject::create(thread, 0);
    if ((S32)fd < 0) {
        testFail("inotify fd was not created, got %d (0x%X)", (S32)fd, fd);
        cleanupRoot(root);
        return;
    }

    U32 wd = KInotifyObject::addWatch(thread, fd, B("/tmp/watch-link"), K_IN_CREATE | K_IN_MOVED_TO);
    if ((S32)wd < 0) {
        testFail("inotify watch was not added, got %d (0x%X)", (S32)wd, wd);
        cleanupRoot(root);
        return;
    }

    expectZero("mkdir watched symlink target child", process->mkdir(B("/tmp/watch-target/child"), 0777));
    if (!process->getFileDescriptor(fd)->kobject->isReadReady()) {
        testFail("inotify fd was not readable after watched symlink target mkdir");
        process->close(fd);
        process->removeThread(thread);
        delete thread;
        KSystem::eraseProcess(process->id);
        process->memory = nullptr;
        cleanupRoot(root);
        return;
    }

    U32 read = process->read(thread, fd, BUFFER, 64);
    expectU32("read symlink inotify event length", read, 24);
    expectU32("symlink event watch descriptor", memory->readd(BUFFER), wd);
    expectU32("symlink event mask", memory->readd(BUFFER + 4), K_IN_CREATE | K_IN_ISDIR);
    expectU32("symlink event cookie", memory->readd(BUFFER + 8), 0);
    expectU32("symlink event name length", memory->readd(BUFFER + 12), 8);
    if (strcmp(memory->readString(BUFFER + 16).c_str(), "child")) {
        testFail("symlink event name expected child, got %s", memory->readString(BUFFER + 16).c_str());
    }

    expectZero("mkdir through watched symlink", process->mkdir(B("/tmp/watch-link/alias-child"), 0777));
    if (!process->getFileDescriptor(fd)->kobject->isReadReady()) {
        testFail("inotify fd was not readable after mkdir through watched symlink");
    } else {
        read = process->read(thread, fd, BUFFER, 64);
        expectU32("read symlink-alias inotify event length", read, 28);
        expectU32("symlink-alias event watch descriptor", memory->readd(BUFFER), wd);
        expectU32("symlink-alias event mask", memory->readd(BUFFER + 4), K_IN_CREATE | K_IN_ISDIR);
        expectU32("symlink-alias event cookie", memory->readd(BUFFER + 8), 0);
        expectU32("symlink-alias event name length", memory->readd(BUFFER + 12), 12);
    if (strcmp(memory->readString(BUFFER + 16).c_str(), "alias-child")) {
            testFail("symlink-alias event name expected alias-child, got %s", memory->readString(BUFFER + 16).c_str());
        }
    }

    U32 fileFd = process->open(B("/tmp/source"), K_O_CREAT | K_O_RDWR, 0666);
    if ((S32)fileFd < 0) {
        testFail("symlink rename source was not created, got %d (0x%X)", (S32)fileFd, fileFd);
    } else {
        process->close(fileFd);
        expectZero("rename into watched symlink", process->rename(B("/tmp/source"), B("/tmp/watch-link/renamed")));
        if (!process->getFileDescriptor(fd)->kobject->isReadReady()) {
            testFail("inotify fd was not readable after rename into watched symlink");
        } else {
            read = process->read(thread, fd, BUFFER, 64);
            expectU32("read symlink rename inotify event length", read, 24);
            expectU32("symlink rename event watch descriptor", memory->readd(BUFFER), wd);
            expectU32("symlink rename event mask", memory->readd(BUFFER + 4), K_IN_MOVED_TO);
            if (strcmp(memory->readString(BUFFER + 16).c_str(), "renamed")) {
                testFail("symlink rename event name expected renamed, got %s", memory->readString(BUFFER + 16).c_str());
            }
        }
    }

    process->close(fd);
    process->removeThread(thread);
    delete thread;
    KSystem::eraseProcess(process->id);
    process->memory = nullptr;
    cleanupRoot(root);
}

void testInotifyPollReportsChildDirectoryDelete() {
    TestContext& context = testContext();
    KMemory* memory = context.memory;

    BString root = B("tmp/test-inotify-directory-delete-root");
    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp/watch"));
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KProcessPtr process = KProcess::create();
    process->memory = memory;
    KThread* thread = process->createThread();
    ChangeThread current(thread);

    U32 fd = KInotifyObject::create(thread, 0);
    if ((S32)fd < 0) {
        testFail("inotify fd was not created, got %d (0x%X)", (S32)fd, fd);
        cleanupRoot(root);
        return;
    }

    U32 wd = KInotifyObject::addWatch(thread, fd, B("/tmp/watch"), K_IN_DELETE);
    if ((S32)wd < 0) {
        testFail("inotify watch was not added, got %d (0x%X)", (S32)wd, wd);
        cleanupRoot(root);
        return;
    }

    KPollData pollData = {};
    pollData.fd = fd;
    pollData.events = K_POLLIN;
    expectU32("poll before watched rmdir", internal_poll(thread, &pollData, 1, 0), 0);
    expectU32("poll before watched rmdir revents", pollData.revents, 0);

    expectZero("mkdir watched child before delete", process->mkdir(B("/tmp/watch/child"), 0777));
    expectZero("rmdir watched child", process->rmdir(B("/tmp/watch/child")));

    pollData.revents = 0;
    expectU32("poll after watched rmdir", internal_poll(thread, &pollData, 1, 0), 1);
    expectU32("poll after watched rmdir revents", pollData.revents, K_POLLIN);

    U32 read = process->read(thread, fd, BUFFER, 64);
    expectU32("read inotify delete event length", read, 24);
    expectU32("delete event watch descriptor", memory->readd(BUFFER), wd);
    expectU32("delete event mask", memory->readd(BUFFER + 4), K_IN_DELETE | K_IN_ISDIR);
    expectU32("delete event cookie", memory->readd(BUFFER + 8), 0);
    expectU32("delete event name length", memory->readd(BUFFER + 12), 8);
    if (strcmp(memory->readString(BUFFER + 16).c_str(), "child")) {
        testFail("delete event name expected child, got %s", memory->readString(BUFFER + 16).c_str());
    }

    process->close(fd);
    process->removeThread(thread);
    delete thread;
    KSystem::eraseProcess(process->id);
    process->memory = nullptr;
    cleanupRoot(root);
}

void testInotifyAsyncSignalsSigioOnDelete() {
    TestContext& context = testContext();
    KMemory* memory = context.memory;

    BString root = B("tmp/test-inotify-async-sigio-root");
    cleanupRoot(root);
    initTestFileSystem(root);
    Fs::makeLocalDirs(B("/tmp/watch"));
    Fs::makeLocalDirs(B("/proc"));
    setTestProcNode();

    KProcessPtr process = KProcess::create();
    process->memory = memory;
    KThread* thread = process->createThread();
    ChangeThread current(thread);
    U64 oldSigMask = thread->sigMask;
    const U64 sigioBit = 1ULL << (K_SIGIO - 1);

    U32 fd = KInotifyObject::create(thread, 0);
    if ((S32)fd < 0) {
        testFail("inotify fd was not created, got %d (0x%X)", (S32)fd, fd);
        cleanupRoot(root);
        return;
    }

    U32 wd = KInotifyObject::addWatch(thread, fd, B("/tmp/watch"), K_IN_DELETE);
    if ((S32)wd < 0) {
        testFail("inotify watch was not added, got %d (0x%X)", (S32)wd, wd);
        cleanupRoot(root);
        return;
    }

    if (thread->cpu) {
        thread->cpu->reg[3].u32 = fd;
    }
    thread->sigMask |= sigioBit;
    expectZero("inotify fcntl F_SETSIG SIGIO", process->fcntrl(thread, fd, K_F_SETSIG, K_SIGIO));
    expectZero("inotify fcntl F_SETFL O_ASYNC", process->fcntrl(thread, fd, K_F_SETFL, K_O_ASYNC));

    expectZero("mkdir watched async child before delete", process->mkdir(B("/tmp/watch/child"), 0777));
    expectZero("rmdir watched async child", process->rmdir(B("/tmp/watch/child")));

    if (!(process->pendingSignals & sigioBit)) {
        testFail("inotify async delete did not signal SIGIO");
    }
    U32 sigioInfo[K_SIG_INFO_SIZE] = {};
    {
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(process->pendingSignalsMutex);
        process->pendingSignalQueue.take(process->pendingSignals, K_SIGIO, sigioInfo);
    }
    expectU32("inotify async SIGIO code", sigioInfo[2], K_POLL_IN);
    expectU32("inotify async SIGIO band", sigioInfo[3], 0);
    expectU32("inotify async SIGIO fd", sigioInfo[4], fd);

    thread->sigMask = oldSigMask;
    process->close(fd);
    process->removeThread(thread);
    delete thread;
    KSystem::eraseProcess(process->id);
    process->memory = nullptr;
    cleanupRoot(root);
}

namespace {
class PartialWriteStream final : public FsVirtualOpenNode {
public:
    PartialWriteStream() : FsVirtualOpenNode(
        std::make_shared<FsMemNode>(0, 0, B("/test-partial-write")), K_O_WRONLY) {}

    U32 readNative(U8*, U32) override { return -K_EINVAL; }
    U32 writeNative(U8* data, U32 len) override {
        if (calls++ == failCall) {
            return failure;
        }
        bytes.insert(bytes.end(), data, data + len);
        return len;
    }

    U32 calls = 0;
    U32 failCall = 1;
    U32 failure = -K_EWOULDBLOCK;
    std::vector<U8> bytes;
};
}

void testGuestWritePreservesPartialProgress() {
    TestContext& context = testContext();
    // A single guest write is split at guest page boundaries. Filling an audio
    // queue on one chunk must not cause the already accepted prefix to be retried.
    for (U32 offset : {0u, 8u, K_PAGE_SIZE - 8u}) {
        const U32 address = TEST_HEAP_ADDRESS + offset;
        const U32 length = K_PAGE_SIZE * 2;
        const U32 firstChunk = K_PAGE_SIZE - offset;
        std::vector<U8> input(length);
        for (U32 i = 0; i < length; ++i) {
            input[i] = (U8)((i * 37 + i / K_PAGE_SIZE) & 0xff);
        }
        context.memory->memcpy(address, input.data(), length);

        for (U32 failure : {(U32)-K_EWOULDBLOCK, (U32)-K_EIO, 0u}) {
            PartialWriteStream stream;
            stream.failure = failure;
            U32 result = stream.write(context.thread, address, length, nullptr);
            if (result != firstChunk || stream.bytes.size() != firstChunk) {
                testFail("partial write offset=%u error=%d expected %u accepted bytes, returned %d, stored %zu",
                    offset, (S32)failure, firstChunk, (S32)result, stream.bytes.size());
                continue;
            }
            stream.failCall = 0xffffffffu;
            U32 remaining = stream.write(context.thread, address + result, length - result, nullptr);
            if (remaining != length - result || stream.bytes != input) {
                testFail("partial write retry offset=%u error=%d duplicated or lost data", offset, (S32)failure);
            }
        }

        PartialWriteStream blocked;
        blocked.failCall = 0;
        U32 result = blocked.write(context.thread, address, length, nullptr);
        if (result != (U32)-K_EWOULDBLOCK || !blocked.bytes.empty()) {
            testFail("write with no progress must preserve EWOULDBLOCK");
        }

        PartialWriteStream full;
        full.failCall = 0xffffffffu;
        if (full.write(context.thread, address, length, nullptr) != length || full.bytes != input) {
            testFail("successful cross-page write must return the complete byte count");
        }
    }
}


namespace {

// a disc image of `sectors` data sectors stored as `sectorSize` byte sectors with the user
// data at `dataOffset`: sector 16 holds the primary volume descriptor, every sector starts
// its user data with its own number
std::vector<U8> dataTrackImage(U32 sectors, U32 sectorSize, U32 dataOffset) {
    std::vector<U8> image((size_t)sectors * sectorSize, 0);
    for (U32 sector = 0; sector < sectors; sector++) {
        U8* data = image.data() + (size_t)sector * sectorSize + dataOffset;
        if (sectorSize == DISC_RAW_SECTOR_SIZE) {
            U8* raw = image.data() + (size_t)sector * sectorSize;
            memset(raw + 1, 0xFF, 10); // sync pattern
        }
        if (sector == 16) {
            memcpy(data, "\001CD001", 6);
        } else {
            data[0] = (U8)sector;
        }
    }
    return image;
}

void writeTestFile(const std::filesystem::path& path, const void* data, size_t size) {
    FILE* file = fopen(path.string().c_str(), "wb");
    if (file) {
        fwrite(data, 1, size, file);
        fclose(file);
    }
}

}

void testDiscImageLayouts() {
    std::error_code error;
    std::filesystem::path dir = std::filesystem::temp_directory_path(error) / "boxedwine-discimage-test";
    std::filesystem::remove_all(dir, error);
    std::filesystem::create_directories(dir, error);

    struct Layout { const char* name; U32 sectorSize; U32 dataOffset; U32 mode; };
    const Layout layouts[] = {
        { "iso.iso", 2048, 0, 1 },
        { "mode1.bin", 2352, 16, 1 },
        { "mode2.bin", 2352, 24, 2 },
        { "mode2336.bin", 2336, 8, 2 },
    };
    for (const Layout& layout : layouts) {
        std::vector<U8> image = dataTrackImage(20, layout.sectorSize, layout.dataOffset);
        writeTestFile(dir / layout.name, image.data(), image.size());
        std::shared_ptr<DiscImage> disc = DiscImage::open(BString::copy((dir / layout.name).string().c_str()));
        if (!disc || disc->tracks.size() != 1 || disc->leadOut != 20) {
            testFail("%s did not open as one data track of 20 sectors", layout.name);
            continue;
        }
        if (disc->tracks[0].audio || disc->tracks[0].mode != layout.mode) {
            testFail("%s data track has mode %u, expected %u", layout.name, disc->tracks[0].mode, layout.mode);
        }
        U8 descriptor[6] = {};
        U8 sector3 = 0;
        if (disc->readData(16 * 2048, descriptor, 6) != 6 || memcmp(descriptor, "\001CD001", 6)
                || disc->readData(3 * 2048, &sector3, 1) != 1 || sector3 != 3) {
            testFail("%s does not read user data from where its layout keeps it", layout.name);
        }
    }

    // A BIN is read through the CUE sheet of the same name, which adds its audio track
    std::vector<U8> bin = dataTrackImage(20, 2352, 16);
    bin.resize(bin.size() + 10 * 2352, 0);
    const char* cue = "FILE \"%s\" BINARY\n  TRACK 01 MODE1/2352\n    INDEX 01 00:00:00\n  TRACK 02 AUDIO\n    INDEX 01 00:00:20\n";
    for (const char* name : { "game", "GAME" }) {
        BString binName = BString::copy(name) + (name[0] == 'g' ? ".bin" : ".BIN");
        BString cueName = BString::copy(name) + (name[0] == 'g' ? ".cue" : ".CUE");
        writeTestFile(dir / binName.c_str(), bin.data(), bin.size());
        char text[256];
        snprintf(text, sizeof(text), cue, binName.c_str());
        writeTestFile(dir / cueName.c_str(), text, strlen(text));
        std::shared_ptr<DiscImage> disc = DiscImage::open(BString::copy((dir / binName.c_str()).string().c_str()));
        if (!disc || disc->tracks.size() != 2 || !disc->tracks[1].audio || disc->tracks[1].start != 20 || disc->leadOut != 30) {
            testFail("%s was not read through %s", binName.c_str(), cueName.c_str());
        }
    }
    std::filesystem::remove_all(dir, error);
}

#endif
