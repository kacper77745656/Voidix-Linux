/* Input through libinput. See input.h. */
#define _GNU_SOURCE
#include "input.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <libinput.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <unistd.h>

static int open_restricted(const char *path, int flags, void *ud)
{
	(void)ud;
	int fd = open(path, flags | O_CLOEXEC);
	return fd < 0 ? -errno : fd;
}

static void close_restricted(int fd, void *ud) { (void)ud; close(fd); }

static const struct libinput_interface iface = { open_restricted, close_restricted };

static void log_handler(struct libinput *li, enum libinput_log_priority p, const char *fmt, va_list ap)
{
	(void)li; (void)p;
	fputs("vcomp: libinput: ", stderr);
	vfprintf(stderr, fmt, ap);
}

static void add_path(struct input *in, const char *path)
{
	/* NULL means libinput found nothing it can use on this device (fine). */
	libinput_path_add_device(in->li, path);
}

static void add_existing(struct input *in)
{
	DIR *d = opendir("/dev/input");
	struct dirent *e;
	while (d && (e = readdir(d))) {
		if (strncmp(e->d_name, "event", 5)) continue;
		char p[300];
		snprintf(p, sizeof p, "/dev/input/%s", e->d_name);
		add_path(in, p);
	}
	if (d) closedir(d);
}

int input_open(struct input *in, const struct input_handlers *h, void *ctx)
{
	memset(in, 0, sizeof *in);
	in->h = *h;
	in->ctx = ctx;
	in->li = libinput_path_create_context(&iface, NULL);
	if (!in->li) return -1;
	libinput_log_set_handler(in->li, log_handler);
	libinput_log_set_priority(in->li, LIBINPUT_LOG_PRIORITY_ERROR);
	in->watch = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	if (in->watch >= 0) inotify_add_watch(in->watch, "/dev/input", IN_CREATE);
	add_existing(in);
	input_dispatch(in);
	return 0;
}

void input_close(struct input *in)
{
	if (in->li) libinput_unref(in->li);
	if (in->watch >= 0) close(in->watch);
	memset(in, 0, sizeof *in);
	in->watch = -1;
}

int input_fd(const struct input *in) { return libinput_get_fd(in->li); }
int input_watch_fd(const struct input *in) { return in->watch; }

void input_watch_dispatch(struct input *in)
{
	char buf[4096] __attribute__((aligned(8)));
	ssize_t n;
	while ((n = read(in->watch, buf, sizeof buf)) > 0) {
		for (char *p = buf; p < buf + n;) {
			struct inotify_event *e = (struct inotify_event *)p;
			if ((e->mask & IN_CREATE) && e->len && !strncmp(e->name, "event", 5)) {
				char path[300];
				snprintf(path, sizeof path, "/dev/input/%s", e->name);
				/* The node may exist a moment before the kernel finishes the device. */
				for (int i = 0; i < 20 && access(path, R_OK) != 0; i++) usleep(10000);
				add_path(in, path);
			}
			p += sizeof *e + e->len;
		}
	}
	input_dispatch(in);
}

static void configure(struct libinput_device *d)
{
	/* Touchpad choices: tap to click on, natural
	   scrolling off, "disable while typing" off. */
	if (libinput_device_config_tap_get_finger_count(d) > 0)
		libinput_device_config_tap_set_enabled(d, LIBINPUT_CONFIG_TAP_ENABLED);
	if (libinput_device_config_dwt_is_available(d))
		libinput_device_config_dwt_set_enabled(d, LIBINPUT_CONFIG_DWT_DISABLED);
	if (libinput_device_config_scroll_has_natural_scroll(d))
		libinput_device_config_scroll_set_natural_scroll_enabled(d, 0);
	/* Pointer acceleration off: the flat profile, speed left at libinput's default (0). */
	if (libinput_device_config_accel_is_available(d) &&
	    (libinput_device_config_accel_get_profiles(d) & LIBINPUT_CONFIG_ACCEL_PROFILE_FLAT)) {
		libinput_device_config_accel_set_profile(d, LIBINPUT_CONFIG_ACCEL_PROFILE_FLAT);
		if (libinput_device_config_accel_get_profile(d) == LIBINPUT_CONFIG_ACCEL_PROFILE_FLAT)
			fprintf(stderr, "vcomp: %s: pointer acceleration off (flat profile)\n", libinput_device_get_name(d));
	}
}

static void device_added(struct input *in, struct libinput_device *d)
{
	configure(d);
	if (in->ndev >= INPUT_MAX_DEVICES) return;
	struct input_device_info *i = &in->dev[in->ndev++];
	snprintf(i->name, sizeof i->name, "%s", libinput_device_get_name(d));
	i->keyboard = libinput_device_has_capability(d, LIBINPUT_DEVICE_CAP_KEYBOARD);
	i->pointer = libinput_device_has_capability(d, LIBINPUT_DEVICE_CAP_POINTER);
	i->touch = libinput_device_has_capability(d, LIBINPUT_DEVICE_CAP_TOUCH);
	i->touchpad = i->pointer && libinput_device_config_tap_get_finger_count(d) > 0;
	i->handle = d;
	libinput_device_ref(d);
	fprintf(stderr, "vcomp: input device: %s (%s%s%s%s)\n", i->name, i->keyboard ? "keyboard " : "",
		i->touchpad ? "touchpad " : i->pointer ? "pointer " : "", i->touch ? "touch " : "", "");
}

static void device_removed(struct input *in, struct libinput_device *d)
{
	for (int k = 0; k < in->ndev; k++)
		if (in->dev[k].handle == d) {
			fprintf(stderr, "vcomp: input device gone: %s\n", in->dev[k].name);
			libinput_device_unref(d);
			in->dev[k] = in->dev[--in->ndev];
			break;
		}
}

