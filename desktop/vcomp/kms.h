/* The screen: our own raw calls to the kernel's DRM/KMS interface (no libdrm). Since milestone 8 step 4b the pictures come
   from the GPU path (gpu.h): it makes the buffers (GBM) and their framebuffers, and this code opens the display, picks the
   output and mode, sets the video mode and queues page flips (kms_present_fb). If page flipping does not work on a driver,
   the video mode is set again for every frame instead. */
#ifndef VCOMP_KMS_H
#define VCOMP_KMS_H
#include <stddef.h>
#include <stdint.h>
#include <drm/drm_mode.h>

/* A hardware pointer on one display output (its cursor plane). */
struct kcur {
	int ok;                /* set up and in use */
	int size;              /* the buffers' side (64, 128 or 256) */
	int n, kind;           /* shapes made, shape shown */
	uint32_t handle[8];
	int hot_x[8], hot_y[8];
	int x, y;              /* where the hot spot is (pixels of this output) */
	int hidden;
};

/* The external screen: a TV or monitor on HDMI or USB-C, showing a copy of the laptop's picture. The copy is drawn by the GPU path (gpu_ext_*); this part finds the screen, sets its
   mode and queues its page flips. */
struct kms_ext {
	int on;                /* a screen is connected and set up */
	uint32_t crtc_id, conn_id;
	struct drm_mode_modeinfo mode;
	int width, height, mm_w, mm_h;
	char conn_name[32];
	int modeset_done, flip_pending, landed;
	long flip_sent_ms;
	unsigned long flips;
	struct kcur cur;
};

struct kms {
	int fd;
	char driver[32], path[32];
	char conn_name[32];    /* like "eDP-1" */
	int mm_w, mm_h;        /* physical size of the screen, millimetres (0: unknown) */
	int width, height;     /* pixels */
	struct drm_mode_modeinfo mode;
	uint32_t crtc_id, conn_id;
	int internal;          /* a laptop's own panel: always there */
	int unplugged;         /* a monitor that was switched off or pulled out (kms_replugged) */
	int modeset_done;      /* the first picture has been set with SETCRTC */
	int flip_pending;
	int blit_mode;         /* page flipping off: the video mode is set again for every frame */
	long flip_sent_ms;
	unsigned long flips;   /* completed flips (or mode sets) */
	/* The hardware pointer (the display's cursor plane): the pointer is shown and moved by the display itself, so moving it
	   needs no new picture (code review 2026-11-08). */
	struct kcur cur;
	struct kms_ext ext;    /* the mirrored external screen */
};

/* Open the best display: the first card of a real GPU driver that has a screen connected (a PC can have two cards). Waits up
   to wait_ms for one; then the firmware's screen will do (simpledrm; the GPU path cannot use that one). 0 on success. */
int kms_open(struct kms *k, int wait_ms);
/* Close the display (the GPU path must be closed before). */
void kms_close(struct kms *k);
/* The layouts (modifiers) the screen's main plane takes for pictures of this format (the plane's IN_FORMATS list), at most
   max of them in out. Returns how many, or -1 if the kernel does not say. */
int kms_plane_modifiers(struct kms *k, uint32_t fourcc, uint64_t *out, int max);
/* The same from an IN_FORMATS blob (len bytes): -1 if it is not a valid one (the tests use it on made-up blobs). */
int kms_in_formats(const uint8_t *data, size_t len, uint32_t fourcc, uint64_t *out, int max);
/* Hand the screen over (to the rescue terminal or the lock screen): stop being the master of the display. Nothing may be
   shown between kms_release and kms_take. */
void kms_release(struct kms *k);
/* Take the screen back after kms_release: master again, and the next kms_present_fb sets the video mode and the whole
   picture again. 0 on success, -1 if the display is gone or the master role cannot be had. */
int kms_take(struct kms *k);
/* Look whether the main screen is still plugged in (after a "drm" uevent, and when the screen comes back). A PC's monitor goes
   away when it is switched off, and stays black when it returns until the video mode is set again. 1: it has returned, draw
   the whole picture (the next kms_present_fb sets the mode). Always 0 for a laptop's own panel. */
int kms_replugged(struct kms *k);
/* Show a framebuffer that already holds the picture (the GPU path, gpu.h). The first call sets the video mode (the picture
   is on screen when it returns), later calls queue a page flip. 0: done or flip queued; 1: a flip is still pending, try
   again when kms_events() says it landed; -1: display lost. */
int kms_present_fb(struct kms *k, uint32_t fb_id);
/* Call when the display's file descriptor is readable. Returns 1 if a pending flip of the laptop's screen completed (one of
   the external screen sets k->ext.landed instead). */
int kms_events(struct kms *k);
/* Call now and then: gives up on a flip that never completes (the next frame sets the video mode again, which needs no
   flip event). Returns 1 if it did. */
int kms_watchdog(struct kms *k, long now_ms);
/* The hardware pointer. kms_cursor_init makes one buffer per shape (pixels 0xAARRGGBB, straight alpha, w x h each, at most
   256 x 256); 0 if the display can show them, -1 if not (then the pointer must be drawn into the picture). */
struct sprite;
int kms_cursor_init(struct kms *k, const struct sprite *shapes, int n);
void kms_cursor_move(struct kms *k, int x, int y);            /* the hot spot's position, pixels */
void kms_cursor_shape(struct kms *k, int kind);
void kms_cursor_show(struct kms *k, int on);                  /* off while the screen is someone else's */
void kms_cursor_free(struct kms *k);

/* The external screen. kms_ext_probe looks at the connectors again (at start, after a "drm" uevent, when the screen comes
   back): returns 1 if a screen was found or changed (k->ext describes it; nothing is shown until kms_ext_present_fb), -1
   if the one in use went away (its output is switched off), 0 if nothing changed. */
int kms_ext_probe(struct kms *k);
/* Like kms_present_fb, for the external screen. */
int kms_ext_present_fb(struct kms *k, uint32_t fb_id);
/* Switch the external screen's output off (before the screen is handed over: nothing may stay on the TV while the lock
   screen or the terminal has the laptop's screen) and forget it (on = 0). */
void kms_ext_off(struct kms *k);
/* Gives up on an external flip that never completes, like kms_watchdog. */
int kms_ext_watchdog(struct kms *k, long now_ms);
/* The external screen's own hardware pointer (the shapes drawn at its size by the caller), moved in its pixels. */
int kms_ext_cursor_init(struct kms *k, const struct sprite *shapes, int n);
void kms_ext_cursor_move(struct kms *k, int x, int y);
void kms_ext_cursor_shape(struct kms *k, int kind);
void kms_ext_cursor_show(struct kms *k, int on);
void kms_ext_cursor_free(struct kms *k);
/* A socket for the kernel's device messages (uevents): readable when a screen may have been plugged in or out. -1 if it
   cannot be opened. kms_uevent_drm reads what arrived and returns 1 if any of it was about the display (subsystem drm). */
int kms_uevent_open(void);
int kms_uevent_drm(int fd);

#endif
