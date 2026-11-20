/* Mistral's engine with WPE WebKit (2026-11-20). See engine.h.
 *
 * WebKit's embedding API (WPEPlatform) lets an app bring its own "platform": the display (the connection to the screen), the
 * views (where a page is shown) and the window they are in (the toplevel). WebKit's own Wayland platform opens a window of its
 * own for every page (that is what the "WebKit test" entries showed); ours instead
 *   - hands every finished picture to the page's surface inside Mistral's window (pagesurf.c),
 *   - passes on the mouse and the keys that mistral.c gives it,
 *   - shares the window's clipboard (plain text, through vwin).
 * WebKit draws in its web process with the GPU; a picture arrives here as a WPEBuffer: GPU memory (a dma-buf, which the
 * compositor shows without a copy) or plain memory (when WebKit draws without the GPU; copied once into a shm buffer).
 * WebKit draws the next picture only after "buffer-rendered" (we send it when the compositor has shown the last one), and
 * reuses a buffer after "buffer-released" (when the compositor no longer needs it).
 *
 * maintainer rules, as far as the engine is concerned:
 *   - cookies and the sites' own storage (staying signed in) are kept in the data folder (~/.mistral);
 *   - the HTTP cache (copies of visited pages) is thrown away at every start and end;
 *   - every permission request is refused: no location, camera, microphone or notifications;
 *   - no history: WebKit keeps back/forward in memory only; WPE WebKit has no form or password saving.
 *
 * Tabs (kit 2): a page that opens a new one (a link to a new window, window.open) gets a tab of its own, related to it (a
 * sign-in window can talk to the page that opened it, and closes its tab with window.close()); a middle click or Ctrl+click
 * on a link opens it in a new tab. Every tab but the one shown is unmapped: WebKit stops drawing it.
 *
 * Not yet: the mouse pointer's shape (WebKit asks for "text", "pointer"...; vwin has no way to set it yet, so it stays an
 * arrow), downloads (kit 3).
 */
#define _GNU_SOURCE
#include "engine.h"
#include "pagesurf.h"
#include <wpe/webkit.h>
#include <wpe/wpe-platform.h>
#include <xkbcommon/xkbcommon.h>
#include <xf86drm.h>
#include <drm_fourcc.h>
#include <linux/input-event-codes.h>
#include <ftw.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct engine {
	WebKitWebView *web;
	WPEView *view;
	struct pagesurf *ps;
	const struct engine_events *ev;
	void *ud;
	WPEBuffer *pending;                      /* given to the compositor, its "shown" not yet come (we hold a ref) */
	int shown;                               /* engine_show */
	int ptr_in;                              /* the pointer is over the page */
	double px, py;                           /* its last place, logical px */
};

static struct vwin *win;
static int g_scale = 1;
static WPEDisplay *display;
static WPEToplevel *toplevel;
static WPEKeymap *keymap;
static WPEClipboard *clipboard;
static WPEDRMDevice *drm_dev;
static WebKitNetworkSession *session;
static WebKitSettings *settings;
static WPEModifiers kbd_mods, ptr_mods;
static char *cache_dir;
/* For engine_report (2026-11-20, the "8 % GPU on a still page" question): how many pictures the pages hand over, how they come
   (GPU memory or a CPU copy) and how much of the page each one changes. */
static struct { long pictures, dmabuf, shm, full; double changed; gint64 since; int told; } st;

/* ---- tests (2026-11-20) -------------------------------------------------------------------------------------------------
   Pages on Amazon and claude.ai end WebKit's page process in Mistral, but not in WebKit's own test browser (same WebKit,
   same sandbox), and nothing says why. Started from Terminal with MISTRAL_TEST set, Mistral writes what pages ask for to
   stderr ("mistral-test: ..."), and each letter in the value changes one thing where our platform differs from the test
   browser's, to find which one the crash comes from:
     x  a crash report from every WebKit process (LD_PRELOAD /usr/lib/mistral/crash.so; lines "crash: ...")
     f  no preferred GPU formats (WebKit picks its own)        g  no GPU device (WebKit draws without the GPU)
     s  one screen (our display has none)                       m  the test browser's settings (WebGL, WebRTC, media...)
     n  WebKit's default data folders, no cookie file           c  no handler for new windows
     p  no handler for permission requests
   Without MISTRAL_TEST nothing changes. */
static const char *test;
static int T(char c) { return test && c && strchr(test, c); }
#define TLOG(...) do { if (test) { fprintf(stderr, "mistral-test: " __VA_ARGS__); fputc('\n', stderr); } } while (0)

/* ---- the page's buffers ------------------------------------------------------------------------------------------------ */

struct bufref {                          /* a WebKit buffer's wl_buffer (dma-bufs: made once, reused with the buffer) */
	struct wl_buffer *wl;
	WPEView *view;
	WPEBuffer *buffer;
	int shm;                             /* a copy for this picture only: freed when the compositor releases it */
};

static void bufref_released(void *ud)
{
	struct bufref *r = ud;
	if (r->shm) { ps_buffer_free(r->wl); g_free(r); return; }
	wpe_view_buffer_released(r->view, r->buffer);
}
static void bufref_free(gpointer p)      /* WebKit is done with the buffer */
{
	struct bufref *r = p;
	ps_buffer_free(r->wl);
	g_free(r);
}

static void presented(void *ud)          /* the compositor has shown the last picture: WebKit may draw the next one */
{
	struct engine *e = ud;
	WPEBuffer *b = e->pending;
	if (!b) return;
	e->pending = NULL;
	wpe_view_buffer_rendered(e->view, b);
	g_object_unref(b);
}

