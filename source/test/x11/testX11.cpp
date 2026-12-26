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
#include "../../x11/x11.h"
#include "../../../tools/fs_passthrough/x11/X11_def.h"
#include "knativesystem.h"

static BOXEDWINE_MUTEX paletteTestMutex;

static void initPaletteTestServer() {
    // The CPU test runner has no native screen. Allocate the headless backing
    // screen before XServer queries its default depth; no SDL window is made.
    if (!KNativeSystem::getScreen()) KNativeSystem::initWindow(640, 480, 8, 100, 100, B("0"), 0, 0);
}

extern void x11_init();

void testX11ConcurrentInitialization() {
    extern Int99Callback int9BCallback[];
    extern U32 int9BCallbackSize;
    std::atomic<bool> valid(true);
    auto initializeAndCheck = [&]() {
        for (U32 attempt = 0; attempt < 32; ++attempt) {
            x11_init();
            U32 keycode = XKeyboard::keysymToKeycode(XK_a);
            const char* name = XKeyboard::getKeysymName(XK_Escape);
            if (!keycode || XKeyboard::keycodeToKeysym(keycode, 0) != XK_a ||
                XKeyboard::keycodeToKeysym(keycode, 1) != XK_A ||
                !name || strcmp(name, "Escape") ||
                int9BCallbackSize != X11_COUNT || !int9BCallback[X11_CREATE_IMAGE] ||
                !int9BCallback[X11_GET_WM_HINTS]) {
                valid = false;
            }
        }
    };
#if defined(BOXEDWINE_MULTI_THREADED) && !defined(__EMSCRIPTEN__)
    // Release all callers together while the process-wide tables are still cold.
    constexpr U32 workerCount = 16;
    std::mutex mutex;
    std::condition_variable condition;
    U32 ready = 0;
    bool start = false;
    std::vector<std::thread> workers;
    for (U32 i = 0; i < workerCount; ++i) {
        workers.emplace_back([&]() {
            {
                std::unique_lock<std::mutex> lock(mutex);
                ++ready;
                condition.notify_all();
                condition.wait(lock, [&]() { return start; });
            }
            initializeAndCheck();
        });
    }
    {
        std::unique_lock<std::mutex> lock(mutex);
        condition.wait(lock, [&]() { return ready == workerCount; });
        start = true;
    }
    condition.notify_all();
    for (auto& worker : workers) worker.join();
#else
    initializeAndCheck();
#endif
    if (!valid) testFail("X11 initialization did not publish complete keyboard and callback tables");
}

void testCapturedMouseSensitivity() {
    WarpMouseCapture capture;
    capture.warp(400, 300, 0);
    if (capture.isCaptured()) testFail("A single warp must not capture the mouse");
    capture.warp(401, 300, 10);
    if (capture.isCaptured()) testFail("Different warp destinations must not capture the mouse");
    capture.warp(401, 300, 511);
    if (capture.isCaptured()) testFail("Unrelated warps must not capture the mouse");
    capture.warp(401, 300, 527);
    if (!capture.isCaptured()) testFail("Repeated recentering must capture the mouse");
    capture.warp(401, 300, 10000);
    if (!capture.isCaptured()) testFail("Idle mouse look must retain capture");
    capture.reset();
    capture.warp(401, 300, 10001);
    if (capture.isCaptured()) testFail("Reset must discard previous recentering evidence");
    capture.reset();
    capture.warp(400, 300, UINT32_MAX - 10);
    capture.warp(400, 300, 5);
    if (!capture.isCaptured()) testFail("Warp capture must handle timer wraparound");

    CapturedMouse mouse;
    auto position = [&](int rawX, int rawY, int expectedX, int expectedY) {
        int x = rawX, y = rawY;
        mouse.map(x, y);
        if (x != expectedX || y != expectedY) testFail("Captured mouse %d,%d -> %d,%d, expected %d,%d", rawX, rawY, x, y, expectedX, expectedY);
    };
    mouse.configure(true, false, true, 50);
    position(321, 238, 321, 238); // A grab alone is not relative input.
    mouse.warp(319, 239); // Alice's recenter point.
    position(329, 229, 324, 234);
    position(329, 229, 324, 234); // Queries and events must not count twice.
    mouse.warp(319, 239);
    for (int i = 0; i < 100; ++i) {
        position(320, 238, 319 + i % 2, 239 - i % 2);
        position(320, 238, 319 + i % 2, 239 - i % 2);
        mouse.warp(319, 239);
        position(319, 239, 319, 239); // Warp event contributes no movement.
    }
    // Both signs, direction changes, and changing the warp target.
    position(318, 240, 319, 239);
    mouse.warp(500, 400);
    position(501, 399, 500, 400);
    mouse.configure(true, false, true, 200);
    mouse.warp(319, 239);
    position(324, 236, 329, 233);
    for (int i = 0; i < 100; ++i) {
        mouse.warp(319, 239);
        position(319, 239, 319, 239);
    }
    // Visible menus, release, focus loss, and 100% all bypass the transform.
    for (int mode = 0; mode < 4; ++mode) {
        mouse.configure(mode != 0, mode == 1, mode != 2, mode == 3 ? 100 : 50);
        mouse.warp(319, 239);
        position(329, 229, 329, 229);
        mouse.configure(true, false, true, 50);
        position(329, 229, 329, 229); // No old anchor on reentry.
        mouse.warp(319, 239);
        position(320, 238, 319, 239); // No old remainder either.
    }
    mouse.reset(); // Resolution/presentation change.
    position(329, 229, 329, 229);
    mouse.configure(true, false, true, 0); // Legacy default.
    mouse.warp(319, 239);
    position(329, 229, 329, 229);
    mouse.configure(true, false, true, 1000);
    mouse.warp(0, 0);
    position(INT32_MAX, INT32_MIN, INT32_MAX, INT32_MIN); // Saturate, never wrap.
}

void testX11ImageIncludeInferiors() {
	// No global X server or native window is needed for these backing-store
	// checks. The test windows retain dirty state locally.
	class ImageWindow : public XWindow {
	public:
		using XWindow::XWindow;
		void setDirty() override { isDirty = true; }
	};
	testNewInstruction(0);
	VisualPtr visual = std::make_shared<Visual>();
	visual->bits_per_rgb = 32;
	auto parent = std::make_shared<ImageWindow>(0, nullptr, 8, 6, 32, 50, 60, InputOutput, 0, visual);
	auto child = std::make_shared<ImageWindow>(0, parent, 4, 3, 32, 2, 1, InputOutput, 0, visual);
	auto nested = std::make_shared<ImageWindow>(0, child, 2, 2, 32, 1, 1, InputOutput, 0, visual);
	auto partial = std::make_shared<ImageWindow>(0, parent, 4, 3, 32, 5, 4, InputOutput, 0, visual);
	auto unmapped = std::make_shared<ImageWindow>(0, parent, 2, 2, 32, 0, 0, InputOutput, 0, visual);
	auto otherDepth = std::make_shared<ImageWindow>(0, parent, 2, 2, 24, 0, 0, InputOutput, 0, visual);
	std::vector<XWindowPtr> children = {child, nested, partial, unmapped, otherDepth};
	for (const auto& window : children) {
		window->isMapped = window != unmapped;
		window->addToParent();
	}
	XGCPtr gc = std::make_shared<XGC>(parent);
	for (U32 y = 0; y < 8; ++y) {
		for (U32 x = 0; x < 8; ++x) {
			testContext().memory->writed(TEST_HEAP_ADDRESS + (y * 8 + x) * 4, 0x100000 + y * 100 + x);
		}
	}
	auto upload = [&]() {
		if (parent->copyImageData(testContext().thread, gc, TEST_HEAP_ADDRESS, 32, 32, 1, 1, 1, 1, 5, 4) != Success) {
			testFail("X11 image upload failed");
		}
	};
	upload(); // ClipByChildren must not overwrite the child backing stores.
	for (const auto& window : children) {
		for (U32 i = 0; i < window->getDataSize(); ++i) {
			if (window->getData()[i]) testFail("ClipByChildren changed a child image");
		}
	}
	gc->values.subwindow_mode = IncludeInferiors;
	upload();
	for (const auto& window : children) {
		S32 ox = 0, oy = 0;
		window->windowToScreen(ox, oy);
		ox -= 50; oy -= 60;
		for (U32 y = 0; y < window->height(); ++y) {
			for (U32 x = 0; x < window->width(); ++x) {
				S32 px = ox + x, py = oy + y;
				U32 expected = window != unmapped && window != otherDepth && px >= 1 && px < 6 && py >= 1 && py < 5
					? 0x100000 + py * 100 + px : 0;
				U32 actual;
				memcpy(&actual, window->getData() + y * window->getBytesPerLine() + x * 4, 4);
				if (actual != expected) testFail("IncludeInferiors child pixel mismatch at %u,%u: %x != %x", x, y, actual, expected);
			}
		}
	}
	// Break the parent/child shared-pointer ownership in this isolated tree.
	for (auto it = children.rbegin(); it != children.rend(); ++it) (*it)->removeFromParent();
}

