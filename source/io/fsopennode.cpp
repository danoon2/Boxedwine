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

FsOpenNode::FsOpenNode(std::shared_ptr<FsNode> node, U32 flags) : node(node), flags(flags), listNode(this) {
}

FsOpenNode::~FsOpenNode() {
}

void FsOpenNode::destroy(FsOpenNode* openNode) {
    if (openNode) {
        // Keep the node and its lock alive until the host handle is closed.
        std::shared_ptr<FsNode> node = openNode->node;
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(node->openNodesMutex);
        node->removeOpenNode(openNode);
        delete openNode;
    }
}

U32 FsOpenNode::internalRead(KThread* thread, U32 address, U32 len) {
    U32 result = 0;
    KMemory* memory = thread->memory;

    memory->performOnMemory(address, len, false, [&result, this](U8* ram, U32 len) {
        S64 offset = this->getFilePointer();
        U32 read = this->readNative(ram, len);
        if ((S32)read < 0) {
            result = read;
            return false;
        }
        if ((S32)read > 0) {
            std::shared_ptr<MappedFileCache> cache = KSystem::getFileCache(node->getFileIdentity());
            if (cache) {
                cache->overlayRead(offset, ram, read);
            }
        }
        result += read;
        return read == len;
        });
    return result;
}

U32 FsOpenNode::read(KThread* thread, U32 address, U32 len) {
    BOXEDWINE_MUTEX* mutex = getReadMutex();
    if (mutex) {
        // this will reduce thashing in the zip file
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(*mutex);
        return internalRead(thread, address, len);
    } else {
        return internalRead(thread, address, len);
    }
}

U32 FsOpenNode::write(KThread* thread, U32 address, U32 len,
    const std::shared_ptr<MappedFileCache>& cache) {
    U32 result = 0;
    KMemory* memory = thread->memory;

#ifdef __TEST
    std::shared_ptr<FsFileIdentity> identity = node->getFileIdentity();
    if (identity->testBeforeGuestMemoryAccess && !identity->testBeforeGuestMemoryAccess()) {
        return -K_EINTR;
    }
#endif
    memory->performOnMemory(address, len, true, [&result, this, &cache](U8* ram, U32 len) {
        U32 written = this->writeNative(ram, len);
        if ((S32)written < 0) {
            // Earlier guest pages may already have been written. Report that
            // progress so a retry does not duplicate data (such as queued audio).
            if (!result) {
                result = written;
            }
            return false;
        }
        if ((S32)written > 0) {
            S64 end = this->getFilePointer();
            std::shared_ptr<FsFileIdentity> identity = node->getFileIdentity();
#ifdef __TEST
            if (identity->testAfterBackingMutationBeforeCacheNotification) {
                identity->testAfterBackingMutationBeforeCacheNotification();
            }
#endif
            if (cache) {
                cache->updateWrite(end - written, ram, written);
            }
        }
        result += written;
        return written == len;
        });
    return result;
}

U32 FsOpenNode::allocate(U64 offset, U64 len) {
    if (offset > (U64)std::numeric_limits<S64>::max() ||
        len > (U64)std::numeric_limits<S64>::max() - offset) {
        return -K_EFBIG;
    }
    S64 currentLength = this->length();
    if (currentLength < 0) {
        return -K_EIO;
    }
    U64 end = offset + len;
    if (end > (U64)currentLength && !this->setLength((S64)end)) {
        return -K_EIO;
    }
    return 0;
}

bool FsOpenNode::canWriteNativeAt() {
#ifdef __TEST
    if (testForceWriteNativeAtUnavailable) {
        return false;
    }
#endif
    return true;
}

FsWriteResult FsOpenNode::writeNativeAt(U8* buffer, U64 offset, U32 len) {
    FsWriteResult result;
    if (offset > (U64)std::numeric_limits<S64>::max()) {
        result.error = -K_EINVAL;
        return result;
    }
    S64 previousOffset = getFilePointer();
    if (seek((S64)offset) < 0) {
        result.error = -K_EINVAL;
        return result;
    }
    U32 written = writeNative(buffer, len);
    if ((S32)written < 0) {
        result.error = (S32)written;
    } else {
        result.bytesWritten = written;
    }
    if (seek(previousOffset) < 0 && !result.error) {
        result.error = -K_EIO;
    }
    return result;
}

void FsOpenNode::loadDirEntries() {
    BOXEDWINE_CRITICAL_SECTION;
    if (this->dirEntries.size()==0 && this->node) {
        this->dirEntries.reserve(2 + node->getChildCount());
        this->dirEntries.push_back(this->node);
        std::shared_ptr<FsNode> parent = this->node->getParent().lock();
        if (parent) {
            this->dirEntries.push_back(parent);
        }
        this->node->getAllChildren(this->dirEntries);        
    }
}

U32 FsOpenNode::getDirectoryEntryCount() {
    this->loadDirEntries();
    return (U32)this->dirEntries.size();
}

std::shared_ptr<FsNode> FsOpenNode::getDirectoryEntry(U32 index, BString& name) {
    if (!this->node) {
        return nullptr;
    }
    this->loadDirEntries();
    if (index==0)
        name = B(".");
    else if (index==1 && this->node->getParent().lock())
        name = B("..");
    else
        name = this->dirEntries[index]->name;
    return this->dirEntries[index];
}
