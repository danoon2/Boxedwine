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
#include "x11.h"
#include "knativesystem.h"
#include "ksocket.h"

#ifdef BOXEDWINE_OPENGL_OSMESA
#include "../../source/opengl/osmesa/osmesa.h"
#endif
#ifdef BOXEDWINE_OPENGL_SDL
#include "../../source/opengl/sdl/sdlgl.h"
#endif

std::atomic_int XServer::nextId = 0x10000;

XServer* XServer::server;

XServer* XServer::getServer(bool existingOnly) {
	if (server) {
		return server;
	}
	if (existingOnly) {
		return nullptr;
	}
	BOXEDWINE_CRITICAL_SECTION;
	if (!server) {
		server = new XServer();
	}
	return server;
}

void XServer::shutdown() {
	delete server;
	server = nullptr;
}

U32 XServer::getNextId() {
	return ++nextId;
}

XServer::XServer() 
#ifndef BOXEDWINE_MULTI_THREADED
: cond(std::make_shared<BoxedWineCondition>(B("XServer::lockCond")))
#endif
{
	initAtoms();
	initDepths();
	initVisuals();
	visual = visualsByDepth.get(depths.front())->front();
	extensionXinput2 = internAtom(B("XInputExtension"), false);
	extensionGLX = internAtom(B("GLX"), false);
}

VisualPtr XServer::addVisual(U32 redMask, U32 greenMask, U32 blueMask, U32 depth, U32 bitsPerPixel, U32 pixelFormatIndex) {
	VisualPtr visual = std::make_shared<Visual>();
	visual->visualid = getNextId();
	visual->bits_per_rgb = bitsPerPixel;
	visual->red_mask = redMask;
	visual->green_mask = greenMask;
	visual->blue_mask = blueMask;
	visual->c_class = bitsPerPixel <= 8 ? PseudoColor : TrueColor;
	visual->map_entries = 256;
	visual->ext_data = pixelFormatIndex;
	
	if (!visualsByDepth.contains(depth)) {
		visualsByDepth.set(depth, std::make_shared<std::vector<VisualPtr>>());
	}
	visualsByDepth.get(depth)->push_back(visual);
	visuals.set(visual->visualid, visual);
	return visual;
}

void XServer::initDepths() {
	U32 depth = KNativeSystem::getScreen()->screenBpp();
	depths.push_back(depth);

	if (depth != 32) {
		depths.push_back(32);
	}
	if (depth != 24) {
		depths.push_back(24);
	}
	if (depth != 16) {
		depths.push_back(16);
	}	
	if (depth != 15) {
		//depths.push_back(15);
	}
	if (depth != 8) {
		depths.push_back(8);
	}
}

void XServer::initAtoms() {
	// from https://github.com/aosm/X11/blob/master/xc/include/Xatom.h
	const char* names[] = {
		"NO_ATOM",
		"PRIMARY",
		"SECONDARY",
		"ARC",
		"ATOM",
		"BITMAP",
		"CARDINAL",
		"COLORMAP",
		"CURSOR",
		"CUT_BUFFER0",
		"CUT_BUFFER1",
		"CUT_BUFFER2",
		"CUT_BUFFER3",
		"CUT_BUFFER4",
		"CUT_BUFFER5",
		"CUT_BUFFER6",
		"CUT_BUFFER7",
		"DRAWABLE",
		"FONT",
		"INTEGER",
		"PIXMAP",
		"POINT",
		"RECTANGLE",
		"RESOURCE_MANAGER",
		"RGB_COLOR_MAP",
		"RGB_BEST_MAP",
		"RGB_BLUE_MAP",
		"RGB_DEFAULT_MAP",
		"RGB_GRAY_MAP",
		"RGB_GREEN_MAP",
		"RGB_RED_MAP",
		"STRING",
		"VISUALID",
		"WINDOW",
		"WM_COMMAND",
		"WM_HINTS",
		"WM_CLIENT_MACHINE",
		"WM_ICON_NAME",
		"WM_ICON_SIZE",
		"WM_NAME",
		"WM_NORMAL_HINTS",
		"WM_SIZE_HINTS",
		"WM_ZOOM_HINTS",
		"MIN_SPACE",
		"NORM_SPACE",
		"MAX_SPACE",
		"END_SPACE",
		"SUPERSCRIPT_X",
		"SUPERSCRIPT_Y",
		"SUBSCRIPT_X",
		"SUBSCRIPT_Y",
		"UNDERLINE_POSITION",
		"UNDERLINE_THICKNESS",
		"STRIKEOUT_ASCENT",
		"STRIKEOUT_DESCENT",
		"ITALIC_ANGLE",
		"X_HEIGHT",
		"QUAD_WIDTH",
		"WEIGHT",
		"POINT_SIZE",
		"RESOLUTION",
		"COPYRIGHT",
		"NOTICE",
		"FONT_NAME",
		"FAMILY_NAME",
		"FULL_NAME",
		"CAP_HEIGHT",
		"WM_CLASS",
		"WM_TRANSIENT_FOR",
		NULL
	};
	for (int i = 0; names[i] != NULL; i++) {
		setAtom(B(names[i]), i);
	}
	setAtom(B("_NET_WM_STATE"), _NET_WM_STATE);
	setAtom(B("_NET_WM_STATE_FULLSCREEN"), _NET_WM_STATE_FULLSCREEN);
	setAtom(B("_NET_WM_WINDOW_TYPE"), _NET_WM_WINDOW_TYPE);
	setAtom(B("_NET_WM_WINDOW_TYPE_NORMAL"), _NET_WM_WINDOW_TYPE_NORMAL);
	setAtom(B("_NET_WM_WINDOW_TYPE_DIALOG"), _NET_WM_WINDOW_TYPE_DIALOG);
	setAtom(B("WM_STATE"), WM_STATE);
	setAtom(B("_NET_WM_NAME"), _NET_WM_NAME);
	setAtom(B("_MOTIF_WM_HINTS"), _MOTIF_WM_HINTS);
	setAtom(B("_NET_WM_ICON"), _NET_WM_ICON);
	setAtom(B("CLIPBOARD"), CLIPBOARD);
	setAtom(B("UTF8_STRING"), UTF8_STRING);
	setAtom(B("TARGETS"), TARGETS);
	setAtom(B("EXPORT_CLIPBOARD"), EXPORT_CLIPBOARD);
	nextAtomID = 200;
}

void XServer::setAtom(const BString& name, U32 key) {
	atoms.set(key, name);
	reverseAtoms.set(name, key);
}

bool XServer::getAtom(U32 atom, BString& name) {
	BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(atomMutex);
	return atoms.get(atom, name);
}

U32 XServer::internAtom(const BString& name, bool onlyIfExists) {
	U32 result;

	BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(atomMutex);
	if (reverseAtoms.get(name, result)) {
		return result;
	}
	if (onlyIfExists) {
		return None;
	}
	nextAtomID++;
	result = nextAtomID;
	setAtom(name, result);
	return result;
}

U32 XServer::getNextQuark() {
	BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(quarkMutex);
	nextQuarkID++;
	return nextQuarkID;
}

XWindowPtr XServer::createNewWindow(U32 displayId, const XWindowPtr& parent, U32 width, U32 height, U32 depth, U32 x, U32 y, U32 c_class, U32 border_width, const VisualPtr& visual) {
	XWindowPtr result;
	{
		BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(windowsMutex);
		result = std::make_shared<XWindow>(displayId, parent, width, height, depth, x, y, c_class, border_width, visual);
		windows.set(result->id, result);
	}
	result->onCreate();
	return result;
}

U32 XServer::setInputFocus(const DisplayDataPtr& data, U32 window, U32 revertTo, U32 time, bool trace) {
	if (revertTo != RevertToNone && revertTo != RevertToParent && revertTo != RevertToPointerRoot) {
		return BadValue;
	}
	// Look up the window before locking focus state; event delivery must not
	// hold windowsMutex while clients or the native UI process their events.
	XWindowPtr w = window == PointerRoot ? getRoot() : getWindow(window);
	if (window != None && window != PointerRoot && !w) {
		return BadWindow;
	}
	XWindowPtr pointer = getPointerWindowForFocus();
	{
		BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(inputFocusMutex);
		if (w && !w->isThisAndAncestorsMapped()) {
			return BadMatch;
		}
		U32 now = getEventTime();
		if (time == 0) { // CurrentTime
			time = now;
		}
		// X timestamps wrap at 32 bits. Compare relative to the current time and
		// the last accepted request, rather than comparing unsigned magnitudes.
		if ((S32)(time - now) > 0 || (inputFocusTimeSet && (S32)(time - inputFocusTime) < 0)) {
			return Success;
		}
		if (trace && this->trace) {
			BString log;

			log.append(data->displayId, 16);
			log += " SetInputFocus";
			log += " revert-to=";
			log.append(revertTo, 16);
			log += " focus=";
			log.append(window, 16);
			klog(log.c_str());
		}
		inputFocusTime = time;
		inputFocusTimeSet = true;
		inputFocusRevertTo = revertTo;
		changeInputFocus(w, window == PointerRoot, pointer);
	}
	deliverFocusNotifications();
	return Success;
}