void testX11ClearArea() {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(paletteTestMutex);
    x11_init();
    testNewInstruction(0);
    initPaletteTestServer();
    auto server = XServer::getServer();
    auto& context = testContext();
    auto display = server->getDisplayDataByAddressOfDisplay(context.memory, server->openDisplay(context.thread));
    auto visual = std::make_shared<Visual>();
    visual->bits_per_rgb = 8;
    auto window = server->createNewWindow(display->displayId, server->getRoot(), 8, 6, 8, 0, 0, InputOutput, 0, visual);
    auto child = server->createNewWindow(display->displayId, window, 2, 1, 8, 1, 1, InputOutput, 1, visual);
    auto input = server->createNewWindow(display->displayId, window, 2, 2, 8, 6, 0, InputOnly, 0, visual);
    window->mapWindow(); child->mapWindow(); input->mapWindow();
    display->setEventMask(window->id, ExposureMask);
    display->setEventMask(child->id, ExposureMask);
    auto clear = [&](U32 id, S32 x, S32 y, U32 w, U32 h, U32 exposures) {
        CPU* cpu = context.cpu;
        U32 args[] = {display->displayAddress, id, (U32)x, (U32)y, w, h, exposures};
        for (U32 i = 0; i < 7; ++i) context.memory->writed(cpu->seg[SS].address + cpu->reg[4].u32 + (i + 1) * 4, args[i]);
        callX11(cpu, X11_CLEAR_AREA);
        return EAX;
    };
    auto pixel = [](const XDrawablePtr& drawable, U32 x, U32 y) {
        return drawable->getData()[y * drawable->getBytesPerLine() + x];
    };
    memset(window->getData(), 9, window->getDataSize());
    if (clear(window->id, 0, 0, 0, 0, False) != Success || pixel(window, 0, 0) != 9)
        testFail("XClearArea default background None changed pixels");
    XSetWindowAttributes attributes;
    attributes.background_pixel = 42;
    if (window->setAttributes(nullptr, &attributes, CWBackPixel) != Success) testFail("Set background pixel failed");
    if (clear(window->id, -2, -1, 0, 0, True) != Success) testFail("XClearArea failed");
    for (U32 y = 0; y < 6; ++y) for (U32 x = 0; x < 8; ++x) {
        U8 expected = x >= 1 && x < 5 && y >= 1 && y < 4 ? 9 : 42;
        if (pixel(window, x, y) != expected) testFail("XClearArea child/border clipping mismatch at %u,%u", x, y);
    }
    if (pixel(child, 0, 0)) testFail("XClearArea changed child backing store");
    GuestXEvent event;
    U32 exposedPixels = 0, eventCount = 0;
    S32 remaining = -1;
    while (display->findAndRemoveEvent(window->id, Expose, event)) {
        if (eventCount && event.xexpose.count != remaining - 1) testFail("XClearArea exposure count mismatch");
        remaining = event.xexpose.count;
        ++eventCount;
        for (S32 y = event.xexpose.y; y < event.xexpose.y + event.xexpose.height; ++y)
            for (S32 x = event.xexpose.x; x < event.xexpose.x + event.xexpose.width; ++x)
                if (x < 0 || x >= 8 || y < 0 || y >= 6 || (x >= 1 && x < 5 && y >= 1 && y < 4))
                    testFail("XClearArea exposed outside the clear region");
        exposedPixels += event.xexpose.width * event.xexpose.height;
    }
    if (!eventCount || remaining || exposedPixels != 36 || display->findAndRemoveEvent(child->id, Expose, event))
        testFail("XClearArea exposure coverage or child isolation failed");

    attributes.background_pixmap = 0;
    window->setAttributes(nullptr, &attributes, CWBackPixmap);
    clear(window->id, 5, 4, 1, 1, True);
    if (pixel(window, 5, 4) != 42 || !display->findAndRemoveEvent(window->id, Expose, event) ||
        event.xexpose.x != 5 || event.xexpose.y != 4 || event.xexpose.width != 1 || event.xexpose.height != 1)
        testFail("XClearArea background None did not preserve pixels and expose");
    attributes.background_pixel = 0;
    window->setAttributes(nullptr, &attributes, CWBackPixel);
    clear(window->id, 5, 4, 0, 0, False);
    if (pixel(window, 5, 4) || pixel(window, 7, 5) || pixel(window, 0, 0) != 42 ||
        display->findAndRemoveEvent(window->id, Expose, event)) testFail("XClearArea zero extents or solid black failed");
    clear(window->id, 8, 6, 0, 0, True);
    clear(window->id, INT32_MIN, INT32_MIN, 1, 1, True);
    if (display->findAndRemoveEvent(window->id, Expose, event)) testFail("XClearArea empty region exposed");

    auto tile = server->createNewPixmap(3, 2, 8, visual);
    for (U32 y = 0; y < 2; ++y) for (U32 x = 0; x < 3; ++x) tile->getData()[y * tile->getBytesPerLine() + x] = (U8)(1 + y * 3 + x);
    attributes.background_pixmap = tile->id;
    window->setAttributes(nullptr, &attributes, CWBackPixmap);
    server->removePixmap(tile->id); // The background retains this resource.
    clear(window->id, 0, 0, UINT32_MAX, UINT32_MAX, False);
    if (pixel(window, 7, 5) != 5 || pixel(window, 0, 0) != 1) testFail("XClearArea tiled background or extent overflow failed");
    attributes.background_pixmap = 1; // ParentRelative, includes child border offset.
    child->setAttributes(nullptr, &attributes, CWBackPixmap);
    clear(child->id, 0, 0, 0, 0, False);
    if (pixel(child, 0, 0) != 3 || pixel(child, 1, 0) != 1) testFail("XClearArea ParentRelative tile alignment failed");
    attributes.background_pixel = 17;
    window->setAttributes(nullptr, &attributes, CWBackPixel);
    clear(child->id, 0, 0, 0, 0, False);
    if (pixel(child, 0, 0) != 17) testFail("XClearArea ParentRelative did not follow changed parent background");
    child->unmapWindow();
    clear(window->id, 1, 1, 1, 1, False);
    if (pixel(window, 1, 1) != 17) testFail("XClearArea clipped an unmapped child");
    if (clear(0xffffffff, 0, 0, 1, 1, False) != BadWindow ||
        clear(input->id, 0, 0, 1, 1, False) != BadMatch || clear(window->id, 0, 0, 1, 1, 2) != BadValue)
        testFail("XClearArea did not reject invalid arguments");
    server->closeDisplay(context.thread, display);
}

void testX11MapBackground() {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(paletteTestMutex);
    x11_init();
    testNewInstruction(0);
    initPaletteTestServer();
    auto server = XServer::getServer();
    auto& context = testContext();
    auto display = server->getDisplayDataByAddressOfDisplay(context.memory, server->openDisplay(context.thread));
    auto visual = std::make_shared<Visual>();
    visual->bits_per_rgb = 8;
    auto window = server->createNewWindow(display->displayId, server->getRoot(), 8, 6, 8, 0, 0, InputOutput, 0, visual);
    display->setEventMask(window->id, ExposureMask | StructureNotifyMask);
    XSetWindowAttributes attributes;
    attributes.background_pixel = 42;
    window->setAttributes(nullptr, &attributes, CWBackPixel);
    auto checkBackground = [&](U8 expected) {
        for (U32 y = 0; y < window->height(); ++y) for (U32 x = 0; x < window->width(); ++x)
            if (window->getData()[y * window->getBytesPerLine() + x] != expected)
                testFail("Mapped background mismatch at %u,%u", x, y);
    };
    window->mapWindow();
    checkBackground(42);
    GuestXEvent event;
    if (!display->findAndRemoveEvent(window->id, MapNotify, event) ||
        !display->findAndRemoveEvent(window->id, Expose, event) ||
        display->findAndRemoveEvent(window->id, Expose, event))
        testFail("Mapping should notify and expose once");

    memset(window->getData(), 99, window->getDataSize());
    window->mapWindow();
    checkBackground(99);
    if (display->findAndRemoveEvent(window->id, MapNotify, event) ||
        display->findAndRemoveEvent(window->id, Expose, event))
        testFail("Mapping an already mapped window should do nothing");

    window->unmapWindow();
    attributes.background_pixel = 17;
    window->setAttributes(nullptr, &attributes, CWBackPixel);
    window->mapWindow();
    checkBackground(17);

    window->unmapWindow();
    auto tile = server->createNewPixmap(2, 1, 8, visual);
    tile->getData()[0] = 3;
    tile->getData()[1] = 7;
    attributes.background_pixmap = tile->id;
    window->setAttributes(nullptr, &attributes, CWBackPixmap);
    server->removePixmap(tile->id);
    window->mapWindow();
    for (U32 y = 0; y < window->height(); ++y) for (U32 x = 0; x < window->width(); ++x)
        if (window->getData()[y * window->getBytesPerLine() + x] != (x % 2 ? 7 : 3))
            testFail("Mapped background tile mismatch");
    server->closeDisplay(context.thread, display);
}

void testX11ImageScanlinePadding() {
    x11_init();
    testNewInstruction(0);
    CPU* cpu = testContext().cpu;
    KMemory* memory = cpu->memory;
    const struct { U32 width, depth, pad, suppliedPitch, expectedPitch; } cases[] = {
        {153, 32, 32, 0, 612}, // Wine's partial GDI text upload.
        {154, 24, 32, 0, 616}, {1, 32, 32, 0, 4},
        {5, 16, 32, 0, 12}, {3, 8, 32, 0, 4},
        {3, 8, 16, 0, 4}, {3, 8, 8, 0, 3},
        {1, 1, 8, 0, 1}, {9, 1, 8, 0, 2},
        {17, 1, 16, 0, 4}, {33, 1, 32, 0, 8},
        {153, 32, 32, 1024, 1024} // Preserve an explicit client stride.
    };
    for (const auto& row : cases) {
        U32 args[] = {0, 0, row.depth, ZPixmap, 0, TEST_HEAP_ADDRESS,
            row.width, 3, row.pad, row.suppliedPitch};
        for (U32 i = 0; i < 10; ++i) {
            memory->writed(cpu->seg[SS].address + cpu->reg[4].u32 + (i + 1) * 4, args[i]);
        }
        callX11(cpu, X11_CREATE_IMAGE);
        U32 address = EAX;
        if (!address) { testFail("XCreateImage failed"); continue; }
        XImage image;
        XImage::read(memory, address, &image);
        if ((U32)image.bytes_per_line != row.expectedPitch) {
            testFail("XCreateImage width=%u depth=%u pad=%u stride=%d expected=%u",
                row.width, row.depth, row.pad, image.bytes_per_line, row.expectedPitch);
        }
        if (row.width == 153 && !row.suppliedPitch) {
            // A row-dependent pattern catches the observed shifted scanlines
            // through the actual image-upload operation, beyond header checks.
            for (U32 y = 0; y < 3; ++y) {
                for (U32 x = 0; x < 153; ++x) {
                    memory->writed(TEST_HEAP_ADDRESS + (y * 153 + x) * 4, 0x11000000 + y * 0x10000 + x);
                }
            }
            VisualPtr visual = std::make_shared<Visual>();
            visual->bits_per_rgb = 32;
            auto drawable = std::make_shared<XDrawable>(153, 3, 32, visual, false, false);
            auto gc = std::make_shared<XGC>(drawable);
            if (drawable->putImage(cpu->thread, gc, &image, 0, 0, 0, 0, 153, 3) != Success) {
                testFail("XCreateImage test upload failed");
            }
            U32 incorrect = 0;
            for (U32 y = 0; y < 3; ++y) {
                for (U32 x = 0; x < 153; ++x) {
                    U32 pixel;
                    memcpy(&pixel, drawable->getData() + y * drawable->getBytesPerLine() + x * 4, 4);
                    incorrect += pixel != 0x11000000 + y * 0x10000 + x;
                }
            }
            if (incorrect) testFail("XCreateImage shifted %u uploaded pixels", incorrect);
        }
        cpu->thread->process->free(address);
    }
}

void testXInputValuatorLayout() {
	testNewInstruction(0);
	KMemory* memory = testContext().memory;
	const U32 address = TEST_HEAP_ADDRESS;
	for (U32 offset = 0; offset < 52; offset += 4) memory->writed(address + offset, 0xcccccccc);
	XIValuatorClassInfo::write(memory, address, XIValuatorClass, 7, 1, 42, -10.5, 123.25, 17.75, 300, XIModeRelative);
	long2Double value;
	value.l = memory->readq(address + 32);
	if (value.d != 17.75 || memory->readd(address + 40) != 300 || memory->readd(address + 44) != XIModeRelative) {
		testFail("XInput valuator value, resolution, or relative mode has wrong guest ABI offset");
	}
	if (memory->readd(address + 48) != 0xcccccccc) testFail("XInput valuator write overran guest structure");
}

