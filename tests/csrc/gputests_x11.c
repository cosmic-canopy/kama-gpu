// gputests_x11.c: gputests.h's questions of the system on Linux, on X11, asked on a connection of the tests' own, so a
// change reaches the window's program as the system's would: from outside, and unseen until its next pump.
#include "gputests.h"

#include <time.h>

#include <X11/Xlib.h>

static Display *asking(void) {
    static Display *own = NULL;
    if (own == NULL) own = XOpenDisplay(NULL);
    return own;
}

static int answers(Window w, XWindowAttributes *into) { return XGetWindowAttributes(asking(), w, into) != 0; }

// A window manager takes a request and may refuse it, so the server is asked until it is so, for a second at most.
static void a_moment(void) {
    struct timespec t = { 0, 10000000 };
    nanosleep(&t, NULL);
}

int32_t gputests_system_resize(void *window, int32_t width, int32_t height) {
    Display *d = asking();
    Window w = (Window)(uintptr_t)window;
    if (d == NULL || w == None) return -1;
    XResizeWindow(d, w, (unsigned)width, (unsigned)height);
    XSync(d, False);
    for (int i = 0; i < 100; i++) {
        XWindowAttributes a;
        if (answers(w, &a) && a.width == width && a.height == height) return 1;
        a_moment();
    }
    return 0;
}

int32_t gputests_system_show(void *window, int32_t shown) {
    Display *d = asking();
    Window w = (Window)(uintptr_t)window;
    if (d == NULL || w == None) return -1;
    if (shown) XMapWindow(d, w);
    else XUnmapWindow(d, w);
    XSync(d, False);
    for (int i = 0; i < 100; i++) {
        XWindowAttributes a;
        if (answers(w, &a) && (a.map_state != IsUnmapped) == (shown != 0)) return 1;
        a_moment();
    }
    return 0;
}
