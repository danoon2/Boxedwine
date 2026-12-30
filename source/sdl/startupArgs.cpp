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
#include "startupArgs.h"
#include "../../platform/sdl/sdlStatusBar.h"
#include "../emulation/cpu/wasm/wasmMemoryOrdering.h"

#include "devtty.h"
#include "devurandom.h"
#include "devnull.h"
#include "devzero.h"
#include "devinput.h"
#include "devjoystick.h"
#include "devdsp.h"
#include "procselfexe.h"
// Use the guest /proc header, not asmjit's identically named cpuinfo.h.
#include "../../include/cpuinfo.h"
#include "bufferaccess.h"
#include "meminfo.h"
#include "procstat.h"

#include "uptime.h"
#include "devmixer.h"
#include "devsequencer.h"
#include "devfb.h"
#include "devcdrom.h"
#include "../io/fsiso.h"
#include "../io/cdromautorun.h"
#include "mainloop.h"
#include "../io/fsfilenode.h"
#include "../server/localserver.h"
#include "../io/fszip.h"
#include "loader.h"
#include "kstat.h"
#include "knativesystem.h"
#include "knativeinput.h"
#include "knativeaudio.h"
#include "knativesocket.h"


#ifndef BOXEDWINE_DISABLE_UI
#include "../ui/data/globalSettings.h"
#endif

#include MKDIR_INCLUDE
#include CURDIR_INCLUDE

#if defined(__APPLE__) && defined(BOXEDWINE_NATIVE_RUNTIME) && !defined(__TEST)
#include "../../platform/mac/macLaunch.h"
#endif

static BString nativeCommandLinePath(const BString& path) {
#if defined(__APPLE__) && defined(BOXEDWINE_NATIVE_RUNTIME) && !defined(__TEST)
    const char* directory = macLaunchWorkingDirectory();
    if (macLaunchIsCommandLine() && directory && !path.isEmpty() && !path.startsWith("/")) {
        return BString::copy(directory).stringByApppendingPath(path);
    }
#endif
    return path;
}

static bool nativeCommandLineAccess(const BString& path, bool directory, bool write, bool allowMissing = false) {
#if defined(__APPLE__) && defined(BOXEDWINE_NATIVE_RUNTIME) && !defined(__TEST)
    return macLaunchAccess(path.c_str(), directory, write, allowMissing);
#else
    return true;
#endif
}

void gl_init(BString allowExtensions);
void vulkan_init();
void x11_init();
void createSysfs(const std::shared_ptr<FsNode> rootNode);

U32 StartUpArgs::uiType;

static bool hasEnvValue(const std::vector<BString>& envValues, const char* name) {
    BString prefix = BString::copy(name);
    prefix += "=";
    for (auto& value : envValues) {
        if (value.startsWith(prefix)) {
            return true;
        }
    }
    return false;
}

static void addDefaultEnvValue(std::vector<BString>& envValues, const char* value) {
    const char* equals = strchr(value, '=');
    if (!equals) {
        return;
    }
    BString name = BString::copy(value, (int)(equals - value));
    if (!hasEnvValue(envValues, name.c_str())) {
        envValues.push_back(BString::copy(value));
    }
}

void StartUpArgs::addWineDllOverrides(std::vector<BString>& envValues, const char* overrides) {
    BString prefix = B("WINEDLLOVERRIDES=");
    for (auto& value : envValues) {
        if (value.startsWith(prefix)) {
            // Wine reads only the first environment entry. Within that entry,
            // later DLL rules win, so retain explicit per-app choices last.
            value = prefix + overrides + ";" + value.substr(prefix.length());
            return;
        }
    }
    envValues.push_back(prefix + overrides);
}

void StartUpArgs::addDefaultUtf8LocaleEnv(std::vector<BString>& envValues, bool guestHasUtf8Locale) {
    if (!guestHasUtf8Locale) {
        return;
    }
    addDefaultEnvValue(envValues, "LANG=en_US.UTF-8");
    addDefaultEnvValue(envValues, "LC_ALL=en_US.UTF-8");
}

static bool guestHasUtf8Locale() {
    const char* localePaths[] = {
        "/usr/lib/locale/locale-archive",
        "/usr/lib/locale/en_US.UTF-8",
        "/usr/lib/locale/en_US.utf8",
        "/usr/lib/locale/C.UTF-8",
        "/usr/lib/locale/C.utf8",
    };

    for (const char* path : localePaths) {
        if (Fs::getNodeFromLocalPath(B(""), BString::copy(path), false)) {
            return true;
        }
    }
    return false;
}


// glibc re-reads the timezone on every localtime() when TZ is unset: a stat
// of /etc/localtime each time, which is a proxied call in browser builds.
// With TZ set and unchanged it parses the rule once. Use the POSIX rule that
// ends the guest's own zone file, so the zone and DST stay the same. Wine
// does not pass TZ into the Windows environment.
static BString guestPosixTimeZone() {
    std::shared_ptr<FsNode> node = Fs::getNodeFromLocalPath(B(""), B("/etc/localtime"), true);
    if (!node || node->isDirectory()) {
        return BString::empty;
    }
    FsOpenNodePtr file(node->open(K_O_RDONLY));
    if (!file) {
        return BString::empty;
    }
    // Zone files are small; read it whole (zip-backed files read best in order).
    std::vector<U8> data;
    U8 buffer[4096];
    while (data.size() < 64 * 1024) {
        U32 count = file->readNative(buffer, sizeof(buffer));
        if (!count || count > sizeof(buffer)) {
            break;
        }
        data.insert(data.end(), buffer, buffer + count);
    }
    if (data.size() < 48 || memcmp(data.data(), "TZif", 4) || data[4] < '2' || data.back() != '\n') {
        return BString::empty;
    }
    // The footer is the last line, between two newlines. The data before it
    // is binary, so search back from the end rather than with strrchr.
    data.back() = 0;
    size_t footer = data.size() - 1;
    while (footer > 0 && data[footer - 1] != '\n') {
        footer--;
    }
    if (footer == 0 || footer == data.size() - 1) {
        return BString::empty;
    }
    char* start = (char*)data.data() + footer;
    for (char* c = start; *c; c++) {
        if ((U8)*c < 0x20 || (U8)*c > 0x7e) {
            return BString::empty;
        }
    }
    return BString::copy(start);
}

FsOpenNode* openKernelCommandLine(const std::shared_ptr<FsNode>& node, U32 flags, U32 data) {
    return new BufferAccess(node, flags, B(""));
}

// This parses a resolution given as a string in the format of: '800x600'
// with the width being the first number
//
// This logic taken from WINE source code in desktop.c
int StartUpArgs::parse_resolution(const char *resolutionString, U32 *width, U32 *height)
{
    // Moving pointer for where the character parsing completes at
    char *end;

    // Parse the width
    *width = (U32)strtoul(resolutionString, &end, 10);

    // Width parsing failed, pointer not moved
    if (end == resolutionString) 
        return false;
	
    // If the next character is not an 'x' then it is an improper resolution format
    if (*end != 'x') 
        return false;

    // Advance the string to beyond the 'x'
    resolutionString = end + 1;

    // Attempt to parse the height
    *height = (U32)strtoul(resolutionString, &end, 10);

    // Height parsing failed, character not null (end of string)
    if (*end)
        return false;

    // Made it!  Full string was parsed
    return true;
}