void testX11GetImageBounds() {
    testNewInstruction(0);
    auto visual = std::make_shared<Visual>();
    visual->bits_per_rgb = 8;
    XDrawable drawable(4, 2, 8, visual, false);
    for (U32 i = 0; i < 8; ++i) drawable.getData()[i] = (U8)(i + 1);
    auto capture = [&](S32 x, S32 y, U32 w, U32 h) {
        return drawable.getImage(testContext().thread, x, y, w, h, AllPlanes, ZPixmap, 0, 0, 0);
    };
    if (capture(0, 0, 0, 1) || capture(0, 0, 1, 0) || capture(0, 0, 0xffffffff, 2))
        testFail("XGetImage accepted an empty or overflowing image");
    // Last pixel of the last row: copying the padded stride would overread.
    U32 address = capture(3, 1, 1, 1);
    if (!address) { testFail("XGetImage rejected a valid edge pixel"); return; }
    XImage image;
    auto memory = testContext().memory;
    XImage::read(memory, address, &image);
    if (image.bytes_per_line != 4 || memory->readd(image.data) != 8)
        testFail("XGetImage edge pixel/padding incorrect");
    testContext().thread->process->free(image.data);
    testContext().thread->process->free(address);
    // A software cursor can save pixels across all four edges. Keep the
    // requested dimensions, fill missing pixels/padding, and copy only bounds.
    address = capture(-1, -1, 6, 4);
    if (!address) { testFail("XGetImage rejected a rectangle crossing drawable edges"); return; }
    XImage::read(memory, address, &image);
    if (image.width != 6 || image.height != 4 || image.bytes_per_line != 8)
        testFail("XGetImage changed the requested edge rectangle");
    for (U32 row = 0; row < 4; ++row) {
        for (U32 column = 0; column < 8; ++column) {
            U8 expected = row >= 1 && row <= 2 && column >= 1 && column <= 4 ?
                (U8)((row - 1) * 4 + column) : 0;
            if (memory->readb(image.data + row * 8 + column) != expected)
                testFail("XGetImage edge clipping/padding incorrect");
        }
    }
    testContext().thread->process->free(image.data);
    testContext().thread->process->free(address);
    address = capture(4, 2, 1, 1);
    if (!address) { testFail("XGetImage rejected an offscreen cursor rectangle"); return; }
    XImage::read(memory, address, &image);
    if (memory->readd(image.data)) testFail("XGetImage offscreen pixels were not cleared");
    testContext().thread->process->free(image.data);
    testContext().thread->process->free(address);
    drawable.setSize(0, 0);
    if (capture(0, 0, 1, 1)) testFail("XGetImage accepted an empty backing store");
    auto monoVisual = std::make_shared<Visual>();
    monoVisual->bits_per_rgb = 1;
    XDrawable mono(33, 1, 1, monoVisual, false);
    if (mono.getBytesPerLine() != 8) testFail("monochrome drawable lost a partial byte");
    memset(mono.getData(), 0xaa, mono.getDataSize());
    address = mono.getImage(testContext().thread, 1, 0, 32, 1, AllPlanes, ZPixmap, 0, 0, 0);
    if (!address) { testFail("XGetImage rejected a monochrome rectangle"); return; }
    XImage::read(memory, address, &image);
    if (memory->readd(image.data) != 0x55555555) testFail("XGetImage lost the monochrome bit offset");
    testContext().thread->process->free(image.data);
    testContext().thread->process->free(address);
}

void testX11MonochromeCopy() {
    // Keep a guard inside the allocation so the regression reports an error
    // deterministically instead of corrupting the test process's heap.
    class GuardedBitmap : public XDrawable {
    public:
        GuardedBitmap(U32 width, const VisualPtr& visual) : XDrawable(width, 32, 1, visual, false) {
            delete[] data;
            data = new U8[size + 8];
        }
        void setDirty() override { isDirty = true; }
    };
    testNewInstruction(0);
    auto visual = std::make_shared<Visual>();
    visual->bits_per_rgb = 1;
    auto check = [&](U32 bitmapWidth, S32 sx, S32 sy, U32 width, U32 height, S32 dx, S32 dy, bool same) {
        auto src = std::make_shared<GuardedBitmap>(bitmapWidth, visual);
        auto dst = same ? src : std::make_shared<GuardedBitmap>(bitmapWidth, visual);
        U32 size = src->getDataSize(), pitch = src->getBytesPerLine();
        for (U32 i = 0; i < size + 8; ++i) {
            src->getData()[i] = (U8)(i * 37 + 0x69);
            if (!same) dst->getData()[i] = (U8)(i * 13 + 0xa5);
        }
        std::vector<U8> before(src->getData(), src->getData() + size + 8);
        std::vector<U8> expected(dst->getData(), dst->getData() + size + 8);
        bool copied = false;
        // Build the expected result from the original pixels, including when
        // source and destination overlap. Leave all other bits/padding intact.
        for (S32 y = 0; y < 32; ++y) {
            for (S32 x = 0; x < (S32)bitmapWidth; ++x) {
                S64 rx = (S64)x - dx, ry = (S64)y - dy;
                S64 sourceX = sx + rx, sourceY = sy + ry;
                if (rx < 0 || ry < 0 || rx >= width || ry >= height ||
                    sourceX < 0 || sourceX >= bitmapWidth || sourceY < 0 || sourceY >= 32) continue;
                copied = true;
                U8 bit = (before[sourceY * pitch + sourceX / 8] >> (sourceX & 7)) & 1;
                U8& pixel = expected[y * pitch + x / 8];
                pixel = (pixel & ~(1 << (x & 7))) | (bit << (x & 7));
            }
        }
        if (dst->copy(testContext().thread, nullptr, src, sx, sy, width, height, dx, dy) != Success)
            testFail("monochrome copy failed");
        if (memcmp(dst->getData() + size, expected.data() + size, 8)) {
            testFail("monochrome copy overran the bitmap");
            return false;
        }
        if (memcmp(dst->getData(), expected.data(), size))
            testFail("monochrome copy changed pixels/padding: src=(%d,%d) dst=(%d,%d) size=%ux%u same=%d",
                sx, sy, dx, dy, width, height, same);
        if (!same && memcmp(src->getData(), before.data(), size + 8))
            testFail("monochrome copy modified its source");
        if (dst->isDirty != copied) testFail("monochrome copy dirty state incorrect");
        return true;
    };
    // Drowned God's 32x32 cursor: the old byte-rounded copy wrote one byte
    // beyond the final row while copying 31x31 pixels to (1,1).
    if (!check(32, 0, 0, 31, 31, 1, 1, false)) return;
    for (S32 srcBit = 0; srcBit < 8; ++srcBit) {
        for (S32 dstBit = 0; dstBit < 8; ++dstBit) {
            check(33, srcBit, 0, 25, 32, dstBit, 0, false);
        }
    }
    check(32, 0, 0, 31, 31, 1, 1, true);
    check(32, 1, 1, 31, 31, 0, 0, true);
    check(33, 2, 0, 27, 32, 5, 0, true);
    check(33, 5, 0, 27, 32, 2, 0, true);
    check(32, -2, -3, 40, 40, -1, -1, false);
    check(32, 30, 30, 8, 8, 0, 0, false);
    check(32, 0, 0, 8, 8, 30, 30, false);
    check(32, 32, 0, 1, 1, 0, 0, false);
    check(32, 0, 0, 1, 1, 32, 0, false);
    check(32, 0, 0, 0, 32, 1, 1, false);
    check(32, (-2147483647 - 1), (-2147483647 - 1), 0xffffffff, 0xffffffff,
        (-2147483647 - 1), (-2147483647 - 1), false);

    // Wine builds monochrome cursor masks with GXorReverse, then adds a
    // shifted shadow with GXor. Plain copies erase all-black cursors.
    auto src = std::make_shared<GuardedBitmap>(32, visual);
    auto dst = std::make_shared<GuardedBitmap>(32, visual);
    auto gc = std::make_shared<XGC>(dst);
    // The four low bits cover (src,dst) = (1,1), (1,0), (0,1), (0,0).
    // In this order each GX function's result is its own four-bit opcode.
    src->getData()[0] = 0x03;
    for (U32 op = GXclear; op <= GXset; ++op) {
        dst->getData()[0] = 0xa5;
        gc->values.function = op;
        if (dst->copy(testContext().thread, gc, src, 0, 0, 4, 1, 0, 0) != Success ||
            dst->getData()[0] != (0xa0 | op))
            testFail("monochrome copy ignored raster operation %u", op);
    }
    gc->values.function = GXor;
    gc->values.plane_mask = 0;
    dst->getData()[0] = 0x08;
    dst->copy(testContext().thread, gc, src, 0, 0, 4, 1, 1, 0);
    if (dst->getData()[0] != 0x08) testFail("monochrome copy ignored plane mask");
    gc->values.plane_mask = 1;
    gc->hasClipRects = true;
    XRectangle clip;
    clip.x = 2; clip.y = 0; clip.width = 1; clip.height = 1;
    gc->clip_rects = {clip};
    dst->copy(testContext().thread, gc, src, 0, 0, 4, 1, 1, 0);
    if (dst->getData()[0] != 0x0c) testFail("monochrome copy ignored destination clipping");
}