/* ---- our platform: the view ---------------------------------------------------------------------------------------------- */

typedef struct { WPEView parent; } MistralView;
typedef struct { WPEViewClass parent_class; } MistralViewClass;
G_DEFINE_TYPE(MistralView, mistral_view, WPE_TYPE_VIEW)

static gboolean view_render_buffer(WPEView *view, WPEBuffer *buffer, const WPERectangle *rects, guint n, GError **error)
{
	struct engine *e = g_object_get_data(G_OBJECT(view), "mistral");
	int fence = wpe_buffer_take_rendering_fence(buffer);    /* (not explicit sync: WebKit has waited for it already) */
	if (fence >= 0) close(fence);
	if (!e || !e->ps) {                                     /* not ours yet: say it was shown so WebKit carries on */
		wpe_view_buffer_rendered(view, buffer);
		return TRUE;
	}
	if (!e->shown) {                                        /* a hidden page (a tab behind): nothing is shown, nothing kept */
		wpe_view_buffer_rendered(view, buffer);
		wpe_view_buffer_released(view, buffer);
		return TRUE;
	}
	int w = wpe_buffer_get_width(buffer), h = wpe_buffer_get_height(buffer);
	struct wl_buffer *wl = NULL;
	int copied = 0;
	if (WPE_IS_BUFFER_DMA_BUF(buffer)) {
		struct bufref *r = wpe_buffer_get_user_data(buffer);
		if (!r) {
			WPEBufferDMABuf *d = WPE_BUFFER_DMA_BUF(buffer);
			int np = (int)wpe_buffer_dma_buf_get_n_planes(d);
			int fds[4]; uint32_t offs[4], strides[4];
			if (np < 1 || np > 4) np = 1;
			for (int i = 0; i < np; i++) {
				fds[i] = wpe_buffer_dma_buf_get_fd(d, (guint32)i);
				offs[i] = wpe_buffer_dma_buf_get_offset(d, (guint32)i);
				strides[i] = wpe_buffer_dma_buf_get_stride(d, (guint32)i);
			}
			r = g_new0(struct bufref, 1);
			r->view = view; r->buffer = buffer;
			r->wl = ps_buffer_dmabuf(w, h, wpe_buffer_dma_buf_get_format(d), wpe_buffer_dma_buf_get_modifier(d), np, fds, offs,
			                         strides, bufref_released, r);
			if (!r->wl) { g_free(r); r = NULL; }
			else wpe_buffer_set_user_data(buffer, r, bufref_free);
		}
		if (r) wl = r->wl;
	} else if (WPE_IS_BUFFER_SHM(buffer)) {
		GBytes *bytes = wpe_buffer_shm_get_data(WPE_BUFFER_SHM(buffer));
		gsize size = 0;
		const void *px = bytes ? g_bytes_get_data(bytes, &size) : NULL;
		int stride = (int)wpe_buffer_shm_get_stride(WPE_BUFFER_SHM(buffer));
		if (px && size >= (gsize)stride * (gsize)h) {
			struct bufref *r = g_new0(struct bufref, 1);
			r->shm = 1;
			r->wl = ps_buffer_shm(px, w, h, stride, bufref_released, r);
			if (r->wl) { wl = r->wl; copied = 1; } else g_free(r);
		}
	}
	if (!wl) {
		g_set_error_literal(error, WPE_VIEW_ERROR, WPE_VIEW_ERROR_RENDER_FAILED, "mistral: the compositor did not take the picture");
		return FALSE;
	}
	int dmg[4 * 16], nd = 0;
	if (n <= 16) for (guint i = 0; i < n; i++, nd++) {
		dmg[4 * nd] = rects[i].x; dmg[4 * nd + 1] = rects[i].y; dmg[4 * nd + 2] = rects[i].width; dmg[4 * nd + 3] = rects[i].height;
	}
	if (e->pending) {                                       /* (WebKit waits for "rendered"; only if a page was hidden) */
		WPEBuffer *old = e->pending;
		e->pending = NULL;
		wpe_view_buffer_rendered(view, old);
		g_object_unref(old);
	}
	st.pictures++;
	if (copied) st.shm++; else st.dmabuf++;
	if (nd == 0 || w <= 0 || h <= 0) { st.full++; st.changed += 1; }
	else {
		double a = 0;
		for (int i = 0; i < nd; i++) a += (double)dmg[4 * i + 2] * dmg[4 * i + 3];
		st.changed += a / ((double)w * h) > 1 ? 1 : a / ((double)w * h);
	}
	if (!st.told && !copied) {                              /* once: how WebKit draws (GPU memory, its format) */
		WPEBufferDMABuf *d = WPE_BUFFER_DMA_BUF(buffer);
		guint32 f = wpe_buffer_dma_buf_get_format(d);
		fprintf(stderr, "mistral: WebKit draws with the GPU: %dx%d, format %c%c%c%c, modifier 0x%llx\n", w, h, f & 0xff, (f >> 8) & 0xff,
		        (f >> 16) & 0xff, (f >> 24) & 0xff, (unsigned long long)wpe_buffer_dma_buf_get_modifier(d));
		st.told = 1;
	} else if (!st.told) {
		fprintf(stderr, "mistral: WebKit draws WITHOUT the GPU (pictures in plain memory, copied: slow, more CPU)\n");
		st.told = 1;
	}
	if (test) {
		static int lw, lh;
		if (w != lw || h != lh) { TLOG("picture %dx%d (%s)", w, h, copied ? "copy" : "GPU"); lw = w; lh = h; }
	}
	e->pending = g_object_ref(buffer);
	ps_present(e->ps, wl, dmg, nd);                         /* (calls presented() at once when the page is hidden) */
	if (copied) wpe_view_buffer_released(view, buffer);     /* our copy is on its way; WebKit may draw into it again */
	return TRUE;
}

