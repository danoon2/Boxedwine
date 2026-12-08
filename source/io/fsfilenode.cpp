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

#include <stdio.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <time.h>
#include <map>

#include UNISTD
#include UTIME
#include MKDIR_INCLUDE

#include "fsfilenode.h"
#include "fsdiropennode.h"
#include "fsfileopennode.h"
#include "kstat.h"
#include "fszipnode.h"
#include "knativethread.h"

static constexpr U32 FS_UTIME_OMIT = 0x3ffffffe;

static U64 fileTimeOverrideMillis(const FsFileTimeOverride& value) {
    return value.seconds * 1000 + value.nanos / 1000000;
}

static void unlinkXAttrSidecars(const BString& nativePath) {
    Platform::unlink((nativePath + EXT_DOSATTRIB).c_str());
    Platform::unlink((nativePath + EXT_WINEREPARSE).c_str());
}

static void renameXAttrSidecarsInternal(const BString& oldNativePath, const BString& newNativePath) {
    BString dosAttrib = oldNativePath + EXT_DOSATTRIB;
    if (Fs::doesNativePathExist(dosAttrib)) {
        BString dosAttribDst = newNativePath + EXT_DOSATTRIB;
        if (dosAttrib != dosAttribDst) {
            Platform::unlink(dosAttribDst.c_str());
        }
        Platform::rename(dosAttrib.c_str(), dosAttribDst.c_str());
    }
    BString wineReparse = oldNativePath + EXT_WINEREPARSE;
    if (Fs::doesNativePathExist(wineReparse)) {
        BString wineReparseDst = newNativePath + EXT_WINEREPARSE;
        if (wineReparse != wineReparseDst) {
            Platform::unlink(wineReparseDst.c_str());
        }
        Platform::rename(wineReparse.c_str(), wineReparseDst.c_str());
    }
}

static std::map<BString, std::weak_ptr<FsHardLinkState> > hardLinkStatesByNativePath;

FsHardLinkState::FsHardLinkState(U32 id, BString nativePath, U32 linkCount, U32 modeOverride) : id(id), nativePath(nativePath), linkCount(linkCount), modeOverride(modeOverride) {
}

std::set<BString> FsFileNode::nonExecFileFullPaths;

FsFileNode::FsFileNode(U32 id, U32 rdev, BString path, BString link, BString nativePath, bool isDirectory, bool isRootPath, std::shared_ptr<FsNode> parent) : FsNode(Type::File, id, rdev, path, link, nativePath, isDirectory, parent), isRootPath(isRootPath), modeOverride(0) {
}

BString FsFileNode::getNativeTmpPath() {
    BString localPath;
    BString nativePath;
    getTmpPath(nativePath, localPath);
    return nativePath;
}

BString FsFileNode::getLocalTmpPath() {
    BString localPath;
    BString nativePath;
    getTmpPath(nativePath, localPath);
    return localPath;
}

static U32 nextTmpId;

void FsFileNode::getTmpPath(BString& nativePath, BString& localPath) {
    BOXEDWINE_CRITICAL_SECTION;
    Fs::makeLocalDirs(B("/tmp/del"));
    std::shared_ptr<FsNode> delDir = Fs::getNodeFromLocalPath(B(""), B("/tmp/del"), true);

    for (;nextTmpId<100000000;nextTmpId++) {
        BString name = "del"+BString::valueOf(nextTmpId)+".tmp";
        Fs::localNameToRemote(name);
        nativePath = delDir->nativePath.stringByApppendingPath(name);
        if (!Fs::doesNativePathExist(nativePath)) {
            localPath = "/tmp/del/"+name;
            break;
        }
    }
}