U32 XServer::getInputFocus(U32& revertTo) {
	BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(inputFocusMutex);
	revertTo = inputFocusRevertTo;
	return inputFocusIsPointerRoot ? PointerRoot : (inputFocus ? inputFocus->id : None);
}

XWindowPtr XServer::getInputFocusWindow() {
	BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(inputFocusMutex);
	return inputFocus;
}

static bool focusAncestor(const XWindowPtr& ancestor, XWindowPtr window) {
	if (!ancestor) return false;
	for (; window; window = window->getParent()) {
		if (window == ancestor) return true;
	}
	return false;
}

XWindowPtr XServer::getPointerWindowForFocus() {
	// Native pointer queries take grab/viewport locks. Keep them outside the
	// focus lock, which input event delivery can acquire while holding a grab.
	S32 x = 0, y = 0;
	KNativeSystem::getCurrentInput()->getMousePos(&x, &y, false);
	return root->getWindowFromPoint(x, y);
}

void XServer::changeInputFocus(const XWindowPtr& window, bool pointerRoot, const XWindowPtr& pointer) {
	if (inputFocus == window && inputFocusIsPointerRoot == pointerRoot) return;
	XWindowPtr from = inputFocusIsPointerRoot ? nullptr : inputFocus;
	XWindowPtr to = pointerRoot ? nullptr : window;
	bool fromPointerRoot = inputFocusIsPointerRoot;
	// Publish the complete new state before waking clients with focus events.
	inputFocus = window;
	inputFocusIsPointerRoot = pointerRoot;
	++mouseFocusGeneration;

	// 'stop' is excluded. FocusOut travels up; FocusIn travels down.
	auto notify = [this](const XWindowPtr& w, bool in, S32 detail) {
		pendingFocusNotifications.push_back({w, in, detail});
	};
	auto path = [&notify](XWindowPtr bottom, const XWindowPtr& stop, bool in, S32 detail) {
		std::vector<XWindowPtr> windows;
		for (; bottom && bottom != stop; bottom = bottom->getParent()) windows.push_back(bottom);
		if (in) {
			for (auto it = windows.rbegin(); it != windows.rend(); ++it) notify(*it, true, detail);
		} else {
			for (auto& w : windows) notify(w, false, detail);
		}
	};
	// Core X11 focus events (one screen). None and PointerRoot are distinct
	// focus states, not ordinary transitions to the root window.
	// https://www.x.org/releases/X11R7.6/doc/xproto/x11protocol.html
	if (!from || !to) {
		if (from) {
			if (pointer != from && focusAncestor(from, pointer)) path(pointer, from, false, NotifyPointer);
			notify(from, false, NotifyNonlinear);
			path(from->getParent(), nullptr, false, NotifyNonlinearVirtual);
		} else {
			if (fromPointerRoot) path(pointer, nullptr, false, NotifyPointer);
			notify(root, false, fromPointerRoot ? NotifyPointerRoot : NotifyDetailNone);
		}
		if (to) {
			path(to->getParent(), nullptr, true, NotifyNonlinearVirtual);
			notify(to, true, NotifyNonlinear);
			if (pointer != to && focusAncestor(to, pointer)) path(pointer, to, true, NotifyPointer);
		} else {
			notify(root, true, pointerRoot ? NotifyPointerRoot : NotifyDetailNone);
			if (pointerRoot) path(pointer, nullptr, true, NotifyPointer);
		}
	} else if (focusAncestor(to, from)) {
		notify(from, false, NotifyAncestor);
		path(from->getParent(), to, false, NotifyVirtual);
		notify(to, true, NotifyInferior);
		if (pointer != to && focusAncestor(to, pointer) &&
			!focusAncestor(from, pointer) && !focusAncestor(pointer, from)) {
			path(pointer, to, true, NotifyPointer);
		}
	} else if (focusAncestor(from, to)) {
		if (pointer != from && focusAncestor(from, pointer) &&
			!focusAncestor(to, pointer) && !focusAncestor(pointer, to)) {
			path(pointer, from, false, NotifyPointer);
		}
		notify(from, false, NotifyInferior);
		path(to->getParent(), from, true, NotifyVirtual);
		notify(to, true, NotifyAncestor);
	} else {
		XWindowPtr common = from->getParent();
		while (common && !focusAncestor(common, to)) common = common->getParent();
		if (pointer != from && focusAncestor(from, pointer)) path(pointer, from, false, NotifyPointer);
		notify(from, false, NotifyNonlinear);
		path(from->getParent(), common, false, NotifyNonlinearVirtual);
		path(to->getParent(), common, true, NotifyNonlinearVirtual);
		notify(to, true, NotifyNonlinear);
		if (pointer != to && focusAncestor(to, pointer)) path(pointer, to, true, NotifyPointer);
	}
}

void XServer::revertInputFocus(const XWindowPtr& unmapped) {
	XWindowPtr pointer = getPointerWindowForFocus();
	// Like a window manager, give focus back to the window a closing dialog belongs to. Reverting
	// a top-level dialog to its parent focuses the root, and Wine then treats its owner as
	// deactivated: a fullscreen DirectDraw game minimizes itself and stops responding.
	XWindowPtr owner;
	if (unmapped->getParent() == root && unmapped->WM_TRANSIENT_FOR()) {
		owner = getWindow(unmapped->WM_TRANSIENT_FOR());
		if (owner && (owner == unmapped || !owner->isThisAndAncestorsMapped())) owner.reset();
	}
	{
		BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(inputFocusMutex);
		if (inputFocusIsPointerRoot || !focusAncestor(unmapped, inputFocus)) return;
		XWindowPtr next;
		bool pointerRoot = inputFocusRevertTo == RevertToPointerRoot;
		if (pointerRoot) {
			next = root;
		} else if (inputFocusRevertTo == RevertToParent && owner) {
			next = owner;
		} else if (inputFocusRevertTo == RevertToParent) {
			next = inputFocus->getParent();
			while (next && !next->isThisAndAncestorsMapped()) next = next->getParent();
			inputFocusRevertTo = RevertToNone;
		}
		// Automatic reversion must not update the last-focus-change timestamp.
		changeInputFocus(next, pointerRoot, pointer);
	}
	deliverFocusNotifications();
}

void XServer::deliverFocusNotifications() {
	{
		BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(inputFocusMutex);
		if (deliveringFocusNotifications) return;
		deliveringFocusNotifications = true;
	}
	// Clients can query focus while holding their event queue lock. Never hold
	// inputFocusMutex while delivering events. One drainer preserves transition
	// order if another thread changes focus while delivery is in progress.
	for (;;) {
		std::vector<FocusNotification> notifications;
		{
			BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(inputFocusMutex);
			if (pendingFocusNotifications.empty()) {
				deliveringFocusNotifications = false;
				return;
			}
			notifications.swap(pendingFocusNotifications);
		}
		for (const auto& event : notifications) {
			if (event.in) event.window->focusIn(event.detail);
			else event.window->focusOut(event.detail);
		}
	}
}

const XWindowPtr& XServer::getRoot() {
	if (!root) {
		KNativeScreenPtr screen = KNativeSystem::getScreen();

		root = createNewWindow(0, nullptr, screen->screenWidth(), screen->screenHeight(), screen->screenBpp(), 0, 0, InputOutput, 0, visual);

		U32 rect[] = { 0, 0, (U32)screen->screenWidth(), (U32)screen->screenHeight() };
		U32 atom = server->internAtom(B("_GTK_WORKAREAS_D0"), false);
		root->setProperty(atom, XA_CARDINAL, 32, sizeof(U32) * 4, (U8*)&rect, false);
		root->isMapped = true; // so that grab works
		// Like an X server without a window manager, initially deliver keys to
		// the pointer window. A rejected early focus request (e.g. AoE focusing
		// its still-hidden window) must not leave keyboard input disabled.
		inputFocus = root;
		inputFocusIsPointerRoot = true;
		root->colorMap = getDefaultColorMap();
		root->attributes.colormap = root->colorMap->id;
		root->cursor = std::make_shared<XCursor>(132); // XC_top_left_arrow
		addCursor(root->cursor);
		pointerWindow = root;
		initClipboard();		
	}
	return root;
}