static void mistral_view_class_init(MistralViewClass *c) { WPE_VIEW_CLASS(c)->render_buffer = view_render_buffer; }
static void mistral_view_init(MistralView *v) { (void)v; }

/* ---- the clipboard: the window's (vwin), plain text ------------------------------------------------------------------------ */

typedef struct { WPEClipboard parent; } MistralClipboard;
typedef struct { WPEClipboardClass parent_class; } MistralClipboardClass;
G_DEFINE_TYPE(MistralClipboard, mistral_clipboard, WPE_TYPE_CLIPBOARD)

static int is_text(const char *format) { return format && !strncmp(format, "text/plain", 10); }

static GBytes *clip_read(WPEClipboard *c, const char *format)           /* a page pastes what another app copied */
{
	(void)c;
	if (!is_text(format) || !win) return NULL;
	char *t = vwin_clip_get(win);
	if (!t) return NULL;
	return g_bytes_new_with_free_func(t, strlen(t), free, t);
}
static void clip_changed(WPEClipboard *c, GPtrArray *formats, gboolean local, WPEClipboardContent *content)
{
	if (local && content && win) {                                      /* a page copied: it becomes the window's */
		const char *t = wpe_clipboard_content_get_text(content);
		if (t) vwin_clip_set(win, t);
	}
	WPE_CLIPBOARD_CLASS(mistral_clipboard_parent_class)->changed(c, formats, local, content);
}
static void mistral_clipboard_class_init(MistralClipboardClass *c)
{
	WPE_CLIPBOARD_CLASS(c)->read = clip_read;
	WPE_CLIPBOARD_CLASS(c)->changed = clip_changed;
}
static void mistral_clipboard_init(MistralClipboard *c) { (void)c; }

void engine_selection(int has_text, int ours)        /* the clipboard changed (another app copied, or it was emptied) */
{
	if (ours || !clipboard) return;
	GPtrArray *f = NULL;
	if (has_text) {
		f = g_ptr_array_new_null_terminated(2, NULL, TRUE);
		g_ptr_array_add(f, (gpointer)g_intern_static_string("text/plain;charset=utf-8"));
		g_ptr_array_add(f, (gpointer)g_intern_static_string("text/plain"));
	}
	WPE_CLIPBOARD_CLASS(mistral_clipboard_parent_class)->changed(clipboard, f, FALSE, NULL);
	if (f) g_ptr_array_unref(f);
}

/* ---- our platform: the display ----------------------------------------------------------------------------------------- */

typedef struct { WPEDisplay parent; } MistralDisplay;
typedef struct { WPEDisplayClass parent_class; } MistralDisplayClass;
G_DEFINE_TYPE(MistralDisplay, mistral_display, WPE_TYPE_DISPLAY)

static gboolean disp_connect(WPEDisplay *d, GError **error) { (void)d; (void)error; return TRUE; }
static WPEView *disp_create_view(WPEDisplay *d)
{
	WPEView *v = g_object_new(mistral_view_get_type(), "display", d, NULL);
	wpe_view_set_toplevel(v, toplevel);                  /* every page is in our one window */
	return v;
}
static WPEKeymap *disp_get_keymap(WPEDisplay *d) { (void)d; return keymap; }
static WPEClipboard *disp_get_clipboard(WPEDisplay *d) { (void)d; return clipboard; }
static WPEDRMDevice *disp_get_drm_device(WPEDisplay *d) { (void)d; return drm_dev; }

/* What WebKit may draw into: the formats the compositor said it shows directly, the usual 8-bit ones first (WebKit takes the
   first it can draw into). */
static WPEBufferFormats *disp_get_formats(WPEDisplay *d)
{
	(void)d;
	if (T('f')) { TLOG("no preferred formats (f)"); return NULL; }
	int n = 0;
	const struct ps_format *f = ps_formats(&n);
	static const uint32_t want[] = { DRM_FORMAT_ARGB8888, DRM_FORMAT_XRGB8888 };
	int any = 0;
	for (int i = 0; i < n; i++) if (f[i].fourcc == want[0] || f[i].fourcc == want[1]) any = 1;
	if (!any) return NULL;                               /* (WebKit then decides itself) */
	WPEBufferFormatsBuilder *b = wpe_buffer_formats_builder_new(drm_dev);
	wpe_buffer_formats_builder_append_group(b, NULL, WPE_BUFFER_FORMAT_USAGE_RENDERING);
	for (int k = 0; k < 2; k++)
		for (int i = 0; i < n; i++) if (f[i].fourcc == want[k]) wpe_buffer_formats_builder_append_format(b, f[i].fourcc, f[i].modifier);
	return wpe_buffer_formats_builder_end(b);           /* (it frees the builder) */
}

typedef struct { WPEScreen parent; } MistralScreen;
typedef struct { WPEScreenClass parent_class; } MistralScreenClass;
G_DEFINE_TYPE(MistralScreen, mistral_screen, WPE_TYPE_SCREEN)
static void mistral_screen_class_init(MistralScreenClass *c) { (void)c; }
static void mistral_screen_init(MistralScreen *s) { (void)s; }
static WPEScreen *screen;
static guint disp_n_screens(WPEDisplay *d) { (void)d; return screen ? 1 : 0; }
static WPEScreen *disp_get_screen(WPEDisplay *d, guint i) { (void)d; return i == 0 ? screen : NULL; }

