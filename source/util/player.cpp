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
#include "knativesystem.h"
#include "pixelMatch.h"
#include "../server/screencapture.h"

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#endif

#ifdef BOXEDWINE_RECORDER

#pragma warning(push)
#pragma warning (disable : ALL_CODE_ANALYSIS_WARNINGS)
#include "stb_image.h"

static void flipRGBBitmap(unsigned char* data, int stride, int height) {
    for (int y = 0; y < height; y++) {
        for (int x = 0; x < stride; x += 4) {
            unsigned char b = data[x];
            data[x] = data[x + 2];
            data[x + 2] = b;
        }
        data += stride;
    }
}

Player* Player::instance;

static BString getAutomationScriptPath(BString path, BString& directory) {
    int lastSlash = path.lastIndexOf('/');
    int lastBackslash = path.lastIndexOf('\\');
    int separator = lastSlash > lastBackslash ? lastSlash : lastBackslash;
    if (separator >= 0 && path.substr(separator + 1) == RECORDER_SCRIPT) {
        directory = separator == 0 ? path.substr(0, 1) : path.substr(0, separator);
        return path;
    }
    directory = path;
    return path.stringByApppendingPath(RECORDER_SCRIPT);
}

static bool readVirtualFile(BString path, std::vector<U8>& data) {
    std::shared_ptr<FsNode> node = Fs::getNodeFromLocalPath(BString::empty, path, true);
    if (!node || node->isDirectory()) {
        return false;
    }
    FsOpenNode* openNode = node->open(K_O_RDONLY);
    if (!openNode) {
        return false;
    }
    S64 fileLength = openNode->length();
    if (fileLength < 0) {
        openNode->close();
        return false;
    }
    data.resize((size_t)fileLength);
    U32 totalRead = 0;
    while (totalRead < data.size()) {
        U32 read = openNode->readNative(data.data() + totalRead, (U32)(data.size() - totalRead));
        if (!read) {
            break;
        }
        totalRead += read;
    }
    openNode->close();
    data.resize(totalRead);
    return totalRead == fileLength;
}

static void splitScriptLines(const std::vector<U8>& data, std::vector<BString>& lines) {
    BString line;
    for (U8 value : data) {
        char c = (char)value;
        if (c == '\n') {
            lines.push_back(line);
            line.removeAll();
        } else if (c != '\r') {
            line.append(c);
        }
    }
    if (line.length()) {
        lines.push_back(line);
    }
}

static U16 readLe16(const std::vector<U8>& data, size_t offset) {
    return (U16)data[offset] | ((U16)data[offset + 1] << 8);
}

static U32 readLe32(const std::vector<U8>& data, size_t offset) {
    return (U32)data[offset] | ((U32)data[offset + 1] << 8) | ((U32)data[offset + 2] << 16) | ((U32)data[offset + 3] << 24);
}

static S32 readLe32Signed(const std::vector<U8>& data, size_t offset) {
    return (S32)readLe32(data, offset);
}

static unsigned char* loadBmpFromMemory(const std::vector<U8>& data, int* width, int* height) {
    if (data.size() < 54 || data[0] != 'B' || data[1] != 'M') {
        return nullptr;
    }

    U32 pixelOffset = readLe32(data, 10);
    U32 dibSize = readLe32(data, 14);
    if (dibSize < 40 || pixelOffset >= data.size()) {
        return nullptr;
    }

    S32 bmpWidth = readLe32Signed(data, 18);
    S32 bmpHeight = readLe32Signed(data, 22);
    U16 planes = readLe16(data, 26);
    U16 bpp = readLe16(data, 28);
    U32 compression = readLe32(data, 30);
    if (bmpWidth <= 0 || bmpHeight == 0 || planes != 1 || compression != 0 || (bpp != 24 && bpp != 32)) {
        return nullptr;
    }

    bool topDown = bmpHeight < 0;
    U32 outWidth = (U32)bmpWidth;
    U32 outHeight = (U32)(topDown ? -bmpHeight : bmpHeight);
    U32 bytesPerPixel = bpp / 8;
    U32 rowStride = ((outWidth * bytesPerPixel) + 3) & ~3;
    U64 neededSize = (U64)pixelOffset + (U64)rowStride * outHeight;
    if (neededSize > data.size()) {
        return nullptr;
    }

    unsigned char* out = (unsigned char*)malloc((size_t)outWidth * outHeight * 4);
    if (!out) {
        return nullptr;
    }

    for (U32 y = 0; y < outHeight; y++) {
        U32 fileY = topDown ? y : outHeight - 1 - y;
        const U8* row = data.data() + pixelOffset + (size_t)fileY * rowStride;
        for (U32 x = 0; x < outWidth; x++) {
            const U8* src = row + x * bytesPerPixel;
            unsigned char* dst = out + ((size_t)y * outWidth + x) * 4;
            dst[0] = src[2];
            dst[1] = src[1];
            dst[2] = src[0];
            dst[3] = bpp == 32 ? src[3] : 255;
        }
    }

    *width = (int)outWidth;
    *height = (int)outHeight;
    return out;
}