void XServer::initClipboard() {
	KNativeScreenPtr screen = KNativeSystem::getScreen();

	selectionWindow = std::make_shared<XWindow>(0, root, 0, 0, 32, 0, 0, InputOnly, 0, visual);
	windows.set(selectionWindow->id, selectionWindow);

	selectionWindow->onPropertyChanged.push_back([this](U32 propAtom) {
		if (propAtom == EXPORT_CLIPBOARD) {
			XPropertyPtr prop = this->selectionWindow->getProperty(propAtom);
			if (!prop) {
				return;
			}
			char* value = new char[prop->length + 1];
			memcpy(value, prop->value, prop->length);
			value[prop->length] = 0;
			KNativeSystem::getScreen()->clipboardSetText(value);
			delete[] value;
			this->selectionWindow->deleteProperty(propAtom);
			return;
		}
	});

	KNativeSystem::getCurrentInput()->onFocusGained.push_back([] {
		XServer* server = XServer::getServer();
		KNativeScreenPtr screen = KNativeSystem::getScreen();
		if (!screen->clipboardIsTextAvailable()) {
			return;
		}
		BString text = screen->clipboardGetText();
		if (server->sdlLastSelection != text) {
			server->sdlLastSelection = text;
			if (!server->selectionOwner) {
				server->selectionOwner = server->selectionWindow->id;
			}
			XWindowPtr owner = server->getWindow(server->selectionOwner);

			if (owner && server->selectionOwner != server->selectionWindow->id) {
				GuestXEvent event;
				DisplayDataPtr data = server->getDisplayDataById(owner->displayId);
				event.type = SelectionClear;
				event.xselectionclear.display = data->displayAddress;
				event.xselectionclear.selection = CLIPBOARD;
				event.xselectionclear.serial = data->getNextEventSerial();
				event.xselectionclear.time = server->getEventTime();
				event.xselectionclear.send_event = False;
				event.xselectionclear.window = server->selectionOwner;
				data->putEvent(event);

				server->selectionOwner = server->selectionWindow->id;
			}
		}
	});
	KNativeSystem::getCurrentInput()->onFocusLost.push_back([] {
		if (server->selectionOwner && server->selectionOwner != server->selectionWindow->id) {
			XWindowPtr owner = server->getWindow(server->selectionOwner);
			GuestXEvent event;
			DisplayDataPtr data = server->getDisplayDataById(owner->displayId);
			event.type = SelectionRequest;
			event.xselectionrequest.display = data->displayAddress;
			event.xselectionrequest.owner = server->selectionOwner;
			event.xselectionrequest.requestor = server->selectionWindow->id;
			event.xselectionrequest.selection = CLIPBOARD;
			event.xselectionrequest.target = UTF8_STRING;
			event.xselectionrequest.property = EXPORT_CLIPBOARD;
			event.xselectionrequest.serial = data->getNextEventSerial();
			event.xselectionrequest.time = server->getEventTime();
			event.xselectionrequest.send_event = False;

			data->putEvent(event);
		}
	});
}

void XServer::colorMapChanged(const XColorMapPtr& colorMap) {
	colorMap->dirty = true;
	BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(windowsMutex);
	// Every window sharing the map needs a new RGB conversion, even when
	// its indexed pixels have not changed (palette fades/animation).
	for (auto& entry : windows) {
		if (entry.value->colorMap == colorMap) entry.value->setDirty();
	}
	isDisplayDirty = true;
}

void XServer::draw(bool drawNow) {
	static U32 lastDraw;

	if (!isDisplayDirty || !root) {
		return;
	}
	{
		BOXEDWINE_CRITICAL_SECTION;
		if (!isDisplayDirty) {
			return;
		}
		U32 now = KSystem::getMilliesSinceStart();
		if (!drawNow && (now - lastDraw < 16)) {
			return;
		}
		lastDraw = now;
		isDisplayDirty = false;
	}

	KNativeScreenPtr screen = KNativeSystem::getScreen();
	if (!screen->canBltToScreen()) {
		return;
	}
	screen->getInput()->runOnUiThread([screen, this]() {
		if (screen->canKeepFrame()) {
			// Skip the redraw if the same windows are in the same places and none
			// was drawn to. Redraw once a second anyway, in case the page lost the
			// canvas contents.
			std::vector<S32> layout;
			bool dirty = false;
			root->iterateMappedChildrenBackToFront([&layout, &dirty](const XWindowPtr& child) {
				if (child->c_class == InputOutput) child->addToLayout(layout, dirty);
				return true;
			});
			U32 now = KSystem::getMilliesSinceStart();
			if (!dirty && !layout.empty() && layout == lastLayout && now - lastFullDraw < 1000) {
				return;
			}
			lastLayout = std::move(layout);
			lastFullDraw = now;
		} else {
			lastLayout.clear(); // it does not describe this frame
		}
		screen->clear();
		// Recompose every mapped window in stacking order, including cached ones.
		// A second pass over only dirty windows can cover a clean foreground dialog.
		root->iterateMappedChildrenBackToFront([](const XWindowPtr& child) {
			if (child->c_class == InputOutput) child->draw();
			return true;
		});
		screen->present();
	});	
}

XWindowPtr XServer::getWindow(U32 window) {
	BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(windowsMutex);
	return windows.get(window);
}

bool XServer::requestCloseWindow(const XWindowPtr& wnd) {
    U32 protocols = internAtom(B("WM_PROTOCOLS"), true);
    U32 deleteWindow = internAtom(B("WM_DELETE_WINDOW"), true);
    if (!protocols || !deleteWindow) return false;
    // Wine's Vulkan drawable is often a child of its managed window. Find the
    // nearest owner of the close protocol, including inside a virtual desktop.
    for (auto window = wnd; window && window != root; window = window->getParent()) {
        auto property = window->getProperty(protocols);
        if (!property || property->type != XA_ATOM || property->format != 32 ||
            !property->contains32(deleteWindow)) continue;
        auto display = getDisplayDataById(window->displayId);
        if (!display) return false;
        GuestXEvent event = {};
        event.xclient.type = ClientMessage;
        event.xclient.serial = display->getNextEventSerial();
        event.xclient.send_event = True;
        event.xclient.display = display->displayAddress;
        event.xclient.window = window->id;
        event.xclient.message_type = protocols;
        event.xclient.format = 32;
        event.xclient.data.l[0] = deleteWindow;
        event.xclient.data.l[1] = getEventTime();
        display->putEvent(event);
        return true;
    }
    return false;
}

void XServer::requestFocusWindow(const XWindowPtr& wnd) {
    // Override-redirect windows (menus, tooltips) bypass window-manager
    // activation. WM_TAKE_FOCUS makes Wine activate a popup and dismiss its menu.
    if (!wnd || wnd->attributes.override_redirect || !wnd->isThisAndAncestorsMapped()) return;
    U32 protocols = internAtom(B("WM_PROTOCOLS"), true);
    U32 takeFocus = internAtom(B("WM_TAKE_FOCUS"), true);
    if (!protocols || !takeFocus) return;
    auto property = wnd->getProperty(protocols);
    if (!property || property->type != XA_ATOM || property->format != 32 || !property->contains32(takeFocus)) return;
    for (auto focus = getInputFocusWindow(); focus; focus = focus->getParent()) {
        if (focus == wnd) return;
    }
    auto display = getDisplayDataById(wnd->displayId);
    if (!display) return;
    GuestXEvent event = {};
    event.xclient.type = ClientMessage;
    event.xclient.serial = display->getNextEventSerial();
    event.xclient.send_event = True;
    event.xclient.display = display->displayAddress;
    event.xclient.window = wnd->id;
    event.xclient.message_type = protocols;
    event.xclient.format = 32;
    event.xclient.data.l[0] = takeFocus;
    event.xclient.data.l[1] = getEventTime();
    display->putEvent(event);
}

int XServer::destroyWindow(U32 window) {
	XWindowPtr w;
	{
		BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(windowsMutex);
		w = windows.get(window);
		if (!w) return BadWindow;
		if (w == root) return Success;
		windows.remove(window);
	}
	// DestroyWindow unmaps first, including focus reversion for descendants.
	// Do not hold windowsMutex across native window updates during unmap.
	w->unmapWindow();
	// XDestroyWindow also destroys all inferiors, including another client's.
	// Snapshot the children before callbacks modify the parent's child table.
	std::vector<U32> children;
	{
		BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(w->childrenMutex);
		for (auto& child : w->children) children.push_back(child.key);
	}
	for (U32 child : children) destroyWindow(child);
	if (pointerWindow) {
		XWindowPtr current = pointerWindow;
		while (current) {
			if (current->id == window) {
				pointerWindow = root;
				break;
			}
			current = current->getParent();
		}
	}
	w->onDestroy();
	if (w->id == grabbedId) {
		ungrabPointer(0);
	}
	clearFakeFullScreenWindow(w);
	return Success;
}

XPixmapPtr XServer::createNewPixmap(U32 width, U32 height, U32 depth, const VisualPtr& visual) {
	BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(pixmapsMutex);
	XPixmapPtr result = std::make_shared<XPixmap>(width, height, depth, visual);
	pixmaps.set(result->id, result);
	return result;
}