static void mistral_display_class_init(MistralDisplayClass *c)
{
	WPEDisplayClass *dc = WPE_DISPLAY_CLASS(c);
	dc->connect = disp_connect;
	dc->create_view = disp_create_view;
	dc->get_keymap = disp_get_keymap;
	dc->get_clipboard = disp_get_clipboard;
	dc->get_drm_device = disp_get_drm_device;
	dc->get_preferred_buffer_formats = disp_get_formats;
	dc->get_n_screens = disp_n_screens;
	dc->get_screen = disp_get_screen;
}
static void mistral_display_init(MistralDisplay *d) { (void)d; }

/* In an app's sandbox only the GPU's drawing device (renderD*) is there, never its screen device (card*), so libdrm cannot name
   the screen device. WebKit wants both names (wpe_drm_device_new refuses a missing one) but uses the screen device's only as
   a label: it always opens the drawing device. /sys (read-only in the sandbox) still names it. (2026-11-20: without this,
   Mistral's first run on the laptop drew without the GPU.) */
static void screen_node_name(const char *rend, char *out, size_t len)
{
	struct stat st;
	if (stat(rend, &st) || !S_ISCHR(st.st_mode)) return;
	char p[96];
	snprintf(p, sizeof p, "/sys/dev/char/%u:%u/device/drm", major(st.st_rdev), minor(st.st_rdev));
	DIR *d = opendir(p);
	if (!d) return;
	struct dirent *e;
	while ((e = readdir(d)))
		if (!strncmp(e->d_name, "card", 4) && e->d_name[4] >= '0' && e->d_name[4] <= '9' && !strchr(e->d_name, '-')) {
			snprintf(out, len, "/dev/dri/%s", e->d_name);
			break;
		}
	closedir(d);
}

/* The GPU WebKit draws with: the compositor's (from its dma-buf feedback), else the first one with a render node. */
static WPEDRMDevice *find_drm_device(void)
{
	char prim[64] = "", rend[64] = "";
	drmDevicePtr dev = NULL;
	dev_t id = ps_device();
	if (id && !drmGetDeviceFromDevId(id, 0, &dev)) {
		if (dev->available_nodes & (1 << DRM_NODE_PRIMARY)) g_strlcpy(prim, dev->nodes[DRM_NODE_PRIMARY], sizeof prim);
		if (dev->available_nodes & (1 << DRM_NODE_RENDER)) g_strlcpy(rend, dev->nodes[DRM_NODE_RENDER], sizeof rend);
		drmFreeDevice(&dev);
	}
	if (!*rend) {
		drmDevicePtr list[8];
		int n = drmGetDevices2(0, list, 8);
		for (int i = 0; i < n && !*rend; i++) {
			if (!(list[i]->available_nodes & (1 << DRM_NODE_RENDER))) continue;
			g_strlcpy(rend, list[i]->nodes[DRM_NODE_RENDER], sizeof rend);
			prim[0] = 0;
			if (list[i]->available_nodes & (1 << DRM_NODE_PRIMARY)) g_strlcpy(prim, list[i]->nodes[DRM_NODE_PRIMARY], sizeof prim);
		}
		if (n > 0) drmFreeDevices(list, n);
	}
	if (!*rend && !*prim) return NULL;
	if (!*prim) screen_node_name(rend, prim, sizeof prim);
	if (!*prim) g_strlcpy(prim, rend, sizeof prim);      /* (only a label: see screen_node_name) */
	return wpe_drm_device_new(prim, *rend ? rend : NULL);
}

/* ---- the cache, thrown away ------------------------------------------------------------------------------------------- */

static int rm_one(const char *path, const struct stat *st, int type, struct FTW *ftw)
{
	(void)st; (void)ftw;
	if (type == FTW_DP) rmdir(path); else unlink(path);
	return 0;
}
static void drop_cache(void) { if (cache_dir) nftw(cache_dir, rm_one, 16, FTW_DEPTH | FTW_PHYS); }

/* ---- start and end ----------------------------------------------------------------------------------------------------- */