bool FsFileNode::remove() {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(this->openNodesMutex);
    if (!this->hardLinkCount) {
        errno = ENOENT;
        return false;
    }
    bool result = false;
    bool exists = Fs::doesNativePathExist(this->getNativePathForData());

    if (this->hardLinkState) {
        Platform::unlink((this->nativePath + EXT_HARDLINK).c_str());
        if (this->hardLinkState->linkCount > 1) {
            this->hardLinkState->linkCount--;
            this->hardLinkCount = 0;
            this->removeNodeFromParent();
            return true;
        }
    }

    if (!exists) {
        this->hardLinkCount = 0;
        if (this->hardLinkState) {
            this->hardLinkState->linkCount = 0;
        }
        this->removeNodeFromParent();
        return true;
    }
#ifdef BOXEDWINE_ZLIB
    if (zipNode) {
        std::shared_ptr<FsZip> fsZip = zipNode->fsZip;
        if (fsZip) {
            fsZip->remove(this->path);
        }
        zipNode = nullptr;
        result = true;
    }
#endif
    if (exists) {
        unlinkXAttrSidecars(this->getNativePathForData());
        result = Platform::unlink(this->getNativePathForData().c_str()) == 0;
    }
    // if the file failed to be deleted and it exists then its because someone else has it open, 
    // so we need to close all references, move the file then re-open the file for those handles
    // that still have it open.  By moving the file it will appear that it was deleted, but handles
    // that have it open can still use it, just like Linux does.
    if (!result && exists && this->openNodes.size()) {
        S64* tmpPos = new S64[this->openNodes.size()];
        U32 i=0;

        this->openNodes.for_each([&tmpPos,&i](KListNode<FsOpenNode*>* n) {
            FsOpenNode* openNode = n->data;
            if (openNode->isOpen()) {
                tmpPos[i++] = openNode->getFilePointer();
                openNode->close();
            }
        });
        
        Fs::makeLocalDirs(B("/tmp/del"));
        std::shared_ptr<FsNode> delDir = Fs::getNodeFromLocalPath(B(""), B("/tmp/del"), true);

        BString newNativePath = FsFileNode::getNativeTmpPath();

        BString oldNativePath = this->getNativePathForData();
        if (Platform::rename(oldNativePath.c_str(), newNativePath.c_str())!=0) {
            klog_fmt("could not rename %s", oldNativePath.c_str());
        }

        if (this->hardLinkState) {
            this->hardLinkState->nativePath = newNativePath;
        } else {
            this->nativePath = newNativePath;
        }

        i=0;
        this->openNodes.for_each([&tmpPos,&i](KListNode<FsOpenNode*>* n) {
            FsOpenNode* openNode = n->data;
            openNode->reopen();
            if (openNode->isOpen()) {
                openNode->seek(tmpPos[i++]);
            }
        });
        result = true;
        delete[] tmpPos;
    }
    if (result) {
        this->hardLinkCount = 0;
        if (this->hardLinkState) {
            this->hardLinkState->linkCount = 0;
        }
        this->removeNodeFromParent();
    }
    return result;
}

U64 FsFileNode::lastModified() {
    const FsFileTimeOverride& timeOverride = this->hardLinkState ? this->hardLinkState->modifiedTimeOverride : this->modifiedTimeOverride;
    if (timeOverride.active) {
        return fileTimeOverrideMillis(timeOverride);
    }
    Platform::Stat buf;

    if (Platform::stat(this->getNativePathForData().c_str(), &buf)==0) {
        if (buf.st_mtime == 0) {
            // I've seen this happen with the Age of Empires installer on Raspberry Pi 5
            return ((U64)buf.st_ctime) * 1000l;
        }
        return ((U64)buf.st_mtime)*1000l;
    }
#ifdef BOXEDWINE_ZLIB
    if (this->zipNode)
        return this->zipNode->lastModified();
#endif
    return 0;
}

U32 FsFileNode::lastModifiedNano() {
    const FsFileTimeOverride& timeOverride = this->hardLinkState ?
        this->hardLinkState->modifiedTimeOverride : this->modifiedTimeOverride;
    if (timeOverride.active) {
        return timeOverride.nanos;
    }
#ifndef BOXEDWINE_MSVC
    Platform::Stat buf;
    if (Platform::stat(this->getNativePathForData().c_str(), &buf) == 0) {
#ifdef __APPLE__
        return (U32)(buf.st_mtime == 0 ? buf.st_ctimespec.tv_nsec :
            buf.st_mtimespec.tv_nsec);
#else
        return (U32)(buf.st_mtime == 0 ? buf.st_ctim.tv_nsec :
            buf.st_mtim.tv_nsec);
#endif
    }
#endif
    return FsNode::lastModifiedNano();
}

