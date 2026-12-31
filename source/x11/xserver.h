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

#ifndef __X_SERVER_H__
#define __X_SERVER_H__

#include "capturedMouse.h"

#define XI_DEVICE_ID 1

#define XServerPtr std::shared_ptr<XServer>

#define XServerDisplayDataPtr std::shared_ptr<XServerDisplayData>

class XServer {
public:	
	static XServer* getServer(bool existingOnly = false);
	static void shutdown();

	XServer();
	
	void mouseMove(S32 x, S32 y, bool relative, const CapturedMouse::HostPosition* host = nullptr);
	bool sendRelativeMouseMotion(S32 x, S32 y); // False when the guest needs absolute motion instead.
	bool wantsRelativeMouse();
    bool wantsMouseConfinement();
    void noteMouseWarp(U32 displayId, S32 x, S32 y);
	void clampPointerToGrab(S32& x, S32& y);
    void mapCapturedMouse(S32& x, S32& y, const CapturedMouse::HostPosition* host = nullptr);
    void warpCapturedMouse(S32 x, S32 y, const CapturedMouse::HostPosition* host = nullptr);
    void setRelativeMouseMode(bool enabled, S32 x = 0, S32 y = 0);
    bool getRelativeMousePosition(S32& x, S32& y);
    void resetCapturedMouse();
    void setMouseCursorVisible(bool visible);
    void setMouseFocused(bool focused);
	void mouseButton(U32 button, S32 x, S32 y, bool pressed, const CapturedMouse::HostPosition* host = nullptr);
	void key(U32 key, bool pressed);

	U32 internAtom(const BString& name, bool onlyIfExists);
	bool getAtom(U32 atom, BString& name);
	U32 getNextQuark();
	U32 getExtensionInput2() {return this->extensionXinput2;}
	U32 getExtensionGLX() {return this->extensionGLX;}

	XWindowPtr createNewWindow(U32 displayId, const XWindowPtr& parent, U32 width, U32 height, U32 depth, U32 x, U32 y, U32 c_class, U32 border_width, const VisualPtr& visual);
	XWindowPtr getWindow(U32 window);
	void setFakeFullScreenWindow(const XWindowPtr& wnd) {
        bool changed;
        {
            BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(fakeFullScreenMutex);
            changed = fakeFullScreenWnd != wnd;
            fakeFullScreenWnd = wnd;
        }
        if (changed) resetCapturedMouse();
	}
	XWindowPtr getFakeFullScreenWindow() {
		BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(fakeFullScreenMutex);
		return fakeFullScreenWnd;
	}
	void clearFakeFullScreenWindow(const XWindowPtr& wnd) {
        bool changed;
        {
            BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(fakeFullScreenMutex);
            changed = fakeFullScreenWnd == wnd;
            if (changed) fakeFullScreenWnd = nullptr;
        }
        if (changed) resetCapturedMouse();
	}
	int destroyWindow(U32 window);
	bool requestCloseWindow(const XWindowPtr& wnd);
	void requestFocusWindow(const XWindowPtr& wnd);

	XPixmapPtr createNewPixmap(U32 width, U32 height, U32 depth, const VisualPtr& visual);
	XPixmapPtr getPixmap(U32 pixmap);
	int removePixmap(U32 pixmap);
	XPBufferPtr createNewPBuffer(U32 width, U32 height, U32 depth, const VisualPtr& visual, U32 fbConfigId, bool preservedContents, U32 eventMask);
	XPBufferPtr getPBuffer(U32 pbuffer);
	int removePBuffer(U32 pbuffer);

	XGCPtr createGC(XDrawablePtr drawable);
	XGCPtr getGC(U32 gc);
	void removeGC(U32 gc);

	XDrawablePtr getDrawable(U32 xid);	
	
	void addCursor(const XCursorPtr& cursor);
	XCursorPtr getCursor(U32 id);
	int removeCursor(U32 id);
	void updateCursor(const XWindowPtr& wnd);

	void iterateEventMask(U32 wndId, U32 mask, std::function<void(const DisplayDataPtr& data)> callback);
	void iterateInput2Mask(U32 wndId, U32 mask, std::function<void(const DisplayDataPtr& data)> callback);

	U32 openDisplay(KThread* thread);
	int closeDisplay(KThread* thread, const DisplayDataPtr& data);
	DisplayDataPtr getDisplayDataByAddressOfDisplay(KMemory* memory, U32 address);
	DisplayDataPtr getDisplayDataById(U32 id);
	void changeScreen(U32 width, U32 height);
	void processExit(U32 pid);

	void draw(bool drawNow = false);
	void colorMapChanged(const XColorMapPtr& colorMap);
	const XWindowPtr& getRoot();
	U32 getEventTime();
	U32 getInputModifiers();
	U32 grabPointer(const DisplayDataPtr& display, const XWindowPtr& grabbed, XWindowPtr confined, U32 mask, U32 time);
	// A zero displayId is an internal release (window unmap/destroy or client exit).
	U32 ungrabPointer(U32 time, U32 displayId = 0);
	U32 setInputFocus(const DisplayDataPtr& data, U32 window, U32 revertTo, U32 time, bool trace = false);
	U32 getInputFocus(U32& revertTo);
	XWindowPtr getInputFocusWindow();
	void revertInputFocus(const XWindowPtr& unmapped);
	int mapWindow(const DisplayDataPtr& data, const XWindowPtr& window);
	int unmapWindow(const DisplayDataPtr& data, const XWindowPtr& window);
	U32 createColorMap(const Visual* visual, int alloc);
	XColorMapPtr getDefaultColorMap();
	XColorMapPtr getColorMap(U32 id);
	VisualPtr getVisual(U32 id) {return visuals.get(id);}