int engine_init(struct vwin *w, const char *data_dir)
{
	win = w;
	g_scale = w->scale > 0 ? w->scale : 1;
	test = getenv("MISTRAL_TEST");
	if (test) {
		fprintf(stderr, "mistral-test: MISTRAL_TEST=%s\n", test);
		if (T('x')) {                                      /* before WebKit starts any process: they inherit it */
			const char *old = getenv("LD_PRELOAD");
			char *v = g_strdup_printf("/usr/lib/mistral/crash.so%s%s", old && *old ? ":" : "", old && *old ? old : "");
			setenv("LD_PRELOAD", v, 1);
			g_free(v);
			TLOG("crash reports on (x)");
		}
	}
	if (ps_init(w)) return -1;
	drm_dev = T('g') ? NULL : find_drm_device();
	if (T('g')) TLOG("no GPU device (g)");
	else if (drm_dev) TLOG("GPU device %s / %s", wpe_drm_device_get_primary_node(drm_dev), wpe_drm_device_get_render_node(drm_dev));
	if (!drm_dev) fprintf(stderr, "mistral: no GPU device found; WebKit draws without the GPU\n");
	display = g_object_new(mistral_display_get_type(), NULL);
	keymap = wpe_keymap_xkb_new();
	clipboard = g_object_new(mistral_clipboard_get_type(), "display", display, NULL);
	toplevel = g_object_new(WPE_TYPE_TOPLEVEL, "display", display, "max-views", 0, NULL);
	wpe_toplevel_scale_changed(toplevel, g_scale);
	GError *err = NULL;
	if (!wpe_display_connect(display, &err)) {
		fprintf(stderr, "mistral: %s\n", err ? err->message : "the display did not connect");
		g_clear_error(&err);
		return -1;
	}
	if (T('s')) {                                          /* (before set_primary: WebKit reads the screens then) */
		screen = g_object_new(mistral_screen_get_type(), "id", 1, NULL);
		wpe_screen_set_position(screen, 0, 0);
		wpe_screen_set_size(screen, 1440, 900);
		wpe_screen_set_physical_size(screen, 302, 189);
		wpe_screen_set_scale(screen, g_scale);
		wpe_screen_set_refresh_rate(screen, 60000);
		TLOG("one screen (s)");
	}
	wpe_display_set_primary(display);
	/* (pages ask whether there is a mouse: hover menus and the like) */
	wpe_display_set_available_input_devices(display, WPE_AVAILABLE_INPUT_DEVICE_MOUSE | WPE_AVAILABLE_INPUT_DEVICE_KEYBOARD);

	cache_dir = g_build_filename(data_dir, "cache", NULL);
	drop_cache();
	if (T('n')) {
		session = webkit_network_session_new(NULL, NULL);
		TLOG("WebKit's default data folders, no cookie file (n)");
	} else {
		session = webkit_network_session_new(data_dir, cache_dir);
		char *cookies = g_build_filename(data_dir, "cookies.sqlite", NULL);
		webkit_cookie_manager_set_persistent_storage(webkit_network_session_get_cookie_manager(session), cookies,
		                                             WEBKIT_COOKIE_PERSISTENT_STORAGE_SQLITE);
		g_free(cookies);
	}
	settings = webkit_settings_new();
	webkit_settings_set_enable_developer_extras(settings, FALSE);
	if (test)
		TLOG("settings: webgl %d, webrtc %d, media-stream %d, encrypted-media %d, media %d, mediasource %d, js %d",
		     webkit_settings_get_enable_webgl(settings), webkit_settings_get_enable_webrtc(settings),
		     webkit_settings_get_enable_media_stream(settings), webkit_settings_get_enable_encrypted_media(settings),
		     webkit_settings_get_enable_media(settings), webkit_settings_get_enable_mediasource(settings),
		     webkit_settings_get_enable_javascript(settings));
	if (T('m')) {
		g_object_set(settings, "enable-developer-extras", TRUE, "enable-webgl", TRUE, "enable-media-stream", TRUE, "enable-webrtc", TRUE,
		             "enable-encrypted-media", TRUE, NULL);
		TLOG("the test browser's settings (m)");
	}
	return 0;
}

void engine_exit(void)
{
	g_clear_object(&settings);
	g_clear_object(&session);
	drop_cache();
	g_free(cache_dir); cache_dir = NULL;
	ps_exit();
}

/* ---- a page ------------------------------------------------------------------------------------------------------------- */

static void notify(GObject *o, GParamSpec *ps, gpointer ud) { (void)o; (void)ps; struct engine *e = ud; if (e->ev->changed) e->ev->changed(e->ud); }
static void load_changed(WebKitWebView *v, WebKitLoadEvent ev, gpointer ud)
{
	static const char *names[] = { "started", "redirected", "committed", "finished" };
	TLOG("load %s %s", ev <= WEBKIT_LOAD_FINISHED ? names[ev] : "?", webkit_web_view_get_uri(v));
	notify(NULL, NULL, ud);
}
static gboolean t_load_failed(WebKitWebView *v, WebKitLoadEvent ev, char *uri, GError *err, gpointer ud)
{
	(void)v; (void)ev; (void)ud;
	TLOG("load failed %s: %s", uri, err ? err->message : "?");
	return FALSE;
}
static gboolean t_policy(WebKitWebView *v, WebKitPolicyDecision *d, WebKitPolicyDecisionType type, gpointer ud)
{
	(void)v; (void)ud;
	if (type == WEBKIT_POLICY_DECISION_TYPE_RESPONSE) {
		WebKitURIResponse *r = webkit_response_policy_decision_get_response(WEBKIT_RESPONSE_POLICY_DECISION(d));
		TLOG("policy response %s %s (%s)", webkit_uri_response_get_mime_type(r), webkit_uri_response_get_uri(r),
		     webkit_response_policy_decision_is_mime_type_supported(WEBKIT_RESPONSE_POLICY_DECISION(d)) ? "shown" : "NOT shown");
	} else {
		WebKitNavigationAction *a = webkit_navigation_policy_decision_get_navigation_action(WEBKIT_NAVIGATION_POLICY_DECISION(d));
		WebKitURIRequest *rq = webkit_navigation_action_get_request(a);
		TLOG("policy %s %s", type == WEBKIT_POLICY_DECISION_TYPE_NAVIGATION_ACTION ? "navigation" : "new window",
		     rq ? webkit_uri_request_get_uri(rq) : "?");
	}
	return FALSE;
}
static gboolean t_dialog(WebKitWebView *v, WebKitScriptDialog *dl, gpointer ud)
{
	(void)v; (void)ud;
	TLOG("script dialog type %d", (int)webkit_script_dialog_get_dialog_type(dl));
	return FALSE;
}
static gboolean t_query(WebKitWebView *v, WebKitPermissionStateQuery *q, gpointer ud)
{
	(void)v; (void)ud;
	TLOG("permission state query %s", webkit_permission_state_query_get_name(q));
	return FALSE;
}
static gboolean t_bool(WebKitWebView *v, gpointer ud) { (void)v; TLOG("%s", (const char *)ud); return FALSE; }
static void t_void(WebKitWebView *v, gpointer ud) { (void)v; TLOG("%s", (const char *)ud); }
static void t_responsive(GObject *o, GParamSpec *ps, gpointer ud)
{
	(void)ps; (void)ud;
	TLOG("page process responsive: %d", webkit_web_view_get_is_web_process_responsive(WEBKIT_WEB_VIEW(o)));
}
static gboolean refuse(WebKitWebView *v, WebKitPermissionRequest *r, gpointer ud)    /* location, camera, notifications... */
{
	(void)v; (void)ud;
	TLOG("permission request %s: refused", G_OBJECT_TYPE_NAME(r));
	webkit_permission_request_deny(r);
	return TRUE;
}
static WebKitWebView *new_window(WebKitWebView *v, WebKitNavigationAction *a, gpointer ud)
{
	struct engine *e = ud;
	struct engine *n = e->ev->open ? e->ev->open(e->ud) : NULL;
	if (n) { TLOG("new window: a new tab"); return n->web; }   /* (WebKit loads the page in it; the tab keeps the reference) */
	WebKitURIRequest *rq = webkit_navigation_action_get_request(a);   /* no room for a tab: here */
	const char *u = rq ? webkit_uri_request_get_uri(rq) : NULL;
	TLOG("new window %s: loaded in this page", u ? u : "(none)");
	if (u && *u) webkit_web_view_load_uri(v, u);
	return NULL;
}
static void crashed(WebKitWebView *v, WebKitWebProcessTerminationReason why, gpointer ud)
{
	(void)ud;
	fprintf(stderr, "mistral: the page's process ended (%s)\n", why == WEBKIT_WEB_PROCESS_EXCEEDED_MEMORY_LIMIT ? "too much memory" :
	        why == WEBKIT_WEB_PROCESS_TERMINATED_BY_API ? "ended" : "crashed");
	notify(NULL, NULL, ud);
	(void)v;
}