XPixmapPtr XServer::getPixmap(U32 pixmap) {
	BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(pixmapsMutex);
	return pixmaps.get(pixmap);
}

int XServer::removePixmap(U32 pixmap) {
	BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(pixmapsMutex);
	XPixmapPtr old = pixmaps.get(pixmap);
	if (old) {
		pixmaps.remove(pixmap);
		return Success;
	}
	return BadPixmap;
}

XPBufferPtr XServer::createNewPBuffer(U32 width, U32 height, U32 depth, const VisualPtr& visual, U32 fbConfigId, bool preservedContents, U32 eventMask) {
	BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(pbuffersMutex);
	XPBufferPtr result = std::make_shared<XPBuffer>(width, height, depth, visual, fbConfigId, preservedContents, eventMask);
	pbuffers.set(result->id, result);
	return result;
}

XPBufferPtr XServer::getPBuffer(U32 pbuffer) {
	BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(pbuffersMutex);
	return pbuffers.get(pbuffer);
}

int XServer::removePBuffer(U32 pbuffer) {
	BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(pbuffersMutex);
	if (!pbuffers.get(pbuffer)) {
		return BadDrawable;
	}
	pbuffers.remove(pbuffer);
	return Success;
}

XDrawablePtr XServer::getDrawable(U32 xid) {
	XDrawablePtr result = getPixmap(xid);
	if (result) {
		return result;
	}
	result = getWindow(xid);
	if (result) {
		return result;
	}
	return getPBuffer(xid);
}

void XServer::addCursor(const XCursorPtr& cursor) {
	BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(cursorsMutex);
	cursors.set(cursor->id, cursor);
}

XCursorPtr XServer::getCursor(U32 id) {
	BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(cursorsMutex);
	return cursors.get(id);
}

int XServer::removeCursor(U32 id) {
	BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(cursorsMutex);
	if (!cursors.contains(id)) return BadCursor;
	// Free the XID immediately. Windows that selected it retain their own references.
	cursors.remove(id);
	return Success;
}

void XServer::updateCursor(const XWindowPtr& wnd) {
	XWindowPtr pointer = pointerWindow;
	// Cursor=None inherits from the nearest ancestor with a cursor. Wine can
	// define the menu/gameplay cursor on the parent of its rendering surface,
	// so refresh it without requiring the pointer to leave that surface.
	for (XWindowPtr current = pointer; current; current = current->getParent()) {
		if (current == wnd) {
			KNativeSystem::getScreen()->setCursor(pointer->getCursor());
			return;
		}
		if (std::atomic_load(&current->cursor)) return; // This descendant overrides the changed ancestor.
	}
}

XGCPtr XServer::createGC(XDrawablePtr drawable) {
	BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(gcsMutex);
	XGCPtr result = std::make_shared<XGC>(drawable);
	gcs.set(result->id, result);
	return result;
}

XGCPtr XServer::getGC(U32 gc) {
	BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(gcsMutex);
	return gcs.get(gc);
}

void XServer::removeGC(U32 gc) {
	BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(gcsMutex);
	gcs.remove(gc);
}

void XServer::iterateEventMask(U32 wndId, U32 mask, std::function<void(const DisplayDataPtr& display)> callback) {
	std::vector<U32> ids;

	{
		BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(displayMutex);

		for (auto& display : displays) {
			ids.push_back(display.key);
		}
	}
	for (U32& key : ids) {
		DisplayDataPtr data;
		{
			BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(displayMutex);
			data = displays.get(key);
		}
		if (data) {
			// don't hold displayMutext when calling this, since the callback will likely lock events
			if (data->getEventMask(wndId) & mask) {
				callback(data);
			}
		}
	}
}

void XServer::iterateInput2Mask(U32 wndId, U32 mask, std::function<void(const DisplayDataPtr& display)> callback) {
	std::vector<U32> ids;

	{
		BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(displayMutex);

		for (auto& display : displays) {
			ids.push_back(display.key);
		}
	}
	for (U32& key : ids) {
		DisplayDataPtr data;
		{
			BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(displayMutex);
			data = displays.get(key);
		}
		if (data) {
			// don't hold displayMutext when calling this, since the callback will likely lock events
			if (data->getInput2Mask(wndId) & mask) {
				callback(data);
			}
		}
	}
}

XColorMapPtr XServer::getDefaultColorMap() {
	if (!defaultColorMap) {
		defaultColorMap = std::make_shared<XColorMap>();
		colorMaps.set(defaultColorMap->id, defaultColorMap);
	}
	return defaultColorMap;
}

U32 XServer::createScreen(KThread* thread, U32 displayAddress) {
	KMemory* memory = thread->memory;
	KNativeScreenPtr screen = KNativeSystem::getScreen();

	U32 visualsCount = 0;
	for (auto& visuals : visualsByDepth) {
		visualsCount += (U32)visuals.value->size();
	}
	U32 screenAddress = thread->process->alloc(thread, (U32)(sizeof(Screen) + (sizeof(Depth) * depths.size()) + (sizeof(Visual) * visualsCount)));
	U32 depthVisualAddress = screenAddress + sizeof(Screen);	
	U32 defaultVisualAddress = depthVisualAddress;

	std::vector<Depth> screenDepths;

	for (auto& depth : depths) {
		Depth d;
		d.depth = depth;
		d.nvisuals = (S32)visualsByDepth.get(depth)->size();
		d.visuals = depthVisualAddress;
		screenDepths.push_back(d);

		for (S32 i = 0; i < d.nvisuals; i++) {
			VisualPtr visual = visualsByDepth.get(depth)->at(i);
			visual->write(memory, depthVisualAddress);
			
			depthVisualAddress += sizeof(Visual);
		}
	}
	U32 depthList = depthVisualAddress;
	for (auto& depth : screenDepths) {
		depth.write(memory, depthVisualAddress);
		depthVisualAddress += sizeof(Depth);
	}

	X11_WRITED(Screen, screenAddress, display, displayAddress);
	X11_WRITED(Screen, screenAddress, width, screen->screenWidth());
	X11_WRITED(Screen, screenAddress, height, screen->screenHeight());
	X11_WRITED(Screen, screenAddress, mwidth, (U32)(screen->screenWidth() * 0.2646));
	X11_WRITED(Screen, screenAddress, mheight, (U32)(screen->screenHeight() * 0.2646));
	X11_WRITED(Screen, screenAddress, ndepths, (U32)depths.size());
	X11_WRITED(Screen, screenAddress, depths, depthList);
	X11_WRITED(Screen, screenAddress, root_depth, screenDepths[0].depth);
	X11_WRITED(Screen, screenAddress, root_visual, defaultVisualAddress);
	X11_WRITED(Screen, screenAddress, white_pixel, 0x00FFFFFF);
	X11_WRITED(Screen, screenAddress, black_pixel, 0);
	X11_WRITED(Screen, screenAddress, root, server->getRoot()->id);
	X11_WRITED(Screen, screenAddress, cmap, server->getDefaultColorMap()->id);
	
	return screenAddress;
}

int XServer::closeDisplay(KThread* thread, const DisplayDataPtr& data) {
	{
		BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(displayMutex);
		displays.remove(data->displayId);
	}
	// Do not hold displayMutex while destruction notifies surviving clients
	// or waits for the native UI thread to update its windows and cursor.
	destroyDisplayWindows(data->displayId);
	
	KMemory* memory = thread->memory;
	U32 vendor = X11_READD(Display, data->displayAddress, vendor);
	thread->process->free(vendor);

	U32 screen = X11_READD(Display, data->displayAddress, screens);
	thread->process->free(screen);
	thread->process->free(data->displayAddress);
	return Success;
}