static unsigned char* loadAutomationImage(Player* player, const BString& fileName, int* width, int* height) {
    BString path = player->directory.stringByApppendingPath(fileName);
    if (!player->useVirtualFiles) {
        return stbi_load(path.c_str(), width, height, nullptr, 4);
    }
    std::vector<U8> data;
    if (!readVirtualFile(path, data) || data.empty()) {
        return nullptr;
    }
    // STB asserts on these recorder BMPs when decoding from memory.
    unsigned char* bmp = loadBmpFromMemory(data, width, height);
    if (bmp) {
        return bmp;
    }
    return stbi_load_from_memory(data.data(), (int)data.size(), width, height, nullptr, 4);
}

void Player::readCommand() {
    this->nextCommand.clear();
    this->nextValue.clear();

    BString line;
    bool hasLine = false;
    if (this->useVirtualFiles) {
        if (this->scriptLineIndex < this->scriptLines.size()) {
            line = this->scriptLines[this->scriptLineIndex++];
            hasLine = true;
        }
    } else {
        hasLine = file.readLine(line);
    }
    if (!hasLine) {
        klog("script finished: success");
        this->nextCommand = B("DONE"); // will cause success exit code to be returned
        KSystem::killTime = KSystem::getMilliesSinceStart() + 30000;
        return;
    }
    std::vector<BString> results;
    line.split("=", results);
    if (results.size() == 2) {
        this->nextCommand = results[0];
        this->nextValue = results[1];
    } else if (results.size() == 1) {
        this->nextCommand = results[0];
    } else {
        klog_fmt("malformed script.  Line = %s", line.c_str());
#ifdef BOXEDWINE_MULTI_THREADED
        KSystem::destroy();
#endif
        exit(99);
    }    
    this->lastCommandTime = KSystem::getMicroCounter();
    this->lastCommandWallTime = KSystem::getMilliesSinceStart();
    this->lastScreenshotLogTime = 0;
    if (this->nextCommand.length()==0) {
        klog_fmt("malformed script.  Line = %s", line.c_str());
#ifdef BOXEDWINE_MULTI_THREADED
        KSystem::destroy();
#endif
        exit(99);
    }
}

bool Player::start(BString directory) {
    Player::instance = new Player();
    BString script = getAutomationScriptPath(directory, instance->directory);
    instance->file.open(script);
    if (!instance->file.isOpen()) {
        std::vector<U8> scriptData;
        if (readVirtualFile(script, scriptData)) {
            splitScriptLines(scriptData, instance->scriptLines);
            instance->useVirtualFiles = true;
        }
    }
    instance->lastCommandTime = 0;
    instance->lastScreenRead = 0;
    if (!instance->file.isOpen() && instance->scriptLines.empty()) {
        klog_fmt("script not found: %s error=%d(%s)", script.c_str(), errno, strerror(errno));
        exit(100);
    } else {
        klog_fmt("using script: %s", script.c_str());
    }
    instance->readCommand();
    instance->version = instance->nextValue;
    if (instance->version!="2" && instance->version!="3") {
        klog_fmt("script is wrong version, was expecting 2 or 3 and instead got %s", instance->version.c_str());
        exit(99);
    }
    instance->readCommand();
    return true;
}

void Player::initCommandLine(BString root, const std::vector<BString>& zips, BString working, const std::vector<BString>& args) {
    while (this->nextCommand=="ROOT" || this->nextCommand=="ZIP" || this->nextCommand=="CWD" || this->nextCommand=="ARGC" || this->nextCommand.startsWith("ARG")) {
        instance->readCommand();
    }
}

static U8* buffer;
static U32 bufferlen;
static BString lastFileName;
static U32 comparingPixels;
static int image_width;
static int image_height;
static unsigned char* image_data;
static U8* output;
static U32 outputLen;

