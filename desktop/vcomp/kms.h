/* The screen: our own raw calls to the kernel's DRM/KMS interface (no
   libdrm). Two "dumb buffers" are shown in turn with page flips, so a
   frame is never seen half drawn; we draw in an ordinary memory copy
   (the shadow, fast to read and blend) and copy only the changed parts into
   whichever buffer is not on screen. If page flipping does not work on a
   driver, the code falls back to copying straight into the shown buffer and
   telling the driver what changed, the way vterm does. */
#ifndef VCOMP_KMS_H
#define VCOMP_KMS_H
#include <stdint.h>
#include <drm/drm_mode.h>
#include "region.h"

struct kbuf {
	uint32_t handle, fb_id, pitch;
	uint64_t size;
	uint8_t *map;
	struct region stale;   /* what the shadow has that this buffer lacks */
	int full;              /* nothing copied into it yet */
};

struct kms {
	int fd;
	char driver[32], path[32];
	char conn_name[32];    /* like "eDP-1" */
	int mm_w, mm_h;        /* physical size of the screen, millimetres (0: unknown) */
	int width, height;     /* pixels */
	struct drm_mode_modeinfo mode;
	uint32_t crtc_id, conn_id;
	struct kbuf buf[2];
	int shown;             /* buffer on screen (or about to be, once the flip lands) */
	int target;            /* buffer a flip is in progress to */
	int modeset_done;      /* the first picture has been set with SETCRTC */
	int flip_pending;
	int blit_mode;         /* page flipping off: copy into the shown buffer */
	int gpu_mode;          /* the GPU path shows its own framebuffers (kms_present_fb); the two buffers above are not used */
	long flip_sent_ms;
	unsigned long flips;   /* completed flips (or blits) */
};

/* Open the best display: a real GPU driver if one is ready, else the
   firmware's screen (simpledrm). Waits up to wait_ms. 0 on success. */
int kms_open(struct kms *k, int wait_ms);
/* keep_image: leave the last picture on screen for the next program. */
void kms_close(struct kms *k, int keep_image);
/* Hand the screen over (to the rescue terminal or the lock screen): stop being the master of the display. The buffers
   stay, so kms_take can show the desktop again. Nothing may be shown between kms_release and kms_take. */
void kms_release(struct kms *k);
/* Take the screen back after kms_release: master again, and the next kms_present sets the video mode and the whole
   picture again. 0 on success, -1 if the display is gone or the master role cannot be had. */
int kms_take(struct kms *k);
/* Show the shadow picture `pix` (width*height pixels, 0x00RRGGBB) where it
   changed. 0: done or flip queued; 1: a flip is still pending, try again
   when kms_events() says it landed; -1: display lost. */
int kms_present(struct kms *k, const uint32_t *pix, const struct region *damage);
/* The GPU path (gpu.h): show a framebuffer that already holds the picture. The first call sets the video mode (the picture
   is on screen when it returns), later calls queue a page flip. Same answers as kms_present. */
int kms_present_fb(struct kms *k, uint32_t fb_id);
/* Call when the display's file descriptor is readable. Returns 1 if a
   pending flip completed. */
int kms_events(struct kms *k);
/* Call now and then: gives up on a flip that never completes. Returns 1
   if it switched to blit mode. */
int kms_watchdog(struct kms *k, long now_ms);

#endif