void FsFileNode::clearModifiedTimeOverride() {
    FsFileTimeOverride& timeOverride = this->hardLinkState ?
        this->hardLinkState->modifiedTimeOverride : this->modifiedTimeOverride;
    timeOverride.active = false;
}

U64 FsFileNode::lastAccessed() {
    const FsFileTimeOverride& timeOverride = this->hardLinkState ?
        this->hardLinkState->accessTimeOverride : this->accessTimeOverride;
    if (timeOverride.active) {
        return fileTimeOverrideMillis(timeOverride);
    }
    Platform::Stat buf;

    if (Platform::stat(this->getNativePathForData().c_str(), &buf) == 0) {
        return ((U64)buf.st_atime) * 1000l;
    }
#ifdef BOXEDWINE_ZLIB
    if (this->zipNode) {
        return this->zipNode->lastModified();
    }
#endif
    return 0;
}

U32 FsFileNode::lastAccessedNano() {
    const FsFileTimeOverride& timeOverride = this->hardLinkState ?
        this->hardLinkState->accessTimeOverride : this->accessTimeOverride;
    if (timeOverride.active) {
        return timeOverride.nanos;
    }
#ifndef BOXEDWINE_MSVC
    Platform::Stat buf;
    if (Platform::stat(this->getNativePathForData().c_str(), &buf) == 0) {
#ifdef __APPLE__
        return (U32)buf.st_atimespec.tv_nsec;
#else
        return (U32)buf.st_atim.tv_nsec;
#endif
    }
#endif
    return FsNode::lastAccessedNano();
}

U64 FsFileNode::length() {
    if (this->isDirectory())
        return 4096;

    Platform::Stat buf;
    if (Platform::stat(this->getNativePathForData().c_str(), &buf)==0) {
        return buf.st_size;
    }
#ifdef BOXEDWINE_ZLIB
    if (this->zipNode)
        return this->zipNode->length();
#endif
    return 0;
}

BString FsFileNode::getLink() {
#if defined(BOXEDWINE_ZLIB) && !defined(__EMSCRIPTEN__)
    if (KSystem::cacheReads) {
        ensurePathIsLocal(false);
    }
#endif
    return this->link; 
}

void FsFileNode::ensurePathIsLocal(bool prepareForWrite) {
#ifdef BOXEDWINE_ZLIB
    BOXEDWINE_CRITICAL_SECTION;
    if (this->zipNode && !Fs::doesNativePathExist(this->nativePath)) {
        if (this->isDirectory()) {
            Fs::makeLocalDirs(this->path);
        } else {
            BString parentPath = Fs::getParentPath(this->path);
            Fs::makeLocalDirs(parentPath);
            this->zipNode->moveToFileSystem(shared_from_this());
        }
    } else if (prepareForWrite) {
        std::shared_ptr<FsNode> parent = this->getParent().lock();
        if (parent && parent->type == Type::File) {
            BString parentPath = Fs::getParentPath(this->path);
            Fs::makeLocalDirs(parentPath);
        }
    }
#endif
}