void input_dispatch(struct input *in)
{
	if (libinput_dispatch(in->li) < 0) return;
	struct libinput_event *ev;
	int changed = 0;
	while ((ev = libinput_get_event(in->li))) {
		switch (libinput_event_get_type(ev)) {
		case LIBINPUT_EVENT_DEVICE_ADDED:
			device_added(in, libinput_event_get_device(ev));
			changed = 1;
			break;
		case LIBINPUT_EVENT_DEVICE_REMOVED:
			device_removed(in, libinput_event_get_device(ev));
			changed = 1;
			break;
		case LIBINPUT_EVENT_POINTER_MOTION: {
			struct libinput_event_pointer *p = libinput_event_get_pointer_event(ev);
			if (in->h.motion) in->h.motion(in->ctx, libinput_event_pointer_get_dx(p), libinput_event_pointer_get_dy(p),
			                               libinput_event_pointer_get_dx_unaccelerated(p), libinput_event_pointer_get_dy_unaccelerated(p),
			                               libinput_event_pointer_get_time_usec(p));
			break;
		}
		case LIBINPUT_EVENT_POINTER_MOTION_ABSOLUTE: {
			struct libinput_event_pointer *p = libinput_event_get_pointer_event(ev);
			if (in->h.motion_abs)
				in->h.motion_abs(in->ctx, libinput_event_pointer_get_absolute_x_transformed(p, 10000) / 10000.0,
				                 libinput_event_pointer_get_absolute_y_transformed(p, 10000) / 10000.0);
			break;
		}
		case LIBINPUT_EVENT_POINTER_BUTTON: {
			struct libinput_event_pointer *p = libinput_event_get_pointer_event(ev);
			if (in->h.button)
				in->h.button(in->ctx, libinput_event_pointer_get_button(p),
				             libinput_event_pointer_get_button_state(p) == LIBINPUT_BUTTON_STATE_PRESSED);
			break;
		}
		case LIBINPUT_EVENT_POINTER_SCROLL_WHEEL:
		case LIBINPUT_EVENT_POINTER_SCROLL_FINGER:
		case LIBINPUT_EVENT_POINTER_SCROLL_CONTINUOUS: {
			struct libinput_event_pointer *p = libinput_event_get_pointer_event(ev);
			int wheel = libinput_event_get_type(ev) == LIBINPUT_EVENT_POINTER_SCROLL_WHEEL;
			double h = 0, v = 0;
			int stop = 0;
			if (wheel) {
				if (libinput_event_pointer_has_axis(p, LIBINPUT_POINTER_AXIS_SCROLL_HORIZONTAL))
					h = libinput_event_pointer_get_scroll_value_v120(p, LIBINPUT_POINTER_AXIS_SCROLL_HORIZONTAL) / 120.0;
				if (libinput_event_pointer_has_axis(p, LIBINPUT_POINTER_AXIS_SCROLL_VERTICAL))
					v = libinput_event_pointer_get_scroll_value_v120(p, LIBINPUT_POINTER_AXIS_SCROLL_VERTICAL) / 120.0;
			} else {
				/* An axis that is present with the value 0 means scrolling on that axis has ended (fingers lifted).
				   One event can end one axis and still move the other, so the end is passed per axis. */
				if (libinput_event_pointer_has_axis(p, LIBINPUT_POINTER_AXIS_SCROLL_HORIZONTAL)) {
					h = libinput_event_pointer_get_scroll_value(p, LIBINPUT_POINTER_AXIS_SCROLL_HORIZONTAL);
					if (h == 0) stop |= 2;
				}
				if (libinput_event_pointer_has_axis(p, LIBINPUT_POINTER_AXIS_SCROLL_VERTICAL)) {
					v = libinput_event_pointer_get_scroll_value(p, LIBINPUT_POINTER_AXIS_SCROLL_VERTICAL);
					if (v == 0) stop |= 1;
				}
			}
			if (in->h.scroll) in->h.scroll(in->ctx, h, v, wheel, stop);
			break;
		}
		case LIBINPUT_EVENT_KEYBOARD_KEY: {
			struct libinput_event_keyboard *k = libinput_event_get_keyboard_event(ev);
			if (in->h.key)
				in->h.key(in->ctx, libinput_event_keyboard_get_key(k),
				          libinput_event_keyboard_get_key_state(k) == LIBINPUT_KEY_STATE_PRESSED);
			break;
		}
		case LIBINPUT_EVENT_GESTURE_PINCH_BEGIN:
			if (in->h.pinch_begin) in->h.pinch_begin(in->ctx, libinput_event_gesture_get_finger_count(libinput_event_get_gesture_event(ev)));
			break;
		case LIBINPUT_EVENT_GESTURE_PINCH_UPDATE: {
			struct libinput_event_gesture *g = libinput_event_get_gesture_event(ev);
			if (in->h.pinch) in->h.pinch(in->ctx, libinput_event_gesture_get_dx(g), libinput_event_gesture_get_dy(g),
			                             libinput_event_gesture_get_scale(g), libinput_event_gesture_get_angle_delta(g));
			break;
		}
		case LIBINPUT_EVENT_GESTURE_PINCH_END:
			if (in->h.pinch_end) in->h.pinch_end(in->ctx, libinput_event_gesture_get_cancelled(libinput_event_get_gesture_event(ev)));
			break;
		default:                       /* touch, other gestures, tablets: not used yet */
			break;
		}
		libinput_event_destroy(ev);
	}
	if (changed && in->h.devices_changed) in->h.devices_changed(in->ctx);
}