/* A middle click or a Ctrl+click on a link: the page in a new tab (as other browsers do), not here. */
static gboolean decide(WebKitWebView *v, WebKitPolicyDecision *d, WebKitPolicyDecisionType type, gpointer ud)
{
	(void)v;
	struct engine *e = ud;
	if (type != WEBKIT_POLICY_DECISION_TYPE_NAVIGATION_ACTION || !e->ev->open) return FALSE;
	WebKitNavigationAction *a = webkit_navigation_policy_decision_get_navigation_action(WEBKIT_NAVIGATION_POLICY_DECISION(d));
	if (webkit_navigation_action_get_navigation_type(a) != WEBKIT_NAVIGATION_TYPE_LINK_CLICKED) return FALSE;
	int middle = webkit_navigation_action_get_mouse_button(a) == 2;
	int ctrl = (webkit_navigation_action_get_modifiers(a) & WPE_MODIFIER_KEYBOARD_CONTROL) != 0;
	if (!middle && !ctrl) return FALSE;
	WebKitURIRequest *rq = webkit_navigation_action_get_request(a);
	char *u = rq && webkit_uri_request_get_uri(rq) ? g_strdup(webkit_uri_request_get_uri(rq)) : NULL;
	if (!u) return FALSE;
	webkit_policy_decision_ignore(d);
	struct engine *n = e->ev->open(e->ud);
	webkit_web_view_load_uri(n ? n->web : e->web, u);
	g_free(u);
	return TRUE;
}

static void close_asked(WebKitWebView *v, gpointer ud) { (void)v; struct engine *e = ud; if (e->ev->closed) e->ev->closed(e->ud); }

struct engine *engine_new(const struct engine_events *ev, void *ud, struct engine *related)
{
	struct engine *e = g_new0(struct engine, 1);
	e->ev = ev; e->ud = ud;
	e->ps = ps_new(presented, e);
	if (!e->ps) { g_free(e); return NULL; }
	if (related)                                          /* (a related view takes its session and settings from it) */
		e->web = g_object_new(WEBKIT_TYPE_WEB_VIEW, "display", display, "related-view", related->web, NULL);
	else
		e->web = g_object_new(WEBKIT_TYPE_WEB_VIEW, "display", display, "network-session", session, "settings", settings, NULL);
	e->view = webkit_web_view_get_wpe_view(e->web);
	if (!e->view) { g_object_unref(e->web); ps_free(e->ps); g_free(e); return NULL; }
	g_object_set_data(G_OBJECT(e->view), "mistral", e);
	if (wpe_view_get_toplevel(e->view) != toplevel) wpe_view_set_toplevel(e->view, toplevel);
	WebKitColor bg = { 0x1c / 255.0, 0x1c / 255.0, 0x1e / 255.0, 1 };   /* Charcoal behind a page that has not drawn yet */
	webkit_web_view_set_background_color(e->web, &bg);
	static const char *props[] = { "notify::uri", "notify::title", "notify::estimated-load-progress", "notify::is-loading" };
	for (unsigned i = 0; i < G_N_ELEMENTS(props); i++) g_signal_connect(e->web, props[i], G_CALLBACK(notify), e);
	g_signal_connect(e->web, "load-changed", G_CALLBACK(load_changed), e);
	if (!T('p')) g_signal_connect(e->web, "permission-request", G_CALLBACK(refuse), e);
	else TLOG("no permission handler (p)");
	if (!T('c')) g_signal_connect(e->web, "create", G_CALLBACK(new_window), e);
	else TLOG("no new-window handler (c)");
	g_signal_connect(e->web, "web-process-terminated", G_CALLBACK(crashed), e);
	g_signal_connect(e->web, "close", G_CALLBACK(close_asked), e);
	if (test) {                                    /* (before decide: a handled decision stops the signal) */
		g_signal_connect(e->web, "load-failed", G_CALLBACK(t_load_failed), e);
		g_signal_connect(e->web, "decide-policy", G_CALLBACK(t_policy), e);
		g_signal_connect(e->web, "script-dialog", G_CALLBACK(t_dialog), e);
		g_signal_connect(e->web, "query-permission-state", G_CALLBACK(t_query), e);
		g_signal_connect(e->web, "enter-fullscreen", G_CALLBACK(t_bool), (gpointer)"enter fullscreen");
		g_signal_connect(e->web, "show-notification", G_CALLBACK(t_bool), (gpointer)"show notification");
		g_signal_connect(e->web, "run-file-chooser", G_CALLBACK(t_bool), (gpointer)"file chooser");
		g_signal_connect(e->web, "authenticate", G_CALLBACK(t_bool), (gpointer)"authenticate");
		g_signal_connect(e->web, "close", G_CALLBACK(t_void), (gpointer)"window.close()");
		g_signal_connect(e->web, "insecure-content-detected", G_CALLBACK(t_void), (gpointer)"insecure content");
		g_signal_connect(e->web, "notify::is-web-process-responsive", G_CALLBACK(t_responsive), e);
	}
	g_signal_connect(e->web, "decide-policy", G_CALLBACK(decide), e);
	return e;
}