static const U32 SCREENSHOT_WAIT_LOG_MS = 30 * 1000;

#define COMPARING_PIXELS_WAITING 0
#define COMPARING_PIXELS_WORKING 1
#define COMPARING_PIXELS_SUCCESS 2
#define COMPARING_PIXELS_DONE 3
#define COMPARING_PIXELS_FAILED 4

static std::mutex comparingCondMutex;
static std::condition_variable comparingCond;

#ifdef __EMSCRIPTEN__
#ifdef BOXEDWINE_MULTI_THREADED
EM_JS_DEPS(automation_exit_deps, "emscripten_force_exit");
#endif
static void finishEmscriptenAutomation(U32 code) {
    klog_fmt("automation shutdown: result=%u", code);
    emscripten_cancel_main_loop();
    if (Player::instance) {
        Player::instance->quit();
    }
    klog("automation shutdown: comparison stopped");
    // force_exit runs C++ static destructors before Emscripten terminates its
    // workers. Stop guest threads first: a timed-out guest can still be using
    // the process, memory and decoder tables those destructors release.
    KSystem::destroy();
    klog("automation shutdown: guest stopped");
    // force_exit runs static destructors on the browser thread. Release SDL/GL
    // backends here, while their owning UI worker can still handle cleanup.
    // Otherwise a destructor can dispatch back to the cancelled main loop.
    KNativeSystem::shutdown();
    klog("automation shutdown: native backends stopped");
#ifdef BOXEDWINE_MULTI_THREADED
    // A synchronous proxy can wake this worker after the browser thread has
    // destroyed the runtime. Queue exit and unwind the worker before that
    // happens; no C++ frames may resume against the destroyed engine.
    MAIN_THREAD_ASYNC_EM_ASM({ _emscripten_force_exit($0); }, code);
    emscripten_exit_with_live_runtime();
#else
    emscripten_force_exit(code);
#endif
}
#endif

static bool compareScreenshotPixels(U32* diffOut = nullptr) {
    if (outputLen < bufferlen) {
        if (output) {
            delete[] output;
        }
        output = new U8[bufferlen];
        outputLen = bufferlen;
    }
    U32 diff = pixelmatch(image_data, image_width * 4, buffer, image_width * 4, image_width, image_height, output);
    if (diffOut) {
        *diffOut = diff;
    }
    return diff == 0;
}

static void logScreenshotWait(Player* player, const BString& fileName, bool captured, U32 diffCount) {
    U32 nowMs = KSystem::getMilliesSinceStart();
    U32 elapsedMs = nowMs - player->lastCommandWallTime;
    if (player->lastScreenshotLogTime != 0 && nowMs - player->lastScreenshotLogTime < SCREENSHOT_WAIT_LOG_MS) {
        return;
    }
    player->lastScreenshotLogTime = nowMs;
    if (captured) {
        klog_fmt("script: waiting for screenshot %s elapsed=%ums diff=%u", fileName.c_str(), elapsedMs, diffCount);
    } else {
        klog_fmt("script: waiting for screenshot %s elapsed=%ums capture=pending", fileName.c_str(), elapsedMs);
    }
}

static bool isAutomationTimedOut(Player* player) {
    return player->lastCommandWallTime != 0 && KSystem::getMilliesSinceStart() - player->lastCommandWallTime > player->commandTimeoutMs;
}