void testX11ImageReadback() {
    class ImageWindow : public XWindow {
    public:
        using XWindow::XWindow;
        void setDirty() override { isDirty = true; }
    };
    testNewInstruction(0);
    auto thread = testContext().thread;
    auto memory = thread->memory;
    for (U32 depth : {8u, 32u}) {
        auto visual = std::make_shared<Visual>();
        visual->bits_per_rgb = depth;
        auto root = std::make_shared<ImageWindow>(0, nullptr, 8, 6, depth, 50, 60, InputOutput, 0, visual);
        auto game = std::make_shared<ImageWindow>(0, root, 5, 4, depth, 1, 1, InputOutput, 0, visual);
        auto nested = std::make_shared<ImageWindow>(0, game, 4, 4, depth, 3, 2, InputOutput, 0, visual);
        auto overlap = std::make_shared<ImageWindow>(0, root, 2, 2, depth, 5, 3, InputOutput, 0, visual);
        auto partial = std::make_shared<ImageWindow>(0, root, 4, 3, depth, 6, 5, InputOutput, 0, visual);
        auto hidden = std::make_shared<ImageWindow>(0, root, 8, 6, depth, 0, 0, InputOutput, 0, visual);
        auto input = std::make_shared<ImageWindow>(0, root, 8, 6, depth, 0, 0, InputOnly, 0, visual);
        auto otherDepth = std::make_shared<ImageWindow>(0, root, 8, 6, depth + 1, 0, 0, InputOutput, 0, visual);
        std::vector<XWindowPtr> windows = {root, game, nested, overlap, partial, hidden, input, otherDepth};
        for (U32 i = 0; i < windows.size(); ++i) {
            auto window = windows[i];
            window->isMapped = window != hidden;
            if (window != root) window->addToParent();
            for (U32 y = 0; y < window->height(); ++y) for (U32 x = 0; x < window->width(); ++x) {
                U32 color = 11 + i * 11;
                memcpy(window->getData() + y * window->getBytesPerLine() + x * (depth / 8), &color, depth / 8);
            }
        }
        auto expected = [&](S32 x, S32 y) -> U32 {
            if (x < 0 || y < 0 || x >= 8 || y >= 6) return 0;
            U32 value = 11;
            if (x >= 1 && x < 6 && y >= 1 && y < 5) {
                value = 22;
                if (x >= 4 && y >= 3) value = 33;
            }
            if (x >= 5 && x < 7 && y >= 3 && y < 5) value = 44;
            if (x >= 6 && y == 5) value = 55;
            return value;
        };
        auto verify = [&]() {
            U32 address = root->getImage(thread, -1, -1, 10, 8, AllPlanes, ZPixmap, 0, 0, 0);
            XImage image;
            XImage::read(memory, address, &image);
            for (U32 y = 0; y < 8; ++y) for (U32 x = 0; x < 10; ++x) {
                U32 pixel = image.data + y * image.bytes_per_line + x * (depth / 8);
                U32 actual = depth == 8 ? memory->readb(pixel) : memory->readd(pixel);
                if (actual != expected(x - 1, y - 1)) testFail("Window readback depth=%u at %u,%u: %u", depth, x, y, actual);
            }
            thread->process->free(image.data);
            thread->process->free(address);
        };
        verify(); // Includes nested children, stacking, parent clipping and screen edges.
        auto gc = std::make_shared<XGC>(root);
        gc->values.subwindow_mode = IncludeInferiors;
        for (U32 i = 0; i < 6; ++i) memory->writed(TEST_HEAP_ADDRESS + i * 4, 0xcccccccc);
        for (S32 x : {0, 3, 5}) {
            U32 address = root->getImage(thread, x, 3, 3, 2, AllPlanes, ZPixmap, 0, 0, 0);
            XImage saved;
            XImage::read(memory, address, &saved);
            root->copyImageData(thread, gc, TEST_HEAP_ADDRESS, 3 * (depth / 8), depth, 0, 0, x, 3, 3, 2);
            root->putImage(thread, gc, &saved, 0, 0, x, 3, 3, 2);
            thread->process->free(saved.data);
            thread->process->free(address);
            verify(); // Repeated cursor movement must leave the visible background intact.
        }
        for (auto it = windows.rbegin(); it != windows.rend() - 1; ++it) (*it)->removeFromParent();
    }
}

void testX11PalettedDrawing() {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(paletteTestMutex);
    x11_init();
    testNewInstruction(0);
    initPaletteTestServer();
    auto visual = std::make_shared<Visual>();
    visual->bits_per_rgb = 8;
    auto server = XServer::getServer();
    auto drawable = server->createNewPixmap(5, 4, 8, visual);
    auto gc = server->createGC(drawable);
    auto thread = testContext().thread;
    auto memory = thread->memory;
    CPU* cpu = testContext().cpu;
    auto call = [&](U32 function, std::initializer_list<U32> args, U32 expected = Success) {
        U32 i = 1;
        for (U32 arg : args) memory->writed(cpu->seg[SS].address + cpu->reg[4].u32 + i++ * 4, arg);
        callX11(cpu, function);
        if (EAX != expected) testFail("Paletted drawing X11 call failed: %u", function);
    };
    auto pixel = [&](U32 x, U32 y) { return drawable->getData()[y * drawable->getBytesPerLine() + x]; };
    memset(drawable->getData(), 0xcc, drawable->getDataSize());
    gc->values.foreground = 73;
    drawable->fillRectangle(thread, gc, -2, -2, 4, 4);
    for (U32 y = 0; y < 4; y++) for (U32 x = 0; x < drawable->getBytesPerLine(); x++) {
        if (pixel(x, y) != (x < 2 && y < 2 ? 73 : 0xcc)) testFail("8-bit fill bounds/padding");
    }
    drawable->fillRectangle(thread, gc, 7, 7, 2, 2);
    gc->values.foreground = 42;
    drawable->drawLine(thread, gc, 4, 3, 4, -3);
    drawable->drawLine(thread, gc, 8, 3, -3, 3);
    for (U32 y = 0; y < 4; y++) if (pixel(4, y) != 42) testFail("8-bit reversed vertical line");
    for (U32 x = 0; x < 5; x++) if (pixel(x, 3) != 42) testFail("8-bit reversed horizontal line");
    gc->values.foreground = 99;
    gc->values.cap_style = CapNotLast;
    drawable->drawLine(thread, gc, 0, 3, 4, 3);
    if (pixel(3, 3) != 99 || pixel(4, 3) != 42) testFail("8-bit CapNotLast endpoint");
    gc->values.cap_style = CapButt;

    // The XFillRectangles guest ABI uses signed 16-bit origins and 8-byte records.
    U32 rects = TEST_HEAP_ADDRESS;
    memory->writew(rects, (U16)-1); memory->writew(rects + 2, 0);
    memory->writew(rects + 4, 2); memory->writew(rects + 6, 1);
    memory->writew(rects + 8, 3); memory->writew(rects + 10, 2);
    memory->writew(rects + 12, 2); memory->writew(rects + 14, 1);
    call(X11_FILL_RECTANGLES, {0, drawable->id, gc->id, rects, 2});
    if (pixel(0, 0) != 99 || pixel(3, 2) != 99 || pixel(4, 2) != 99) testFail("XFillRectangles guest layout");

    memory->writew(rects, 0); memory->writew(rects + 2, 0);
    memory->writew(rects + 4, 2); memory->writew(rects + 6, 1);
    call(X11_SET_CLIP_RECTANGLES, {0, gc->id, 1, 1, rects, 1, 0});
    gc->values.foreground = 17;
    drawable->fillRectangle(thread, gc, 0, 0, 5, 4);
    if (pixel(1, 1) != 17 || pixel(2, 1) != 17 || pixel(0, 0) != 99 || pixel(4, 3) != 42)
        testFail("8-bit GC clip rectangle/origin");
    call(X11_SET_CLIP_RECTANGLES, {0, gc->id, 0, 0, rects, 0, 0});
    gc->values.foreground = 18;
    drawable->fillRectangle(thread, gc, 0, 0, 5, 4);
    if (pixel(1, 1) != 17) testFail("Empty GC clip must suppress drawing");
    call(X11_SET_CLIP_MASK, {0, gc->id, None});

    // XSetDashes retains a complete pattern, expands odd lists, and rejects
    // invalid replacements without changing the existing GC.
    memory->writeb(rects, 3); memory->writeb(rects + 1, 2); memory->writeb(rects + 2, 1);
    call(X11_SET_DASHES, {0, gc->id, 5, rects, 3});
    if (gc->dashList != std::vector<U8>({3, 2, 1, 3, 2, 1}) || gc->values.dash_offset != 5)
        testFail("XSetDashes odd pattern/offset");
    memory->writeb(rects, 0);
    call(X11_SET_DASHES, {0, gc->id, 0, rects, 1}, BadValue);
    if (EAX != BadValue || gc->dashList[0] != 3 || gc->values.dash_offset != 5)
        testFail("XSetDashes accepted a zero length");
    call(X11_SET_DASHES, {0, gc->id, 0, rects, 0}, BadValue);
    if (EAX != BadValue) testFail("XSetDashes accepted an empty pattern");

    const U8 rops[] = {0, 0x12, 0x84, 0x96, 0x48, 0x5a, 0xcc, 0xde,
        0x21, 0x33, 0xa5, 0xb7, 0x69, 0x7b, 0xed, 0xff};
    for (U32 op = 0; op < 16; op++) {
        drawable->getData()[0] = 0x5a;
        gc->values.foreground = 0x96;
        gc->values.function = op;
        gc->values.plane_mask = 0x3c;
        drawable->fillRectangle(thread, gc, 0, 0, 1, 1);
        if (pixel(0, 0) != ((0x5a & ~0x3c) | (rops[op] & 0x3c))) testFail("8-bit raster operation %u", op);
    }
    server->removeGC(gc->id);
    server->removePixmap(drawable->id);
}

