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
#ifndef BOXEDWINE_DISABLE_UI
#include "../ui/mainui.h"
#include "../ui/data/boxedwineData.h"
#include "../ui/data/globalSettings.h"
#endif
#include "knativesystem.h"

#if defined(BOXEDWINE_NATIVE_RUNTIME) && defined(__linux__)
#include "../../project/linux/nativeRuntime.h"
#include "../../project/linux/nativeAppIdentity.h"
#endif

#ifdef BOXEDWINE_MSVC
#include <Windows.h>
#include <SDL3/SDL_hints.h>
#endif

#if defined(BOXEDWINE_NATIVE_RUNTIME) && defined(__APPLE__)
#include "../../platform/mac/macLaunch.h"
extern "C" int MacPlatformAcquireRuntimeProgramFolder(void);
extern "C" void MacPlatformReleaseRuntimeProgramFolder(void);
#endif

#ifndef __TEST

U32 gensrc;

#ifdef GENERATE_SOURCE
void writeSource();
#endif

int boxedmain(int argc, const char **argv) {
    StartUpArgs startupArgs;                  

    klog("Starting ...");
#ifdef BOXEDWINE_NATIVE_RUNTIME
#ifdef __APPLE__
    if (!MacPlatformAcquireRuntimeProgramFolder()) {
        klog("Access to the selected program folder failed. Choose the file and folder again.");
        return 2;
    }
    struct ProgramFolderAccess {
        ~ProgramFolderAccess() { MacPlatformReleaseRuntimeProgramFolder(); }
    } programFolderAccess;
#endif
    // The native engine requires a program; never open the legacy UI.
    if (argc < 2) {
        klog("Provide a program and its arguments, directly or in an engine launch document.");
        return 2;
    }
#endif
#if defined(__MACH__) && !defined(BOXEDWINE_NATIVE_RUNTIME)
    std::vector<BString> lines;
    std::vector<const char*> args;
    BString dataPath = KNativeSystem::getLocalDirectory();
    BString argsPath = dataPath.stringByApppendingPath("args.txt");
    readLinesFromFile(argsPath, lines);
    Fs::deleteNativeFile(argsPath);
    if (lines.size()) {
        KSystem::showWindowTimestamp = dataPath.stringByApppendingPath(lines[0]+".txt");
        U32 createdTime = lines[0].toInt();
        U32 now = (U32)(KSystem::getSystemTimeAsMicroSeconds() / 100000);
        if (createdTime + 10 > now) {
            args.push_back(argv[0]);
            
            for (int i=1;i<(int)lines.size();i++) {
                args.push_back(lines[i].c_str());
            }
            argc = (int)args.size();
            argv = args.data();
        }
    }
#endif
    KSystem::startMicroCounter();
    KSystem::exePath = BString::copy(argv[0]);
    if (KSystem::exePath.contains("\\")) {
        KSystem::exePath = KSystem::exePath.substr(0, KSystem::exePath.lastIndexOf('\\')+1);
    } else {
        KSystem::exePath = KSystem::exePath.substr(0, KSystem::exePath.lastIndexOf('/')+1);
    }
    if (argc == 1) {
        if (!startupArgs.loadDefaultResource(argv[0])) {
            return 1;
        }
        
    } else if (!startupArgs.parseStartupArgs(argc, argv)) {
        return 1;
    }
    
#ifdef BOXEDWINE_MSVC
    bool dpiAware = startupArgs.dpiAware;
#ifndef BOXEDWINE_DISABLE_UI
    dpiAware = dpiAware || startupArgs.shouldStartUI();
#endif
    if (dpiAware) {
        SetProcessDPIAware();
    } else {
        // SDL3 defaults to per-monitor awareness. Let Windows scale legacy
        // games unless the user explicitly opted into native resolution.
        SDL_SetHint("SDL_WINDOWS_DPI_AWARENESS", "unaware");
    }
#endif

#ifdef _DEBUG
    U32 cpuCount = Platform::getCpuCount();
    if (cpuCount==1) {
        klog_fmt("%d MHz CPU detected", Platform::getCpuFreqMHz());
    } else {
        klog_fmt("%dx %d MHz CPUs detected", cpuCount, Platform::getCpuFreqMHz());
    }
#endif

#ifdef BOXEDWINE_NATIVE_RUNTIME
    if (startupArgs.shouldStartUI()) {
        klog("The native runtime requires a program to launch.");
        return 2;
    }
#endif
#if defined(BOXEDWINE_NATIVE_RUNTIME) && defined(__linux__)
    initializeLinuxAppIcon();
#endif
    Platform::init();
    // currently to fake sound, we really need to play it and just silence it right before it goes to speaker, 
    // this way the timing of the callback to get the audio from wine are correct.  Without this timing, things can hange.
    if (!KNativeSystem::init(startupArgs.videoOption, true/* startupArgs.soundEnabled */)) {
        return 1;
    }
#ifdef BOXEDWINE_NATIVE_RUNTIME
    // The launcher owns stdin. Its disappearance closes the pipe, ensuring a
    // crashed launcher cannot leave a running emulator behind. A quit command
    // is handled by SDL on the runtime's main thread.
#ifdef __linux__
    startLinuxNativeControl();
#else
#ifdef __APPLE__
    if (macLaunchHasControl()) {
#endif
    std::thread([]() {
        char command[32];
        while (fgets(command, sizeof(command), stdin)) {
            if (!strcmp(command, "quit\n")) {
                KNativeSystem::postQuit();
            }
        }
        // std::_Exit skips stdio cleanup, so write out what is still buffered for -log
        if (KSystem::logFile.isOpen()) {
            KSystem::logFile.flush();
        }
#ifdef __APPLE__
        macLaunchReportExit(0);
#endif
        std::_Exit(0);
    }).detach();
#ifdef __APPLE__
    }
#endif
#endif
#endif
#if !defined(BOXEDWINE_DISABLE_UI) && !defined(BOXEDWINE_NATIVE_RUNTIME)
    BoxedwineData::init(argc, argv);
#endif
    if (!startupArgs.shouldStartUI()) {
        if (!startupArgs.apply()) {
            return 1;
        }
    } else {
#ifndef BOXEDWINE_DISABLE_UI

#ifdef BOXEDWINE_MSVC
        if (StartUpArgs::uiType == UI_TYPE_UNSET) {
#ifdef BOXEDWINE_IMGUI_DX9
            StartUpArgs::uiType = UI_TYPE_DX9;
#else
            StartUpArgs::uiType = UI_TYPE_OPENGL;
#endif
        }
#else
        if (StartUpArgs::uiType == UI_TYPE_UNSET) {
            StartUpArgs::uiType = UI_TYPE_OPENGL;
        }
#endif
        while (true) {
            if (GlobalSettings::keepUIRunning) {
                GlobalSettings::keepUIRunning();
                GlobalSettings::keepUIRunning = nullptr;
                if (!uiContinue()) {
                    break;
                }
            } else {
                if (!uiShow(GlobalSettings::getExePath() + Fs::nativePathSeperator)) {
                    break;
                }
            }
            if (GlobalSettings::restartUI) {
                GlobalSettings::restartUI = false;
                if (GlobalSettings::reinit) {
                    GlobalSettings::reinit = false;
                    GlobalSettings::init(argc, argv);
                } else {
                    GlobalSettings::startUp();
                }
                continue;
            }
            BoxedwineData::startApp();
            // The UI loop does not call KNativeSystem::tick, so the end of the app's -log output would stay buffered
            if (KSystem::logFile.isOpen()) {
                KSystem::logFile.flush();
            }
            GlobalSettings::startUpArgs.readyToLaunch = false;
            // the app's apply() may have turned it on for an automation run; the UI goes back to the command line's choice
            KSystem::noErrorDialog = startupArgs.runAutomation.length() != 0;

            KNativeSystem::preReturnToUI();
            if (!GlobalSettings::keepUIRunning) {
                GlobalSettings::startUp(); // we we come back in after launching a game, we will need to create icons, like the demo icons
            }
        }
#endif
    }              

    klog("Boxedwine shutdown");
    KNativeSystem::cleanup();
#if defined(BOXEDWINE_NATIVE_RUNTIME) && (defined(_WIN32) || defined(__linux__))
    // Native launchers do not use the recorder's legacy "no playback" exit code.
    return 0;
#else
    return BOXEDWINE_RECORDER_QUIT();
#endif
}

#endif