static void failAutomationTimeout(Player* player, KNativeScreenPtr screen, const BString& nextValue) {
    klog_fmt("script timed out %s", player->directory.c_str());
    if (player->nextCommand == "SCREENSHOT") {
        std::vector<BString> items;
        nextValue.split(',', items);

        if (items.size() > 4) {
            U32 x = atoi(items[0].c_str());
            U32 y = atoi(items[1].c_str());
            U32 w = atoi(items[2].c_str());
            U32 h = atoi(items[3].c_str());

            screen->partialScreenShot(B("failed.bmp"), x, y, w, h, nullptr, 0);
        } else {
            screen->screenShot(B("failed.bmp"), nullptr, 0);
        }
    } else {
        screen->screenShot(B("failed.bmp"), nullptr, 0);
    }
    screen->saveBmp(B("failed_diff.bmp"), output, 32, image_width, image_height);
    screen->screenShot(B("failed-screen.bmp"), nullptr, 0);
#ifdef __EMSCRIPTEN__
#ifndef BOXEDWINE_MULTI_THREADED
    // Guest threads are paused between slices here, so their stacks are stable.
    KSystem::printStacks();
#endif
    // These files live in the browser's memory filesystem and would otherwise
    // disappear when the runner closes the browser. Retain the whole desktop as
    // well as the crop and diff so startup failures can be diagnosed in CI.
    MAIN_THREAD_EM_ASM({
        if (typeof Module['boxedwineAutomationFileDump'] !== 'function') return;
        for (const name of ['failed.bmp', 'failed_diff.bmp', 'failed-screen.bmp']) {
            try {
                Module['boxedwineAutomationFileDump'](name, FS.readFile(name));
            } catch (error) {
                console.error('Could not export automation screenshot ' + name + ': ' + error);
            }
        }
    });
    finishEmscriptenAutomation(2);
#else
    player->quit();
    // Native exit also runs static destructors while guest threads may still
    // be using their process and memory. Finish their cleanup before exit.
    KSystem::destroy();
    // Release native backends before exit destroys their static mutexes and
    // context tables. The OpenGL shared_ptr otherwise outlives those globals
    // on macOS and its destructor tries to lock an already-destroyed mutex.
    KNativeSystem::shutdown();
    exit(2);
#endif
}

void bitmapCompareThread(Player* player) {    
    while (true) {
        {
            std::unique_lock<std::mutex> boxedWineCriticalSection(comparingCondMutex);
            comparingCond.wait(boxedWineCriticalSection, [] {
                return comparingPixels == COMPARING_PIXELS_WORKING || comparingPixels == COMPARING_PIXELS_DONE;
            });
            if (comparingPixels == COMPARING_PIXELS_DONE) {
                break;
            }
        }
        if (compareScreenshotPixels()) {
            std::unique_lock<std::mutex> boxedWineCriticalSection(comparingCondMutex);
            if (comparingPixels == COMPARING_PIXELS_DONE) {
                break;
            }
            comparingPixels = COMPARING_PIXELS_SUCCESS;
        } else {
            std::unique_lock<std::mutex> boxedWineCriticalSection(comparingCondMutex);
            if (comparingPixels == COMPARING_PIXELS_DONE) {
                break;
            }
            comparingPixels = COMPARING_PIXELS_FAILED;
        }
    }
}

