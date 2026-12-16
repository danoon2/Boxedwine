/* Run on Xvfb without a WM and through Boxedwine; compare the TREE lines.
 * Window names, rather than XIDs, make the results portable between servers.
 */
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <stdio.h>
#include <stdlib.h>

static Display *display;
static Window root, parent, windows[5];
static unsigned failures;

static Window make_window(Window owner, int x, int y, unsigned width, unsigned height, unsigned border)
{
    XSetWindowAttributes attributes = {0};
    return XCreateWindow(display, owner, x, y, width, height, border, CopyFromParent,
        InputOutput, CopyFromParent, CWBackPixel | CWBorderPixel, &attributes);
}

static char name(Window window)
{
    unsigned i;
    for (i = 0; i < 5; ++i) if (window == windows[i]) return 'A' + i;
    if (window == parent) return 'P';
    if (window == root) return 'R';
    return window ? '?' : '-';
}

static void tree(unsigned step, Window window)
{
    Window actual_root, actual_parent, *children = NULL;
    unsigned i, count;
    if (!XQueryTree(display, window, &actual_root, &actual_parent, &children, &count)) exit(2);
    if (actual_root != root || (!count && children)) ++failures;
    printf("TREE %u %c parent=%c children=", step, name(window), name(actual_parent));
    for (i = 0; i < count; ++i) putchar(name(children[i]));
    putchar('\n');
    XFree(children);
}

int main(void)
{
    unsigned i, seed = 17;
    Window actual_root, actual_parent, *children;
    unsigned count;
    display = XOpenDisplay(NULL);
    if (!display) return 2;
    root = DefaultRootWindow(display);
    if (!XQueryTree(display, root, &actual_root, &actual_parent, &children, &count)) return 2;
    if (actual_root != root || actual_parent != None) ++failures;
    XFree(children);
    parent = make_window(root, 0, 0, 120, 120, 0);
    for (i = 0; i < 4; ++i)
        windows[i] = make_window(parent, 10, 10, 20, 20, i % 3);
    windows[4] = XCreateWindow(display, parent, 10, 10, 20, 20, 0, 0, InputOnly, CopyFromParent, 0, NULL);
    XSetTransientForHint(display, windows[2], windows[0]); // A hint must not change X parentage.
    tree(0, parent);
    tree(0, windows[0]);
    XMapWindow(display, parent);
    for (i = 0; i < 5; ++i) XMapWindow(display, windows[i]);
    /* Deterministic combinations cover all modes, hidden/InputOnly siblings,
     * no sibling, moves, border overlap, and both directions in the stack. */
    for (i = 1; i <= 250; ++i) {
        XWindowChanges change = {0};
        unsigned w, s, mode, mask = CWStackMode;
        seed = seed * 1664525u + 1013904223u;
        w = (seed >> 8) % 5; s = (w + 1 + (seed >> 16) % 4) % 5;
        mode = (seed >> 24) % 5;
        change.stack_mode = mode; change.sibling = windows[s];
        if (seed & 1) mask |= CWSibling;
        if (seed & 2) { mask |= CWX | CWY; change.x = (seed >> 2) % 60; change.y = (seed >> 9) % 30; }
        if (i % 7 == 0) XUnmapWindow(display, windows[s]);
        if (i % 11 == 0) XMapWindow(display, windows[s]);
        XConfigureWindow(display, windows[w], mask, &change);
        tree(i, parent);
    }
    XReparentWindow(display, windows[3], windows[0], 0, 0);
    tree(251, parent); tree(251, windows[0]); tree(251, windows[3]);
    XDestroyWindow(display, windows[3]);
    tree(252, windows[0]);
    XDestroyWindow(display, parent);
    XCloseDisplay(display);
    printf("RESULT failures=%u\n", failures);
    return failures ? 1 : 0;
}
