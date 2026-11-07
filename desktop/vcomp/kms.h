/* The screen: our own raw calls to the kernel's DRM/KMS interface (no libdrm). Since milestone 8 step 4b the pictures come
   from the GPU path (gpu.h): it makes the buffers (GBM) and their framebuffers, and this code opens the display, picks the
   output and mode, sets the video mode and queues page flips (kms_present_fb). If page flipping does not work on a driver,
   the video mode is set again for every frame instead. */
#ifndef VCOMP_KMS_H
#define VCOMP_KMS_H
#include <stdint.h>
#include <drm/drm_mode.h>

struct kms {
	int fd;
	char driver[32], path[32];
	char conn_name[32];    /* like "eDP-1" */
	int mm_w, mm_h;        /* physical size of the screen, millimetres (0: unknown) */
	int width, height;     /* pixels */
	struct drm_mode_modeinfo mode;
	uint32_t crtc_id, conn_id;
	int modeset_done;      /* the first picture has been set with SETCRTC */
	int flip_pending;
	int blit_mode;         /* page flipping off: the video mode is set again for every frame */
	long flip_sent_ms;
	unsigned long flips;   /* completed flips (or mode sets) */
};

/* Open the best display: a real GPU driver if one is ready, else the
   firmware's screen (simpledrm; the GPU path cannot use that one). Waits up to wait_ms. 0 on success. */
int kms_open(struct kms *k, int wait_ms);
/* Close the display (the GPU path must be closed before). */
void kms_close(struct kms *k);
/* Hand the screen over (to the rescue terminal or the lock screen): stop being the master of the display. Nothing may be
   shown between kms_release and kms_take. */
void kms_release(struct kms *k);
/* Take the screen back after kms_release: master again, and the next kms_present_fb sets the video mode and the whole
   picture again. 0 on success, -1 if the display is gone or the master role cannot be had. */
int kms_take(struct kms *k);
/* Show a framebuffer that already holds the picture (the GPU path, gpu.h). The first call sets the video mode (the picture
   is on screen when it returns), later calls queue a page flip. 0: done or flip queued; 1: a flip is still pending, try
   again when kms_events() says it landed; -1: display lost. */
int kms_present_fb(struct kms *k, uint32_t fb_id);
/* Call when the display's file descriptor is readable. Returns 1 if a
   pending flip completed. */
int kms_events(struct kms *k);
/* Call now and then: gives up on a flip that never completes (the next frame sets the video mode again, which needs no
   flip event). Returns 1 if it did. */
int kms_watchdog(struct kms *k, long now_ms);

#endif