U32 XServer::openDisplay(KThread* thread) {
	KMemory* memory = thread->memory;
	U32 displayAddress = thread->process->alloc(thread, sizeof(Display));

	U32 fdPairAddress = thread->process->alloc(thread, sizeof(U32) * 2);
	ksocketpair(thread, K_AF_UNIX, K_SOCK_STREAM, 0, fdPairAddress, 0);
	U32 fd1 = memory->readd(fdPairAddress);
	U32 fd2 = memory->readd(fdPairAddress + 4);
	thread->process->free(fdPairAddress);

	X11_WRITED(Display, displayAddress, fd, fd1);
	X11_WRITED(Display, displayAddress, proto_major_version, 11);
	X11_WRITED(Display, displayAddress, proto_minor_version, 4);

	U32 vendor = thread->process->createString(thread, B("Boxedwine.org"));
	X11_WRITED(Display, displayAddress, vendor, vendor);
	X11_WRITED(Display, displayAddress, byte_order, LSBFirst);
	X11_WRITED(Display, displayAddress, bitmap_bit_order, LSBFirst);
	X11_WRITED(Display, displayAddress, release, 1);  // NOT NEEDED /* Until version 1.10.4 rawinput was broken in XOrg, see https://bugs.freedesktop.org/show_bug.cgi?id=30068 */broken_rawevents = strstr(XServerVendor(gdi_display), "X.Org") && XVendorRelease(gdi_display) < 11004000;
	X11_WRITED(Display, displayAddress, request, 1);
	X11_WRITED(Display, displayAddress, display_name, vendor);
	X11_WRITED(Display, displayAddress, nscreens, 1);

	// values from Debian 11 32-bit
	S32 min_keycode = 0;
	S32 max_keycode = 0;
	XKeyboard::getMinMaxKeycodes(min_keycode, max_keycode);
	X11_WRITED(Display, displayAddress, min_keycode, min_keycode);
	X11_WRITED(Display, displayAddress, max_keycode, max_keycode);

	DisplayDataPtr data = std::make_shared<DisplayData>();
	data->displayAddress = displayAddress;
	data->pCurrentRequest = (U32*)memory->getRamPtr(displayAddress + offsetof(Display, request), 4, true);

	U32 screenAddress = createScreen(thread, displayAddress);
	X11_WRITED(Display, displayAddress, screens, screenAddress);
	U32 displayId = XServer::getNextId();
	X11_WRITED(Display, displayAddress, id, displayId);
	data->displayId = displayId;
	data->root = root->id;
	data->clientFd = fd1;
	data->serverFd = fd2;
	data->process = thread->process;
	data->processId = thread->process->id;

	BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(displayMutex);
	displays.set(displayId, data);

	return displayAddress;
}

void XServer::changeScreen(U32 width, U32 height) {
    resetCapturedMouse();
	KNativeSystem::changeScreenSize(width, height);
	root->moveResize(0, 0, width, height);

	U32 rect[] = { 0, 0, width, height };
	U32 atom = server->internAtom(B("_GTK_WORKAREAS_D0"), false);
	root->setProperty(atom, XA_CARDINAL, 32, sizeof(U32) * 4, (U8*)&rect, false);
}

void XServer::processExit(U32 pid) {
    if (auto gl = KNativeSystem::getOpenGL(true)) gl->resetGammaRamp(pid);
	std::vector<U32> processDisplays;
	{
		BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(displayMutex);
		for (auto& display : displays) {
			if (display.value->processId == pid) processDisplays.push_back(display.key);
		}
		// Remove every dead connection before destruction can deliver events:
		// the exiting process has already released its guest memory and sockets.
		for (U32 display : processDisplays) displays.remove(display);
	}
	for (U32 display : processDisplays) destroyDisplayWindows(display);
}

void XServer::destroyDisplayWindows(U32 displayId) {
	if (grabbedDisplayId == displayId) ungrabPointer(0);
	std::vector<U32> ownedWindows;
	{
		BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(windowsMutex);
		for (auto& window : windows) {
			if (window.value != root && window.value->displayId == displayId) ownedWindows.push_back(window.key);
		}
	}
	for (U32 window : ownedWindows) destroyWindow(window);
}

DisplayDataPtr XServer::getDisplayDataByAddressOfDisplay(KMemory* memory, U32 address) {
	U32 id = X11_READD(Display, address, id);
	BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(displayMutex);
	return displays.get(id);
}

DisplayDataPtr XServer::getDisplayDataById(U32 id) {
	BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(displayMutex);
	return displays.get(id);
}

U32 XServer::getEventTime() {
	return KSystem::getMilliesSinceStart();
}

U32 XServer::getInputModifiers() {
	U32 modifiers = KNativeSystem::getCurrentInput()->getInputModifiers();
	U32 result = 0;

	if (modifiers & NATIVE_LEFT_BUTTON_MASK) {
		result |= Button1Mask;
	}	
	if (modifiers & NATIVE_MIDDLE_BUTTON_MASK) {
		result |= Button2Mask;
	}
	if (modifiers & NATIVE_RIGHT_BUTTON_MASK) {
		result |= Button3Mask;
	}
	if (modifiers & NATIVE_BUTTON_4_MASK) {
		result |= Button4Mask;
	}
	if (modifiers & NATIVE_BUTTON_5_MASK) {
		result |= Button5Mask;
	}
	if (modifiers & NATIVE_SHIFT_MASK) {
		result |= ShiftMask;
	}
	if (modifiers & NATIVE_CAPS_MASK) {
		result |= LockMask;
	}
	if (modifiers & NATIVE_CONTROL_MASK) {
		result |= ControlMask;
	}
	if (modifiers & NATIVE_ALT_MASK) {
		result |= Mod1Mask;
	}
	if (modifiers & NATIVE_NUM_MASK) {
		result |= NumMask;
	}
	if (modifiers & NATIVE_SCROLL_MASK) {
		result |= ScrollMask;
	}
	return result;
}

// https://tronche.com/gui/x/xlib/events/window-entry-exit/normal.html
/*
EnterNotify and LeaveNotify events are generated when the pointer moves from one window to another window.Normal events are identified by XEnterWindowEvent or XLeaveWindowEvent structures whose mode member is set to NotifyNormal.

When the pointer moves from window A to window B and A is an inferior of B, the X server does the following :
  * It generates a LeaveNotify event on window A, with the detail member of the XLeaveWindowEvent structure set to NotifyAncestor.
  * It generates a LeaveNotify event on each window between window A and window B, exclusive, with the detail member of each XLeaveWindowEvent structure set to NotifyVirtual.
  * It generates an EnterNotify event on window B, with the detail member of the XEnterWindowEvent structure set to NotifyInferior.

When the pointer moves from window A to window B and B is an inferior of A, the X server does the following :
  * It generates a LeaveNotify event on window A, with the detail member of the XLeaveWindowEvent structure set to NotifyInferior.
  * It generates an EnterNotify event on each window between window A and window B, exclusive, with the detail member of each XEnterWindowEvent structure set to NotifyVirtual.
  * It generates an EnterNotify event on window B, with the detail member of the XEnterWindowEvent structure set to NotifyAncestor.

When the pointer moves from window A to window B and window C is their least common ancestor, the X server does the following :
  * It generates a LeaveNotify event on window A, with the detail member of the XLeaveWindowEvent structure set to NotifyNonlinear.
  * It generates a LeaveNotify event on each window between window A and window C, exclusive, with the detail member of each XLeaveWindowEvent structure set to NotifyNonlinearVirtual.
  * It generates an EnterNotify event on each window between window C and window B, exclusive, with the detail member of each XEnterWindowEvent structure set to NotifyNonlinearVirtual.
  * It generates an EnterNotify event on window B, with the detail member of the XEnterWindowEvent structure set to NotifyNonlinear.

When the pointer moves from window A to window B on different screens, the X server does the following :
  * It generates a LeaveNotify event on window A, with the detail member of the XLeaveWindowEvent structure set to NotifyNonlinear.
  * If window A is not a root window, it generates a LeaveNotify event on each window above window A up to and including its root, with the detail member of each XLeaveWindowEvent structure set to NotifyNonlinearVirtual.
  * If window B is not a root window, it generates an EnterNotify event on each window from window B's root down to but not including window B, with the detail member of each XEnterWindowEvent structure set to NotifyNonlinearVirtual.
  * It generates an EnterNotify event on window B, with the detail member of the XEnterWindowEvent structure set to NotifyNonlinear.
*/

// First Case: When the pointer moves from window A to window B and B is an inferior of A
void XServer::pointerMovedParentToChild(const XWindowPtr& from, const XWindowPtr& to, S32 x, S32 y, U32 mode) {
	XServer::getServer()->iterateEventMask(from->id, LeaveWindowMask, [=](const DisplayDataPtr& data) {
		from->crossingNotify(data, false, x, y, mode, NotifyAncestor);
		});

	// gather windows from child to parent (not including child/parent)
	std::vector<XWindowPtr> betweenWindows;
	XWindowPtr betweenWindow = to->getParent();
	while (betweenWindow && betweenWindow->id != from->id) {
		betweenWindows.push_back(betweenWindow);
		betweenWindow = betweenWindow->getParent();
	}

	// now iterate from parent to child (not including child/parent)
	for (auto it = betweenWindows.rbegin(); it != betweenWindows.rend(); ++it) {
		XServer::getServer()->iterateEventMask((*it)->id, LeaveWindowMask, [=](const DisplayDataPtr& data) {
			(*it)->crossingNotify(data, false, x, y, mode, NotifyVirtual);
			});
	}

	XServer::getServer()->iterateEventMask(to->id, EnterWindowMask, [=](const DisplayDataPtr& data) {
		to->crossingNotify(data, true, x, y, mode, NotifyInferior);
		});
}