void StartUpArgs::buildVirtualFileSystem() {
    Fs::makeLocalDirs(B("/dev"));
    Fs::makeLocalDirs(B("/proc"));
    Fs::makeLocalDirs(B("/mnt"));
    Fs::makeLocalDirs(B("/etc"));

    std::shared_ptr<FsNode> rootNode = Fs::getNodeFromLocalPath(B(""), B("/"), true);
    std::shared_ptr<FsNode> devNode = Fs::addFileNode(B("/dev"), B(""), rootNode->nativePath.stringByApppendingPath("dev"), true, rootNode);
    std::shared_ptr<FsNode> inputNode = Fs::addFileNode(B("/dev/input"), B(""), B(""), true, devNode);
    KSystem::setProcNode(
        Fs::addFileNode(B("/proc"), B(""), B(""), true, rootNode));
    std::shared_ptr<FsNode> procSysNode = Fs::addFileNode(B("/proc/sys"), B(""), B(""), true, KSystem::procNode);
    std::shared_ptr<FsNode> procNetNode = Fs::addFileNode(B("/proc/net"), B(""), B(""), true, KSystem::procNode);
    std::shared_ptr<FsNode> procSysKernelNode = Fs::addFileNode(B("/proc/sys/kernel"), B(""), B(""), true, procSysNode);
    Fs::addVirtualFile(B("/proc/sys/kernel/ngroups_max"), [](const std::shared_ptr<FsNode>& node, U32 flags, U32 data) {
        return new BufferAccess(node, flags, B("65536"));
        }, K__S_IREAD, k_mdev(0, 0), procSysKernelNode);
    Fs::addVirtualFile(B("/proc/filesystems"), [](const std::shared_ptr<FsNode>& node, U32 flags, U32 data) {
        return new BufferAccess(node, flags, B("nodev\tsysfs\nnodev\trootfs\nnodev\tbdev\nnodev\tproc\nnodev\tcpuset\nnodev\tcgroup\nnodev\tcgroup2\nnodev\ttmpfs\nnodev\tdevtmpfs\nnodev\tdebugfs\nnodev\ttracefs\nnodev\tsecurityfs\nnodev\tsockfs\nnodev\tdax\nnodev\tbpf\nnodev\tpipefs\nnodev\thugetlbfs\nnodev\tdevpts\nodev\tmqueue\nnodev\tpstore\next3\next2\next4\nnodev\tautofs\nfuseblk\nnodev\tfuse\nnodev\tfusectl\n"));
        }, K__S_IREAD, k_mdev(0, 0), KSystem::procNode);
    Fs::addVirtualFile(B("/proc/net/dev"), openProcNetDev, K__S_IREAD, k_mdev(0, 0), procNetNode);

    std::shared_ptr<FsNode> etcNode = Fs::getNodeFromLocalPath(B(""), B("/etc"), true);
    createSysfs(rootNode);    

    Fs::addVirtualFile(B("/dev/tty0"), openDevTTY, K__S_IREAD|K__S_IWRITE|K__S_IFCHR, k_mdev(4, 0), devNode);
    Fs::addVirtualFile(B("/dev/tty"), openDevTTY, K__S_IREAD|K__S_IWRITE|K__S_IFCHR, k_mdev(4, 0), devNode);
    Fs::addVirtualFile(B("/dev/tty2"), openDevTTY, K__S_IREAD|K__S_IWRITE|K__S_IFCHR, k_mdev(4, 2), devNode); // used by XOrg
    Fs::addVirtualFile(B("/dev/urandom"), openDevURandom, K__S_IREAD|K__S_IFCHR, k_mdev(1, 9), devNode);
    Fs::addVirtualFile(B("/dev/random"), openDevURandom, K__S_IREAD|K__S_IFCHR, k_mdev(1, 8), devNode);
    Fs::addVirtualFile(B("/dev/null"), openDevNull, K__S_IREAD|K__S_IWRITE|K__S_IFCHR, k_mdev(1, 3), devNode);
    Fs::addVirtualFile(B("/dev/zero"), openDevZero, K__S_IREAD|K__S_IWRITE|K__S_IFCHR, k_mdev(1, 5), devNode);
    Fs::addVirtualFile(B("/proc/meminfo"), openMemInfo, K__S_IREAD, k_mdev(0, 0), KSystem::procNode);
    Fs::addVirtualFile(B("/proc/stat"), openProcStat, K__S_IREAD, k_mdev(0, 0), KSystem::procNode);
    Fs::addVirtualFile(B("/proc/uptime"), openUptime, K__S_IREAD, k_mdev(0, 0), KSystem::procNode);
    Fs::addVirtualFile(B("/proc/cpuinfo"), openCpuInfo, K__S_IREAD, k_mdev(0, 0), KSystem::procNode);
    Fs::addDynamicLinkFile(B("/proc/self"), k_mdev(0, 0), KSystem::procNode, true, [] {
        return BString::valueOf(KThread::currentThread()->process->id);
        });
    Fs::addVirtualFile(B("/proc/mounts"), [](const std::shared_ptr<FsNode>& node, U32 flags, U32 data) {
        return new BufferAccess(node, flags, B("proc /proc proc rw,nosuid,nodev,noexec,relatime 0 0\n/dev/nvme0n1p5 / ext4 rw,relatime,errors=remount-ro 0 0\nudev /dev devtmpfs rw,nosuid,relatime,size=16371216k,nr_inodes=4092804,mode=755,inode64 0 0"));
        }, K__S_IREAD, k_mdev(0, 0), KSystem::procNode);
    Fs::addVirtualFile(B("/proc/cmdline"), openKernelCommandLine, K__S_IREAD, k_mdev(0, 0), KSystem::procNode); // kernel command line
    Fs::addVirtualFile(B("/dev/fb0"), openDevFB, K__S_IREAD | K__S_IWRITE | K__S_IFCHR, k_mdev(0x1d, 0), devNode);
    Fs::addVirtualFile(B("/dev/input/mice"), openDevInputTouch, K__S_IWRITE | K__S_IREAD | K__S_IFCHR, k_mdev(0xd, 0x43), inputNode);
    Fs::addVirtualFile(B("/dev/input/event3"), openDevInputTouch, K__S_IWRITE|K__S_IREAD|K__S_IFCHR, k_mdev(0xd, 0x43), inputNode);
    Fs::addVirtualFile(B("/dev/input/event4"), openDevInputKeyboard, K__S_IWRITE|K__S_IREAD|K__S_IFCHR, k_mdev(0xd, 0x44), inputNode);
    Fs::addVirtualFile(B("/dev/input/boxedwine-v1"), openDevJoystick, K__S_IREAD | K__S_IFCHR, k_mdev(0xa, 0xf0), inputNode);
	Fs::addVirtualFile(B("/dev/dsp"), openDevDsp, K__S_IWRITE | K__S_IREAD | K__S_IFCHR, k_mdev(14, 3), devNode);
	Fs::addVirtualFile(B("/dev/mixer"), openDevMixer, K__S_IWRITE | K__S_IREAD | K__S_IFCHR, k_mdev(14, 0), devNode);
    Fs::addVirtualFile(B("/dev/sequencer"), openDevSequencer, K__S_IWRITE | K__S_IREAD | K__S_IFCHR, k_mdev(14, 1), devNode);    

    // CD-ROM block device (Linux SCSI CD-ROM major = 11)
    Fs::addVirtualFile(B("/dev/cdrom"), openDevCDROM, K__S_IREAD | K__S_IFCHR, k_mdev(11, 0), devNode);
    Fs::addVirtualFile(B("/dev/sr0"),   openDevCDROM, K__S_IREAD | K__S_IFCHR, k_mdev(11, 0), devNode);

    // /proc/sys/dev/cdrom/info — Wine reads this to detect CD drives
    std::shared_ptr<FsNode> procSysDevNode = Fs::addFileNode(B("/proc/sys/dev"), B(""), B(""), true, procSysNode);
    std::shared_ptr<FsNode> procSysCdromNode = Fs::addFileNode(B("/proc/sys/dev/cdrom"), B(""), B(""), true, procSysDevNode);
    Fs::addVirtualFile(B("/proc/sys/dev/cdrom/info"), [](const std::shared_ptr<FsNode>& node, U32 flags, U32 data) {
        return new BufferAccess(node, flags, B(
            "CD-ROM information, Id: cdrom.c 3.20 2003/12/17\n"
            "\n"
            "drive name:\t\tsr0\n"
            "drive speed:\t\t52\n"
            "drive # of slots:\t1\n"
            "Can close tray:\t\t1\n"
            "Can open tray:\t\t1\n"
            "Can lock tray:\t\t1\n"
            "Can change speed:\t1\n"
            "Can select disk:\t0\n"
            "Can read multisession:\t1\n"
            "Can read MCN:\t\t1\n"
            "Reports media changed:\t1\n"
            "Can play audio:\t\t1\n"
            "Can write CD-R:\t\t0\n"
            "Can write CD-RW:\t0\n"
            "Can read DVD:\t\t1\n"
            "Can write DVD-R:\t0\n"
            "Can write DVD-RAM:\t0\n"
            "Can read MRW:\t\t1\n"
            "Can write MRW:\t\t0\n"
            "Can write RAM:\t\t0\n"
            "\n\n"
        ));
    }, K__S_IREAD, k_mdev(0, 0), procSysCdromNode);

    Fs::addVirtualFile(B("/etc/hostname"), openHostname, K__S_IREAD, k_mdev(0, 0), etcNode);
    Fs::addVirtualFile(B("/etc/hosts"), openHosts, K__S_IREAD, k_mdev(0, 0), etcNode);
}

