/* Compare transient stacking and focus against an X server without a WM. */
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xatom.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static Display *display;
static Window root, owner, other, popup;
static unsigned checks, failures;

static Window make_window(int x, int y, unsigned width, unsigned height, unsigned long color)
{
    XSetWindowAttributes attributes = {0};
    attributes.background_pixel = color;
    return XCreateWindow(display, root, x, y, width, height, 0, CopyFromParent,
        InputOutput, CopyFromParent, CWBackPixel, &attributes);
}

static void raise_window(Window window)
{
    XWindowChanges changes = {0};
    changes.stack_mode = Above;
    XConfigureWindow(display, window, CWStackMode, &changes);
}

static Time timestamp(void)
{
    char *name = "BOXEDWINE_STACK_REFERENCE_TIME";
    Atom atom;
    XInternAtoms(display, &name, 1, False, &atom);
    unsigned long value = 1;
    XChangeProperty(display, owner, atom, XA_INTEGER, 32, PropModeReplace, (unsigned char *)&value, 1);
    XEvent event;
    XSync(display, False);
    while (XCheckTypedWindowEvent(display, owner, PropertyNotify, &event))
        if (event.xproperty.atom == atom) return event.xproperty.time;
    fprintf(stderr, "Missing timestamp event\n");
    exit(2);
}

static void verify(const char *step, Window expected_top, Window expected_focus)
{
    Window top, focus, over_owner;
    int x, y, revert;
    XSync(display, False);
    XTranslateCoordinates(display, root, root, 35, 35, &x, &y, &top);
    XTranslateCoordinates(display, root, root, 15, 15, &x, &y, &over_owner);
    XGetInputFocus(display, &focus, &revert);
    unsigned failed = (top != expected_top) + (focus != expected_focus) +
        (over_owner != other);
    checks += 3;
    failures += failed;
    printf("%s hit=%s focus=%s owner_obscured=%s failures=%u\n", step,
        top == popup ? "popup" : top == other ? "other" : "unexpected",
        focus == popup ? "popup" : focus == other ? "other" : "unexpected",
        over_owner == other ? "yes" : "no", failed);
}

int main(void)
{
    display = XOpenDisplay(NULL);
    if (!display) return 2;
    root = DefaultRootWindow(display);
    owner = make_window(10, 10, 200, 180, 0xff0000);
    other = make_window(10, 10, 200, 180, 0x00ff00);
    popup = make_window(30, 30, 100, 80, 0x0000ff);
    XSetTransientForHint(display, popup, owner);
    XSelectInput(display, owner, PropertyChangeMask);
    XMapWindow(display, owner);
    XMapWindow(display, other);
    XMapWindow(display, popup);
    raise_window(other);
    Time old_time = timestamp();
    while (!old_time) { usleep(5000); old_time = timestamp(); }
    usleep(5000);
    Time new_time = timestamp();
    XSetInputFocus(display, other, RevertToParent, new_time);
    verify("initial", other, other);
    raise_window(popup);
    verify("raise_transient", popup, other);
    XSetInputFocus(display, popup, RevertToParent, old_time);
    verify("reject_stale_focus", popup, other);
    XUnmapWindow(display, popup);
    raise_window(other);
    raise_window(popup);
    verify("raise_unmapped_transient", other, other);
    XMapWindow(display, popup);
    verify("map_preconfigured_transient", popup, other);
    XSetInputFocus(display, popup, RevertToParent, CurrentTime);
    verify("accept_current_focus", popup, popup);
    XCloseDisplay(display);
    printf("TRANSIENT_STACKING checks=%u failures=%u\n", checks, failures);
    return failures != 0;
}