// Second Case: When the pointer moves from window A to window B and B is an inferior of A
void XServer::pointerMovedChildToParent(const XWindowPtr& from, const XWindowPtr& to, S32 x, S32 y, U32 mode) {
	XServer::getServer()->iterateEventMask(from->id, LeaveWindowMask, [=](const DisplayDataPtr& data) {
		from->crossingNotify(data, false, x, y, mode, NotifyInferior);
		});

	// iterate from child to parent (not including child/parent)
	XWindowPtr betweenWindow = from->getParent();
	while (betweenWindow && betweenWindow->id != to->id) {
		XServer::getServer()->iterateEventMask(betweenWindow->id, EnterWindowMask, [=](const DisplayDataPtr& data) {
			betweenWindow->crossingNotify(data, true, x, y, mode, NotifyVirtual);
			});
		betweenWindow = betweenWindow->getParent();
	}
	XServer::getServer()->iterateEventMask(to->id, EnterWindowMask, [=](const DisplayDataPtr& data) {
		to->crossingNotify(data, true, x, y, mode, NotifyInferior);
		});
}

// Third Case: When the pointer moves from window A to window B and window C is their least common ancestor
void XServer::pointerMovedBetweenSiblings(const XWindowPtr& from, const XWindowPtr& to, const XWindowPtr& commonAncestor, S32 x, S32 y, U32 mode) {
	XServer::getServer()->iterateEventMask(from->id, LeaveWindowMask, [=](const DisplayDataPtr& data) {
		from->crossingNotify(data, false, x, y, mode, NotifyNonlinear);
		});

	// iterate from first window to common ancestor (not including child/parent)
	XWindowPtr betweenWindow = from->getParent();
	while (betweenWindow && betweenWindow->id != commonAncestor->id) {
		XServer::getServer()->iterateEventMask(betweenWindow->id, LeaveWindowMask, [=](const DisplayDataPtr& data) {
			betweenWindow->crossingNotify(data, false, x, y, mode, NotifyNonlinearVirtual);
			});
		betweenWindow = betweenWindow->getParent();
	}

	// gather windows from common ancestor to second window (not including child/parent)
	std::vector<XWindowPtr> betweenWindows;
	betweenWindow = to->getParent();
	while (betweenWindow && betweenWindow->id != commonAncestor->id) {
		betweenWindows.push_back(betweenWindow);
		betweenWindow = betweenWindow->getParent();
	}

	// now iterate from common ancestor to second window (not including child/parent)
	for (auto it = betweenWindows.rbegin(); it != betweenWindows.rend(); ++it) {
		XServer::getServer()->iterateEventMask((*it)->id, EnterWindowMask, [=](const DisplayDataPtr& data) {
			(*it)->crossingNotify(data, true, x, y, mode, NotifyNonlinearVirtual);
			});
	}

	XServer::getServer()->iterateEventMask(to->id, EnterWindowMask, [=](const DisplayDataPtr& data) {
		to->crossingNotify(data, true, x, y, mode, NotifyNonlinear);
		});
}

void XServer::pointerMoved(const XWindowPtr& from, const XWindowPtr& to, S32 x, S32 y, U32 mode) {
	// A temporary grab changes event routing, not the window being played.
	if (from != to && mode == NotifyNormal) ++mouseFocusGeneration;
	const XWindowPtr& commonAncestor = from->getLeastCommonAncestor(to);

	if (commonAncestor->id == from->id) {
		pointerMovedParentToChild(from, to, x, y, mode);
	} else if (commonAncestor->id == to->id) {
		pointerMovedChildToParent(from, to, x, y, mode);
	} else {
		pointerMovedBetweenSiblings(from, to, commonAncestor, x, y, mode);
	}
}

int XServer::mapWindow(const DisplayDataPtr& data, const XWindowPtr& window) {
	if (server->trace) {
		BString log;

		log.append(data->displayId, 16);
		log += " MapWindow";
		log += " window=";
		log.append(window->id, 16);
		klog(log.c_str());
	}
	int result = window->mapWindow();

	if (result == Success) {
		int x = 0;
		int y = 0;
		KNativeSystem::getCurrentInput()->getMousePos(&x, &y, false);

		XWindowPtr wnd = root->getWindowFromPoint(x, y);
		if (wnd) {
			if (wnd != server->pointerWindow) {
				server->pointerMoved(server->pointerWindow, wnd, x, y, NotifyNormal);
				server->pointerWindow = wnd;
			}
		}
	}
	return result;
}

int XServer::unmapWindow(const DisplayDataPtr& data, const XWindowPtr& window) {
	if (server->trace) {
		BString log;

		log.append(data->displayId, 16);
		log += " UnmapWindow";
		log += " window=";
		log.append(window->id, 16);
		klog(log.c_str());
	}
	if (grabbedId == window->id) {
		ungrabPointer(0);
	}
	int result = window->unmapWindow();

	if (result == Success) {
		int x = 0;
		int y = 0;
		
		KNativeSystem::getCurrentInput()->getMousePos(&x, &y, false);

		XWindowPtr wnd = root->getWindowFromPoint(x, y);
		if (wnd) {
			if (wnd != server->pointerWindow) {
				server->pointerMoved(server->pointerWindow, wnd, x, y, NotifyNormal);
				server->pointerWindow = wnd;
			}
		}
	}
	return result;
}

bool XServer::wantsRelativeMouse() {
	BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(grabbedMutex);
	if (!isGrabbed) return false;
	// DirectInput games such as Force Commander integrate raw motion into
	// their own cursor. A bounded host pointer cannot supply further movement
	// at an edge, even when the game's cursor has not reached that edge yet.
	// Visible cursors and unconfined warp-based mouse look keep absolute input.
	if (!KSystem::forceRelativeMouse &&
		(!grabbedConfinedId || mouseCursorVisible || !mouseFocused)) return false;
	DisplayDataPtr display = getDisplayDataById(grabbedDisplayId);
	return display && root && (display->getInput2Mask(root->id) & XI_RawMotionMask);
}

bool XServer::wantsMouseConfinement() {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(grabbedMutex);
    updateWarpMouseCapture();
    // Warp-based mouse look can grab a hidden cursor without confine_to.
    return (isGrabbed && (grabbedConfinedId || !mouseCursorVisible)) || warpMouseCapture.isCaptured();
}

void XServer::updateWarpMouseCapture() {
    U32 generation = mouseFocusGeneration;
    XWindowPtr owner = warpMouseOwner.lock();
    if (mouseCursorVisible || !mouseFocused || generation != warpMouseFocusGeneration ||
            !owner || !owner->isThisAndAncestorsMapped()) {
        warpMouseCapture.reset();
        warpMouseOwner.reset();
    }
    warpMouseFocusGeneration = generation;
}

void XServer::noteMouseWarp(U32 displayId, S32 x, S32 y) {
    // Only guest XWarpPointer requests count. Host warps used for clipping,
    // resize, or recapture must not infer a new gameplay capture. Query focus
    // before taking grabbedMutex to preserve the focus/grab lock order.
    XWindowPtr pointer = getPointerWindowForFocus();
    XWindowPtr focus;
    U32 generation;
    {
        BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(inputFocusMutex);
        // PointerRoot is the normal no-window-manager focus mode. In particular,
        // Portal 2 can leave it active throughout gameplay.
        focus = inputFocusIsPointerRoot ? pointer : inputFocus;
        if (!focus || focus == root || !focus->isThisAndAncestorsMapped()) return;
        generation = mouseFocusGeneration;
    }
    if (focus->displayId != displayId) {
        // Wine may warp through a thread's display connection rather than the
        // connection that created the window. Both must belong to the same app.
        DisplayDataPtr source = getDisplayDataById(displayId);
        DisplayDataPtr owner = getDisplayDataById(focus->displayId);
        if (!source || !owner || !source->processId || source->processId != owner->processId) return;
    }
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(grabbedMutex);
    updateWarpMouseCapture();
    if (generation == warpMouseFocusGeneration && !mouseCursorVisible && mouseFocused && !KSystem::forceRelativeMouse) {
        if (warpMouseOwner.lock() != focus) warpMouseCapture.reset();
        warpMouseOwner = focus;
        warpMouseCapture.warp(x, y, KSystem::getMilliesSinceStart());
    }
}

void XServer::configureCapturedMouse() {
    updateWarpMouseCapture();
    capturedMouse.configure(isGrabbed && !KSystem::forceRelativeMouse,
        mouseCursorVisible, mouseFocused, KSystem::relativeMouseSensitivity);
}

void XServer::mapCapturedMouse(S32& x, S32& y, const CapturedMouse::HostPosition* host) {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(grabbedMutex);
    if (getRelativeMousePosition(x, y)) return;
    configureCapturedMouse();
    capturedMouse.map(x, y, host);
}