std::vector<BString> StartUpArgs::buildArgs() {
    std::vector<BString> args;

    if (root.length()) {
        args.push_back(B("-root"));
        args.push_back(root);
    }
    for (auto& z : zips) {
        args.push_back(B("-zip"));
        args.push_back(z);
    }
    if (title.length()) {
        args.push_back(B("-title"));
        args.push_back(title);
    }
    for (auto& path : cdromPaths) {
        args.push_back(B("-cdrom"));
        args.push_back(path);
        args.push_back(cdromDrive);
    }
    if (cdromInstall) args.push_back(B("-cdromInstall"));
    if (userId != UID) {
        args.push_back(B("-uid"));
        args.push_back(BString::valueOf(userId));
    }
    if (effectiveUserId != UID) {
        args.push_back(B("-euid"));
        args.push_back(BString::valueOf(effectiveUserId));
    }
    if (nozip) {
        args.push_back(B("-nozip"));
    }
    if (workingDir.length()) {
        args.push_back(B("-w"));
        args.push_back(workingDir);
    }
    if (sdlFullScreen == FULLSCREEN_STRETCH) {
        args.push_back(B("-fullscreen"));
    }
    if (vsync != VSYNC_DEFAULT) {
        args.push_back(B("-vsync"));
        args.push_back(BString::valueOf(vsync));
    }
    if (sdlFullScreen == FULLSCREEN_ASPECT) {
        args.push_back(B("-fullscreenAspect"));
    }
    if (sdlScaleX != 100) {
        args.push_back(B("-scale"));
        args.push_back(BString::valueOf(sdlScaleX));
    }
    if (sdlScaleQuality.length() && sdlScaleQuality != "0") {
        args.push_back(B("-scale_quality"));
        args.push_back(sdlScaleQuality);
    }
    args.push_back(B("-resolution"));
    args.push_back(BString::valueOf(screenCx) + "x" + BString::valueOf(screenCy));
    if (screenBpp != 32) {
        args.push_back(B("-bpp"));
        args.push_back(BString::valueOf(screenBpp));
    }
    if (glExt.length()) {
        args.push_back(B("-glext"));
        args.push_back(glExt);
    }
    if (dpiAware) {
        args.push_back(B("-dpiAware"));
    }
    if (openGlLib.length()) {
        args.push_back(B("-opengl"));
        args.push_back(openGlLib);
    }
    if (ttyPrepend) {
        args.push_back(B("-ttyPrepend"));
    }
    if (recordAutomation.length()) {
        args.push_back(B("-record"));
        args.push_back(recordAutomation);
    }
    if (runAutomation.length()) {
        args.push_back(B("-automation"));
        args.push_back(runAutomation);
    }
    if (skipFrameFPS) {
        args.push_back(B("-skipFrameFPS"));
        args.push_back(BString::valueOf(skipFrameFPS));
    }
    if (cpuAffinity) {
        args.push_back(B("-cpuAffinity"));
        args.push_back(BString::valueOf(cpuAffinity));
    }
    if (pollRate > 0) {
        args.push_back(B("-pollRate"));
        args.push_back(BString::valueOf(this->pollRate));
    }
    for (auto& e : envValues) {
        args.push_back(B("-env"));
        args.push_back(e);
    }
    if (logPath.c_str()) {
        args.push_back(B("-log"));
        args.push_back(logPath);
    }
    if (!sharedFolder.isEmpty()) {
        args.push_back(B("-shared_folder"));
        args.push_back(sharedFolder);
    }
    for (auto& m : mountInfo) {
        if (m.wine) {
            args.push_back(B("-mount_drive"));
        } else {
            args.push_back(B("-mount"));
        }
        args.push_back(m.nativePath);
        args.push_back(m.localPath);
    }    
    if (!this->ddrawOverridePath.isEmpty()) {
        args.push_back(B("-ddrawOverride"));
        args.push_back(this->ddrawOverridePath);
    }
    args.push_back(B("-dxvk"));
    args.push_back(B(this->enableDXVK ? "1" : "0"));
    if (this->disableHideCursor) {
        args.push_back(B("-disableHideCursor"));
    }
    if (this->forceRelativeMouse) {
        args.push_back(B("-forceRelativeMouse"));
    }
    if (this->rel_mouse_sensitivity) {
        args.push_back(B("-rel_mouse_sensitivity"));
        args.push_back(BString::valueOf(this->rel_mouse_sensitivity));
    }
    if (this->cacheReads) {
        args.push_back(B("-cacheReads"));
    }
    if (this->safeMemory) {
        args.push_back(B("-safe-memory"));
    }
    if (this->disableLinearMemory) {
        args.push_back(B("-disableLinearMemory"));
    }
#ifdef BOXEDWINE_LOCAL_SERVER
    if (localServerPort >= 0) {
        args.push_back(B("-localServer"));
        args.push_back(BString::valueOf((U32)localServerPort));
    }
#endif
    if (!cdromInstall) for (auto& a : this->args) args.push_back(a);
    return args;
}

static std::vector<BString> cdromInstallerArgs(const BString& drive) {
    BString windowsRoot = drive + ":\\";
    std::vector<BString> fallback = {B("/bin/wine"), B("explorer"), windowsRoot};
    auto root = Fs::getNodeFromLocalPath(B(""), B("/mnt/cdrom"), true);
    auto ini = root ? root->getChildByNameIgnoreCase(B("autorun.inf")) : nullptr;
    if (!ini || ini->isDirectory() || ini->length() > 65536) return fallback;
    FsOpenNodePtr file(ini->open(K_O_RDONLY));
    if (!file) return fallback;
    std::string contents((size_t)ini->length(), '\0');
    if (file->readNative((U8*)contents.data(), (U32)contents.size()) != contents.size()) return fallback;
    auto command = CdromAutorun::command(contents);
    if (command.empty()) return fallback;
    auto parts = CdromAutorun::path(command[0], drive.c_str()[0]);
    if (parts.empty()) return fallback;
    auto target = root;
    for (const auto& part : parts) {
        target = target && target->isDirectory() ? target->getChildByNameIgnoreCase(BString::copy(part.c_str())) : nullptr;
    }
    if (!target || target->isDirectory()) return fallback;
    // /unix avoids start's special interpretation of quoted filenames as titles.
    // /d preserves the disc-root working directory expected by old installers.
    std::vector<BString> result = {B("/bin/wine"), B("start"), B("/wait"), B("/d"), windowsRoot, B("/unix"), target->path};
    for (size_t i = 1; i < command.size(); ++i) result.push_back(BString::copy(command[i].c_str()));
    return result;
}

// mountmgr reads each drive's type from HKLM\Software\Wine\Drives once, when Wine
// starts, so the value has to be in system.reg before launch ("reg add" from the
// launched command would only take effect on the next run). winecfg writes the
// same value when a drive's type is set to CD-ROM.
static void setWineDriveType(const char* drive, const char* type) {
    std::shared_ptr<FsNode> node = Fs::getNodeFromLocalPath(B(""), B("/home/username/.wine/system.reg"), true);
    FsOpenNode* openNode = node ? node->open(K_O_RDONLY) : nullptr;
    if (!openNode) {
        klog_fmt("could not set drive %s to %s: system.reg was not found", drive, type);
        return;
    }
    std::string reg;
    U8 buffer[4096];
    U32 len;
    while ((len = openNode->readNative(buffer, sizeof(buffer))) > 0 && len != (U32)-1) {
        reg.append((const char*)buffer, len);
    }
    openNode->close();
    FsOpenNode::destroy(openNode);

    auto lower = [](std::string s) {
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)tolower(c); });
        return s;
    };
    // system.reg keys are relative to HKLM and escape their backslashes
    const std::string section = "[Software\\\\Wine\\\\Drives]";
    const std::string name = std::string("\"") + drive + "\"=";
    const std::string entry = name + "\"" + type + "\"";
    size_t insertAt = std::string::npos;
    bool inSection = false;
    bool replaced = false;
    for (size_t pos = 0; pos < reg.size();) {
        size_t next = reg.find('\n', pos);
        next = (next == std::string::npos) ? reg.size() : next + 1;
        std::string line = reg.substr(pos, next - pos);
        while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) {
            line.pop_back();
        }
        std::string lowerLine = lower(line);
        if (!line.empty() && line[0] == '[') {
            if (inSection) {
                break;
            }
            inSection = lowerLine.compare(0, section.size(), lower(section)) == 0;
            if (inSection) {
                insertAt = next;
            }
        } else if (inSection) {
            if (lowerLine.compare(0, name.size(), lower(name)) == 0) {
                if (lowerLine == lower(entry)) {
                    return;
                }
                reg.replace(pos, line.size(), entry);
                replaced = true;
                break;
            }
            if (!line.empty() && line[0] == '#') {
                insertAt = next; // keep the value after the key's #time= line
            }
        }
        pos = next;
    }
    if (!replaced) {
        if (insertAt == std::string::npos) {
            if (!reg.empty() && reg.back() != '\n') {
                reg += "\n";
            }
            reg += "\n" + section + "\n";
            insertAt = reg.size();
        } else if (insertAt > 0 && reg[insertAt - 1] != '\n') {
            reg.insert(insertAt++, "\n");
        }
        reg.insert(insertAt, entry + "\n");
    }

    openNode = node->open(K_O_WRONLY | K_O_TRUNC);
    if (!openNode) {
        klog_fmt("could not set drive %s to %s: system.reg could not be written", drive, type);
        return;
    }
    if (openNode->writeNative((U8*)reg.data(), (U32)reg.size()) != reg.size()) {
        klog_fmt("could not set drive %s to %s: system.reg write failed", drive, type);
    } else {
        klog_fmt("set Wine drive %s to %s in system.reg", drive, type);
    }
    openNode->close();
    FsOpenNode::destroy(openNode);
}

