/* Compare Background=None mapping with an uncomposited X server. */
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int checks, failures;
static unsigned long depth_mask;

static void check(Display *d, Window w, int x, int y, const char *name,
                  unsigned long expected)
{
    XSync(d, False);
    XImage *image = XGetImage(d, w, x, y, 1, 1, AllPlanes, ZPixmap);
    uint32_t value = 0;
    /* The Boxedwine bridge does not populate XGetPixel's callback. */
    if (!image || image->byte_order != LSBFirst ||
        (image->bits_per_pixel != 8 && image->bits_per_pixel != 16 && image->bits_per_pixel != 32)) {
        fprintf(stderr, "Unsupported image format\n");
        ++failures;
        if (image) XDestroyImage(image);
        return;
    }
    memcpy(&value, image->data, image->bits_per_pixel / 8);
    XDestroyImage(image);
    expected &= depth_mask;
    value &= depth_mask;
    ++checks;
    failures += value != expected;
    printf("%s expected=%06lx actual=%06x %s\n", name, expected, value,
           value == expected ? "PASS" : "FAIL");
}

static Window window(Display *d, Window parent, int x, int y,
                     unsigned width, unsigned height, unsigned long mask,
                     unsigned long background)
{
    XSetWindowAttributes a = {0};
    a.background_pixel = background;
    a.background_pixmap = background;
    a.override_redirect = True;
    a.backing_store = NotUseful;
    a.event_mask = ExposureMask;
    return XCreateWindow(d, parent, x, y, width, height, 0, CopyFromParent,
        InputOutput, CopyFromParent,
        mask | CWOverrideRedirect | CWBackingStore | CWEventMask, &a);
}

static void paint(Display *d, Window w, GC gc, unsigned long color)
{
    XSetForeground(d, gc, color);
    XFillRectangle(d, w, gc, 0, 0, 180, 120);
}

int main(void)
{
    Display *d = XOpenDisplay(NULL);
    if (!d) return 2;
    int s = DefaultScreen(d);
    depth_mask = DefaultDepth(d, s) == 32 ? 0xffffffffUL : (1UL << DefaultDepth(d, s)) - 1;
    Window root = RootWindow(d, s);
    Window lower = window(d, root, 40, 40, 180, 120, CWBackPixel, 0x3366cc);
    XMapWindow(d, lower);
    check(d, lower, 5, 5, "explicit_background_control", 0x3366cc);
    GC gc = XCreateGC(d, lower, 0, NULL);
    Window upper = window(d, root, 50, 50, 120, 80, 0, 0);
    XMapWindow(d, upper);
    check(d, upper, 5, 5, "none_first_map_over_sibling", 0x3366cc);
    XEvent event;
    ++checks;
    if (!XCheckTypedWindowEvent(d, upper, Expose, &event)) {
        ++failures;
        puts("none_map_exposure FAIL");
    }
    paint(d, upper, gc, 0xcc3399);
    XMapWindow(d, upper);
    check(d, upper, 5, 5, "already_mapped_preserves_paint", 0xcc3399);
    XClearArea(d, upper, 0, 0, 0, 0, False);
    check(d, upper, 5, 5, "none_clear_preserves_paint", 0xcc3399);
    XUnmapWindow(d, upper);
    paint(d, lower, gc, 0x22aa44);
    XMapWindow(d, upper);
    check(d, upper, 5, 5, "none_remap_over_changed_sibling", 0x22aa44);
    XDestroyWindow(d, upper);

    paint(d, lower, gc, 0x8844bb);
    Window child = window(d, lower, 10, 10, 120, 80, 0, 0);
    XMapWindow(d, child);
    check(d, child, 5, 5, "none_first_map_over_parent", 0x8844bb);
    paint(d, child, gc, 0x554477);
    upper = window(d, root, 50, 50, 120, 80, 0, 0);
    XMapWindow(d, upper);
    check(d, upper, 5, 5, "none_copies_sibling_descendant", 0x554477);
    XDestroyWindow(d, upper);
    XDestroyWindow(d, child);

    paint(d, lower, gc, 0x8844bb);
    XSetWindowAttributes a = {0};
    a.background_pixmap = None;
    XChangeWindowAttributes(d, lower, CWBackPixmap, &a);
    child = window(d, lower, 10, 10, 120, 80, CWBackPixmap, ParentRelative);
    XMapWindow(d, child);
    check(d, child, 5, 5, "parent_relative_none", 0x8844bb);
    XUnmapWindow(d, child);
    a.background_pixel = 0;
    XChangeWindowAttributes(d, lower, CWBackPixel, &a);
    XMapWindow(d, child);
    check(d, child, 5, 5, "parent_relative_explicit_black", 0);
    XDestroyWindow(d, child);
    paint(d, lower, gc, 0x8844bb);

    /* An InputOnly sibling cannot supply or obscure background pixels. */
    a.override_redirect = True;
    Window input = XCreateWindow(d, root, 40, 40, 180, 120, 0, 0,
        InputOnly, CopyFromParent, CWOverrideRedirect, &a);
    XMapWindow(d, input);
    upper = window(d, root, 50, 50, 120, 80, 0, 0);
    XMapWindow(d, upper);
    check(d, upper, 5, 5, "input_only_does_not_obscure", 0x8844bb);
    XDestroyWindow(d, upper);
    XDestroyWindow(d, input);

    child = window(d, lower, -5, -5, 120, 80, 0, 0);
    XMapWindow(d, child);
    check(d, child, 5, 5, "negative_origin_clipping", 0x8844bb);
    XDestroyWindow(d, child);
    paint(d, lower, gc, 0x8844bb);

    /* Mapping an ancestor makes its already-mapped children viewable. */
    upper = window(d, root, 50, 50, 120, 80, CWBackPixel, 0x22aa44);
    child = window(d, upper, 0, 0, 40, 40, 0, 0);
    XMapWindow(d, child);
    XMapWindow(d, upper);
    check(d, child, 5, 5, "child_becomes_viewable_with_parent", 0x8844bb);
    check(d, upper, 80, 50, "parent_background_outside_child", 0x22aa44);
    XUnmapWindow(d, upper);
    paint(d, lower, gc, 0x667722);
    XMapWindow(d, upper);
    check(d, child, 5, 5, "child_becomes_viewable_again", 0x667722);
    XDestroyWindow(d, child);
    XDestroyWindow(d, upper);
    XFreeGC(d, gc);
    XDestroyWindow(d, lower);
    XCloseDisplay(d);
    printf("MAP_BACKGROUND_NONE checks=%d failures=%d\n", checks, failures);
    return failures != 0;
}