FsOpenNode* FsFileNode::openImpl(U32 flags) {
    // Path lookup can precede unlink while the actual open waits for the
    // handle lock. Do not open a replacement file through the retired node.
    if (!this->hardLinkCount) {
        errno = ENOENT;
        return nullptr;
    }
    U32 openFlags = O_BINARY;
    BString dataNativePath = this->getNativePathForData();

    if (this->isDirectory()) {
        return new FsDirOpenNode(shared_from_this(), flags);
    }
#ifdef BOXEDWINE_ZLIB
    // A ZIP entry already exists even before it has a host backing file.
    if (this->zipNode && (flags & K_O_CREAT) && (flags & K_O_EXCL)) {
        errno = EEXIST;
        return nullptr;
    }
#endif
    if ((flags & K_O_ACCMODE)==K_O_RDONLY) {
        U32 overrideMode = this->hardLinkState ? this->hardLinkState->modeOverride : this->modeOverride;
        if (overrideMode && (overrideMode & K__S_IREAD)==0) {
            errno = EACCES;
            return nullptr;
        }
        openFlags|=O_RDONLY;
#ifdef BOXEDWINE_ZLIB
        // O_CREAT also preserves an existing file on a read-only open. Without
        // copying its ZIP contents first, the host open would shadow it with an
        // empty file (Wine's GENERIC_READ + OPEN_ALWAYS uses this combination).
        if (this->zipNode && (flags & K_O_CREAT)) {
            ensurePathIsLocal(false);
        }
#endif
        // make the file local so that it will load faster (no inflate and weird seeking logic)
#if defined(BOXEDWINE_ZLIB) && !defined(__EMSCRIPTEN__)
        if (KSystem::cacheReads && this->zipNode) {
            ensurePathIsLocal(false);
        }
#endif
    } else {
        U32 overrideMode = this->hardLinkState ? this->hardLinkState->modeOverride : this->modeOverride;
        if (overrideMode && Fs::doesNativePathExist(dataNativePath) && (overrideMode & K__S_IWRITE)==0) {
            errno = EACCES;
            return nullptr;
        }
        if ((flags & K_O_ACCMODE)==K_O_WRONLY) {
            openFlags|=O_WRONLY;        
        } else {
            openFlags|=O_RDWR;            
        }
        BString parentPath = Fs::getNativeParentPath(dataNativePath);
        if (!Fs::doesNativePathExist(parentPath)) {
            ensurePathIsLocal(true);
        }
#ifdef BOXEDWINE_ZLIB
        else if (this->zipNode) {
            ensurePathIsLocal(false);
        }
#endif
    }
    if (flags & K_O_CREAT) {
        openFlags|=O_CREAT;
    }
    if (flags & K_O_EXCL) {
        openFlags|=O_EXCL;
    }
    if (flags & K_O_TRUNC) {
        openFlags|=O_TRUNC;
    }
    if (flags & K_O_APPEND) {
        openFlags|=O_APPEND;
    }
    bool createdFile = false;
    auto openHostFile = [&]() -> U32 {
        while (flags & K_O_CREAT) {
            // Use the host's atomic create result, not a separate existence
            // check or the caller that happened to cache this pathname first.
            U32 result = Platform::open(dataNativePath.c_str(), openFlags | O_EXCL, 0666);
            if (result != 0xFFFFFFFF) {
                createdFile = true;
                return result;
            }
            if ((flags & K_O_EXCL) || errno != EEXIST) {
                return result;
            }
            result = Platform::open(dataNativePath.c_str(), openFlags & ~O_CREAT, 0666);
            if (result != 0xFFFFFFFF || errno != ENOENT) {
                return result;
            }
            // A host-mounted file can disappear between the two opens.
        }
        return Platform::open(dataNativePath.c_str(), openFlags, 0666);
    };
    U32 f;
    std::shared_ptr<MappedFileCache> cache;
    if (flags & K_O_TRUNC) {
        std::shared_ptr<FsFileIdentity> identity = this->getFileIdentity();
        {
            BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX_NR(identity->mutationOperationMutex);
            f = openHostFile();
            if (f != 0xFFFFFFFF) {
                this->clearModifiedTimeOverride();
#ifdef __TEST
                if (identity->testAfterBackingMutationBeforeCacheNotification) {
                    identity->testAfterBackingMutationBeforeCacheNotification();
                }
#endif
                cache = KSystem::getFileCache(identity);
                if (cache) {
                    cache->setLength(0);
                }
            }
        }
    } else {
        f = openHostFile();
    }
    if (f==0xFFFFFFFF) {
#ifdef BOXEDWINE_ZLIB
        if (this->zipNode && (flags & K_O_ACCMODE)==K_O_RDONLY)
            return this->zipNode->open(shared_from_this(), flags);
#endif
        return nullptr;
    }
    FsOpenNode* result = new FsFileOpenNode(std::dynamic_pointer_cast<FsFileNode>(shared_from_this()), flags, f);
    result->createdFile = createdFile;
    return result;
}

U32 FsFileNode::getType(bool checkForLink) {	
    if (this->isDirectory())
        return 4; // DT_DIR
    if (checkForLink && this->isLink()) 
        return 10; // DT_LNK
    return 8; // DT_REG
}

bool FsFileNode::isInHostMount() {
    for (auto node = std::static_pointer_cast<FsFileNode>(shared_from_this()); node;
        node = std::dynamic_pointer_cast<FsFileNode>(node->getParent().lock())) {
        if (node->isRootPath) {
            return node->path != "/";
        }
    }
    return false;
}