void Player::runSlice() {  
    // A matched screenshot leaves time for the guest UI to settle. Settings
    // also read the next command, which resets lastCommandTime; do not let
    // them discard that pending delay before the next input.
    if (KSystem::getMicroCounter() < this->lastCommandTime) {
        return;
    }
    // at least 10 ms between mouse moves
    if (this->nextCommand == "MODIFIERS") {
        // This describes the following input event. Publishing it now would
        // report a release while playback is still holding the button/key.
        nextInputModifiers = atoi(nextValue.c_str());
        instance->readCommand();
    } else if (this->nextCommand == "TIMEOUT") {
        char* end = nullptr;
        long seconds = strtol(nextValue.c_str(), &end, 10);
        if (end == nextValue.c_str() || *end || seconds < 1 || seconds > 3600) {
            klog("script: TIMEOUT requires 1..3600 seconds");
#ifdef __EMSCRIPTEN__
            finishEmscriptenAutomation(99);
#else
            quit();
            KSystem::destroy();
            exit(99);
#endif
            return;
        }
        commandTimeoutMs = (U32)seconds * 1000;
        instance->readCommand();
    } else if (this->nextCommand == "PRESSDURATION") {
        char* end = nullptr;
        long duration = strtol(nextValue.c_str(), &end, 10);
        if (end == nextValue.c_str() || *end || duration < 1 || duration > 10000) {
            klog("script: PRESSDURATION requires 1..10000 milliseconds");
#ifdef __EMSCRIPTEN__
            finishEmscriptenAutomation(99);
#else
            quit();
            KSystem::destroy();
            exit(99);
#endif
            return;
        }
        pressDurationMs = (U32)duration;
        instance->readCommand();
    } else if (this->nextCommand == "WHILEWAITING") {
        std::vector<BString> items;
        this->nextValue.split(',', items);
        timerWhileWaiting = atoi(items[0].c_str());
        if (!timerWhileWaiting) {
            // A bare WHILEWAITING=0 disables the previous action.
            waitCommand = BString::empty;
        } else if (items.size() > 1) {
            waitCommand = items[1];
        }
        if (waitCommand == "LBUTTON") {
            waitMousePositions.clear();
            waitMousePositionIndex = 0;
            if (items.size() > 3) {
                if ((items.size() - 2) % 2 != 0) {
                    klog("script: WHILEWAITING LBUTTON requires x,y pairs");
                    exit(99);
                }
                waitMouseX = atoi(items[2].c_str());
                waitMouseY = atoi(items[3].c_str());
                for (size_t i = 2; i < items.size(); ++i) {
                    waitMousePositions.push_back(atoi(items[i].c_str()));
                }
            } else {
                waitMouseX = 1;
                waitMouseY = 1;
            }
        } else if (waitCommand == "KEY") {
            waitKey = atoi(items[2].c_str());
        }
        nextWaitTime = KSystem::getMilliesSinceStart() + timerWhileWaiting * 1000;
        instance->readCommand();
    }

    if (KSystem::getMicroCounter()<this->lastCommandTime+10000)
        return;

    KNativeScreenPtr screen = KNativeSystem::getScreen();
    KNativeInputPtr input = KNativeSystem::getCurrentInput();

    if (isAutomationTimedOut(this)) {
        failAutomationTimeout(this, screen, this->nextValue);
        return;
    }

    if (this->nextCommand=="MOVETO") {
        std::vector<BString> items;
        this->nextValue.split(',', items);
        if (items.size()!=2) {
            klog_fmt("script: %s MOVETO should have 2 values: %s", this->directory.c_str(), this->nextValue.c_str());
            exit(99);
        }
        currentInputModifiers = nextInputModifiers;
        input->mouseMove(atoi(items[0].c_str()), atoi(items[1].c_str()), false);
        instance->readCommand();
        return;
    } 
    // 1000 ms between all other commands
    if (KSystem::getMicroCounter()<this->lastCommandTime+1000000 && this->nextCommand!="MOUSEUP" && this->nextCommand!="KEYUP" && this->nextCommand != "SCREENSHOT" && !processWaitCommand)
        return;
    // Slow guests need a held press to observe it during a frame. Recordings
    // can request a shorter press for menus that repeat while a button is held.
    U64 minimumInputDelay = processWaitCommand || this->nextCommand == "MOUSEUP" || this->nextCommand == "KEYUP" ? (U64)pressDurationMs * 1000 : 100000;
    if (KSystem::getMicroCounter() < this->lastCommandTime + minimumInputDelay)
        return;

    // process before any other command so that button up/down and key up/down stays balanced
    if (processWaitCommand) {
        if (waitCommand == "LBUTTON") {
            processWaitCommand = false;
            this->lastCommandTime = KSystem::getMicroCounter();
            this->currentInputModifiers &= ~NATIVE_LEFT_BUTTON_MASK;
            input->mouseButton(0, 0, waitMouseX, waitMouseY);
            klog_fmt("script WHILEWAITING LBUTTON x=%u y=%u", waitMouseX, waitMouseY);
            return;
        } else if (waitCommand == "KEY") {
            processWaitCommand = false;
            this->lastCommandTime = KSystem::getMicroCounter();
            input->key(waitKey, 0, 0);
            klog("script WHILEWAITING KEY");
            return;
        }
    }

    if (this->nextCommand=="MOUSEDOWN" || this->nextCommand=="MOUSEUP") {
        std::vector<BString> items;
        this->nextValue.split(',', items);
        if (items.size()!=3) {
            klog_fmt("script: %s %s should have 3 values: %s", this->directory.c_str(), this->nextCommand.c_str(), this->nextValue.c_str());
            exit(99);
        }
        // Some recordings move directly between button events. Keep polling
        // (GetCursorPos/XQueryPointer) at the event's coordinates as well; a
        // control tracking a held button can otherwise cancel the click.
        input->mouseMove(atoi(items[1].c_str()), atoi(items[2].c_str()), false);
        currentInputModifiers = nextInputModifiers;
        input->mouseButton((this->nextCommand=="MOUSEDOWN")?1:0, atoi(items[0].c_str()), atoi(items[1].c_str()), atoi(items[2].c_str()));
        instance->readCommand();
    } else if (this->nextCommand=="KEYDOWN" || this->nextCommand=="KEYUP") {
        currentInputModifiers = nextInputModifiers;
        input->key(atoi(this->nextValue.c_str()), 0, (this->nextCommand=="KEYDOWN")?1:0);
        instance->readCommand();
    } else if (this->nextCommand=="WAIT") {
        if (KSystem::getMicroCounter()>this->lastCommandTime+1000000l*this->nextValue.toInt64()) {
            klog_fmt("script: done waiting %s", this->nextValue.c_str());
            instance->readCommand();            
        }
    } else if (this->nextCommand=="DONE") {
#ifdef __EMSCRIPTEN__
        // Like native playback, let the guest finish before reporting success.
        // Installers still write files/registry after their final click, and a
        // command-only recording (winecfg -v winxp) starts with DONE. Exiting
        // immediately can silently skip that command or truncate installation.
        if (KSystem::getRunningProcessCount() == 0) {
            finishEmscriptenAutomation(111);
        }
#endif
    } else if (this->nextCommand=="SCREENSHOT") {
        if (KSystem::getMicroCounter()<this->lastScreenRead+1000000) {
            return;
        }
        bool recover = false;
        {
            std::unique_lock<std::mutex> boxedWineCriticalSection(comparingCondMutex);
            if (comparingPixels == COMPARING_PIXELS_WORKING) {
                return;
            }
            if (comparingPixels == COMPARING_PIXELS_FAILED) {
                comparingPixels = COMPARING_PIXELS_WAITING;
                recover = timerWhileWaiting && nextWaitTime < KSystem::getMilliesSinceStart();
            }
        }
        // Consume the comparison before sending another input. A pending or
        // successful capture can otherwise be followed by a recovery Escape
        // that closes the menu whose old pixels are about to be accepted.
        if (recover) {
            runWaitingInput();
            return;
        }
        std::vector<BString> items;
        this->nextValue.split(',', items);              

        if (items.size()>4) {
            U32 x = atoi(items[0].c_str());
            U32 y = atoi(items[1].c_str());
            U32 w = atoi(items[2].c_str());
            U32 h = atoi(items[3].c_str());
            BString fileName = items[4];
                
            if (lastFileName != fileName) {
                if (image_data) {
                    free(image_data);
                }
                image_data = loadAutomationImage(this, fileName, &image_width, &image_height);
                if (!image_data) {
                    klog_fmt("script: screenshot image not found, %s", fileName.c_str());
                    exit(101);
                }
                lastFileName = fileName;
                U32 len = image_width * 4 * image_height;
                if (bufferlen < len) {
                    if (buffer) {
                        delete[] buffer;
                    }
                    buffer = new U8[len];
                    bufferlen = len;
                }
                // reverses RGB
                flipRGBBitmap(image_data, image_width * 4, image_height);
            }            
            std::unique_lock<std::mutex> boxedWineCriticalSection(comparingCondMutex);
            if (comparingPixels == COMPARING_PIXELS_SUCCESS) {
                klog_fmt("script: screen shot matched, %s", fileName.c_str());
                this->instance->readCommand();
                this->timerWhileWaiting = 0;
                this->lastCommandTime += 4000000; // sometimes the screen isn't ready for input even though you can see it
                this->instance->lastScreenRead = KSystem::getMicroCounter();
                comparingPixels = COMPARING_PIXELS_WAITING;
            } else if (comparingPixels == COMPARING_PIXELS_WAITING) {
                if (screen->partialScreenShot(B(""), x, y, w, h, buffer, bufferlen)) {
#if defined(__EMSCRIPTEN__) && !defined(BOXEDWINE_MULTI_THREADED)
                    U32 diffCount = 0;
                    comparingPixels = compareScreenshotPixels(&diffCount) ? COMPARING_PIXELS_SUCCESS : COMPARING_PIXELS_FAILED;
                    if (comparingPixels == COMPARING_PIXELS_FAILED) {
                        logScreenshotWait(this, fileName, true, diffCount);
                    }
#else
                    comparingPixels = COMPARING_PIXELS_WORKING;
                    if (comparingThread.native_handle() == 0) {
                        comparingThread = std::thread(bitmapCompareThread, this);
                    }
                    comparingCond.notify_one();
#endif
                } else {
                    // Pending GL readback must complete before recovery input.
                    comparingPixels = ScreenCapture::isFramePending() ? COMPARING_PIXELS_WAITING : COMPARING_PIXELS_FAILED;
#if defined(__EMSCRIPTEN__) && !defined(BOXEDWINE_MULTI_THREADED)
                    logScreenshotWait(this, fileName, false, 0);
#endif
                }
            }
        } else if (items.size()>0) {
            BString fileName = items[0];

            if (lastFileName != fileName) {
                if (image_data) {
                    free(image_data);
                }
                image_data = loadAutomationImage(this, fileName, &image_width, &image_height);
                if (!image_data) {
                    klog_fmt("script: screenshot image not found, %s", fileName.c_str());
                    exit(101);
                }
                lastFileName = fileName;
                U32 len = image_width * 4 * image_height;
                if (bufferlen < len) {
                    if (buffer) {
                        delete[] buffer;
                    }
                    buffer = new U8[len];
                    bufferlen = len;
                }
                // reverses RGB
                flipRGBBitmap(image_data, image_width * 4, image_height);
            }
            std::unique_lock<std::mutex> boxedWineCriticalSection(comparingCondMutex);
            if (comparingPixels == COMPARING_PIXELS_SUCCESS) {
                klog_fmt("script: screen shot matched, %s", fileName.c_str());
                this->instance->readCommand();
                this->timerWhileWaiting = 0;
                this->lastCommandTime += 4000000; // sometimes the screen isn't ready for input even though you can see it
                this->instance->lastScreenRead = KSystem::getMicroCounter();
                comparingPixels = COMPARING_PIXELS_WAITING;
            } else if (comparingPixels == COMPARING_PIXELS_WAITING) {
                if (screen->screenShot(B(""), buffer, bufferlen)) {
#if defined(__EMSCRIPTEN__) && !defined(BOXEDWINE_MULTI_THREADED)
                    U32 diffCount = 0;
                    comparingPixels = compareScreenshotPixels(&diffCount) ? COMPARING_PIXELS_SUCCESS : COMPARING_PIXELS_FAILED;
                    if (comparingPixels == COMPARING_PIXELS_FAILED) {
                        logScreenshotWait(this, fileName, true, diffCount);
                    }
#else
                    comparingPixels = COMPARING_PIXELS_WORKING;
                    if (comparingThread.native_handle() == 0) {
                        comparingThread = std::thread(bitmapCompareThread, this);
                    }
                    comparingCond.notify_one();
#endif
                } else {
                    // Pending GL readback must complete before recovery input.
                    comparingPixels = ScreenCapture::isFramePending() ? COMPARING_PIXELS_WAITING : COMPARING_PIXELS_FAILED;
#if defined(__EMSCRIPTEN__) && !defined(BOXEDWINE_MULTI_THREADED)
                    logScreenshotWait(this, fileName, false, 0);
#endif
                }
            }
        }        
    }
    if (this->nextCommand == "DONE") {
        runWaitingInput();
    }
}

