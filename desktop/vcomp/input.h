/* Keyboard, mouse and touchpad through libinput in "path" mode: we open the
   /dev/input/event* devices ourselves (no udev daemon) and watch the folder
   for devices plugged in later. Touchscreens are off for now (decided
   2026-10-17: touch does nothing until it is switched on in settings). */
#ifndef VCOMP_INPUT_H
#define VCOMP_INPUT_H
#include <stdint.h>

#define INPUT_MAX_DEVICES 32

struct input_device_info {
	char name[64];
	int keyboard, pointer, touchpad, touch;
	void *handle;                 /* the libinput device (opaque) */
};

struct input_handlers {
	/* relative move, already accelerated; ux, uy: the same without acceleration (games), us: when, in microseconds */
	void (*motion)(void *ctx, double dx, double dy, double ux, double uy, uint64_t us);
	void (*motion_abs)(void *ctx, double fx, double fy);      /* absolute pointer, 0..1 of the screen */
	void (*button)(void *ctx, unsigned code, int pressed);    /* Linux BTN_* code */
	void (*scroll)(void *ctx, double h, double v, int wheel, int stop); /* wheel: clicks (v120 / 120); else pixels.
	                                                                     stop: fingers lifted, 1 = vertical, 2 = horizontal scrolling ended */
	/* Two or more fingers move apart or together. begin, any number of moves, end. scale: compared to the begin. */
	void (*pinch_begin)(void *ctx, int fingers);
	void (*pinch)(void *ctx, double dx, double dy, double scale, double rotation);
	void (*pinch_end)(void *ctx, int cancelled);
	void (*key)(void *ctx, unsigned code, int pressed);       /* Linux KEY_* code */
	void (*devices_changed)(void *ctx);
};

struct input {
	struct libinput *li;
	int watch;                    /* inotify on /dev/input */
	struct input_handlers h;
	void *ctx;
	struct input_device_info dev[INPUT_MAX_DEVICES];
	int ndev;
};

/* Open libinput and every input device present. 0 on success. */
int input_open(struct input *in, const struct input_handlers *h, void *ctx);
void input_close(struct input *in);
int input_fd(const struct input *in);      /* libinput's descriptor: poll for readable */
int input_watch_fd(const struct input *in);
void input_dispatch(struct input *in);     /* after input_fd is readable */
void input_watch_dispatch(struct input *in); /* after input_watch_fd is readable */

#endif