U32 FsFileNode::getMode() {
    if (this->hardLinkState && this->hardLinkState->modeOverride) {
        return this->hardLinkState->modeOverride;
    }
    if (this->modeOverride) {
        return this->modeOverride;
    }
    U32 result = K__S_IREAD | (FsFileNode::getType(false) << 12);
    if (this->path == "/etc/sudoers") {
        return result | K__S_IRGRP;
    }
    if (!FsFileNode::nonExecFileFullPaths.count(this->path)) {
        result |= K__S_IEXEC;
        if (this->path.startsWith("/usr/local/bin") || this->path.startsWith("/usr/bin") || this->path.startsWith("/bin") || this->path.startsWith("/opt/wine/bin")) {
            result |= K__S_IXGRP | K__S_IXOTH;
        }
    }
    bool isAutomationFilesPath = this->path == "/files" ||
        this->path.startsWith("/files/");
    if (KThread::currentThread()->process->userId == 0 ||
        this->path.startsWith("/tmp") ||
        this->path.startsWith("/var") ||
        this->path.startsWith("/home") ||
        isAutomationFilesPath ||
        // Host directory mounts are writable regardless of their guest path.
        // InstallShield, for example, creates temporary files beside SETUP.EXE.
        // Explicit guest modes above and host filesystem permissions still apply.
        isInHostMount()) {
        result |= K__S_IWRITE;
        // wine server needs to be private, but winetricks check "-w" in the script on /tmp which needs these 2
        if (!this->path.startsWith("/tmp/.wine")) {
            result |= K__S_IWGRP | K__S_IWOTH;
        }
    }
    return result;
}

U32 FsFileNode::setMode(U32 mode) {
    U32 permissionMask = K__S_IRWXU | K__S_IRWXG | K__S_IRWXO | K__S_ISUID | K__S_ISGID | K__S_ISVTX;
    U32 newMode = (FsFileNode::getType(false) << 12) | (mode & permissionMask);
    if (this->hardLinkState) {
        this->hardLinkState->modeOverride = newMode;
    } else {
        this->modeOverride = newMode;
    }
    return 0;
}

S32 translateErr(U32 e) {
    switch (e) {
    case EPERM: return K_EPERM;
    case ENOENT: return K_ENOENT;
    case ESRCH: return K_ESRCH;
    case EINTR: return K_EINTR;
    case EIO: return K_EIO;
    case ENXIO: return K_ENXIO;
    //case E2BIG: return K_E2BIG;
    case ENOEXEC: return K_ENOEXEC;
    case EBADF: return K_EBADF;
    case ECHILD: return K_ECHILD;
    case EAGAIN: return K_EAGAIN;
    case ENOMEM: return K_ENOMEM;
    case EACCES: return K_EACCES;
    case EFAULT: return K_EFAULT;
    case EBUSY: return K_EBUSY;
    case EEXIST: return K_EEXIST;
    case EXDEV: return K_EXDEV;
    case ENODEV: return K_ENODEV;
    case ENOTDIR: return K_ENOTDIR;
    case EISDIR: return K_EISDIR;
    case ENFILE: return K_ENFILE;
    case EMFILE: return K_EMFILE;
    case ENOTTY: return K_ENOTTY;
    case EFBIG: return K_EFBIG;
    case ENOSPC: return K_ENOSPC;
    case ESPIPE: return K_ESPIPE;
    case EROFS: return K_EROFS;
    //case EMLINK: return K_EMLINK;
    case EPIPE: return K_EPIPE;
    //case EDOM: return K_EDOM;
    //case EDEADLK: return K_EDEADLK;
    case ENAMETOOLONG: return K_ENAMETOOLONG;
    case ENOLCK: return K_ENOLCK;
    case ENOSYS: return K_ENOSYS;
    case ENOTEMPTY: return K_ENOTEMPTY;
    case EINVAL: return K_EINVAL;
#ifdef EOPNOTSUPP
    case EOPNOTSUPP: return K_EOPNOTSUPP;
#endif
    default: return K_EIO;
    }
}