void engine_free(struct engine *e)
{
	if (!e) return;
	g_signal_handlers_disconnect_by_data(e->web, e);
	g_object_set_data(G_OBJECT(e->view), "mistral", NULL);
	if (e->pending) { g_object_unref(e->pending); e->pending = NULL; }
	g_object_unref(e->web);
	ps_free(e->ps);
	g_free(e);
}

void engine_place(struct engine *e, int x, int y, int w, int h)
{
	if (!e) return;
	ps_place(e->ps, x, y, w, h, g_scale);
	wpe_view_resized(e->view, w / g_scale, h / g_scale);
}

void engine_show(struct engine *e, int on)
{
	if (!e) return;
	e->shown = on;
	ps_show(e->ps, on);
	if (on) { wpe_view_set_visible(e->view, TRUE); wpe_view_map(e->view); }
	else {
		wpe_view_unmap(e->view);
		presented(e);                         /* a picture waiting to be shown never will be: let WebKit go on */
	}
}

void engine_load(struct engine *e, const char *uri) { if (e) webkit_web_view_load_uri(e->web, uri); }
void engine_back(struct engine *e) { if (e) webkit_web_view_go_back(e->web); }
void engine_forward(struct engine *e) { if (e) webkit_web_view_go_forward(e->web); }
void engine_reload(struct engine *e) { if (e) webkit_web_view_reload(e->web); }
void engine_stop(struct engine *e) { if (e) webkit_web_view_stop_loading(e->web); }
const char *engine_uri(struct engine *e) { const char *u = e ? webkit_web_view_get_uri(e->web) : NULL; return u ? u : ""; }
const char *engine_title(struct engine *e) { const char *t = e ? webkit_web_view_get_title(e->web) : NULL; return t ? t : ""; }
int engine_progress(struct engine *e) { return e ? (int)(webkit_web_view_get_estimated_load_progress(e->web) * 100 + 0.5) : 0; }
int engine_loading(struct engine *e) { return e && webkit_web_view_is_loading(e->web); }
int engine_can_back(struct engine *e) { return e && webkit_web_view_can_go_back(e->web); }
int engine_can_forward(struct engine *e) { return e && webkit_web_view_can_go_forward(e->web); }

/* ---- what the user does ----------------------------------------------------------------------------------------------- */

static WPEModifiers mods(void) { return (WPEModifiers)(kbd_mods | ptr_mods); }

static void send(WPEView *v, WPEEvent *ev) { wpe_view_event(v, ev); wpe_event_unref(ev); }

void engine_pointer(struct engine *e, int what, int x, int y, int button)
{
	if (!e) return;
	double lx = (double)x / g_scale, ly = (double)y / g_scale;
	guint32 t = win->ev_time;
	if (what == VW_PTR_LEAVE) {
		if (!e->ptr_in) return;
		e->ptr_in = 0;
		send(e->view, wpe_event_pointer_move_new(WPE_EVENT_POINTER_LEAVE, e->view, WPE_INPUT_SOURCE_MOUSE, t, mods(), -1, -1, 0, 0));
		return;
	}
	if (!e->ptr_in) {
		e->ptr_in = 1;
		e->px = lx; e->py = ly;
		send(e->view, wpe_event_pointer_move_new(WPE_EVENT_POINTER_ENTER, e->view, WPE_INPUT_SOURCE_MOUSE, t, mods(), lx, ly, 0, 0));
	}
	if (what == VW_PTR_MOVE) {
		send(e->view, wpe_event_pointer_move_new(WPE_EVENT_POINTER_MOVE, e->view, WPE_INPUT_SOURCE_MOUSE, t, mods(), lx, ly,
		                                         lx - e->px, ly - e->py));
		e->px = lx; e->py = ly;
		return;
	}
	guint b = button == BTN_LEFT ? WPE_BUTTON_PRIMARY : button == BTN_RIGHT ? WPE_BUTTON_SECONDARY :
	          button == BTN_MIDDLE ? WPE_BUTTON_MIDDLE : (guint)(button - BTN_LEFT + 1);
	WPEModifiers m = b == 1 ? WPE_MODIFIER_POINTER_BUTTON1 : b == 2 ? WPE_MODIFIER_POINTER_BUTTON2 : b == 3 ? WPE_MODIFIER_POINTER_BUTTON3 :
	                 b == 4 ? WPE_MODIFIER_POINTER_BUTTON4 : b == 5 ? WPE_MODIFIER_POINTER_BUTTON5 : 0;
	int down = what == VW_PTR_DOWN;
	if (down) ptr_mods |= m; else ptr_mods &= ~m;
	guint count = down ? wpe_view_compute_press_count(e->view, lx, ly, b, t) : 0;
	send(e->view, wpe_event_pointer_button_new(down ? WPE_EVENT_POINTER_DOWN : WPE_EVENT_POINTER_UP, e->view, WPE_INPUT_SOURCE_MOUSE,
	                                           t, mods(), b, lx, ly, count));
}