bool StartUpArgs::apply() {
    // Set before anything below can kpanic. An automation script can't dismiss a dialog, and its
    // timeout can't fire while one blocks the main thread.
    KSystem::noErrorDialog = this->runAutomation.length() != 0;
#if defined(BOXEDWINE_WASM_JIT) && defined(BOXEDWINE_MULTI_THREADED)
    wasmJitInitMemoryOrdering(this->safeMemory);
#endif
    KSystem::init(this->disableLinearMemory);
    klog_fmt("BoxedWine build timestamp: %s %s", __DATE__, __TIME__);
#ifdef BOXEDWINE_MULTI_THREADED
    KSystem::setCpuAffinityCountForApp(this->cpuAffinity);
    if (KSystem::getCpuAffinityCountForApp()) {
        klog_fmt("CPU Affinity set to %d", KSystem::getCpuAffinityCountForApp());
    }
#endif
    KSystem::disableHideCursor = this->disableHideCursor;
    KSystem::forceRelativeMouse = this->forceRelativeMouse;
    KSystem::relativeMouseSensitivity = this->rel_mouse_sensitivity ? this->rel_mouse_sensitivity : 100;
    KSystem::cacheReads = this->cacheReads;
    KSystem::pentiumLevel = this->pentiumLevel;
    KSystem::pollRate = this->pollRate;
    if (KSystem::pollRate < 0) {
        KSystem::pollRate = 0;
    }
    KSystem::openglLib = this->openGlLib;
    KSystem::ttyPrepend = this->ttyPrepend;
    KSystem::skipFrameFPS = this->skipFrameFPS;
    if (!KSystem::logFile.isOpen() && this->logPath.length()) {
        KSystem::logFile.createNew(this->logPath);
    }

    for (U32 f=0;f<nonExecFileFullPaths.size();f++) {
        FsFileNode::nonExecFileFullPaths.insert(nonExecFileFullPaths[f]);
    }
#ifdef BOXEDWINE_RECORDER
    if (this->recordAutomation.length()) {
        Recorder::start(this->recordAutomation);
    }
#endif

    klog_fmt("Using root directory: %s", root.c_str());
#ifdef BOXEDWINE_ZLIB
    std::vector<BString> fullfilled;
    for (auto& zip : zips) {
        BString fullfills;
        FsZip::readFileFromZip(zip, B("fullfills.txt"), fullfills);
        if (fullfills.length()) {
            fullfilled.push_back(fullfills);
        }
    }
    std::vector<BString> depends;
    for (auto& zip : zips) {
        BString depend;
        FsZip::readFileFromZip(zip, B("depends.txt"), depend);
        if (depend.length() && !vectorContainsIgnoreCase(depends, depend) && !vectorContainsIgnoreCase(zips, depend) && !vectorContainsIgnoreCase(fullfilled, depend)) {
            BString originalDepend = depend;
            if (!Fs::doesNativePathExist(depend)) {
                BString parentPath = Fs::getNativeParentPath(zip);
                depend = parentPath.stringByApppendingPath(depend);
            }
            if (!Fs::doesNativePathExist(depend)) {
                klog_fmt("%s depends on %s, and %s could not be found", zip.c_str(), originalDepend.c_str(), originalDepend.c_str());
            }
            depends.push_back(depend);
        }
    }
    if (depends.size()) {
        zips.insert(zips.end(), depends.begin(), depends.end());
    }
#endif
    for (auto& zip : zips) {
        klog_fmt("Using zip file system: %s", zip.c_str());
    }
    if (!Fs::initFileSystem(root)) {
        kwarn_fmt("root %s does not exist", root.c_str());
        return false;
    }
    if (this->resolutionSet) {
        klog_fmt("Resolution set to: %dx%d", this->screenCx, this->screenCy);
    }
#ifdef BOXEDWINE_ZLIB
    std::vector<std::shared_ptr<FsZip>> openZips;
    for (auto& zip : zips) {
        U64 startTime = KSystem::getMicroCounter();
        std::shared_ptr<FsZip> fsZip = std::make_shared<FsZip>();
        if (!fsZip->init(zip, B(""))) {
            return false;
        }
        openZips.push_back(fsZip);
        U64 endTime = KSystem::getMicroCounter();
        klog_fmt("Loaded %s in %d ms", zip.c_str(), (U32)(endTime - startTime) / 1000);
    }

    std::shared_ptr<FsNode> wineVersionNode = Fs::getNodeFromLocalPath(B(""), B("/wineVersion.txt"), false);
    if (wineVersionNode) {
        FsOpenNode* openNode = wineVersionNode->open(K_O_RDONLY);
        if (openNode) {
            U8 tmp[64];
            U32 len = openNode->readNative(tmp, 64);
            if (len > 2) {
                BString wineVersion;
                wineVersion.append((char*)tmp, len);
                std::vector<BString> parts;
                wineVersion.split('.', parts);
                if (parts.size() == 2) {
                    KSystem::wineMajorVersion = parts[0].toInt();
                }
                if (KSystem::wineMajorVersion == 2 || KSystem::wineMajorVersion == 1) {
                    std::shared_ptr<FsNode> freeTypeNode = Fs::getNodeFromLocalPath(B(""), B("/usr/lib/i386-linux-gnu/libfreetype.so.6"), false);
                    if (freeTypeNode) {
                        freeTypeNode->link = B("libfreetype.so.6.12.3");
                    }
                }
            }
            openNode->close();
        }
    }

    S32 fileSystemVersion = 0;
    std::shared_ptr<FsNode> fileSystemVersionNode = Fs::getNodeFromLocalPath(B(""), B("/version.txt"), false);
    if (fileSystemVersionNode) {
        FsOpenNode* openNode = fileSystemVersionNode->open(K_O_RDONLY);
        if (openNode) {
            U8 tmp[64];
            U32 len = openNode->readNative(tmp, 64);
            if (len) {
                BString version;
                version.append((char*)tmp, len);
                fileSystemVersion = version.trim().toInt();
            }
            openNode->close();
        }
    }
    if (fileSystemVersion < 10) {
        std::shared_ptr<FsNode> libGlNode = Fs::getNodeFromLocalPath(B(""), B("/lib/libGL.so.1"), false);
        if (libGlNode) {
            libGlNode->removeNodeFromParent();
        }
    }
#endif
    KSystem::title = title;

    buildVirtualFileSystem();

#ifdef BOXEDWINE_RECORDER
    if (this->runAutomation.length()) {
        Player::start(this->runAutomation);
    }
    BOXEDWINE_RECORDER_INIT(this->root, this->zips, this->workingDir, this->args);
#endif

    envValues.push_back(B("HOME=/home/username"));
    envValues.push_back(B("LOGNAME=username"));
    envValues.push_back(B("USERNAME=username"));
    envValues.push_back(B("USER=username"));
    envValues.push_back("PWD="+this->workingDir);
    envValues.push_back(B("DISPLAY=:0"));
    envValues.push_back(B("WINE_FAKE_WAIT_VBLANK=60"));
    addDefaultUtf8LocaleEnv(envValues, guestHasUtf8Locale());
    BString guestTz = guestPosixTimeZone();
    if (guestTz.length()) {
        addDefaultEnvValue(envValues, ("TZ=" + guestTz).c_str());
    }

#ifdef __EMSCRIPTEN__
    envValues.push_back(B("WINE_D3D_CONFIG=webgl=1,webgl_glsl_es=1"));
    addWineDllOverrides(envValues, "ddraw,d3d9,d3d8,dxgi,wined3d,d3dxof,d3dx9_36,d3dx9_43=n,b");
    std::shared_ptr<FsNode> parent = Fs::getNodeFromLocalPath(BString::empty, B("/home/username/.wine/drive_c/windows/system32"), true);
    std::shared_ptr<FsNode> webglParent = Fs::getNodeFromLocalPath(BString::empty, B("/home/username/.wine/drive_c/webgl"), true);
    if (!webglParent) {
        klog("-webgl WineD3D overrides were enabled but /home/username/.wine/drive_c/webgl was not found in the file system");
    } else if (!parent) {
        klog("-webgl WineD3D overrides were enabled but /home/username/.wine/drive_c/windows/system32 was not found in the file system");
    } else {
        for (const char* pName : { "ddraw.dll", "d3d8.dll", "d3d9.dll", "dxgi.dll", "wined3d.dll", "d3dxof.dll", "d3dx9_36.dll", "d3dx9_43.dll" }) {
            Fs::addFileNode(parent->path + "/" + pName, webglParent->path + "/" + pName, webglParent->nativePath + "/" + pName, false, parent);
        }
    }
#endif
    if (!this->ddrawOverridePath.isEmpty()) {
        addWineDllOverrides(envValues, "ddraw=n,b");
        std::shared_ptr<FsNode> parent = Fs::getNodeFromLocalPath(BString::empty, this->ddrawOverridePath, true);
        if (!parent) {
            klog_fmt("-ddrawOverride %s not found", this->ddrawOverridePath.c_str());
        }
        std::shared_ptr<FsNode> ddrawParent = Fs::getNodeFromLocalPath(BString::empty, B("/home/username/.wine/drive_c/ddraw"), true);
        if (!ddrawParent) {
            klog("-ddrawOverride was specificied but /home/username/.wine/drive_c/ddraw was not found in the file system");
        }
        if (parent && ddrawParent) {
            Fs::addFileNode(this->ddrawOverridePath + "/ddraw.dll", B("/home/username/.wine/drive_c/ddraw/ddraw.dll"), ddrawParent->nativePath.stringByApppendingPath("ddraw.dll"), false, parent);
            // Keep an app's renderer and timing settings when it supplies them.
            if (!Fs::getNodeFromLocalPath(BString::empty, this->ddrawOverridePath + "/ddraw.ini", true)) {
                Fs::addFileNode(this->ddrawOverridePath + "/ddraw.ini", B("/home/username/.wine/drive_c/ddraw/ddraw.ini"), ddrawParent->nativePath.stringByApppendingPath("ddraw.ini"), false, parent);
            }
        }
    }
#ifndef __EMSCRIPTEN__
    if (this->enableDXVK) {
        envValues.push_back(B("DXVK_LOG_LEVEL=warn"));
        addWineDllOverrides(envValues, "d3d11,d3d10core,d3d9,d3d8,dxgi=n,b");
        std::shared_ptr<FsNode> parent = Fs::getNodeFromLocalPath(BString::empty, B("/home/username/.wine/drive_c/windows/system32"), true);
        std::shared_ptr<FsNode> dxvkParent = Fs::getNodeFromLocalPath(BString::empty, B("/home/username/.wine/drive_c/dxvk"), true);
        if (!dxvkParent) {
            klog("-dxvk was enabled but not found in the file system");
        } else {
            for (const char* pName : { "d3d8.dll", "d3d9.dll", "d3d10core.dll", "d3d11.dll", "dxgi.dll" }) {
                Fs::addFileNode(parent->path + "/" + pName, dxvkParent->path + "/" + pName, dxvkParent->nativePath + "/" + pName, false, parent);
            }
        }
    }
#endif

    // automatically tell wine to use ddraw.dll if its in the same directory as the app being launched
    // this is a quality of life issue so that the user doesn't have to manually add this with winecfg
    // gog's hellfire uses this
    bool foundWineDllOverride = false;

    for (auto& value : envValues) {
        if (value.startsWith("WINEDLLOVERRIDES")) {
            foundWineDllOverride = true;
        }
    }
    if (!foundWineDllOverride) {
        if (args.size() >= 2 && args[0] == "/bin/wine") {
            std::shared_ptr<FsNode> appNode = Fs::getNodeFromLocalPath(workingDir, args[1], true);
            if (appNode) {
                std::shared_ptr<FsNode> parentNode = appNode->getParent().lock();
                if (parentNode && parentNode->getChildByNameIgnoreCase(B("ddraw.dll"))) {
                    envValues.push_back(B("WINEDLLOVERRIDES=ddraw=n,b"));
                    klog("automatically applied WINEDLLOVERRIDES=ddraw=n,b");
                }
            }
        }
    }
    // Prefer the installed Intel Indeo 5 codec, with Wine's codec as fallback.
    // Add this after ddraw detection so it does not suppress that default.
    // Explicit -env DLL choices remain last and take precedence.
    addWineDllOverrides(envValues, "ir50_32=n,b");
    // Suppress noisy FIXME diagnostics unless the caller explicitly sets WINEDEBUG.
    addDefaultEnvValue(envValues, "WINEDEBUG=fixme-all");
     
    if (userId==0) {
        envValues.push_back(B("PATH=/bin:/usr/bin:/usr/local/bin:/sbin:/usr/sbin:/usr/local/sbin"));
    } else {
        envValues.push_back(B("PATH=/bin:/usr/bin:/usr/local/bin"));
    }

    for(auto&& info: this->mountInfo) {
        if (info.wine) {
            std::shared_ptr<FsNode> mntDir = Fs::getNodeFromLocalPath(B(""), B("/mnt"), true);
            std::shared_ptr<FsNode> drive_d = Fs::addRootDirectoryNode("/mnt/drive_"+info.localPath, info.nativePath, mntDir);
            std::shared_ptr<FsNode> parent = Fs::getNodeFromLocalPath(B(""), B("/home/username/.wine/dosdevices"), true);
            Fs::addFileNode("/home/username/.wine/dosdevices/"+info.localPath+":", "/mnt/drive_"+info.localPath, B(""), false, parent); 
        } else {
            BString ext = info.nativePath.substr(info.nativePath.length()-4).toLowerCase();
            if (ext == ".zip") {
    #ifdef BOXEDWINE_ZLIB
                U64 startTime = KSystem::getMicroCounter();
                std::shared_ptr<FsZip> fsZip = std::make_shared<FsZip>();
                if (!info.localPath.endsWith("/", false)) {
                    info.localPath= info.localPath+"/";
                }
                if (!fsZip->init(info.nativePath, info.localPath)) {
                    return false;
                }
                openZips.push_back(fsZip);
                U64 endTime = KSystem::getMicroCounter();
                klog_fmt("Mounted %s in %d ms", info.nativePath.c_str(), (U32)(endTime - startTime) / 1000);
    #else
                klog_fmt("% not mounted because zlib was not compiled in", info.nativePath.c_str());
    #endif
            } else {
                Fs::makeLocalDirs(info.localPath);
                std::shared_ptr<FsNode> parent = Fs::getNodeFromLocalPath(B(""), Fs::getParentPath(info.localPath), true);
                Fs::addRootDirectoryNode(info.localPath, info.nativePath, parent);
            }
        }
    }

#ifndef BOXEDWINE_VULKAN
    // Wine probes Vulkan during display initialization, even for GDI apps.
    // Hide the guest bridge when host Vulkan support is not compiled in.
    std::shared_ptr<FsNode> libVulkanNode = Fs::getNodeFromLocalPath(B(""), B("/lib/libvulkan.so.1"), false);
    if (libVulkanNode) {
        libVulkanNode->removeNodeFromParent();
    }
#endif

    if (!sharedFolder.isEmpty()) {
        const BString path = B("/home/username/Shared");
        Fs::makeLocalDirs(path);
        auto parent = Fs::getNodeFromLocalPath(B(""), Fs::getParentPath(path), true);
        auto devices = Fs::getNodeFromLocalPath(B(""), B("/home/username/.wine/dosdevices"), true);
        if (!parent || !devices || !Fs::isNativePathDirectory(sharedFolder)) {
            klog("The app's Shared Files folder is unavailable.");
            return false;
        }
        auto existing = Fs::getNodeFromLocalPath(B(""), B("/home/username/.wine/dosdevices/y:"), false);
        if (existing && existing->getLink() != path) {
            klog("Y: is already assigned. Remove its custom Wine drive mapping to use Shared Files.");
            return false;
        }
        auto shared = Fs::addRootDirectoryNode(path, sharedFolder, parent);
        Fs::addFileNode(B("/home/username/.wine/dosdevices/y:"), path, B(""), false, devices);
        Fs::watchSharedFolder(shared);
    }

    bool configureCdrom = !this->cdromPaths.empty();
#if !defined(__EMSCRIPTEN__) && !defined(__TEST) && !defined(__ANDROID__)
    // Reserve an empty drive before Wine's mountmgr starts, so a user can
    // choose the first disc at runtime. D: is normally the writable host mount.
    if (!configureCdrom) {
        for (char letter = 'e'; letter <= 'z'; ++letter) {
            BString candidate;
            candidate.append(letter);
            BString link = B("/home/username/.wine/dosdevices/") + candidate + ":";
            if (!Fs::getNodeFromLocalPath(B(""), link, false) &&
                    !Fs::getNodeFromLocalPath(B(""), link + ":", false)) {
                this->cdromDrive = candidate;
                configureCdrom = true;
                break;
            }
        }
    }
#endif
    if (configureCdrom) {
        // The drive letter links to the disc while one is in the drive (see cdromInit).
        // Disc 1 goes in now: Wine's mountmgr only sets up drives whose link exists
        // when it starts.
        BString drive = this->cdromDrive + ":";
        BString link = "/home/username/.wine/dosdevices/" + drive;
        std::shared_ptr<FsNode> dosdevParent = Fs::getNodeFromLocalPath(B(""), B("/home/username/.wine/dosdevices"), true);
        if (Fs::getNodeFromLocalPath(B(""), link, false)) {
            klog_fmt("-cdrom: drive %s is already in use, so the CD-ROM drive has no drive letter", drive.c_str());
            link = BString::empty;
        } else if (dosdevParent) {
            Fs::addFileNode(link + ":", B("/dev/sr0"), B(""), false, dosdevParent);
            setWineDriveType(drive.c_str(), "cdrom");
        } else {
            link = BString::empty;
        }
        cdromInit(this->cdromPaths, B("/mnt/cdrom"), link);
        if (!this->cdromPaths.empty()) {
            bool inserted = cdromInsert(0);
            if (cdromInstall && (!inserted || link.isEmpty())) {
                klog("Could not mount the installation disc. Check the image and any CUE track files.");
                return false;
            }
        }
        else if (!link.isEmpty()) {
            // mountmgr enumerates the letter from this empty mount at startup;
            // /dev/sr0 reports no medium until a disc is selected.
            Fs::addFileNode(link, B("/mnt/cdrom"), B(""), false, dosdevParent);
        }
    }

    sdlStatusBarConfigure(configureCdrom && videoOption == VIDEO_NORMAL &&
        runAutomation.isEmpty() && recordAutomation.isEmpty());

    if (cdromInstall) {
        this->args = cdromInstallerArgs(cdromDrive);
        workingDir = B("/mnt/cdrom");
        klog(this->args[1] == "explorer" ? "No usable disc autorun entry; opening the CD-ROM in Wine Explorer." : "Starting the disc's autorun program.");
    }
    if (this->args.size()==0) {
        args.push_back(B("/bin/wine"));
        args.push_back(B("explorer"));
        args.push_back(B("/desktop=shell"));
    }
    if (this->args.size()) {
        std::shared_ptr<FsNode> node = Fs::getNodeFromLocalPath(workingDir, this->args[0], true);        

        bool validLinuxCommand = false;
        if (node) {
            BString interpreter;
            BString loader;
            std::vector<BString> interpreterArgs;
            std::vector<BString> args;

            FsOpenNode* openNode=ElfLoader::inspectNode(workingDir, node, loader, interpreter, interpreterArgs);
            if (openNode) {
                openNode->close();
                validLinuxCommand = true;
            }
        }
        if (!validLinuxCommand) {
            if (Fs::doesNativePathExist(args[0])) {
                BString dir = args[0];
                dir = Fs::trimTrailingSlash(dir);
                bool isDir = Fs::isNativePathDirectory(dir);
                std::shared_ptr<FsNode> mntDir = Fs::getNodeFromLocalPath(B(""), B("/mnt"), true);

                if (!isDir) {
                    dir = Fs::getNativeParentPath(dir);
                }
                
                std::shared_ptr<FsNode> drive_d = Fs::addRootDirectoryNode(B("/mnt/drive_t"), dir, mntDir);
                std::shared_ptr<FsNode> parent = Fs::getNodeFromLocalPath(B(""), B("/home/username/.wine/dosdevices"), true);
                if (parent) {
                    Fs::addFileNode(B("/home/username/.wine/dosdevices/t:"), B("/mnt/drive_t"), B(""), false, parent);
                }

                if (!workingDirSet) {
                    workingDir = B("/mnt/drive_t");
                }
            
                if (isDir) {
                    args.clear();
                    args.push_back(B("/bin/wine"));
                    args.push_back(B("explorer"));
                    args.push_back(B("t:\\"));
                } else {
                    BString fileName = Fs::getFileNameFromNativePath(args[0]);
                    args.erase(args.begin());
                    args.insert(args.begin(), "t:\\" + fileName);
                    if (fileName.endsWith(".msi", true)) {
                        args.insert(args.begin(), B("start"));
                    }
                    args.insert(args.begin(), B("/bin/wine"));
                }
            }
        }
    }
    if (this->sdlFullScreen!=FULLSCREEN_NOTSET && !this->resolutionSet) {
        U32 width = 0;
        U32 height = 0;
        if (KNativeSystem::getScreenDimensions(&width, &height)) {
#ifdef __ANDROID__
            this->screenCx = width / 2;
            this->screenCy = height / 2;
#else
            this->screenCx = width;
            this->screenCy = height;
#endif
        }
    }
    KSystem::videoOption = this->videoOption;
#ifdef __EMSCRIPTEN__
    if (this->audioFreq) {
        dspSetMaxOutputFreq(this->audioFreq);
    }
#endif
    KSystem::soundEnabled = this->soundEnabled;
#ifdef __EMSCRIPTEN__
    if (KSystem::soundEnabled) {
        KSystem::soundEnabled = false;
        KSystem::enableSoundAfterMouseClick = true;
    }
#endif
#ifdef BOXEDWINE_LOCAL_SERVER
    // Before the window and audio exist, so a failure leaves nothing to tear down.
    if (this->localServerPort >= 0) {
        startMediaCapture();
        std::string error;
        if (!LocalServer::start((U32)this->localServerPort, error)) {
            kwarn_fmt("Local server could not start: %s", error.c_str());
            stopMediaCapture();
            return false;
        }
        klog_fmt("Local server listening on http://127.0.0.1:%u/", LocalServer::port());
    }
#endif
    KNativeSystem::initWindow(this->screenCx, this->screenCy, this->screenBpp, this->sdlScaleX, this->sdlScaleY, this->sdlScaleQuality, this->sdlFullScreen, this->vsync);
    KNativeAudio::init();
#ifdef BOXEDWINE_OPENGL
    PlatformOpenGL::init();
    gl_init(this->glExt);        
#endif   
#ifdef BOXEDWINE_VULKAN
    vulkan_init();
#endif
    x11_init();

    if (this->args.size()) {
        // Boxedwine controls guest mappings, so ordinary Wine app launches do
        // not need a preloader that can overlap large fixed-address PE images.
        // NOEXEC also skips Wine's command-line/alias handling: keep it out of
        // utility commands and shells (e.g. winetricks invokes wine --version).
        if (args.size() > 1 && (args[0] == "wine" || args[0].endsWith("/wine")) && !args[1].startsWith("-")) {
            addDefaultEnvValue(envValues, "WINELOADERNOEXEC=1");
        }
        klog_nonewline("Launching ");
        for (U32 i=0;i<this->args.size();i++) {
            klog_nonewline_fmt("\"%s\" ", this->args[i].c_str());
        }
        klog_nonewline("\n");
        bool result = false;
        {
            KProcessPtr process = KProcess::create();// keep in this small scope so we don't hold onto it for the life of the program
            KThread* thread = process->startProcess(this->workingDir, this->args, this->envValues, this->userId, this->groupId, this->effectiveUserId, this->effectiveGroupId);
            result = thread != nullptr;
        }
        if (result) {
            if (!doMainLoop()) {
#ifdef BOXEDWINE_LOCAL_SERVER
                LocalServer::stop();
                stopMediaCapture();
#endif
                return false; // doMainLoop should have handled any cleanup, like SDL_Quit if necessary
            }
        }
    }
#ifdef GENERATE_SOURCE
    if (gensrc)
        writeSource();
#endif    
#ifdef BOXEDWINE_LOCAL_SERVER
    if (LocalServer::isRunning()) {
        LocalServer::stop();
        stopMediaCapture();
    }
#endif
	KSystem::destroy();
    KNativeSystem::shutdown();
    KNativeAudio::shutdown();
    dspShutdown();

#ifdef BOXEDWINE_ZLIB
    openZips.clear();
#endif    
    return true;
}