void XServer::warpCapturedMouse(S32 x, S32 y, const CapturedMouse::HostPosition* host) {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(grabbedMutex);
    if (relativeMouseMode) {
        relativeMouseX = x;
        relativeMouseY = y;
        return;
    }
    configureCapturedMouse();
    capturedMouse.warp(x, y, host);
}

void XServer::setRelativeMouseMode(bool enabled, S32 x, S32 y) {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(grabbedMutex);
    relativeMouseMode = enabled;
    relativeMouseX = x;
    relativeMouseY = y;
    capturedMouse.reset();
}

bool XServer::getRelativeMousePosition(S32& x, S32& y) {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(grabbedMutex);
    if (!relativeMouseMode) return false;
    // Resizing the confinement rectangle also moves the virtual pointer.
    // Retain that position so reversing direction leaves the edge immediately.
    clampPointerToGrab(relativeMouseX, relativeMouseY);
    x = relativeMouseX;
    y = relativeMouseY;
    return true;
}

void XServer::resetCapturedMouse() {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(grabbedMutex);
    warpMouseCapture.reset();
    warpMouseOwner.reset();
    capturedMouse.reset();
}

void XServer::setMouseCursorVisible(bool visible) {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(grabbedMutex);
    mouseCursorVisible = visible;
    configureCapturedMouse();
}

void XServer::setMouseFocused(bool focused) {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(grabbedMutex);
    mouseFocused = focused;
    configureCapturedMouse();
}

void XServer::clampPointerToGrab(S32& x, S32& y) {
	BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(grabbedMutex);
	if (!isGrabbed || !grabbedConfinedId) return;
	XWindowPtr confined = getWindow(grabbedConfinedId);
	if (!confined || !confined->width() || !confined->height()) return;
	confined->screenToWindow(x, y);
	x = std::max(0, std::min(x, (S32)confined->width() - 1));
	y = std::max(0, std::min(y, (S32)confined->height() - 1));
	confined->windowToScreen(x, y);
}

bool XServer::sendRelativeMouseMotion(S32 x, S32 y) {
	BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(grabbedMutex);
	if (!isGrabbed || !root) return false;
	XWindowPtr grabbed = getWindow(grabbedId);
	DisplayDataPtr display = getDisplayDataById(grabbedDisplayId);
	if (!grabbed || !display || !(display->getInput2Mask(root->id) & XI_RawMotionMask)) return false;
	if (relativeMouseMode) {
		// SDL's bounded absolute cursor does not follow guest warps in raw mode.
		// Keep one guest cursor for queries and buttons; raw deltas still pass
		// through unchanged, including movement beyond a confinement edge.
		relativeMouseX = (S32)std::clamp<S64>((S64)relativeMouseX + x, 0, (S64)root->width() - 1);
		relativeMouseY = (S32)std::clamp<S64>((S64)relativeMouseY + y, 0, (S64)root->height() - 1);
		clampPointerToGrab(relativeMouseX, relativeMouseY);
	}
	if (x || y) grabbed->input2Notify(display, x, y, XI_RawMotion);
	return true;
}

void XServer::mouseMove(S32 x, S32 y, bool relative, const CapturedMouse::HostPosition* host) {
	if (relative) {
		if (wantsRelativeMouse()) sendRelativeMouseMotion(x, y);
		// A grab can end after SDL queues a relative event. Never interpret
		// that stale delta as an absolute position after returning to a menu.
		return;
	}
	XWindowPtr presentedWindow = getFakeFullScreenWindow();
	if (isGrabbed) {
		BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(grabbedMutex);
		XWindowPtr grabbed = getWindow(grabbedId);
		DisplayDataPtr grabbedDisplay = getDisplayDataById(grabbedDisplayId);

		if (grabbed && grabbedDisplay) {
			if ((grabbedDisplay->getInput2Mask(root->id) & XI_RawMotionMask) && KSystem::forceRelativeMouse) {
				KNativeInputPtr input = KNativeSystem::getCurrentInput();
				S32 midX = input->screenWidth() / 2;
				S32 midY = input->screenHeight() / 2;
				x = x - midX;
				y = y - midY;
				KNativeSystem::warpMouse(midX, midY);
				// Absolute-input fallback for recorder playback and other producers.
				grabbed->input2Notify(grabbedDisplay, x, y, XI_RawMotion);
				return;
			}
			if (!(grabbedMask & PointerMotionMask)) {
				return;
			}
			if (presentedWindow) {
				presentedWindow->windowToScreen(x, y);
			}
			mapCapturedMouse(x, y, host);
			clampPointerToGrab(x, y);
			grabbed->motionNotify(grabbedDisplay, x, y);
			return;
		} else {
			ungrabPointer(0);
		}
	}
	if (root) { // might not be set at the very start
		// Hit testing and the delivered event must use the same desktop coords.
		if (presentedWindow) {
			presentedWindow->windowToScreen(x, y);
		}
		XWindowPtr wnd = root->getWindowFromPoint(x, y);
		if (wnd) {
			if (wnd != pointerWindow) {
				pointerMoved(pointerWindow, wnd, x, y, NotifyNormal);
				pointerWindow = wnd;
				KNativeSystem::getScreen()->setCursor(wnd->getCursor());
			}
			while (wnd && !wnd->mouseMoveScreenCoords(x, y)) {
				wnd = wnd->parent;
			}
		}
	}
}

void XServer::mouseButton(U32 button, S32 x, S32 y, bool pressed, const CapturedMouse::HostPosition* host) {
	XWindowPtr presentedWindow = getFakeFullScreenWindow();
	if (presentedWindow) {
		presentedWindow->windowToScreen(x, y);
	}
    mapCapturedMouse(x, y, host);
	clampPointerToGrab(x, y);
	if (isGrabbed) {
		BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(grabbedMutex);
		XWindowPtr grabbed = getWindow(grabbedId);
		DisplayDataPtr grabbedDisplay = getDisplayDataById(grabbedDisplayId);

		if (grabbed && grabbedDisplay) {
			U32 mask = pressed ? ButtonPressMask : ButtonReleaseMask;
			if (!(grabbedMask & mask)) {
				return;
			}
			// XButtonEvent coordinates are absolute, even when motion is raw.
			// Wine converts any position change here into another raw movement.
			grabbed->buttonNotify(grabbedDisplay, button, x, y, pressed);
			return;
		} else {
			ungrabPointer(0);
		}
	}
	if (root) { // might not be set at the very start
		XWindowPtr wnd = root->getWindowFromPoint(x, y);
		while (wnd && !wnd->mouseButtonScreenCoords(button, x, y, pressed)) {
			wnd = wnd->parent;
		}
	}
}

void XServer::key(U32 key, bool pressed) {
	XWindowPtr focus = getInputFocusWindow(); // PointerRoot is stored as root.
	if (focus) {
		S32 x = 0;
		S32 y = 0;
		KNativeSystem::getCurrentInput()->getMousePos(&x, &y);
		XWindowPtr pointer = root ? root->getWindowFromPoint(x, y) : nullptr;
		// Keyboard events start at the pointer window when it is within the
		// focus subtree, including when focus reverts to the explicit root.
		// Otherwise they start at the focus window, and never propagate above it.
		XWindowPtr wnd = focusAncestor(focus, pointer) ? pointer : focus;
		while (wnd && !wnd->keyScreenCoords(key, x, y, pressed)) {
			if (wnd == focus) {
				break;
			}
			wnd = wnd->getParent();
		}
	}
}

U32 XServer::grabPointer(const DisplayDataPtr& display, const XWindowPtr& grabbed, XWindowPtr confined, U32 mask, U32 time) {
	if (!time) {
		time = KSystem::getMilliesSinceStart();
	}
	XWindowPtr cursorWindow;
	{
		BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(grabbedMutex);

        if (isGrabbed && grabbedDisplayId != display->displayId) return AlreadyGrabbed;

        if (!isGrabbed || grabbedId != grabbed->id || grabbedDisplayId != display->displayId ||
                grabbedConfinedId != (confined ? confined->id : 0)) {
            capturedMouse.reset();
        }
		this->grabbedId = grabbed->id;
		this->grabbedConfinedId = confined ? confined->id : 0;
		this->grabbedMask = mask;
		this->grabbedTime = time;
		this->grabbedDisplayId = display->displayId;
		this->isGrabbed = true;

		if (pointerWindow->id != grabbed->id) {
			S32 x = 0;
			S32 y = 0;
			KNativeSystem::getCurrentInput()->getMousePos(&x, &y);
			XWindowPtr underPointer = root->getWindowFromPoint(x, y);
			// XGrabPointer with cursor=None keeps the normal cursor inside the
			// grabbed subtree. In particular, Wine's temporary root grab around
			// SetCursorPos must not reveal the root cursor during mouse look.
			cursorWindow = focusAncestor(grabbed, underPointer) ? underPointer : grabbed;
			pointerMoved(pointerWindow, grabbed, x, y, NotifyGrab);
			pointerWindow = grabbed;
		}
	}
	if (cursorWindow) {
		// don't call this with grabbedMutex locked
		KNativeSystem::getScreen()->setCursor(cursorWindow->getCursor());
	}
	KNativeSystem::getCurrentInput()->setMouseConfinement(confined != nullptr);
	return GrabSuccess;
}

