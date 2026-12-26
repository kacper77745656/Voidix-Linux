/* Which card and screen vcomp takes, and what it does when a PC's monitor is switched off and on: the real desktop/vcomp/kms.c on
   made-up graphics cards (its open, access, ioctl and nanosleep go to the functions here). Run by scale.sh. */
#define _GNU_SOURCE
#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

struct conn { uint32_t type, state; int w, h, mm_w, mm_h; };       /* state: 1 connected, 2 not, 3 cannot tell */
struct card { const char *driver; int from_ms, nconns; struct conn c[4]; };
static struct card cards[3];
static int now, modesets, tries;

static struct card *of(int fd) { return &cards[fd - 1000]; }

static int fake_access(const char *p, int how)
{
	int i = p[strlen(p) - 1] - '0';
	(void)how;
	if (strncmp(p, "/dev/dri/card", 13)) return -1;
	return i < 3 && cards[i].driver && now >= cards[i].from_ms ? 0 : -1;
}
static int fake_open(const char *p, int flags, ...) { (void)flags; tries++; return fake_access(p, 0) ? -1 : 1000 + p[strlen(p) - 1] - '0'; }
static int fake_close(int fd) { (void)fd; return 0; }
static int fake_nanosleep(const struct timespec *t, struct timespec *r) { (void)r; now += (int)(t->tv_nsec / 1000000); return 0; }

static int fake_ioctl(int fd, unsigned long req, ...)
{
	va_list ap;
	va_start(ap, req);
	void *a = va_arg(ap, void *);
	va_end(ap);
	struct card *k = of(fd);
	if (req == DRM_IOCTL_VERSION) {
		struct drm_version *v = a;
		snprintf(v->name, v->name_len, "%s", k->driver);
	} else if (req == DRM_IOCTL_MODE_GETRESOURCES) {                      /* connectors 10.., encoders 20.., CRTCs 30, 31 */
		struct drm_mode_card_res *r = a;
		if (r->connector_id_ptr) for (int i = 0; i < k->nconns; i++) { ((uint32_t *)(uintptr_t)r->connector_id_ptr)[i] = 10 + (uint32_t)i; ((uint32_t *)(uintptr_t)r->encoder_id_ptr)[i] = 20 + (uint32_t)i; }
		if (r->crtc_id_ptr) { ((uint32_t *)(uintptr_t)r->crtc_id_ptr)[0] = 30; ((uint32_t *)(uintptr_t)r->crtc_id_ptr)[1] = 31; }
		r->count_connectors = r->count_encoders = (uint32_t)k->nconns;
		r->count_crtcs = 2;
		r->count_fbs = 0;
	} else if (req == DRM_IOCTL_MODE_GETCONNECTOR) {
		struct drm_mode_get_connector *c = a;
		const struct conn *s = &k->c[c->connector_id - 10];
		if (c->modes_ptr && c->count_modes) {
			struct drm_mode_modeinfo *m = (void *)(uintptr_t)c->modes_ptr;
			*m = (struct drm_mode_modeinfo){ .hdisplay = (uint16_t)s->w, .vdisplay = (uint16_t)s->h, .vrefresh = 60, .type = DRM_MODE_TYPE_PREFERRED };
		}
		if (c->encoders_ptr && c->count_encoders) *(uint32_t *)(uintptr_t)c->encoders_ptr = c->connector_id + 10;
		c->count_modes = s->state == 2 ? 0 : 1;
		c->count_encoders = 1;
		c->connection = s->state;
		c->connector_type = s->type;
		c->connector_type_id = 1;
		c->mm_width = (uint32_t)s->mm_w;
		c->mm_height = (uint32_t)s->mm_h;
		c->encoder_id = 0;
	} else if (req == DRM_IOCTL_MODE_GETENCODER) ((struct drm_mode_get_encoder *)a)->possible_crtcs = 3;
	else if (req == DRM_IOCTL_MODE_SETCRTC) modesets++;
	return 0;
}

