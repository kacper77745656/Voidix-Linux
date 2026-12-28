/* Steam's windows ask the X server how many dots an inch has (the resource Xft.dpi) and draw everything twice as large when it says
 * 192. Voidix's X server does not say it, because all X programs share it and the others (Unity) have their own way. So it is said
 * only while Steam starts: until its first real window is there (steamwebhelper), which has read it then.
 *   xdpi 192 &        (store/steam/run)
 * And how large the screen is, in its own pixels:
 *   xdpi size         prints "2880 1800" */
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static int gone(Display *d, XErrorEvent *e) { (void)d; (void)e; return 0; }     /* (a window that was closed meanwhile) */

int main(int argc, char **argv)
{
	Display *d = argc > 1 ? XOpenDisplay(NULL) : NULL;
	char t[40];
	if (!d) return 1;
	if (!strcmp(argv[1], "size")) {
		printf("%d %d\n", DisplayWidth(d, DefaultScreen(d)), DisplayHeight(d, DefaultScreen(d)));
		XCloseDisplay(d);
		return 0;
	}
	XSetErrorHandler(gone);
	Window root = DefaultRootWindow(d);
	XSelectInput(d, root, SubstructureNotifyMask);
	int n = snprintf(t, sizeof t, "Xft.dpi:\t%.8s\n", argv[1]);
	XChangeProperty(d, root, XA_RESOURCE_MANAGER, XA_STRING, 8, PropModeReplace, (unsigned char *)t, n);
	XFlush(d);
	for (;;) {
		XEvent e;
		XClassHint c = { NULL, NULL };
		XNextEvent(d, &e);
		if (e.type != MapNotify || !XGetClassHint(d, e.xmap.window, &c)) continue;
		int yes = c.res_name && !strcmp(c.res_name, "steamwebhelper");
		XFree(c.res_name);
		XFree(c.res_class);
		if (yes) break;
	}
	XDeleteProperty(d, root, XA_RESOURCE_MANAGER);
	XCloseDisplay(d);
	return 0;
}