// https://www.x.org/releases/X11R7.6/doc/xproto/x11protocol.html#requests:UngrabPointer
U32 XServer::ungrabPointer(U32 time, U32 displayId) {
	XWindowPtr prev;
	{
		BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(this->grabbedMutex);
		// XUngrabPointer only releases this client's grab. Wine uses separate
		// connections for the application window and its input helper.
		if (!grabbedId || (displayId && displayId != grabbedDisplayId)) return GrabSuccess;
		prev = getWindow(grabbedId);
		this->grabbedId = 0;
		this->grabbedDisplayId = 0;
		this->grabbedConfinedId = 0;
		this->isGrabbed = false;
        capturedMouse.reset();
	}
	KNativeSystem::getCurrentInput()->setMouseConfinement(false);
	S32 x = 0;
	S32 y = 0;
	KNativeSystem::getCurrentInput()->getMousePos(&x, &y);

	pointerWindow = root->getWindowFromPoint(x, y);
	if (pointerWindow && prev) {
		pointerMoved(prev, pointerWindow, x, y, NotifyUngrab);
		KNativeSystem::getScreen()->setCursor(pointerWindow->getCursor());
	}
	return GrabSuccess;
}

U32 XServer::createColorMap(const Visual* visual, int alloc) {
	BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(colorMapMutex);
	XColorMapPtr colorMap = std::make_shared<XColorMap>();
	colorMaps.set(colorMap->id, colorMap);
	return colorMap->id;
}

XColorMapPtr XServer::getColorMap(U32 id) {
	BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(colorMapMutex);
	return colorMaps.get(id);
}

void XServer::initVisuals() {	
	// add these first for each depth as a default
	VisualPtr vis32 = addVisual(0xFF0000, 0xFF00, 0xFF, 32, 32, 0);
	VisualPtr vis24 = addVisual(0xFF0000, 0xFF00, 0xFF, 24, 32, 0);
	VisualPtr vis16 = addVisual(0xF800, 0x7E0, 0x1F, 16, 16, 0);
	//VisualPtr vis15 = addVisual(0x7C00, 0x3E0, 0x1F, 15, 16, 0);
	VisualPtr vis8 = addVisual(0, 0, 0, 8, 8, 0);
	 
#ifdef BOXEDWINE_OPENGL_OSMESA
    if (KSystem::openglLib == "osmesa") {
        OsMesaGL::iterateFormats([this, &vis32, &vis16, &vis8](const GLPixelFormatPtr& format) {
            PixelFormat* pf = &format->pf;

            U32 rMask = ((1 << pf->cRedBits) - 1) << pf->cRedShift;
            U32 gMask = ((1 << pf->cGreenBits) - 1) << pf->cGreenShift;
            U32 bMask = ((1 << pf->cBlueBits) - 1) << pf->cBlueShift;
            U32 depth = pf->cColorBits;

            CLXFBConfigPtr cfg = std::make_shared<CLXFBConfig>();

            // try to match a real format with a default
            if (vis32 && rMask == vis32->red_mask && gMask == vis32->green_mask && bMask == vis32->blue_mask && depth == (U32)vis32->bits_per_rgb) {
                vis32->ext_data = format->id;
                cfg->visualId = vis32->visualid;
                vis32 = nullptr;
            } else if (vis16 && rMask == vis16->red_mask && gMask == vis16->green_mask && bMask == vis16->blue_mask && depth == (U32)vis16->bits_per_rgb) {
                vis16->ext_data = format->id;
                cfg->visualId = vis16->visualid;
                vis16 = nullptr;
            } else if (vis8 && rMask == vis8->red_mask && gMask == vis8->green_mask && bMask == vis8->blue_mask && depth == (U32)vis8->bits_per_rgb) {
                vis8->ext_data = format->id;
                cfg->visualId = vis8->visualid;
                vis8 = nullptr;
            } else {
                cfg->visualId = addVisual(rMask, gMask, bMask, format->depth, format->bitsPerPixel, format->id)->visualid;
            }
            cfg->fbId = getNextId();
            cfg->glPixelFormat = format;
            cfg->depth = format->pf.cColorBits;
            fbConfigById.set(cfg->fbId, cfg);
        });
        return;
    } else
#endif

#ifdef BOXEDWINE_OPENGL_SDL
    {
        SDLGL::iterateFormats([this, &vis32, &vis24, &vis16, &vis8](const GLPixelFormatPtr& format) {
            PixelFormat* pf = &format->pf;
            
            U32 rMask = ((1 << pf->cRedBits) - 1) << pf->cRedShift;
            U32 gMask = ((1 << pf->cGreenBits) - 1) << pf->cGreenShift;
            U32 bMask = ((1 << pf->cBlueBits) - 1) << pf->cBlueShift;
            U32 depth = pf->cColorBits;
            
            CLXFBConfigPtr cfg = std::make_shared<CLXFBConfig>();
            
            // try to match a real format with a default
            if (vis32 && rMask == vis32->red_mask && gMask == vis32->green_mask && bMask == vis32->blue_mask && depth == (U32)vis32->bits_per_rgb) {
                vis32->ext_data = format->id;
                cfg->visualId = vis32->visualid;
                vis32 = nullptr;
            } else if (vis24 && rMask == vis24->red_mask && gMask == vis24->green_mask && bMask == vis24->blue_mask && depth == (U32)vis24->bits_per_rgb) {
                vis24->ext_data = format->id;
                cfg->visualId = vis24->visualid;
                vis24 = nullptr;
            } else if (vis16 && rMask == vis16->red_mask && gMask == vis16->green_mask && bMask == vis16->blue_mask && depth == (U32)vis16->bits_per_rgb) {
                vis16->ext_data = format->id;
                cfg->visualId = vis16->visualid;
                vis16 = nullptr;
            } else if (vis8 && rMask == vis8->red_mask && gMask == vis8->green_mask && bMask == vis8->blue_mask && depth == (U32)vis8->bits_per_rgb) {
                vis8->ext_data = format->id;
                cfg->visualId = vis8->visualid;
                vis8 = nullptr;
            } else {
                cfg->visualId = addVisual(rMask, gMask, bMask, format->depth, format->bitsPerPixel, format->id)->visualid;
            }
            cfg->fbId = getNextId();
            cfg->glPixelFormat = format;
            cfg->depth = format->pf.cColorBits;
            fbConfigById.set(cfg->fbId, cfg);
            if (format->id & PIXEL_FORMAT_NATIVE_INDEX_MASK) {
                fbNativeConfigsSorted.push_back(cfg);
            }
        });
    }
#else
	U32 count = KSystem::getPixelFormatCount();
	for (U32 i = 1; i < count; i++) {
		PixelFormat* pf = KSystem::getPixelFormat(i);

		U32 rMask = ((1 << pf->cRedBits) - 1) << pf->cRedShift;
		U32 gMask = ((1 << pf->cGreenBits) - 1) << pf->cGreenShift;
		U32 bMask = ((1 << pf->cBlueBits) - 1) << pf->cBlueShift;
		U32 depth = pf->cColorBits;

		// try to match a real format with a default
		if (vis32 && rMask == vis32->red_mask && gMask == vis32->green_mask && bMask == vis32->blue_mask && depth == (U32)vis32->bits_per_rgb) {
			vis32->ext_data = i;
			vis32 = nullptr;
		} else if (vis16 && rMask == vis16->red_mask && gMask == vis16->green_mask && bMask == vis16->blue_mask && depth == (U32)vis16->bits_per_rgb) {
			vis16->ext_data = i;
			vis16 = nullptr;
		} else if (vis8 && rMask == vis8->red_mask && gMask == vis8->green_mask && bMask == vis8->blue_mask && depth == (U32)vis8->bits_per_rgb) {
			vis8->ext_data = i;
			vis8 = nullptr;
		} else {
			addVisual(rMask, gMask, bMask, depth, depth, i);
		}
	}
#endif
}

CLXFBConfigPtr XServer::getFbConfig(U32 id) {
	return fbConfigById.get(id);
}

U32 XServer::getFbConfigCount() {
	return (U32)fbConfigById.size();
}

void XServer::iterateFbConfigs(std::function<bool(const CLXFBConfigPtr& cfg)> callback) {
	if (fbNativeConfigsSorted.size()) {
		for (auto& cfg : fbNativeConfigsSorted) {
			if (!callback(cfg)) {
				break;
			}
		}
		return;
	}
	for (auto& cfg : fbConfigById) {
		if (!callback(cfg.value)) {
			break;
		}
	}
}