	static U32 getNextId();

	XWindowPtr selectionWindow;
	U32 selectionOwner = 0;
	BString sdlLastSelection;

	XWindowPtr pointerWindow;
	VisualPtr visual;
#ifdef BOXEDWINE_MULTI_THREADED
	BOXEDWINE_MUTEX mutex;
#else
	BOXEDWINE_CONDITION cond;
#endif
	bool isLocked = false;

	bool trace = false;
	bool traceGC = false;
	std::atomic<bool> isDisplayDirty = false;
	// UI thread only: the ids and rectangles of the windows in the last frame drawn
	std::vector<S32> lastLayout;
	U32 lastFullDraw = 0;

	CLXFBConfigPtr getFbConfig(U32 id);	
	U32 getFbConfigCount();
	void iterateFbConfigs(std::function<bool(const CLXFBConfigPtr& cfg)> callback);

private:
	BOXEDWINE_MUTEX inputFocusMutex;
	XWindowPtr inputFocus;
	bool inputFocusIsPointerRoot = false;
	U32 inputFocusRevertTo = 0;
	U32 inputFocusTime = 0;
	bool inputFocusTimeSet = false;
	struct FocusNotification {
		XWindowPtr window;
		bool in;
		S32 detail;
	};
	std::vector<FocusNotification> pendingFocusNotifications;
	bool deliveringFocusNotifications = false;
	XWindowPtr getPointerWindowForFocus();
	void changeInputFocus(const XWindowPtr& window, bool pointerRoot, const XWindowPtr& pointer); // Caller holds inputFocusMutex.
	void deliverFocusNotifications();
	// A presented GL/Vulkan window occupies the host client area. Map its input
	// back to guest desktop coordinates, including its parent window offsets.
	BOXEDWINE_MUTEX fakeFullScreenMutex;
	XWindowPtr fakeFullScreenWnd;
	static std::atomic_int nextId;
	static XServer* server;

	XWindowPtr root;

	U32 grabbedId;
	U32 grabbedConfinedId;
	U32 grabbedDisplayId;
	BOXEDWINE_MUTEX grabbedMutex;
	bool isGrabbed = false;
	U32 grabbedMask;
	U32 grabbedTime;
    CapturedMouse capturedMouse;
    bool relativeMouseMode = false;
    S32 relativeMouseX = 0, relativeMouseY = 0;
    WarpMouseCapture warpMouseCapture;
    std::weak_ptr<XWindow> warpMouseOwner;
    std::atomic<U32> mouseFocusGeneration{0}; // Updated without taking grabbedMutex under inputFocusMutex.
    U32 warpMouseFocusGeneration = 0;
    bool mouseCursorVisible = true;
    bool mouseFocused = true;
    void configureCapturedMouse(); // Caller holds grabbedMutex.
    void updateWarpMouseCapture(); // Caller holds grabbedMutex.

	U32 extensionXinput2;
	U32 extensionGLX;

	BOXEDWINE_MUTEX atomMutex;
	BHashTable<U32, BString> atoms;
	BHashTable<BString, U32> reverseAtoms;
	U32 nextAtomID = 0;

	BOXEDWINE_MUTEX quarkMutex;
	U32 nextQuarkID = 0;

	BOXEDWINE_MUTEX windowsMutex;
	BHashTable<U32, XWindowPtr> windows;

	BOXEDWINE_MUTEX pixmapsMutex;
	BHashTable<U32, XPixmapPtr> pixmaps;

	BOXEDWINE_MUTEX pbuffersMutex;
	BHashTable<U32, XPBufferPtr> pbuffers;

	BOXEDWINE_MUTEX gcsMutex;
	BHashTable<U32, XGCPtr> gcs;		

	BOXEDWINE_MUTEX displayMutex;
	BHashTable<U32, DisplayDataPtr> displays;

	BOXEDWINE_MUTEX cursorsMutex;
	BHashTable<U32, XCursorPtr> cursors;

	BOXEDWINE_MUTEX colorMapMutex;
	BHashTable<U32, XColorMapPtr> colorMaps;
	XColorMapPtr defaultColorMap;

	// created up front and not modified, so reason to thread protect
	BHashTable<U32, VisualPtr> visuals;
	BHashTable<U32, std::shared_ptr<std::vector<VisualPtr>>> visualsByDepth;
	std::vector<U32> depths;
	BHashTable<U32, CLXFBConfigPtr> fbConfigById;
	std::vector<CLXFBConfigPtr> fbNativeConfigsSorted;

	void initAtoms();
	void initDepths();
	void initVisuals();
	void initClipboard();
	void setAtom(const BString& name, U32 key);
	VisualPtr addVisual(U32 redMask, U32 greenMask, U32 blueMask, U32 depth, U32 bitsPerPixel, U32 pixelFormatIndex);
	U32 createScreen(KThread* thread, U32 displayAddress);
	void destroyDisplayWindows(U32 displayId);

	void pointerMoved(const XWindowPtr& from, const XWindowPtr& to, S32 x, S32 y, U32 mode);
	void pointerMovedBetweenSiblings(const XWindowPtr& from, const XWindowPtr& to, const XWindowPtr& commonAncestor, S32 x, S32 y, U32 mode);
	void pointerMovedChildToParent(const XWindowPtr& from, const XWindowPtr& to, S32 x, S32 y, U32 mode);
	void pointerMovedParentToChild(const XWindowPtr& from, const XWindowPtr& to, S32 x, S32 y, U32 mode);
};

#endif