void testX11ImageRasterOperations() {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(paletteTestMutex);
    testNewInstruction(0);
    initPaletteTestServer();
    auto server = XServer::getServer();
    auto thread = testContext().thread;
    const U32 results[] = {0, 0x12, 0x84, 0x96, 0x48, 0x5a, 0xcc, 0xde,
        0xffffff21, 0xffffff33, 0xffffffa5, 0xffffffb7, 0xffffff69,
        0xffffff7b, 0xffffffed, 0xffffffff};
    for (U32 bits : {1u, 8u, 16u, 24u, 32u}) {
        auto visual = std::make_shared<Visual>(); visual->bits_per_rgb = bits;
        auto target = server->createNewPixmap(5, 3, bits, visual);
        auto gc = server->createGC(target);
        U32 limit = bits == 32 ? 0xffffffff : (1u << bits) - 1;
        U32 pitch = target->getBytesPerLine();
        auto write = [&](U8* data, U32 x, U32 y, U32 value) {
            if (bits == 1) {
                U8 mask = (U8)(1 << (x & 7));
                U8& pixel = data[y * pitch + x / 8];
                pixel = (pixel & ~mask) | ((value & 1) << (x & 7));
            } else memcpy(data + y * pitch + x * (bits / 8), &value, bits / 8);
        };
        auto pixel = [&](U32 x, U32 y) {
            const U8* row = target->getData() + y * pitch;
            if (bits == 1) return (U32)((row[x / 8] >> (x & 7)) & 1);
            U32 value = 0; memcpy(&value, row + x * (bits / 8), bits / 8); return value;
        };
        std::vector<U8> source(target->getDataSize(), 0);
        for (U32 y = 0; y < 3; ++y) for (U32 x = 0; x < 5; ++x) write(source.data(), x, y, 0x96);
        thread->memory->memcpy(TEST_HEAP_ADDRESS, source.data(), (U32)source.size());
        XImage image{};
        image.data = TEST_HEAP_ADDRESS; image.bytes_per_line = pitch; image.bits_per_pixel = bits;
        XRectangle clip; clip.x = 0; clip.y = 0; clip.width = 5; clip.height = 3;
        for (bool clipped : {false, true}) {
            gc->hasClipRects = clipped;
            if (clipped) gc->clip_rects = {clip};
            for (U32 mask : {0xffffffffu, 0x3cu}) for (U32 op = 0; op < 16; ++op) {
                for (U32 y = 0; y < 3; ++y) for (U32 x = 0; x < 5; ++x) write(target->getData(), x, y, 0x5a);
                gc->values.function = op; gc->values.plane_mask = mask;
                if (target->putImage(thread, gc, &image, 1, 1, 1, 1, 3, 1) != Success)
                    testFail("%u-bit image raster operation %u rejected", bits, op);
                U32 expected = ((0x5a & ~mask) | (results[op] & mask)) & limit;
                for (U32 y = 0; y < 3; ++y) for (U32 x = 0; x < 5; ++x) {
                    if (pixel(x, y) != (y == 1 && x >= 1 && x < 4 ? expected : 0x5a & limit))
                        testFail("%u-bit image raster operation %u mask %x clipped %d at %u,%u", bits, op, mask, clipped, x, y);
                }
            }
        }
        // Clipping must use destination coordinates, including a negative
        // destination and a source bitmap that starts between byte boundaries.
        for (U32 y = 0; y < 3; ++y) for (U32 x = 0; x < 5; ++x) write(target->getData(), x, y, 0x5a);
        gc->values.function = GXcopy; gc->values.plane_mask = 0xffffffff;
        clip.x = 2; clip.y = 1; clip.width = 1; clip.height = 1;
        gc->hasClipRects = true; gc->clip_rects = {clip};
        if (target->putImage(thread, gc, &image, 0, 0, -1, 1, 5, 1) != Success)
            testFail("%u-bit clipped image upload rejected", bits);
        if (pixel(1, 1) != (0x5a & limit) || pixel(2, 1) != (0x96 & limit) || pixel(3, 1) != (0x5a & limit))
            testFail("%u-bit image upload ignored GC clipping", bits);
        if (bits == 8) {
            // Shift an exact-fit clip by one pixel to exercise both paths.
            // The pitches differ and each source row has distinct bytes.
            const U8 rows[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
            thread->memory->memcpy(TEST_HEAP_ADDRESS, rows, sizeof(rows));
            image.bytes_per_line = 6;
            clip.x = -1; clip.y = -1; clip.width = 4; clip.height = 2;
            gc->clip_rects = {clip};
            gc->values.clip_y_origin = 2;
            for (S32 origin : {1, 2}) {
                gc->values.clip_x_origin = origin;
                memset(target->getData(), 0xcc, target->getDataSize());
                if (target->putImage(thread, gc, &image, 1, 0, -1, 1, 5, 2) != Success)
                    testFail("8-bit bounded row copy rejected");
                for (U32 y = 0; y < 3; ++y) for (U32 x = 0; x < pitch; ++x) {
                    bool visible = y >= 1 && x >= (U32)(origin - 1) && x < 4;
                    U8 expected = visible ? rows[(y - 1) * 6 + x + 2] : 0xcc;
                    if (target->getData()[y * pitch + x] != expected)
                        testFail("8-bit row copy origin %d at %u,%u", origin, x, y);
                }
            }
        }
        if (bits == 1) {
            // An unaligned bitmap copy must preserve neighboring bits and
            // must not round the source offset up to the next byte.
            gc->hasClipRects = false;
            source.assign(source.size(), 0);
            source[pitch] = 0x12;
            thread->memory->memcpy(TEST_HEAP_ADDRESS, source.data(), (U32)source.size());
            memset(target->getData(), 0xff, target->getDataSize());
            target->putImage(thread, gc, &image, 1, 1, 0, 0, 4, 1);
            if (target->getData()[0] != 0xf9 || target->getData()[pitch] != 0xff)
                testFail("monochrome image upload lost bit alignment or neighboring pixels");
        }
        server->removeGC(gc->id); server->removePixmap(target->id);
    }
}

void testX11PatternFills() {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(paletteTestMutex);
    initPaletteTestServer();
    auto server = XServer::getServer();
    for (U32 bits : {1u, 8u, 16u, 32u}) {
        auto visual = std::make_shared<Visual>(); visual->bits_per_rgb = bits;
        auto bitmapVisual = std::make_shared<Visual>(); bitmapVisual->bits_per_rgb = 1;
        auto target = server->createNewPixmap(7, 5, bits, visual);
        auto tile = server->createNewPixmap(3, 2, bits, visual);
        auto stipple = server->createNewPixmap(3, 2, 1, bitmapVisual);
        auto gc = server->createGC(target);
        auto pixel = [&](const XDrawablePtr& image, U32 x, U32 y) {
            U8* row = image->getData() + y * image->getBytesPerLine();
            U32 value = 0;
            if (image->getBitsPerPixel() == 1) value = (row[x / 8] >> (x & 7)) & 1;
            else memcpy(&value, row + x * (image->getBitsPerPixel() / 8), image->getBitsPerPixel() / 8);
            return value;
        };
        for (U32 y = 0; y < 2; y++) for (U32 x = 0; x < 3; x++) {
            U32 value = 1 + x + y * 3;
            if (bits == 1) tile->getData()[y * tile->getBytesPerLine()] |= (value & 1) << x;
            else memcpy(tile->getData() + y * tile->getBytesPerLine() + x * (bits / 8), &value, bits / 8);
        }
        stipple->getData()[0] = 5; stipple->getData()[stipple->getBytesPerLine()] = 2;
        XGCValues values = gc->values;
        values.tile = tile->id; values.stipple = stipple->id;
        gc->updateValues(GCTile | GCStipple, &values);
        server->removePixmap(tile->id); server->removePixmap(stipple->id);
        gc->values.ts_x_origin = 4; gc->values.ts_y_origin = -3;
        gc->values.fill_style = FillTiled;
        memset(target->getData(), 0xcc, target->getDataSize());
        if (target->fillRectangle(nullptr, gc, -2, -1, 12, 8) != Success) testFail("%u-bit tile fill failed", bits);
        for (U32 y = 0; y < 5; y++) for (U32 x = 0; x < 7; x++) {
            if (pixel(target, x, y) != pixel(tile, (x + 2) % 3, (y + 3) % 2)) testFail("%u-bit tile origin/repetition/lifetime", bits);
        }
        // Empty and offscreen rectangles leave both pixels and row padding intact.
        std::vector<U8> before(target->getData(), target->getData() + target->getDataSize());
        target->fillRectangle(nullptr, gc, 20, 20, 2, 2);
        target->fillRectangle(nullptr, gc, 0, 0, 0, 5);
        if (memcmp(before.data(), target->getData(), before.size())) testFail("%u-bit empty fill changed pixels", bits);
        for (U32 y = 0; y < 5; y++) {
            U32 used = (7 * bits + 7) / 8;
            for (U32 x = used; x < target->getBytesPerLine(); x++)
                if (target->getData()[y * target->getBytesPerLine() + x] != 0xcc) testFail("%u-bit tile changed row padding", bits);
        }
        // A retained tile must be ignored for solid brushes.
        gc->values.fill_style = FillSolid; gc->values.foreground = 0x96;
        const U32 rops[] = {0, 0x12, 0x84, 0x96, 0x48, 0x5a, 0xcc, 0xde,
            ~0xdeu, ~0xccu, ~0x5au, 0x96u | ~0x5au, ~0x96u, ~0x96u | 0x5au, ~0x12u, 0xffffffff};
        for (U32 op = 0; op < 16; op++) {
            memset(target->getData(), 0, target->getDataSize());
            target->getData()[0] = 0x5a;
            gc->values.function = op; gc->values.plane_mask = bits == 1 ? 1 : 0x3c;
            target->fillRectangle(nullptr, gc, 0, 0, 1, 1);
            U32 expected = bits == 1 ? (rops[op] & 1) : ((0x5a & ~0x3c) | (rops[op] & 0x3c));
            if (pixel(target, 0, 0) != expected) testFail("%u-bit patterned GC solid raster operation %u", bits, op);
        }
        gc->values.function = GXcopy; gc->values.plane_mask = 0xffffffff;
        gc->values.foreground = 3; gc->values.background = 4;
        XRectangle clip; clip.x = 0; clip.y = 0; clip.width = 4; clip.height = 2;
        gc->hasClipRects = true; gc->clip_rects = {clip};
        gc->values.clip_x_origin = 1; gc->values.clip_y_origin = 2;
        for (S32 style : {FillTiled, FillStippled, FillOpaqueStippled}) {
            gc->values.fill_style = style;
            memset(target->getData(), 0, target->getDataSize());
            target->fillRectangle(nullptr, gc, 0, 0, 7, 5);
            for (U32 y = 0; y < 5; y++) for (U32 x = 0; x < 7; x++) {
                U32 expected = 0;
                if (x >= 1 && x < 5 && y >= 2 && y < 4) {
                    U32 tx = (x + 2) % 3, ty = (y + 3) % 2;
                    expected = style == FillTiled ? pixel(tile, tx, ty) : pixel(stipple, tx, ty) ? 3 : style == FillOpaqueStippled ? 4 : 0;
                }
                if (bits == 1) expected &= 1;
                if (pixel(target, x, y) != expected) testFail("%u-bit fill style %d clip/origin", bits, style);
            }
        }
        gc->clip_rects.clear();
        memset(target->getData(), 0, target->getDataSize());
        target->fillRectangle(nullptr, gc, 0, 0, 7, 5);
        if (pixel(target, 1, 2)) testFail("Empty pattern clip should suppress painting");
        server->removeGC(gc->id); server->removePixmap(target->id);
    }
}

void testX11HiddenWindowInvalidation() {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(paletteTestMutex);
    x11_init();
    testNewInstruction(0);
    initPaletteTestServer();
    auto server = XServer::getServer();
    auto visual = std::make_shared<Visual>();
    visual->bits_per_rgb = 8;
    auto window = server->createNewWindow(0, nullptr, 2, 2, 8, 0, 0, InputOutput, 0, visual);
    auto gc = server->createGC(window);
    gc->values.foreground = 42;
    window->fillRectangle(nullptr, gc, 0, 0, 2, 2);

    // A presentation consumes the display request but skips unmapped windows.
    // Their backing pixels remain dirty until they can actually be drawn.
    server->isDisplayDirty = false;
    window->draw();
    if (!window->isDirty) testFail("Hidden window lost its pending pixels");
    window->mapWindow();
    if (!server->isDisplayDirty) testFail("Mapping an already-dirty window did not request a redraw");

    window->unmapWindow();
    server->isDisplayDirty = false;
    window->draw();
    gc->values.foreground = 73;
    window->fillRectangle(nullptr, gc, 0, 0, 2, 2);
    if (!server->isDisplayDirty) testFail("Updating an already-dirty window did not request a redraw");
    server->removeGC(gc->id);
    server->destroyWindow(window->id);
}

void testX11RaisedTransientWindow() {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(paletteTestMutex);
    x11_init();
    testNewInstruction(0);
    initPaletteTestServer();
    auto server = XServer::getServer();
    auto visual = std::make_shared<Visual>();
    visual->bits_per_rgb = 8;
    const auto& root = server->getRoot();
    auto owner = server->createNewWindow(0, root, 1, 1, 8, 0, 0, InputOutput, 0, visual);
    auto background = server->createNewWindow(0, root, 8, 8, 8, 0, 0, InputOutput, 0, visual);
    auto dialog = server->createNewWindow(0, root, 2, 2, 8, 2, 2, InputOutput, 0, visual);
    dialog->setTransient(owner->id);
    owner->mapWindow();
    background->mapWindow();
    XWindowChanges changes = {};
    changes.stack_mode = 0; // Above
    background->configure(CWStackMode, &changes);

    // ConfigureWindow changes this X sibling's position, even while unmapped.
    // WM_TRANSIENT_FOR does not make its owner an X parent or raise that owner.
    dialog->configure(CWStackMode, &changes);
    if (root->getWindowFromPoint(0, 0) != background)
        testFail("Raising a hidden transient also raised its owner");
    dialog->mapWindow();
    if (root->getWindowFromPoint(2, 2) != dialog)
        testFail("Mapped transient did not retain its configured stacking position");
    background->configure(CWStackMode, &changes);
    server->setInputFocus(nullptr, background->id, RevertToParent, 0);
    U32 staleTime = server->getEventTime() - 100;
    if (!staleTime) --staleTime;
    dialog->configure(CWStackMode, &changes);
    server->setInputFocus(nullptr, dialog->id, RevertToParent, staleTime);
    if (server->getInputFocusWindow() != background || root->getWindowFromPoint(2, 2) != dialog)
        testFail("Rejected focus request changed the independent transient raise");
    if (root->getWindowFromPoint(0, 0) != background)
        testFail("Raising a transient also raised its owner");
    server->setInputFocus(nullptr, dialog->id, RevertToParent, 0);
    if (server->getInputFocusWindow() != dialog || root->getWindowFromPoint(0, 0) != background)
        testFail("Accepting input focus changed owner stacking");

    auto sibling = server->createNewWindow(0, root, 2, 2, 8, 2, 2, InputOutput, 0, visual);
    sibling->setTransient(owner->id);
    sibling->mapWindow();
    if (root->getWindowFromPoint(2, 2) != sibling)
        testFail("Newer transient was not above its sibling");
    dialog->configure(CWStackMode, &changes);
    if (root->getWindowFromPoint(2, 2) != dialog)
        testFail("Raising a transient did not update sibling order");
    auto nested = server->createNewWindow(0, root, 2, 2, 8, 2, 2, InputOutput, 0, visual);
    nested->setTransient(dialog->id);
    nested->mapWindow();
    background->configure(CWStackMode, &changes);
    if (root->getWindowFromPoint(2, 2) != background)
        testFail("Unrelated window could not be raised above transients");
    server->isDisplayDirty = false;
    nested->configure(CWStackMode, &changes);
    if (root->getWindowFromPoint(2, 2) != nested || !server->isDisplayDirty)
        testFail("Raising a nested transient did not redraw it at the top");
    // Drawing and hit testing must use the same actual X sibling order.
    std::vector<U32> drawOrder;
    std::function<void(const XWindowPtr&)> visit = [&](const XWindowPtr& window) {
        drawOrder.push_back(window->id);
        window->iterateMappedChildrenBackToFront([&](const XWindowPtr& child) {
            visit(child);
            return true;
        });
    };
    visit(root);
    if (drawOrder.back() != nested->id ||
            vectorIndexOf(drawOrder, owner->id) > vectorIndexOf(drawOrder, background->id) ||
            vectorIndexOf(drawOrder, dialog->id) > vectorIndexOf(drawOrder, background->id))
        testFail("Raising a transient moved its owners in the drawing order");
    owner->unmapWindow();
    if (root->getWindowFromPoint(2, 2) != nested)
        testFail("Unmapping an owner hid an independently mapped transient");
    server->setInputFocus(nullptr, PointerRoot, RevertToPointerRoot, 0);
    server->destroyWindow(nested->id);
    server->destroyWindow(sibling->id);
    server->destroyWindow(dialog->id);
    server->destroyWindow(background->id);
    server->destroyWindow(owner->id);
}

void testX11DialogFocusRevert() {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(paletteTestMutex);
    x11_init();
    testNewInstruction(0);
    initPaletteTestServer();
    auto server = XServer::getServer();
    auto visual = std::make_shared<Visual>();
    visual->bits_per_rgb = 8;
    const XWindowPtr& root = server->getRoot();
    auto owner = server->createNewWindow(0, root, 4, 4, 8, 0, 0, InputOutput, 0, visual);
    auto dialog = server->createNewWindow(0, root, 2, 2, 8, 1, 1, InputOutput, 0, visual);
    auto plain = server->createNewWindow(0, root, 2, 2, 8, 1, 1, InputOutput, 0, visual);
    dialog->setTransient(owner->id);
    owner->mapWindow();
    dialog->mapWindow();
    plain->mapWindow();

    // Wine focuses its windows with RevertToParent. Like a window manager, the server must give
    // focus back to a closing dialog's owner; the parent of a top-level dialog is the root, and
    // Wine then treats the owner as deactivated (a fullscreen game minimizes itself).
    if (server->setInputFocus(nullptr, dialog->id, RevertToParent, 0) != Success || server->getInputFocusWindow() != dialog)
        testFail("Could not focus the dialog");
    dialog->unmapWindow();
    if (server->getInputFocusWindow() != owner) testFail("Closing a dialog did not focus its owner window");

    // Explicit None and PointerRoot policies must also be honored for transients.
    dialog->mapWindow();
    if (server->setInputFocus(nullptr, dialog->id, RevertToNone, 0) != Success)
        testFail("Could not focus the dialog with RevertToNone");
    dialog->unmapWindow();
    U32 revertTo;
    U32 focus = server->getInputFocus(revertTo);
    if (focus != None || revertTo != RevertToNone)
        testFail("RevertToNone: got focus=%u (owner=%u), revert=%u; expected None", focus, owner->id, revertTo);

    dialog->mapWindow();
    if (server->setInputFocus(nullptr, dialog->id, RevertToPointerRoot, 0) != Success)
        testFail("Could not focus the dialog with RevertToPointerRoot");
    dialog->unmapWindow();
    focus = server->getInputFocus(revertTo);
    if (focus != PointerRoot || revertTo != RevertToPointerRoot)
        testFail("RevertToPointerRoot did not preserve the requested policy");

    // A window without an owner still reverts to its parent.
    if (server->setInputFocus(nullptr, plain->id, RevertToParent, 0) != Success || server->getInputFocusWindow() != plain)
        testFail("Could not focus the plain window");
    plain->unmapWindow();
    if (server->getInputFocusWindow() != root) testFail("RevertToParent did not focus the parent");

    server->setInputFocus(nullptr, PointerRoot, RevertToPointerRoot, 0);
    server->destroyWindow(dialog->id);
    server->destroyWindow(plain->id);
    server->destroyWindow(owner->id);
}

void testX11DisplayWindowCleanup() {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(paletteTestMutex);
    x11_init();
    testNewInstruction(0);
    initPaletteTestServer();
    auto server = XServer::getServer();
    auto& context = testContext();
    auto first = server->getDisplayDataByAddressOfDisplay(context.memory, server->openDisplay(context.thread));
    auto second = server->getDisplayDataByAddressOfDisplay(context.memory, server->openDisplay(context.thread));
    auto visual = std::make_shared<Visual>();
    visual->bits_per_rgb = 8;
    auto root = server->getRoot();
    auto owner = server->createNewWindow(first->displayId, root, 8, 8, 8, 0, 0, InputOutput, 0, visual);
    auto child = server->createNewWindow(second->displayId, owner, 2, 2, 8, 1, 1, InputOutput, 0, visual);
    auto survivor = server->createNewWindow(second->displayId, root, 4, 4, 8, 20, 20, InputOutput, 0, visual);
    owner->mapWindow(); child->mapWindow(); survivor->mapWindow();
    server->setInputFocus(nullptr, child->id, RevertToParent, 0);

    server->closeDisplay(context.thread, first);
    if (server->getWindow(owner->id) || server->getWindow(child->id) || owner->mapped() || child->mapped())
        testFail("Closing a display retained its window or another client's inferior");
    if (server->getInputFocusWindow() != root)
        testFail("Closing a display retained focus on its destroyed window");
    if (!server->getWindow(survivor->id) || !survivor->mapped() || !server->getDisplayDataById(second->displayId))
        testFail("Closing a display destroyed an unrelated window or connection");

    server->processExit(context.process->id);
    if (server->getDisplayDataById(second->displayId) || server->getWindow(survivor->id) || survivor->mapped())
        testFail("Process exit left a ghost window or display connection");
    if (server->getWindow(root->id) != root)
        testFail("Display cleanup destroyed the server root");
    // Keep the shared test server usable if a regression fails above.
    server->setInputFocus(nullptr, PointerRoot, RevertToPointerRoot, 0);
    server->destroyWindow(child->id); server->destroyWindow(owner->id); server->destroyWindow(survivor->id);
}

void testX11WindowAttributes() {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(paletteTestMutex);
    x11_init();
    testNewInstruction(0);
    initPaletteTestServer();
    auto server = XServer::getServer();
    auto& context = testContext();
    CPU* cpu = context.cpu;
    auto memory = context.memory;
    auto first = server->getDisplayDataByAddressOfDisplay(memory, server->openDisplay(context.thread));
    auto second = server->getDisplayDataByAddressOfDisplay(memory, server->openDisplay(context.thread));
    auto root = server->getRoot();
    auto parent = server->createNewWindow(first->displayId, root, 80, 60, root->getDepth(), 10, 20, InputOutput, 0, root->getVisual());
    auto child = server->createNewWindow(first->displayId, parent, 20, 30, root->getDepth(), -7, 11, InputOutput, 2, root->getVisual());
    first->setEventMask(child->id, StructureNotifyMask);
    second->setEventMask(child->id, ExposureMask);
    U32 output = TEST_HEAP_ADDRESS;
    auto query = [&](const DisplayDataPtr& client, U32 window, U32 state) {
        memory->writed(output + 92, 0xdeadbeef);
        U32 args[] = {client->displayAddress, window, output};
        for (U32 i = 0; i < 3; ++i) memory->writed(cpu->seg[SS].address + cpu->reg[4].u32 + (i + 1) * 4, args[i]);
        callX11(cpu, X11_GET_WINDOW_ATTRIBUTES);
        if (!EAX || memory->readd(output + 68) != state || memory->readd(output + 92) != 0xdeadbeef)
            testFail("XGetWindowAttributes returned the wrong status, map state or ABI size");
    };
    query(first, child->id, 0); // IsUnmapped
    if ((S32)memory->readd(output) != -7 || memory->readd(output + 4) != 11 ||
        memory->readd(output + 8) != 20 || memory->readd(output + 12) != 30 ||
        memory->readd(output + 16) != 2 || memory->readd(output + 20) != root->getDepth())
        testFail("XGetWindowAttributes returned incorrect parent-relative geometry");
    U32 firstVisual = memory->readd(output + 24), firstScreen = memory->readd(output + 88);
    if (memory->readd(output + 28) != root->id || memory->readd(output + 32) != InputOutput ||
        memory->readd(output + 60) != root->colorMap->id ||
        memory->readd(output + 72) != (StructureNotifyMask | ExposureMask) ||
        memory->readd(output + 76) != StructureNotifyMask)
        testFail("XGetWindowAttributes returned incorrect window or event attributes");
    query(second, child->id, 0);
    U32 secondVisual = memory->readd(output + 24), secondScreen = memory->readd(output + 88);
    if (!firstVisual || !secondVisual || firstVisual == secondVisual || firstScreen == secondScreen ||
        X11_READD(Visual, firstVisual, visualid) != child->getVisual()->visualid ||
        X11_READD(Visual, secondVisual, visualid) != child->getVisual()->visualid ||
        X11_READD(Screen, firstScreen, display) != first->displayAddress ||
        X11_READD(Screen, secondScreen, display) != second->displayAddress ||
        memory->readd(output + 76) != ExposureMask)
        testFail("XGetWindowAttributes did not use the querying client's display");
    child->mapWindow(); query(first, child->id, 1); // IsUnviewable: parent is hidden.
    parent->mapWindow(); query(second, child->id, 2); // IsViewable
    parent->unmapWindow(); query(second, child->id, 1);
    parent->mapWindow();
    child->unmapWindow(); query(second, child->id, 0);
    // Pending UnmapNotify events must not obscure the current map state.
    child->mapWindow(); query(second, child->id, 2);
    server->destroyWindow(child->id);
    callX11(cpu, X11_GET_WINDOW_ATTRIBUTES);
    if (EAX) testFail("XGetWindowAttributes reported success for a destroyed window");
    server->destroyWindow(parent->id);
    server->closeDisplay(context.thread, second);
    server->closeDisplay(context.thread, first);
}

void testX11QueryTree() {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(paletteTestMutex);
    x11_init();
    testNewInstruction(0);
    initPaletteTestServer();
    auto server = XServer::getServer();
    auto& context = testContext();
    CPU* cpu = context.cpu;
    auto memory = context.memory;
    auto first = server->getDisplayDataByAddressOfDisplay(memory, server->openDisplay(context.thread));
    auto second = server->getDisplayDataByAddressOfDisplay(memory, server->openDisplay(context.thread));
    auto root = server->getRoot();
    auto make = [&](const XWindowPtr& parent, U32 windowClass) {
        return server->createNewWindow(first->displayId, parent, 20, 20,
            windowClass == InputOnly ? 0 : root->getDepth(), 0, 0, windowClass, 0, root->getVisual());
    };
    auto parent = make(root, InputOutput);
    auto a = make(parent, InputOutput), b = make(parent, InputOutput), input = make(parent, InputOnly);
    auto leaf = make(a, InputOutput);
    b->mapWindow(); // Unmapped children and InputOnly windows must also be returned.
    U32 output = TEST_HEAP_ADDRESS;
    auto query = [&](const DisplayDataPtr& client, U32 window, U32 expectedParent, const std::vector<U32>& expected) {
        for (U32 i = 0; i < 5; ++i) memory->writed(output + i * 4, 0xdeadbeef);
        U32 args[] = {client->displayAddress, window, output, output + 4, output + 8, output + 12};
        for (U32 i = 0; i < 6; ++i) memory->writed(cpu->seg[SS].address + cpu->reg[4].u32 + (i + 1) * 4, args[i]);
        callX11(cpu, X11_QUERY_TREE);
        if (EAX != 1 || memory->readd(output) != root->id || memory->readd(output + 4) != expectedParent ||
            memory->readd(output + 12) != expected.size() || memory->readd(output + 16) != 0xdeadbeef)
            testFail("XQueryTree returned incorrect status, root, parent, count or ABI size");
        U32 children = memory->readd(output + 8);
        if (expected.empty() ? children != 0 : children == 0) testFail("XQueryTree returned an incorrect children pointer");
        for (U32 i = 0; i < expected.size(); ++i)
            if (memory->readd(children + i * 4) != expected[i]) testFail("XQueryTree children are not in bottom-to-top order");
        memory->writed(cpu->seg[SS].address + cpu->reg[4].u32 + 4, children);
        callX11(cpu, X11_FREE);
    };
    query(first, parent->id, root->id, {a->id, b->id, input->id});
    query(second, a->id, parent->id, {leaf->id});
    query(second, leaf->id, a->id, {});
    query(first, root->id, 0, root->getChildrenBottomToTop());
    XWindowChanges change = {};
    change.stack_mode = Above;
    a->configure(CWStackMode, &change);
    query(second, parent->id, root->id, {b->id, input->id, a->id});
    leaf->reparentWindow(parent, 1, 2);
    query(first, a->id, parent->id, {});
    query(second, leaf->id, parent->id, {});
    query(first, parent->id, root->id, {b->id, input->id, a->id, leaf->id});
    server->destroyWindow(b->id);
    query(second, parent->id, root->id, {input->id, a->id, leaf->id});
    memory->writed(cpu->seg[SS].address + cpu->reg[4].u32 + 4, first->displayAddress);
    memory->writed(cpu->seg[SS].address + cpu->reg[4].u32 + 8, b->id);
    callX11(cpu, X11_QUERY_TREE);
    if (EAX) testFail("XQueryTree succeeded for a destroyed window");
    server->destroyWindow(parent->id);
    server->closeDisplay(context.thread, second);
    server->closeDisplay(context.thread, first);
}

void testX11ConfigureStacking() {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(paletteTestMutex);
    x11_init();
    testNewInstruction(0);
    initPaletteTestServer();
    auto server = XServer::getServer();
    auto root = server->getRoot();
    auto make = [&](const XWindowPtr& parent) {
        return server->createNewWindow(0, parent, 20, 20, root->getDepth(), 0, 0, InputOutput, 1, root->getVisual());
    };
    auto parent = make(root), a = make(parent), b = make(parent), c = make(parent), leaf = make(a);
    parent->mapWindow(); a->mapWindow(); b->mapWindow(); c->mapWindow();
    XWindowChanges change = {};
    auto stack = [&](const XWindowPtr& window, S32 mode, const XWindowPtr& sibling, const std::vector<U32>& expected) {
        change.stack_mode = mode;
        change.sibling = sibling ? sibling->id : 0;
        if (window->configure(CWStackMode | (sibling ? CWSibling : 0), &change) != Success ||
            parent->getChildrenBottomToTop() != expected) testFail("Incorrect X11 sibling/conditional stacking for mode %d", mode);
    };
    stack(c, Below, b, {a->id, c->id, b->id});
    stack(a, Above, c, {c->id, a->id, b->id});
    stack(a, Below, nullptr, {a->id, c->id, b->id});
    stack(a, TopIf, c, {c->id, b->id, a->id});
    stack(a, BottomIf, c, {a->id, c->id, b->id});
    stack(a, Opposite, nullptr, {c->id, b->id, a->id});
    stack(a, Opposite, nullptr, {a->id, c->id, b->id});
    b->unmapWindow(); c->unmapWindow();
    stack(a, TopIf, nullptr, {a->id, c->id, b->id});
    stack(b, Below, a, {b->id, a->id, c->id}); // Unconditional modes include hidden windows.
    b->mapWindow(); c->mapWindow();
    // A simultaneous move uses the final rectangle, including the border.
    change.x = 22; change.stack_mode = TopIf;
    a->configure(CWX | CWStackMode, &change);
    if (parent->getChildrenBottomToTop() != std::vector<U32>{b->id, a->id, c->id}) testFail("Touching edges should not occlude");
    change.x = 21;
    a->configure(CWX | CWStackMode, &change);
    if (parent->getChildrenBottomToTop() != std::vector<U32>{b->id, c->id, a->id}) testFail("Border overlap should occlude");
    change.x = 200; change.stack_mode = Above; change.sibling = leaf->id;
    if (a->configure(CWX | CWSibling | CWStackMode, &change) != BadMatch) testFail("Non-sibling stacking was accepted");
    S32 x = 0, y = 0; a->windowToScreen(x, y);
    if (x != 21) testFail("Failed stacking request changed geometry");
    change.sibling = a->id;
    if (a->configure(CWSibling | CWStackMode, &change) != BadMatch) testFail("Window stacked relative to itself");
    change.sibling = b->id;
    if (a->configure(CWSibling, &change) != BadMatch) testFail("Sibling without stack mode was accepted");
    change.stack_mode = 5;
    if (a->configure(CWStackMode, &change) != BadValue) testFail("Invalid stacking mode was accepted");
    change.stack_mode = Above; change.sibling = 0xffffffff;
    if (a->configure(CWSibling | CWStackMode, &change) != BadWindow) testFail("Invalid stacking sibling was accepted");
    server->destroyWindow(parent->id);
}

void testX11RelativeMouseCoordinates() {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(paletteTestMutex);
    x11_init();
    testNewInstruction(0);
    initPaletteTestServer();
    auto server = XServer::getServer();
    auto& context = testContext();
    auto display = server->getDisplayDataByAddressOfDisplay(context.memory, server->openDisplay(context.thread));
    auto root = server->getRoot();
    auto game = server->createNewWindow(display->displayId, root, 200, 150, root->getDepth(), 10, 20, InputOutput, 0, root->getVisual());
    game->mapWindow();
    display->setInput2Mask(root->id, XI_RawMotionMask);
    server->grabPointer(display, game, game, PointerMotionMask | ButtonPressMask | ButtonReleaseMask, 0);
    server->setRelativeMouseMode(true, 110, 95);
    const CapturedMouse::HostPosition staleHost = {199, 149};
    auto lastEvent = [&]() {
        U32 count = display->lockEvents();
        GuestXEvent event = count ? *display->getEvent(count - 1) : GuestXEvent{};
        display->unlockEvents();
        return event;
    };
    auto check = [&](S32 expectedX, S32 expectedY) {
        S32 x = 199, y = 149;
        server->mapCapturedMouse(x, y, &staleHost);
        if (x != expectedX || y != expectedY) testFail("Relative cursor query used stale host coordinates");
        for (bool pressed : {true, false}) {
            server->mouseButton(1, 199, 149, pressed, &staleHost);
            auto event = lastEvent();
            if (event.type != (pressed ? ButtonPress : ButtonRelease) ||
                    event.xbutton.x_root != expectedX || event.xbutton.y_root != expectedY ||
                    event.xbutton.x != expectedX - 10 || event.xbutton.y != expectedY - 20)
                testFail("Relative mouse button disagreed with the guest cursor");
        }
    };
    check(110, 95);
    server->sendRelativeMouseMotion(17, -9);
    check(127, 86);
    // A game recenter must affect queries and both button edges even though
    // SDL still reports its previous absolute position.
    server->warpCapturedMouse(110, 95, &staleHost);
    check(110, 95);
    server->sendRelativeMouseMotion(1000, -1000);
    auto raw = lastEvent();
    if (raw.type != GenericEvent || (S32)raw.pad[20] != 1000 || (S32)raw.pad[21] != -1000)
        testFail("Clamping the relative cursor changed the raw motion");
    check(209, 20);
    server->sendRelativeMouseMotion(-1, 1);
    check(208, 21);
    game->moveResize(10, 20, 150, 100);
    check(159, 21);
    server->sendRelativeMouseMotion(-1, 1);
    check(158, 22);
    server->setRelativeMouseMode(false);
    S32 x = 130, y = 80;
    server->mapCapturedMouse(x, y);
    if (x != 130 || y != 80) testFail("Leaving relative mode retained its virtual cursor");
    server->ungrabPointer(0, display->displayId);
    server->destroyWindow(game->id);
    server->closeDisplay(context.thread, display);
}

void testX11CursorLifetime() {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(paletteTestMutex);
    x11_init();
    testNewInstruction(0);
    initPaletteTestServer();
    auto server = XServer::getServer();
    CPU* cpu = testContext().cpu;
    auto memory = cpu->memory;
    auto call = [&](U32 function, std::initializer_list<U32> args) {
        U32 offset = 4;
        for (U32 arg : args) {
            memory->writed(cpu->seg[SS].address + cpu->reg[4].u32 + offset, arg);
            offset += 4;
        }
        callX11(cpu, function);
        return EAX;
    };
    auto root = server->getRoot();
    auto window = server->createNewWindow(0, root, 8, 8, root->getDepth(), 0, 0, InputOutput, 0, root->getVisual());
    auto child = server->createNewWindow(0, window, 4, 4, root->getDepth(), 0, 0, InputOutput, 0, root->getVisual());
    U32 images = TEST_HEAP_ADDRESS, image = images + 16, pixels = image + 32;
    XcursorImages::write(memory, images, 1, images + 12);
    memory->writed(images + 12, image);
    XcursorImage::write(memory, image, 2, 1, pixels);
    memory->writed(image + 16, 1);
    memory->writed(image + 20, 0);
    memory->writed(pixels, 0xff123456);
    memory->writed(pixels + 4, 0);
    U32 id = call(X11_CURSOR_IMAGES_LOAD_CURSOR, {0, images});
    memory->writed(pixels, 0); // The client owns and can reuse the image buffer.
    std::weak_ptr<XCursor> selected = server->getCursor(id);
    if (!id || call(X11_DEFINE_CURSOR, {0, window->id, id}) != Success ||
            call(X11_FREE_CURSOR, {0, id}) != Success || server->getCursor(id))
        testFail("XFreeCursor did not retire the selected cursor ID");
    if (call(X11_FREE_CURSOR, {0, id}) != BadCursor || call(X11_DEFINE_CURSOR, {0, window->id, id}) != BadCursor)
        testFail("A freed cursor ID was still usable");
    {
        auto inherited = child->getCursor();
        if (!inherited || inherited != selected.lock() || inherited->x != 1 ||
                inherited->pixels.size() != 2 || inherited->pixels[0] != 0xff123456)
            testFail("A selected cursor lost its image or hotspot after XFreeCursor");
    }
    if (call(X11_DEFINE_CURSOR, {0, window->id, None}) != Success || !selected.expired())
        testFail("Replacing the final window reference leaked a cursor");
    server->destroyWindow(child->id);
    server->destroyWindow(window->id);
}

void testX11PointerGrabOwnership() {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(paletteTestMutex);
    x11_init();
    testNewInstruction(0);
    initPaletteTestServer();
    auto server = XServer::getServer();
    auto& context = testContext();
    CPU* cpu = context.cpu;
    auto memory = context.memory;
    auto first = server->getDisplayDataByAddressOfDisplay(memory, server->openDisplay(context.thread));
    auto second = server->getDisplayDataByAddressOfDisplay(memory, server->openDisplay(context.thread));
    auto root = server->getRoot();
    auto firstWindow = server->createNewWindow(first->displayId, root, 80, 60, root->getDepth(), 10, 20, InputOutput, 0, root->getVisual());
    auto secondWindow = server->createNewWindow(second->displayId, root, 80, 60, root->getDepth(), 200, 100, InputOutput, 0, root->getVisual());
    firstWindow->mapWindow();
    secondWindow->mapWindow();
    first->setInput2Mask(root->id, XI_RawMotionMask);
    auto call = [&](U32 function, std::initializer_list<U32> args) {
        U32 offset = 4;
        for (U32 arg : args) {
            memory->writed(cpu->seg[SS].address + cpu->reg[4].u32 + offset, arg);
            offset += 4;
        }
        callX11(cpu, function);
        return EAX;
    };
    auto grab = [&](const DisplayDataPtr& client, const XWindowPtr& window) {
        return call(X11_GRAB_POINTER, {client->displayAddress, window->id, False,
            PointerMotionMask | ButtonPressMask | ButtonReleaseMask,
            GrabModeAsync, GrabModeAsync, window->id, None, 0}); // CurrentTime
    };
    auto ungrab = [&](const DisplayDataPtr& client) {
        call(X11_UNGRAB_POINTER, {client->displayAddress, 0});
    };
    auto checkFirstGrab = [&]() {
        S32 x = 500, y = 400;
        server->clampPointerToGrab(x, y);
        if (x != 89 || y != 79 || !server->sendRelativeMouseMotion(0, -5))
            testFail("Another client changed pointer confinement or raw motion ownership");
    };
    if (grab(first, firstWindow) != GrabSuccess) testFail("Initial pointer grab failed");
    ungrab(second);
    checkFirstGrab();
    if (grab(second, secondWindow) != AlreadyGrabbed) testFail("Another client stole the pointer grab");
    checkFirstGrab();
    if (grab(first, secondWindow) != GrabSuccess) testFail("Grab owner could not replace its own grab");
    S32 x = 500, y = 400;
    server->clampPointerToGrab(x, y);
    if (x != 279 || y != 159) testFail("Same-client regrab did not change confinement");
    ungrab(first);
    if (grab(second, secondWindow) != GrabSuccess) testFail("Owner's ungrab did not release capture");
    server->closeDisplay(context.thread, second);
    if (grab(first, firstWindow) != GrabSuccess) testFail("Closing the grab owner did not release capture");
    server->unmapWindow(first, firstWindow);
    if (server->sendRelativeMouseMotion(0, -5)) testFail("Unmapping the grabbed window retained capture");
    if (grab(first, root) != GrabSuccess) testFail("Could not grab after the old window was unmapped");
    server->closeDisplay(context.thread, first);
    if (server->sendRelativeMouseMotion(0, -5)) testFail("Closing the grab owner retained raw input capture");
}

void testX11PaletteInvalidation() {
    BOXEDWINE_CRITICAL_SECTION_WITH_MUTEX(paletteTestMutex);
    x11_init();
    testNewInstruction(0);
    initPaletteTestServer();
    auto server = XServer::getServer();
    auto visual = std::make_shared<Visual>();
    visual->bits_per_rgb = 8;
    auto map = server->getColorMap(server->createColorMap(visual.get(), AllocNone));
    for (U32 pixel : map->nativePixels) if (pixel) testFail("New colormap contains undefined RGB values");
    auto first = server->createNewWindow(0, nullptr, 2, 2, 8, 0, 0, InputOutput, 0, visual);
    auto second = server->createNewWindow(0, nullptr, 2, 2, 8, 0, 0, InputOutput, 0, visual);
    first->colorMap = second->colorMap = map;
    first->isDirty = second->isDirty = false;
    map->colors[42].flags = COLOR_ALLOCATED | COLOR_WRITE;
    CPU* cpu = testContext().cpu;
    auto memory = cpu->memory;
    U32 color = TEST_HEAP_ADDRESS;
    memory->writed(color, 42);
    memory->writew(color + 4, 0x1212); memory->writew(color + 6, 0x3434); memory->writew(color + 8, 0x5656);
    memory->writeb(color + 10, 7);
    U32 args[] = {0, map->id, color};
    for (U32 i = 0; i < 3; i++) memory->writed(cpu->seg[SS].address + cpu->reg[4].u32 + (i + 1) * 4, args[i]);
    server->isDisplayDirty = false;
    callX11(cpu, X11_STORE_COLOR);
    if (EAX != Success || !first->isDirty || !second->isDirty || !server->isDisplayDirty)
        testFail("Palette-only change did not invalidate every sharing window");
    map->buildCache();
    if (map->nativePixels[42] != 0x123456) testFail("Palette RGB cache did not update");
    // Replacing a window's map must also invalidate its converted pixels.
    first->isDirty = false;
    XSetWindowAttributes attributes = {};
    attributes.colormap = server->createColorMap(visual.get(), AllocNone);
    first->setAttributes(nullptr, &attributes, 1L << 13);
    if (!first->isDirty || first->colorMap == map) testFail("Colormap replacement did not invalidate the window");
    // AllocAll must make every palette cell writable, not just cell zero.
    visual->c_class = PseudoColor;
    visual->map_entries = MAX_COLORMAP_SIZE;
    U32 visualAddress = TEST_HEAP_ADDRESS + 64;
    visual->write(memory, visualAddress);
    U32 createArgs[] = {77, 0, visualAddress, AllocAll};
    for (U32 i = 0; i < 4; i++) memory->writed(cpu->seg[SS].address + cpu->reg[4].u32 + (i + 1) * 4, createArgs[i]);
    callX11(cpu, X11_CREATE_COLORMAP);
    auto privateMap = server->getColorMap(EAX);
    if (!privateMap) testFail("AllocAll did not create a colormap");
    for (U32 i = 0; i < MAX_COLORMAP_SIZE; i++) {
        U32 uses = 0;
        if (privateMap->colors[i].flags != (COLOR_ALLOCATED | COLOR_WRITE) ||
            !privateMap->colors[i].uses.get(77, uses) || uses != 1)
            testFail("AllocAll did not allocate writable cell %u", i);
    }
    server->destroyWindow(first->id);
    server->destroyWindow(second->id);
}

#endif