bool StartUpArgs::loadDefaultResource(const char* app) {
    BString cmd = Platform::getResourceFilePath(B("cmd.txt"));
    static std::vector<BString> lines;
    lines.clear();
    lines.push_back(BString::copy(app));
    if (!cmd.isEmpty() && readLinesFromFile(cmd, lines)) {
        int count = (int)lines.size();
        const char** ppArgs = new const char*[count];
        for (int i=0;i<count;i++) {
            ppArgs[i] = lines[i].c_str();
            if (lines[i] == "-zip" && i+1<count) {
                if (!Fs::doesNativePathExist(lines[i+1])) {
                    BString zip = Platform::getResourceFilePath(lines[i+1]);
                    if (!zip.isEmpty() && Fs::doesNativePathExist(zip)) {
                        i++;
                        ppArgs[i] = strdup(zip.c_str()); // I'm not worried about leaking this
                    }
                }
            }
        }
        return parseStartupArgs((int)lines.size(), ppArgs);
    }
    return true;
}

bool StartUpArgs::parseStartupArgs(int argc, const char **argv) {
    int i;
    // CLI sandbox access is requested after parsing host options, so guest
    // arguments that happen to contain "-log" cannot open host files or panels.
    bool openEarlyLog = true;
#if defined(__APPLE__) && defined(BOXEDWINE_NATIVE_RUNTIME) && !defined(__TEST)
    openEarlyLog = !macLaunchIsCommandLine();
#endif
    // look for -log as soon as possible so that logging is enabled as soon as possible
    for (i = 1; openEarlyLog && i < argc; i++) {
        if (!strcmp(argv[i], "-log") && i + 1 < argc) {
            this->logPath = BString::copy(argv[i + 1]);
            KSystem::logFile.createNew(logPath);
            i++;
        }
    }
    klog_nonewline("Command line arguments:");
    for (i = 0; i < argc; i++) {
        klog_nonewline_fmt(" \"%s\"", argv[i]);
    }
    klog_nonewline("\n");
    for (i=1;i<argc;i++) {
        if (!strcmp(argv[i], "-root") && i+1<argc) {
            this->setRoot(nativeCommandLinePath(BString::copy(argv[i+1])));
            i++;
        } else if (!strcmp(argv[i], "-cdromInstall")) {
            this->cdromInstall = true;
        } else if (!strcmp(argv[i], "-cdrom")) {
            if (i+2>=argc || strlen(argv[i+2])!=1 || !isalpha((unsigned char)argv[i+2][0])) {
                klog("-cdrom expects 2 parameters: <iso file to mount> <drive letter to use for wine>");
                klog("  example: -cdrom \"c:\\my games\\game.iso\" e");
                return false;
            }
            BString drive = BString::copy(argv[i+2]).toLowerCase();
            if (!this->cdromDrive.isEmpty() && this->cdromDrive != drive) {
                klog("-cdrom: every disc must use the same drive letter, they are swapped in one CD-ROM drive");
                return false;
            }
            this->cdromPaths.push_back(nativeCommandLinePath(BString::copy(argv[i+1])));
            this->cdromDrive = drive;
            i+=2;
        } else if (!strcmp(argv[i], "-zip") && i+1<argc) {
#ifdef BOXEDWINE_ZLIB
            this->addZip(nativeCommandLinePath(BString::copy(argv[i+1])));
#else
            kwarn("BoxedWine wasn't compiled with zlib support");
#endif
            i++;
        } else if (!strcmp(argv[i], "-title") && i + 1 < argc) {
            this->title = BString::copy(argv[i + 1]);
            i++;
        } else if (!strcmp(argv[i], "-nozip") && i + 1 < argc) {
            this->nozip = true;
        } else if (!strcmp(argv[i], "-m") && i+1<argc) {
            // no longer used
            i++;
        } else if (!strcmp(argv[i], "-uid") && i+1<argc) {
            this->userId = atoi(argv[i+1]);
            i++;
            if (!this->euidSet)
                this->effectiveUserId = this->userId;
        } else if (!strcmp(argv[i], "-gid") && i+1<argc) {
            this->groupId = atoi(argv[i+1]);
            i++;
        } else if (!strcmp(argv[i], "-euid") && i+1<argc) {
            this->effectiveUserId = atoi(argv[i+1]);
            i++;
            this->euidSet = true;
        } else if (!strcmp(argv[i], "-egid") && i+1<argc) {
            this->effectiveGroupId = atoi(argv[i+1]);
            i++;
        } else if (!strcmp(argv[i], "-w") && i+1<argc) {
            this->setWorkingDir(BString::copy(argv[i+1]));
            i++;
            this->workingDirSet = true;
        } else if (!strcmp(argv[i], "-nosound")) {
			this->soundEnabled = false;
#ifdef __EMSCRIPTEN__
        } else if (!strcmp(argv[i], "-audioFreq") && i+1<argc) {
            U32 audioFreq = atoi(argv[i+1]);
            if (audioFreq == 11025 || audioFreq == 22050) {
                this->audioFreq = audioFreq;
            } else {
                klog("-audioFreq must be 11025 or 22050");
            }
            i++;
#endif
        } else if (!strcmp(argv[i], "-hideWindow")) {
            this->videoOption = VIDEO_HIDE_WINDOW;
        } else if (!strcmp(argv[i], "-novideo")) {
#ifdef BOXEDWINE_MSVC
            this->videoOption = VIDEO_HIDE_WINDOW;
#else
            this->videoOption = VIDEO_NO_WINDOW;
#endif
        } else if (!strcmp(argv[i], "-env")) {
			this->envValues.push_back(BString::copy(argv[i+1]));
            i++;
        } else if (!strcmp(argv[i], "-fullscreen")) {
			this->setFullscreen(FULLSCREEN_STRETCH);
        } else if (!strcmp(argv[i], "-fullscreenAspect")) {
            this->setFullscreen(FULLSCREEN_ASPECT);
        } else if (!strcmp(argv[i], "-vsync")) {
            this->vsync = atoi(argv[i + 1]);
            i++;
            if (this->vsync < 0 || this->vsync > 2) {
                klog("-vsync must be 0, 1 or 2 (0=disabled, 1=enabled, 2=adaptive)");
                this->vsync = VSYNC_DEFAULT;
            }
        } else if (!strcmp(argv[i], "-scale")) {
			this->setScale(atoi(argv[i+1]));
            if (!this->resolutionSet) {
                this->screenCx = 640;
                this->screenCy = 480;
            }
            i++;
        } else if (!strcmp(argv[i], "-scale_quality")) {
			this->setScaleQuality(BString::copy(argv[i+1]));
            i++;
        } else if (!strcmp(argv[i], "-resolution")) {
            setResolution(BString::copy(argv[i+1]));
            i++;
        } else if (!strcmp(argv[i], "-bpp")) {
            setBpp(atoi(argv[i+1]));
            i++;
            if (this->screenBpp!=16 && this->screenBpp!=32 && this->screenBpp!=8) {
                klog("-bpp must be 8, 16 or 32");
                this->screenBpp = 32;
            }
        } else if (!strcmp(argv[i], "-noexecfiles")) {
            B(argv[i + 1]).split(':', this->nonExecFileFullPaths);        
            i++;
        } else if (!strcmp(argv[i], "-p2")) {
            this->pentiumLevel = 2;
        } else if (!strcmp(argv[i], "-p3")) {
            this->pentiumLevel = 3;
        } else if (!strcmp(argv[i], "-glext")) {
            this->setAllowedGlExtension(BString::copy(argv[i+1]));
            i++;
        } else if (!strcmp(argv[i], "-rel_mouse_sensitivity")) {
            if (i + 1 >= argc || !argv[i + 1][0] || strlen(argv[i + 1]) > 4) {
                klog("-rel_mouse_sensitivity needs a percentage from 0 to 1000 (0 means 100%)");
                return false;
            }
            U32 value = 0;
            for (const char* digit = argv[++i]; *digit; ++digit) {
                if (*digit < '0' || *digit > '9') {
                    klog("-rel_mouse_sensitivity needs a whole-number percentage");
                    return false;
                }
                value = value * 10 + (*digit - '0');
            }
            if (value > 1000) {
                klog("-rel_mouse_sensitivity must be at most 1000%");
                return false;
            }
            this->rel_mouse_sensitivity = value;
        } else if (!strcmp(argv[i], "-shared_folder")) {
            if (i + 1 >= argc || !argv[i + 1][0]) {
                klog("-shared_folder expects the app's host Shared Files directory");
                return false;
            }
            sharedFolder = nativeCommandLinePath(BString::copy(argv[++i]));
        } else if (!strcmp(argv[i], "-mount_drive")) {
            if (strlen(argv[i+2])!=1) {
                klog("-mount_drive expects 2 parameters: <host directory to mount> <drive letter to use for wine>");
                klog("  example: -mount_drive \"c:\\my games\" d");
            } else {
                this->mountInfo.push_back(MountInfo(BString::copy(argv[i+2]), nativeCommandLinePath(BString::copy(argv[i+1])), true));
            }
            i+=2;
        } else if (!strcmp(argv[i], "-mount")) {
            if (argv[i+2][0]!='/') {
                klog("-mount expects 2 parameters: <host directory to mount or zip file> <full path on root file>\n");
                klog("example: -mount \"c:\\my games\" \"/home/username/my games\"");
                klog("example: -mount_zip \"c:\\my games\\mygame.zip\" /mnt/game");
            } else {
                if (Fs::doesNativePathExist(BString::copy(argv[i + 2]))) {
                    klog_fmt("mount directory/file does not exist: %s", argv[i + 2]);
                    return false;
                }
                this->mountInfo.push_back(MountInfo(BString::copy(argv[i+2]), nativeCommandLinePath(BString::copy(argv[i+1])), false));
            }
            i+=2;
        } else if (!strcmp(argv[i], "-showStartupWindow")) {
            // no longer used
        } else if (!strcmp(argv[i], "-ui")) {
            i++;
            if (!strcmp(argv[i], "opengl")) {
                this->uiType = UI_TYPE_OPENGL;
            }
        } else if (!strcmp(argv[i], "-dpiAware")) {
            dpiAware = true;
        } else if (!strcmp(argv[i], "-pollRate")) {
            this->pollRate = atoi(argv[i + 1]);
            i++;
        } else if (!strcmp(argv[i], "-opengl")) {
            this->openGlLib = argv[i+1];
#if defined(__MACH__) && !defined(BOXEDWINE_OPENGL_OSMESA)
            if (this->openGlLib == "osmesa") {
                klog("Software Mesa is no longer included on macOS; using native OpenGL.");
                this->openGlLib = BString::empty;
            }
#endif
            i++;
        }
        else if (!strcmp(argv[i], "-ttyPrepend")) { // used to send tty back to WaitDlg for winetricks when BOXEDWINE_UI_LAUNCH_IN_PROCESS is not defined
            this->ttyPrepend = true;
        } else if (!strcmp(argv[i], "-cpuAffinity")) {
#ifdef BOXEDWINE_MULTI_THREADED
            this->cpuAffinity = atoi(argv[i+1]);
#else
            klog("ignoring -cpuAffinity");
#endif
            i++;
        } else if (!strcmp(argv[i], "-skipFrameFPS") && i+1<argc) {
            this->skipFrameFPS = atoi(argv[i+1]);
            i++;
        } else if (!strcmp(argv[i], "-log") && i + 1 < argc) {
            this->logPath = nativeCommandLinePath(BString::copy(argv[i + 1]));
            i++;
        } 
#ifdef BOXEDWINE_RECORDER
        else if (!strcmp(argv[i], "-record")) {
            if (i + 1 >= argc) return false;
            BString path = nativeCommandLinePath(BString::copy(argv[i + 1]));
            if (!nativeCommandLineAccess(path, true, true, true)) return false;
            if (!Fs::doesNativePathExist(path)) {
                static_cast<void>(Platform::mkdir(path.c_str())); // return result ignored
                if (!Fs::doesNativePathExist(path)) {
                    klog_fmt("-record path does not exist and could not be created: %s", argv[i+1]);
                    return false;
                }
            }
            this->recordAutomation = path;
            i++;
        }  else if (!strcmp(argv[i], "-automation")) {
            if (i + 1 >= argc) return false;
            BString path = nativeCommandLinePath(BString::copy(argv[i + 1]));
            if (!nativeCommandLineAccess(path, true, false)) return false;
            if (!Fs::doesNativePathExist(path)) {
                klog_fmt("-automation directory does not exist %s", argv[i+1]);
                return false;
            }
            this->runAutomation = path;
            // also cover a kpanic during startup, before apply() runs
            KSystem::noErrorDialog = true;
            i++;
        }  else if (!strcmp(argv[i], "-play")) {
            if (i + 1 >= argc) return false;
            BString path = nativeCommandLinePath(BString::copy(argv[i + 1]));
            if (!nativeCommandLineAccess(path, true, false)) return false;
            this->runAutomation = path;
            KSystem::noErrorDialog = true;
            i++;
        }
#endif
        else if (!strcmp(argv[i], "-ddrawOverride")) {
            this->ddrawOverridePath = argv[i + 1];
            i++;
        } else if (!strcmp(argv[i], "-disableHideCursor")) {
            this->disableHideCursor = true;
        } else if (!strcmp(argv[i], "-forceRelativeMouse")) {
            this->forceRelativeMouse = true;
        }  else if (!strcmp(argv[i], "-cacheReads")) {
            this->cacheReads = true;
        }  else if (!strcmp(argv[i], "-safe-memory")) {
            this->safeMemory = true;
        }  else if (!strcmp(argv[i], "-disableLinearMemory")) {
            this->disableLinearMemory = true;
        }
#ifdef BOXEDWINE_LOCAL_SERVER
        else if (!strcmp(argv[i], "-localServer") && i + 1 < argc) {
            char* end = nullptr;
            long port = strtol(argv[i + 1], &end, 10);
            if (!*argv[i + 1] || *end || port < 0 || port > 65535) {
                klog_fmt("-localServer needs a port from 0 to 65535, got %s", argv[i + 1]);
                return false;
            }
            this->localServerPort = (int)port;
            i++;
        }
#endif
        else if (!strcmp(argv[i], "-dxvk")) {
            BString dxvk;
            dxvk = argv[i + 1];
            this->enableDXVK = dxvk.startsWith('t', true) || (dxvk == "1") || dxvk.startsWith('y', true);
            i++;
        } else {
            break;
        }
    } 
    char curdir[1024];
    const char* base = getcwd(curdir, sizeof(curdir));
#if defined(__APPLE__) && defined(BOXEDWINE_NATIVE_RUNTIME) && !defined(__TEST)
    if (macLaunchIsCommandLine() && macLaunchWorkingDirectory()) base = macLaunchWorkingDirectory();
#endif
    char pathSeperator = '/';

    if (base!=nullptr && strchr(base, '\\') != nullptr) {
        pathSeperator = '\\';
    }
    if (KNativeSystem::getAppDirectory().length()) {
        BString base2 = KNativeSystem::getAppDirectory();
        base2 = base2.substr(0, base2.length()-1); 
        if (zips.size()==0 && !nozip) {
            std::vector<Platform::ListNodeResult> results;
            if (base) {
                if (!nativeCommandLineAccess(BString::copy(base), true, false)) return false;
                Platform::listNodes(BString::copy(base), results);
                for (auto&& item : results) {
                    if (strstr(item.name.c_str(), "Wine") && strstr(item.name.c_str(), ".zip")) {
                        this->zips.push_back(base + pathSeperator + item.name);
                        break;
                    }
                }
            }
            if (zips.size()==0) {
                results.clear();
                Platform::listNodes(base2, results);
                for (auto&& item : results) {
                    if (strstr(item.name.c_str(), "Wine") && strstr(item.name.c_str(), ".zip")) {
                        this->zips.push_back(BString(base2) + pathSeperator + item.name);
                    }
                }
            }
        }
    }
    if (!this->root.length()) {
#ifdef __ANDROID__
        this->root=SDL_GetAndroidExternalStoragePath();
        this->root+="/root";
#else
        this->root=KNativeSystem::getLocalDirectory()+"root";
#endif
    }  

    argc = argc-i;
    argv = &argv[i];
        
    for (i=0;i<argc;i++) {
        args.push_back(BString::copy(argv[i]));
    }
    if (cdromInstall && (cdromPaths.empty() || !args.empty())) {
        klog("-cdromInstall requires -cdrom and replaces the guest command with disc autorun or Explorer.");
        return false;
    }
    if (!nativeCommandLineAccess(root, true, true, true)) return false;
    for (const auto& zip : zips) {
        if (!nativeCommandLineAccess(zip, false, false)) return false;
    }
    for (const auto& mount : mountInfo) {
        bool zip = !mount.wine && mount.nativePath.endsWith(".zip", true);
        if (!nativeCommandLineAccess(mount.nativePath, !zip, !zip)) return false;
    }
    for (const auto& disc : cdromPaths) {
        if (!nativeCommandLineAccess(disc, false, false)) return false;
        // A CUE sheet can reference other files in its containing folder.
        if (disc.endsWith(".cue", true) && !nativeCommandLineAccess(Fs::getNativeParentPath(disc), true, false)) return false;
    }
    if (!logPath.isEmpty() && !nativeCommandLineAccess(logPath, false, true, true)) return false;
    if (!openEarlyLog && !logPath.isEmpty()) KSystem::logFile.createNew(logPath);
    return true;
}

void StartUpArgs::setResolution(BString resolution) {
    U32 width;
    U32 height;

    int success = parse_resolution(resolution.c_str(), &width, &height);
    if (success) {
        this->screenCx = width;
        this->screenCy = height;
        this->resolutionSet = true;                
    }
}
