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

#ifdef BOXEDWINE_ZLIB

#ifndef __FSZIP_H__
#define __FSZIP_H__

#include "platformBoxedwine.h"
#include <list>
#include <map>
#include <unordered_map>

#undef OF
#define STRICTUNZIP
extern "C"
{
#include "../../lib/zlib/contrib/minizip/unzip.h"
}
#undef OF

class fsZipInfo {
public:
    fsZipInfo() = default;
    BString filename;
    BString link;
    bool isLink = false;
    bool isDirectory = false;
    U64 length = 0;
    U64 compressedLength = 0;
    U64 lastModified = 0;
    U64 offset = 0;
    U64 dataOffset = 0;
    U32 compressionMethod = 0;
};

class FsZip : public std::enable_shared_from_this<FsZip> {
public:
    FsZip() = default;
    ~FsZip();
    bool init(BString zipPath, BString mount);
    unzFile zipfile = nullptr;
    BString zipPath;

    U64 lastZipOffset = 0xFFFFFFFFFFFFFFFFl;
    U64 lastZipFileOffset = 0;

    BOXEDWINE_MUTEX readMutex;

    // fileLength is the entry's inflated size, needed to use the inflated cache.
    S32 readZip(U64 zipOffset, U64 zipFileOffset, U8* buffer, U32 len, U64 fileLength = 0);
    void remove(BString localPath);

    static bool readFileFromZip(BString zipFile, BString file, BString& result);
    static bool extractFileFromZip(BString zipFile, BString file, BString path);
    static BString unzip(BString zipFile, BString path, std::function<void(U32, BString)> percentDone);
    static bool iterateFiles(BString zipFile, std::function<void(BString)> it);
    static bool doesFileExist(BString zipFile, BString file);

    // Most inflated bytes each archive keeps; 0 turns the cache off.
    static U64 inflatedCacheLimit;
    U64 getInflatedCacheSize() const {return inflatedCacheSize;}
private:
    // Wine maps many small libraries and faults them in one page at a time, in
    // scattered order and switching between files. Games read their data files
    // (Quake 2's pak) in a similar way. Each such read would inflate the entry
    // again from its start, or from a checkpoint, and discard the output it
    // skipped. Keep that output instead, and park the inflater when another
    // entry needs it, so most data is inflated only once. Checkpoints still
    // bound the cost of reading data again after it has been evicted.
    static constexpr U32 inflatedSegmentSize = 64 * 1024; // must divide checkpointSpan
    static constexpr size_t maxParkedStreams = 64; // ~56 KiB each
    using SegmentKey = std::pair<U64, U64>; // zip offset, segment index
    struct InflatedSegment {
        std::unique_ptr<U8[]> data;
        U32 length = 0;
        std::list<SegmentKey>::iterator used;
    };
    std::map<SegmentKey, InflatedSegment> inflatedSegments;
    std::list<SegmentKey> inflatedSegmentsByUse; // most recent first
    U64 inflatedCacheSize = 0;
    struct ParkedStream {
        std::shared_ptr<unz_file_snapshot_s> state;
        U64 position = 0;
        U64 used = 0;
    };
    std::unordered_map<U64, ParkedStream> parkedStreams;
    bool parkCurrent = false; // the open entry uses the inflated cache

    bool readCached(U64 zipOffset, U64 zipFileOffset, U8* buffer, U32 len, U64 fileLength);
    bool inflateSegment(U64 zipOffset, U64 segment, U64 fileLength);
    void addInflatedSegment(const SegmentKey& key, std::unique_ptr<U8[]> data, U32 length);
    void dropInflatedSegments(U64 zipOffset);
    void parkStream();

    // At most 128 checkpoints (~7 MiB with zlib's 32 KiB window and 16 KiB
    // input buffer), shared by all entries and handles in this archive.
    static constexpr U64 checkpointSpan = 1024 * 1024;
    static constexpr size_t maxCheckpoints = 128;
    struct Checkpoint {
        std::shared_ptr<unz_file_snapshot_s> state;
        U64 used;
    };
    std::map<std::pair<U64, U64>, Checkpoint> checkpoints;
    U64 checkpointClock = 0;
    bool openZipRead(U64 zipOffset, U64 zipFileOffset);
    bool setupZipRead(U64 zipOffset, U64 zipFileOffset);
    bool finishZipRead();
    S32 readCurrent(U8* buffer, U32 len);
    void saveCheckpoint();
    void resetZipRead();
    BString deleteFilePath;
};
#endif
#endif