U32 FsFileNode::rename(BString path) {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(this->openNodesMutex);
    U32 result=0;
    std::vector<S64> tmpPos;

    std::shared_ptr<FsNode> parent = Fs::getNodeFromLocalPath(B(""), Fs::getParentPath(path), true);
    if (!parent) {
        return -K_ENOENT;
    }

    BString fileName = Fs::getFileNameFromPath(path);
    Fs::localNameToRemote(fileName);
    BString nativePath = parent->nativePath.stringByApppendingPath(fileName);

    if (this->hardLinkState) {
        std::shared_ptr<FsNode> existingNode = Fs::getNodeFromLocalPath(B(""), path, false);
        if (existingNode && existingNode.get() != this) {
            if (existingNode->isDirectory() != this->isDirectory()) {
                if (existingNode->isDirectory()) {
                    return -K_EISDIR;
                }
                return -K_ENOTDIR;
            }
            if (existingNode->isDirectory()) {
                result = existingNode->removeDir();
                if (result != 0) {
                    return result;
                }
            } else {
                existingNode->remove();
            }
        }
        BString oldMetadata = this->nativePath + EXT_HARDLINK;
        BString newMetadata = nativePath + EXT_HARDLINK;
        if (Fs::doesNativePathExist(oldMetadata)) {
            result = Platform::rename(oldMetadata.c_str(), newMetadata.c_str());
            if (result != 0) {
                return -translateErr(errno);
            }
        } else if (!FsFileNode::writeHardLinkMetadata(nativePath, this->hardLinkState)) {
            return -K_EIO;
        }
        this->removeNodeFromParent();
        this->path = path;
        this->nativePath = nativePath;
        this->name = Fs::getFileNameFromPath(path);
        std::shared_ptr<FsNode> parentNode = Fs::getNodeFromLocalPath(B(""), Fs::getParentPath(path), false);
        parentNode->addChild(shared_from_this());
        this->parent = parentNode;
        return 0;
    }

    this->ensurePathIsLocal(false);
    if (this->openNodes.size()) {
        int i=0;
        for (U32 x=0;x<this->openNodes.size();x++) {
            tmpPos.push_back(-1);
        }
        this->openNodes.for_each([&tmpPos,&i](KListNode<FsOpenNode*>* n) {
            FsOpenNode* openNode = n->data;
            if (openNode->isOpen()) {
                tmpPos[i] = openNode->getFilePointer();
                openNode->close();
            }
            i++;
        });
    }

    BString originalPath;

    if (this->isLink()) {
        nativePath = nativePath + EXT_LINK;
    }

    for (U32 i=0;i<3;i++) {
        if (Fs::doesNativePathExist(nativePath)) {
            std::shared_ptr<FsNode> existingNode = Fs::getNodeFromLocalPath(B(""), path, false);
            if (!existingNode) {
                // we must be on windows, nativePath and path are case insensitive the same, but are different case
                //            
                originalPath = path;
            } else {
                if (existingNode->isDirectory()!=this->isDirectory()) {
                    if (existingNode->isDirectory())
                        return -K_EISDIR;
                    return -K_ENOTDIR;
                }
                if (existingNode->isDirectory()) {
                    result = existingNode->removeDir();
                    if (result!=0)
                        return result;
                } else {
                    existingNode->remove();
                }
            }
        }
        if (originalPath.length()) {     
            nativePath = nativePath+EXT_MIXED;
        }    
        result = Platform::rename(this->nativePath.c_str(), nativePath.c_str());
        if (result==0) {
            FsFileNode::renameXAttrSidecars(this->nativePath, nativePath);
            this->removeNodeFromParent();
#ifdef BOXEDWINE_ZLIB
            if (zipNode) {
                std::shared_ptr<FsZip> fsZip = zipNode->fsZip;
                if (fsZip) {
                    fsZip->remove(this->path);
                }
                zipNode = nullptr;
            }
#endif
            this->path = path;
            this->nativePath = nativePath;
            this->name = Fs::getFileNameFromPath(path);
            BString parentPath = Fs::getParentPath(path);
            std::shared_ptr<FsNode> parentNode = Fs::getNodeFromLocalPath(B(""), parentPath, false);
            parentNode->addChild(shared_from_this());
            this->parent = parentNode;            
        } else {
            result = -translateErr(errno);
            KNativeThread::sleep(100); // not sure why on Windows doesNativePathExist fails sometimes, debian stretch /usr/bin/dpkg -i /var/local/xbitmaps_1.1.1-2_all.deb seems to cause this in a reproducible way
            continue;
        }
        break;
    }
    int i=0;
    this->openNodes.for_each([&tmpPos,&i,&path](KListNode<FsOpenNode*>* n) {
        if (i<(int)tmpPos.size() && tmpPos.at(i)!=-1) {
            FsOpenNode* openNode = n->data;
            if (openNode) {
                openNode->openedPath = path;
                openNode->reopen();
                openNode->seek(tmpPos.at(i));
            }
        }
        i++;
    });
    return result;
}