/* Scrolling: a mouse wheel's click comes as 10 units from vcomp; WebKit wants wheel clicks as steps (it scrolls a few lines per
   step, like other browsers), and a touchpad's movement as pixels. */
void engine_scroll(struct engine *e, int x, int y, int dx, int dy)
{
	if (!e) return;
	double lx = (double)x / g_scale, ly = (double)y / g_scale;
	WPEEvent *ev;
	if (win->scroll_wheel)
		ev = wpe_event_scroll_new(e->view, WPE_INPUT_SOURCE_MOUSE, win->ev_time, mods(), -(double)dx / g_scale / 10.0,
		                          -(double)dy / g_scale / 10.0, FALSE, FALSE, lx, ly);
	else
		ev = wpe_event_scroll_new(e->view, WPE_INPUT_SOURCE_TOUCHPAD, win->ev_time, mods(), -(double)dx / g_scale,
		                          -(double)dy / g_scale, TRUE, FALSE, lx, ly);
	send(e->view, ev);
}

void engine_keymap(int fd, uint32_t size)
{
	if (keymap) wpe_keymap_xkb_update(WPE_KEYMAP_XKB(keymap), XKB_KEYMAP_FORMAT_TEXT_V1, fd, size);   /* (it closes fd) */
	else close(fd);
}

void engine_mods(uint32_t depressed, uint32_t latched, uint32_t locked, uint32_t group)
{
	struct xkb_state *st = keymap ? wpe_keymap_xkb_get_xkb_state(WPE_KEYMAP_XKB(keymap)) : NULL;
	if (!st) return;
	xkb_state_update_mask(st, depressed, latched, locked, 0, 0, group);
	kbd_mods = wpe_keymap_get_modifiers(keymap);
}

void engine_key(struct engine *e, unsigned code, int pressed)
{
	struct xkb_state *st = keymap ? wpe_keymap_xkb_get_xkb_state(WPE_KEYMAP_XKB(keymap)) : NULL;
	if (!e || !st) return;
	guint key = code + 8;                                   /* evdev code -> XKB key code */
	guint keyval = xkb_state_key_get_one_sym(st, key);
	if (keyval == XKB_KEY_NoSymbol) return;
	guint m = mods();
	guint bit = 0;
	switch (keyval) {                                       /* a modifier key's own press already counts (as WebKit's seat does) */
	case WPE_KEY_Control_L: case WPE_KEY_Control_R: bit = WPE_MODIFIER_KEYBOARD_CONTROL; break;
	case WPE_KEY_Shift_L: case WPE_KEY_Shift_R: bit = WPE_MODIFIER_KEYBOARD_SHIFT; break;
	case WPE_KEY_Alt_L: case WPE_KEY_Alt_R: bit = WPE_MODIFIER_KEYBOARD_ALT; break;
	case WPE_KEY_Meta_L: case WPE_KEY_Meta_R: bit = WPE_MODIFIER_KEYBOARD_META; break;
	}
	if (bit) { if (pressed) m |= bit; else m &= ~bit; }
	send(e->view, wpe_event_keyboard_new(pressed ? WPE_EVENT_KEYBOARD_KEY_DOWN : WPE_EVENT_KEYBOARD_KEY_UP, e->view,
	                                     WPE_INPUT_SOURCE_KEYBOARD, win->ev_time, (WPEModifiers)m, key, keyval));
}

void engine_focus(struct engine *e, int has)
{
	if (!e) return;
	if (has) wpe_view_focus_in(e->view); else wpe_view_focus_out(e->view);
}

void engine_window_active(int active)
{
	if (toplevel) wpe_toplevel_state_changed(toplevel, active ? WPE_TOPLEVEL_STATE_ACTIVE : WPE_TOPLEVEL_STATE_NONE);
}

void engine_report(void)
{
	gint64 now = g_get_monotonic_time();
	double secs = st.since ? (double)(now - st.since) / 1e6 : 0;
	if (secs <= 0) fprintf(stderr, "mistral: report: counting starts now\n");
	else fprintf(stderr, "mistral: in the last %.0f s the page handed over %ld pictures (%.1f a second; %ld in GPU memory, %ld copied); "
	             "each changed %.0f %% of the page on average (%ld whole pictures)\n", secs, st.pictures, st.pictures / secs, st.dmabuf,
	             st.shm, st.pictures ? 100 * st.changed / st.pictures : 0, st.full);
	int told = st.told;
	memset(&st, 0, sizeof st);
	st.told = told;
	st.since = now;
}

void engine_scale(int scale)
{
	if (scale < 1) scale = 1;
	if (scale == g_scale) return;
	g_scale = scale;
	if (toplevel) wpe_toplevel_scale_changed(toplevel, scale);
}
