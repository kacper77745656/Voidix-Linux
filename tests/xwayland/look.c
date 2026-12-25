/* Looking around as X11 games do it (tests/vcomp-headless/mouse-hold.sh): the pointer hidden, kept in the window and put back in
   the middle after every movement; how far it moved is added up. usage: look hold|show (show: the pointer stays visible) */
#include <X11/Xlib.h>
#include <X11/extensions/XInput2.h>
#include <stdio.h>
#include <string.h>
int main(int c, char **v)
{
	Display *d = XOpenDisplay(NULL);
	if (!d) return 1;
	Window r = DefaultRootWindow(d), w = XCreateSimpleWindow(d, r, 0, 0, 800, 600, 0, 0, 0x305070);
	XStoreName(d, w, "x11game");
	XSelectInput(d, w, StructureNotifyMask | PointerMotionMask | FocusChangeMask | ButtonPressMask);
	XMapWindow(d, w);
	int op, ev, er; unsigned char bits[XIMaskLen(XI_LASTEVENT)] = { 0 };
	if (!XQueryExtension(d, "XInputExtension", &op, &ev, &er)) return 1;
	int a = 2, b = 2; XIQueryVersion(d, &a, &b);
	XISetMask(bits, XI_RawMotion);
	XIEventMask m = { XIAllMasterDevices, sizeof bits, bits };
	XISelectEvents(d, r, &m, 1);
	double sum = 0; int held = 0;
	for (;;) {
		XEvent e;
		XNextEvent(d, &e);
		if (e.type == FocusIn && !held) {
			if (c < 2 || strcmp(v[1], "show")) {
				Pixmap p = XCreateBitmapFromData(d, w, "\0\0\0\0\0\0\0\0", 8, 8); XColor k = { 0 };
				XDefineCursor(d, w, XCreatePixmapCursor(d, p, p, &k, &k, 0, 0));
			}
			held = XGrabPointer(d, w, True, PointerMotionMask | ButtonPressMask, GrabModeAsync, GrabModeAsync, w, None, CurrentTime) == GrabSuccess;
			XWarpPointer(d, None, w, 0, 0, 0, 0, 400, 300);
			printf("held %d\n", held);
		} else if (e.type == MotionNotify) {
			int dx = e.xmotion.x - 400, dy = e.xmotion.y - 300;
			if (dx || dy) { sum += dx; XWarpPointer(d, None, w, 0, 0, 0, 0, 400, 300); }
		} else if (e.type == ButtonPress) { printf("click: turned %.0f\n", sum); sum = 0; }   /* since the last click */
		else if (e.type == GenericEvent && e.xcookie.extension == op && XGetEventData(d, &e.xcookie)) {
			XIRawEvent *re = e.xcookie.data;
			if (XIMaskIsSet(re->valuators.mask, 0)) printf("raw %.0f\n", re->raw_values[0]);
			XFreeEventData(d, &e.xcookie);
		}
		fflush(stdout);
	}
}