U32 FsFileNode::removeDir() {
    if (!this->isDirectory() || this->isLink())
        return -K_ENOTDIR;
    if (this->getChildCount()) {
        return -K_ENOTEMPTY;
    }    
    if (Fs::doesNativePathExist(this->nativePath) && Platform::rmdir(this->nativePath.c_str()) < 0) {
        return -translateErr(errno);
    }
    unlinkXAttrSidecars(this->getNativePathForData());
    std::shared_ptr<FsNode> parent = this->getParent().lock();
    if (parent) {
        parent->removeChildByName(this->name);
    }
    return 0;
}

U32 FsFileNode::setTimes(U64 lastAccessTime, U32 lastAccessTimeNano, U64 lastModifiedTime, U32 lastModifiedTimeNano) {
    Platform::Utimbuf settime = {0, 0};
    bool shouldUpdateHost = false;

    this->ensurePathIsLocal(false);
    BString nativePath = this->getNativePathForData();
    Platform::Stat buf;
    if (Platform::stat(nativePath.c_str(), &buf) == 0) {
        settime.actime = buf.st_atime;
        settime.modtime = buf.st_mtime;
    } else {
        settime.actime = (time_t)(this->lastAccessed() / 1000);
        settime.modtime = (time_t)(this->lastModified() / 1000);
    }
    if (lastAccessTimeNano != FS_UTIME_OMIT) {
        FsFileTimeOverride& timeOverride = this->hardLinkState ? this->hardLinkState->accessTimeOverride : this->accessTimeOverride;
        timeOverride.active = true;
        timeOverride.seconds = lastAccessTime;
        timeOverride.nanos = lastAccessTimeNano;
        settime.actime = lastAccessTime;
        shouldUpdateHost = true;
    }
    if (lastModifiedTimeNano != FS_UTIME_OMIT) {
        FsFileTimeOverride& timeOverride = this->hardLinkState ? this->hardLinkState->modifiedTimeOverride : this->modifiedTimeOverride;
        timeOverride.active = true;
        timeOverride.seconds = lastModifiedTime;
        timeOverride.nanos = lastModifiedTimeNano;
        settime.modtime = lastModifiedTime;
        shouldUpdateHost = true;
    }
    if (shouldUpdateHost) {
        Platform::utime(nativePath.c_str(), &settime);
    }
    return 0; // no error checking, we don't care if this fails
}

U32 FsFileNode::getId() {
    if (this->hardLinkState) {
        return this->hardLinkState->id;
    }
    return this->id;
}

U32 FsFileNode::getHardLinkCount() {
    if (this->hardLinkState) {
        return this->hardLinkState->linkCount;
    }
    return this->hardLinkCount;
}

BString FsFileNode::getNativePathForData() {
    if (this->hardLinkState) {
        return this->hardLinkState->nativePath;
    }
    return this->nativePath;
}

void FsFileNode::setHardLinkState(const std::shared_ptr<FsHardLinkState>& state) {
    if (state) {
        if (!state->fileIdentity) {
            state->fileIdentity = this->fileIdentity;
        } else {
            this->fileIdentity = state->fileIdentity;
        }
    }
    this->hardLinkState = state;
    if (!state) {
        return;
    }
    if (!state->modeOverride && this->modeOverride) {
        state->modeOverride = this->modeOverride;
    }
    std::shared_ptr<FsFileNode> self = std::dynamic_pointer_cast<FsFileNode>(shared_from_this());
    for (auto it = state->nodes.begin(); it != state->nodes.end();) {
        std::shared_ptr<FsFileNode> node = it->lock();
        if (!node) {
            it = state->nodes.erase(it);
            continue;
        }
        if (node.get() == self.get()) {
            return;
        }
        ++it;
    }
    state->nodes.push_back(self);
}