void Player::runWaitingInput() {
    if (timerWhileWaiting && nextWaitTime < KSystem::getMilliesSinceStart()) {
        KNativeInputPtr input = KNativeSystem::getCurrentInput();
        nextWaitTime = KSystem::getMilliesSinceStart() + timerWhileWaiting * 1000;
        if (waitCommand == "LBUTTON") {
            // Cycle through recovery buttons, keeping each down/up pair at the
            // same position. A late popup can otherwise steal the sole Exit click.
            if (!waitMousePositions.empty()) {
                waitMouseX = waitMousePositions[waitMousePositionIndex++];
                waitMouseY = waitMousePositions[waitMousePositionIndex++];
                if (waitMousePositionIndex == waitMousePositions.size()) {
                    waitMousePositionIndex = 0;
                }
            }
            // A guest warp can move the cursor after the recorded MOVETO.
            // Reposition it for recovery clicks as well as delivering button
            // coordinates, so GetCursorPos/XQueryPointer see the same input.
            input->mouseMove(waitMouseX, waitMouseY, false);
            this->currentInputModifiers |= NATIVE_LEFT_BUTTON_MASK;
            input->mouseButton(1, 0, waitMouseX, waitMouseY);
            processWaitCommand = true;
            this->lastCommandTime = KSystem::getMicroCounter();
        } else if (waitCommand == "KEY") {
            input->key(waitKey, 0, 1);
            processWaitCommand = true;
            this->lastCommandTime = KSystem::getMicroCounter();
        }
    }
}

void Player::quit() {
    {
        std::unique_lock<std::mutex> boxedWineCriticalSection(comparingCondMutex);
        comparingPixels = COMPARING_PIXELS_DONE;
        comparingCond.notify_one();
    }
    if (comparingThread.joinable()) {
        comparingThread.join();
    }
}

#endif