#define access fake_access
#define open fake_open
#define close fake_close
#define ioctl fake_ioctl
#define nanosleep fake_nanosleep
#include "kms.c"
#include "scale.h"

#define EDP DRM_MODE_CONNECTOR_eDP
#define DP DRM_MODE_CONNECTOR_DisplayPort
#define HDMI DRM_MODE_CONNECTOR_HDMIA
#define VGA DRM_MODE_CONNECTOR_VGA
static int bad, n;
static struct kms k;

static void check(const char *what, int right) { n++; if (!right) { bad++; printf("FAIL %s\n", what); } }
static int start(struct card a, struct card b, struct card c)
{
	cards[0] = a; cards[1] = b; cards[2] = c;
	now = modesets = tries = 0;
	memset(&k, 0, sizeof k);
	return kms_open(&k, 8000);
}

int main(void)
{
	const struct card none = { 0 }, fw = { "simpledrm", 0, 1, { { DRM_MODE_CONNECTOR_Unknown, 1, 1024, 768, 271, 203 } } };
	const struct conn hd = { DP, 1, 1920, 1080, 531, 299 }, uhd = { HDMI, 1, 3840, 2160, 597, 336 }, off = { DP, 2, 0, 0, 0, 0 };

	check("the laptop: its own panel", !start((struct card){ "i915", 0, 2, { uhd, { EDP, 1, 2880, 1800, 300, 190 } } }, none, none) && k.width == 2880 && k.internal);
	check("and a scale of 2", scale_for(k.width, k.height, k.mm_w, k.mm_h) == 2);
	check("with the other screen as a copy", kms_ext_probe(&k) == 1 && k.ext.width == 3840 && k.ext.conn_id != k.conn_id && k.ext.crtc_id != k.crtc_id);
	check("a PC whose processor's graphics have no monitor: the card with one", !start((struct card){ "i915", 0, 2, { off, off } }, (struct card){ "nouveau", 0, 2, { off, hd } }, none) &&
	      !strcmp(k.driver, "nouveau") && k.width == 1920 && !k.internal);
	check("one monitor is not its own copy", kms_ext_probe(&k) == 0 && !k.ext.on);
	check("the driver comes three seconds after the firmware's screen", !start(fw, (struct card){ "amdgpu", 3000, 1, { hd } }, none) && !strcmp(k.driver, "amdgpu") && now >= 3000 && now < 3100);
	check("no driver at all: the firmware's screen in the end", !start(fw, none, none) && !strcmp(k.driver, "simpledrm") && now >= 8000);
	check("nothing: it says so", start(none, none, none) == -1);
	check("an old VGA output that cannot tell", !start((struct card){ "radeon", 0, 2, { off, { VGA, 3, 1280, 1024, 0, 0 } } }, none, none) && k.width == 1280);
	check("but one that is surely connected comes first", !start((struct card){ "radeon", 0, 2, { { VGA, 3, 1024, 768, 0, 0 }, hd } }, none, none) && k.width == 1920);

	start((struct card){ "amdgpu", 0, 2, { hd, uhd } }, none, none);
	check("two monitors: the second is a copy", k.width == 1920 && kms_ext_probe(&k) == 1 && k.ext.width == 3840);
	kms_present_fb(&k, 1);
	check("nothing happened: the mode is not set again", k.modeset_done && !kms_replugged(&k) && k.modeset_done);
	cards[0].c[0] = off;
	check("the monitor is switched off", !kms_replugged(&k) && k.unplugged && k.modeset_done);
	cards[0].c[0] = hd;
	modesets = 0;
	check("and on: the whole picture again", kms_replugged(&k) == 1 && !k.modeset_done && kms_present_fb(&k, 1) == 0 && modesets == 1);
	check("once", !kms_replugged(&k));
	printf("%d of %d right with made-up cards\n", n - bad, n);
	return bad != 0;
}