std::shared_ptr<FsHardLinkState> FsFileNode::getHardLinkState() {
    return this->hardLinkState;
}

bool FsFileNode::isHardLinked() const {
    return this->hardLinkState != nullptr;
}

U32 FsFileNode::convertToHardLinkBacking(const std::shared_ptr<FsHardLinkState>& state) {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(this->openNodesMutex);
    std::vector<S64> tmpPos;

    if (!state) {
        return -K_EIO;
    }
    if (this->hardLinkState) {
        return 0;
    }
    for (U32 i = 0; i < this->openNodes.size(); i++) {
        tmpPos.push_back(-1);
    }
    int i = 0;
    this->openNodes.for_each([&tmpPos, &i](KListNode<FsOpenNode*>* n) {
        FsOpenNode* openNode = n->data;
        if (openNode->isOpen()) {
            tmpPos[i] = openNode->getFilePointer();
            openNode->close();
        }
        i++;
    });

    if (Platform::rename(this->nativePath.c_str(), state->nativePath.c_str()) != 0) {
        int error = errno;
        i = 0;
        this->openNodes.for_each([&tmpPos, &i](KListNode<FsOpenNode*>* n) {
            if (i < (int)tmpPos.size() && tmpPos.at(i) != -1) {
                FsOpenNode* openNode = n->data;
                if (openNode) {
                    openNode->reopen();
                    openNode->seek(tmpPos.at(i));
                }
            }
            i++;
        });
        return -translateErr(error);
    }
    FsFileNode::renameXAttrSidecars(this->nativePath, state->nativePath);
    this->setHardLinkState(state);

    i = 0;
    this->openNodes.for_each([&tmpPos, &i](KListNode<FsOpenNode*>* n) {
        if (i < (int)tmpPos.size() && tmpPos.at(i) != -1) {
            FsOpenNode* openNode = n->data;
            if (openNode) {
                openNode->reopen();
                openNode->seek(tmpPos.at(i));
            }
        }
        i++;
    });
    return 0;
}

std::shared_ptr<FsHardLinkState> FsFileNode::createHardLinkState(U32 id, const BString& nativePath, U32 linkCount, U32 modeOverride) {
    BOXEDWINE_CRITICAL_SECTION;
    std::shared_ptr<FsHardLinkState> state = hardLinkStatesByNativePath[nativePath].lock();
    if (!state) {
        state = std::make_shared<FsHardLinkState>(id, nativePath, linkCount, modeOverride);
        hardLinkStatesByNativePath[nativePath] = state;
    } else {
        if (state->linkCount < linkCount) {
            state->linkCount = linkCount;
        }
        if (!state->modeOverride && modeOverride) {
            state->modeOverride = modeOverride;
        }
    }
    return state;
}

std::shared_ptr<FsHardLinkState> FsFileNode::readHardLinkMetadata(const BString& metadataNativePath) {
    BReadFile file(metadataNativePath);
    if (!file.isOpen()) {
        return nullptr;
    }
    BString contents = file.readAll();
    std::vector<BString> lines;
    contents.split('\n', lines);
    if (lines.size() < 3 || lines[0].trim() != "boxedwine-hardlink-v1") {
        return nullptr;
    }
    U32 id = (U32)lines[1].trim().toInt();
    BString backingNativePath = lines[2].trim();
    if (!id || backingNativePath.isEmpty()) {
        return nullptr;
    }
    return FsFileNode::createHardLinkState(id, backingNativePath, 0, 0);
}

bool FsFileNode::writeHardLinkMetadata(const BString& visibleNativePath, const std::shared_ptr<FsHardLinkState>& state) {
    if (!state) {
        return false;
    }
    BWriteFile file(visibleNativePath + EXT_HARDLINK, true);
    if (!file.isOpen()) {
        return false;
    }
    file.write(B("boxedwine-hardlink-v1\n"));
    file.write(BString::valueOf(state->id));
    file.write(B("\n"));
    file.write(state->nativePath);
    file.write(B("\n"));
    return true;
}

void FsFileNode::renameXAttrSidecars(const BString& oldNativePath, const BString& newNativePath) {
    renameXAttrSidecarsInternal(oldNativePath, newNativePath);
}
