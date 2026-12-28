/* hh: vcomp's Wayland server without a screen, for trying real apps in the workspace (milestone 8, step 5/6).
   It runs the server code of vcomp (srv.c, xdg.c, seat.c, wm.c, sub.c, dmabuf.c ...) with no GPU, answers frame
   requests 60 times a second, plays a script of pointer and key events, and writes the picture the apps made
   (windows and their subsurfaces, blended on the CPU) to a PPM file.

   usage: hh SOCKET_DIR FONT_DIR SCRIPT [WIDTH HEIGHT]
   script lines: "MS shot FILE" | "MS clipsave FILE" | "MS cliptext TEXT" | "MS clipfile FILE" | "MS clippng FILE" | "MS move X Y" | "MS click X Y" | "MS key CODE" | "MS type TEXT" | "MS chord KEY1 KEY2 [KEY3]" | "MS wheel V" | "MS finger V" | "MS fingers X Y" | "MS pinch SCALE" | "MS down X Y" | "MS up" | "MS info" | "MS quit" */
#define _GNU_SOURCE
#include "srv_priv.h"
#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <stdio.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

struct step { long ms; char cmd[16]; char arg[256]; };
static struct step steps[512];
static int nsteps, next_step;
static struct srv *srv;
static struct wl_event_source *tick_src;
static long t0;
static int W = 1920, H = 1080;
static int quit;
static int noframes;                       /* script "noframes 1": frame callbacks are not answered (the frame watch test) */

static long now_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

static uint32_t *canvas;

const uint32_t *hh_tex(unsigned t, int *w, int *h);   /* gpu_stub.c, HH_GPU_TEX */
/* gpu_stub.c: a stand-in for the GPU, and nothing for the others. gpu_real.c (the program hg): the computer's own GPU. */
struct gpu *hh_gpu(struct srv *s, int w, int h);
int hh_real_shot(const char *file);                   /* 1: it took the picture */
void hh_real_damage(struct rect r);
void hh_real_frame(void);

static void blit(const struct surface *sf, int ox, int oy)
{
	const uint32_t *pix = sf->pix;
	if (!pix && sf->shm && sf->tex) {           /* HH_GPU_TEX: the server's texture, kept in memory by the stub */
		int tw, th;
		pix = hh_tex(sf->tex, &tw, &th);
		if (pix && (tw != sf->bw || th != sf->bh)) { fprintf(stderr, "hh: texture %dx%d for a %dx%d picture\n", tw, th, sf->bw, sf->bh); abort(); }
	}
	if (!pix) return;                           /* GPU buffers cannot be blitted here */
	int w, h;
	surface_logical_size(sf, &w, &h);
	double vx = 0, vy = 0, vw = (double)sf->bw / sf->scale, vh = (double)sf->bh / sf->scale;   /* the part of the picture shown (surface units) */
	if (sf->vp.has_src) { vx = sf->vp.sx; vy = sf->vp.sy; vw = sf->vp.sw; vh = sf->vp.sh; }
	for (int y = 0; y < h; y++) {
		int cy = oy + y;
		if (cy < 0 || cy >= H) continue;
		for (int x = 0; x < w; x++) {
			int cx = ox + x;
			if (cx < 0 || cx >= W) continue;
			int bx = (int)(vx + x * vw / w) * sf->scale, by = (int)(vy + y * vh / h) * sf->scale;
			if (bx >= sf->bw) bx = sf->bw - 1;
			if (by >= sf->bh) by = sf->bh - 1;
			if (!sf->pix) by = surface_tex_row(sf, by);       /* (HH_GPU_TEX: the ring of scrolling on the GPU, scroll.c) */
			uint32_t s = pix[(size_t)by * sf->bw + (size_t)bx];
			uint32_t *d = &canvas[(size_t)cy * W + cx];
			if (!sf->has_alpha) { *d = s | 0xff000000u; continue; }
			unsigned a = s >> 24;
			if (a == 255) { *d = s; continue; }
			unsigned ia = 255 - a, o = 0xff000000u;
			for (int sh = 0; sh <= 16; sh += 8) {
				unsigned v = ((s >> sh) & 255) + ((((*d) >> sh) & 255) * ia + 127) / 255;
				if (v > 255) v = 255;
				o |= v << sh;
			}
			*d = o;
		}
	}
}

static void blit_tree(struct surface *sf)
{
	struct subsurf *e;
	wl_list_for_each(e, &sf->stack, link) {
		if (e == &sf->self) {
			int ox, oy;
			surface_origin(srv, sf, &ox, &oy);
			blit(sf, ox, oy);
		} else if (e->surf) blit_tree(e->surf);
	}
}

/* The scene as the CPU draws it, without the windows of `skip` (a client, or NULL), into `canvas`. */
static void draw_scene(struct wl_client *skip)
{
	for (long i = 0; i < (long)W * H; i++) canvas[i] = 0xff303030u;
	struct window *w;
	wl_list_for_each_reverse(w, &srv->windows, link) {
		if (!w->mapped || !w->surf || w->minimized) continue;
		if (skip && w->surf->client == skip) continue;
		struct rect f = window_frame_rect(w);
		for (int y = f.y; y < f.y + f.h && y < H; y++)
			for (int x = f.x; x < f.x + f.w && x < W; x++)
				if (x >= 0 && y >= 0) canvas[(size_t)y * W + x] = 0xff151e30u;
		blit_tree(w->surf);
	}
	struct panel *pn;                                            /* the desktop shell's panels (pill, menus, cards) */
	wl_list_for_each(pn, &srv->shell.panels, link)               /* bottom first, as vcomp's panel_render draws them */
		if (pn->shown && pn->surf) blit_tree(pn->surf);
	struct popup *p;
	wl_list_for_each_reverse(p, &srv->popups, link)
		if (p->mapped && p->surf && !(skip && p->surf->client == skip)) blit_tree(p->surf);
}

static void write_ppm(const char *file)
{
	FILE *fp = fopen(file, "wb");
	if (!fp) { perror(file); return; }
	fprintf(fp, "P6\n%d %d\n255\n", W, H);
	for (long i = 0; i < (long)W * H; i++) {
		uint32_t c = canvas[i];
		unsigned char px[3] = { (c >> 16) & 255, (c >> 8) & 255, c & 255 };
		fwrite(px, 1, 3, fp);
	}
	fclose(fp);
	fprintf(stderr, "hh: wrote %s\n", file);
}

static void shot(const char *file)
{
	draw_scene(NULL);
	write_ppm(file);
}

/* Screen pictures for the Snipping app (vcomp's capture.c asks main.c for them on the real compositor). With HH_GRAB_DUMP=PREFIX
   every picture is also written as PREFIX-N.ppm. */
static int grabs;
static void write_ppm_buf(const char *file, const uint32_t *buf, int w, int h)
{
	FILE *fp = fopen(file, "wb");
	if (!fp) { perror(file); return; }
	fprintf(fp, "P6\n%d %d\n255\n", w, h);
	for (long i = 0; i < (long)w * h; i++) {
		unsigned char px[3] = { (buf[i] >> 16) & 255, (buf[i] >> 8) & 255, buf[i] & 255 };
		fwrite(px, 1, 3, fp);
	}
	fclose(fp);
}
static int hh_grab(void *ctx, struct wl_client *skip, uint32_t *out, int w, int h)
{
	(void)ctx;
	if (w != W || h != H) return -1;
	draw_scene(skip);                                          /* the scene is drawn in logical pixels: the picture is the screen's size */
	int sc = srv->out.scale > 0 ? srv->out.scale : 1;
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) out[(size_t)y * w + x] = canvas[(size_t)(y / sc) * W + x / sc];
	if (getenv("HH_GRAB_DUMP")) {
		char f[400];
		snprintf(f, sizeof f, "%s-%d.ppm", getenv("HH_GRAB_DUMP"), ++grabs);
		write_ppm_buf(f, out, w, h);
	}
	return 0;
}
static int hh_allow(struct wl_client *c) { (void)c; return 1; }

/* Reading an app's clipboard: the data comes through the event loop (an X11 app's comes by way of vcomp's window manager). */
struct cread { FILE *fp; size_t total; char mime[64]; struct wl_event_source *src; };

static int cread_readable(int fd, uint32_t mask, void *data)
{
	(void)mask;
	struct cread *c = data;
	char buf[4096];
	ssize_t n;
	while ((n = read(fd, buf, sizeof buf)) > 0) { fwrite(buf, 1, (size_t)n, c->fp); c->total += (size_t)n; }
	if (n < 0 && (errno == EAGAIN || errno == EINTR)) return 0;
	fprintf(stderr, "hh: clipboard held by an app: %zu bytes of %s\n", c->total, c->mime);
	fclose(c->fp);
	wl_event_source_remove(c->src);
	close(fd);
	free(c);
	return 0;
}

/* "clipsave FILE": what is on the clipboard, written to a file: the compositor's own (a screenshot) at once; an app's
   (a Wayland app's, or an X11 app's) as text, when it has come. */
static void clipsave(const char *file)
{
	struct data_source *src = srv->seat.selection;
	FILE *fp = fopen(file, "wb");
	if (!fp) { perror(file); return; }
	if (src && src->blob) fwrite(src->blob->p, 1, src->blob->n, fp);
	else if (src && (src->res || src->send)) {
		const char *mime = NULL;
		for (int i = 0; i < src->nmime; i++) if (!strcmp(src->mime[i], "text/plain;charset=utf-8")) mime = src->mime[i];
		for (int i = 0; i < src->nmime && !mime; i++) if (!strncmp(src->mime[i], "text/", 5) || !strcmp(src->mime[i], "UTF8_STRING")) mime = src->mime[i];
		int p[2];
		struct cread *c = calloc(1, sizeof *c);
		if (mime && c && pipe2(p, O_CLOEXEC | O_NONBLOCK) == 0) {
			if (src->res) wl_data_source_send_send(src->res, mime, p[1]);
			else src->send(src, mime, p[1]);
			close(p[1]);
			srv_flush(srv);
			c->fp = fp;
			snprintf(c->mime, sizeof c->mime, "%s", mime);
			c->src = wl_event_loop_add_fd(srv->loop, p[0], WL_EVENT_READABLE, cread_readable, c);
			return;
		}
		free(c);
		fprintf(stderr, "hh: clipboard held by an app, no text in it\n");
		fclose(fp);
		return;
	}
	fclose(fp);
	fprintf(stderr, "hh: clipboard %s (%zu bytes)\n", src && src->blob ? "held by the compositor" : "not held by the compositor", src && src->blob ? src->blob->n : (size_t)0);
}

/* "cliptext TEXT": put text on the clipboard as a Wayland app would (here held by the compositor), for X11 apps to paste. */
static void cliptext(const char *text)
{
	struct data_source *src = calloc(1, sizeof *src);
	struct blob *b = calloc(1, sizeof *b);
	char *mime = strdup("text/plain;charset=utf-8");
	char *copy = strdup(text);
	if (!src || !b || !mime || !copy) { free(src); free(b); free(mime); free(copy); return; }
	b->p = (unsigned char *)copy; b->n = strlen(copy); b->ref = 1;
	src->srv = srv; src->blob = b;
	src->mime[0] = mime; src->nmime = 1;
	seat_set_source(srv, src);
	xwl_selection_changed(srv);
	fprintf(stderr, "hh: clipboard set to %zu bytes of text\n", b->n);
}

static void dump_tree(struct surface *sf, int depth)
{
	struct subsurf *e;
	wl_list_for_each(e, &sf->stack, link) {
		if (e == &sf->self) {
			int ox, oy;
			surface_origin(srv, sf, &ox, &oy);
			int lw, lh;
			surface_logical_size(sf, &lw, &lh);
			fprintf(stderr, "hh:   %*ssurface %p at %d,%d buffer %dx%d scale %d shown as %dx%d%s %s%s%s\n", depth * 2, "", (void *)sf, ox, oy, sf->bw, sf->bh, sf->scale, lw, lh,
			        sf->vp.has_src || sf->vp.has_dst ? " (viewport)" : "",
			        sf->shm ? "shm" : sf->dbuf ? "dmabuf" : "empty", sf->input ? " input-region" : "", sf->sub && sf->sub->sync ? " sync" : "");
		} else if (e->surf) dump_tree(e->surf, depth + 1);
	}
}

static void info(void)
{
	struct window *w;
	int n = 0;
	wl_list_for_each(w, &srv->windows, link) {
		n++;
		fprintf(stderr, "hh: window '%s' app_id '%s' mapped=%d at %d,%d covered=%d\n", w->title, w->app_id, w->mapped, w->x, w->y, w->covered + w->cover_quiet);
		fprintf(stderr, "hh: state '%s' full=%d max=%d game=%d\n", w->title, w->fullscreen, w->maximized, w->game);
		if (w->icon.w) fprintf(stderr, "hh: icon '%s' %d,%d %dx%d\n", w->title, w->icon.x, w->icon.y, w->icon.w, w->icon.h);   /* its app's button (set_window_icon) */
		if (w->surf) dump_tree(w->surf, 0);
		if (w->mapped) { struct rect f = window_frame_rect(w); fprintf(stderr, "hh: frame '%s' %d,%d %dx%d\n", w->title, f.x, f.y, f.w, f.h); }
	}
	struct panel *pn;
	int bars = 0, bars_shown = 0;
	wl_list_for_each(pn, &srv->shell.panels, link) if (pn->layer == 0) { bars++; bars_shown += pn->shown; }
	fprintf(stderr, "hh: bar panels %d, shown %d\n", bars, bars_shown);   /* the pill or bar (auto-hide, full screen) */
	fprintf(stderr, "hh: %d windows, %d clients, kb focus %p\n", n, srv_client_count(srv), (void *)srv->seat.kb_focus);
	fprintf(stderr, "hh: reserved %d\n", srv->out.height / srv->out.scale - srv->work.h);
}

/* Where the shell's panels take the pointer, every 2 logical pixels: one line per row, '1' where a panel's visible pixel is
   (see-through pixels let the pointer through). Compared between the CPU path and HH_GPU_TEX (tests/vcomp-headless/gpu-path.sh). */
static void panelgrid(const char *file)
{
	FILE *f = fopen(file, "w");
	if (!f) return;
	int lw = W / (srv->out.scale > 0 ? srv->out.scale : 1), lh = H / (srv->out.scale > 0 ? srv->out.scale : 1), n = 0;
	for (int y = 0; y < lh; y += 2) {
		for (int x = 0; x < lw; x += 2) {
			struct hit h = { 0 };
			int on = panel_hit(srv, x + 0.25, y + 0.25, &h);
			n += on;
			fputc(on ? '1' : '0', f);
		}
		fputc('\n', f);
	}
	fclose(f);
	fprintf(stderr, "hh: panelgrid %s: %d points on panels\n", file, n);
}

static const struct { char c; int code; int shift; } keys[] = {
	{'a',KEY_A,0},{'b',KEY_B,0},{'c',KEY_C,0},{'d',KEY_D,0},{'e',KEY_E,0},{'f',KEY_F,0},{'g',KEY_G,0},{'h',KEY_H,0},{'i',KEY_I,0},{'j',KEY_J,0},
	{'k',KEY_K,0},{'l',KEY_L,0},{'m',KEY_M,0},{'n',KEY_N,0},{'o',KEY_O,0},{'p',KEY_P,0},{'q',KEY_Q,0},{'r',KEY_R,0},{'s',KEY_S,0},{'t',KEY_T,0},
	{'u',KEY_U,0},{'v',KEY_V,0},{'w',KEY_W,0},{'x',KEY_X,0},{'y',KEY_Y,0},{'z',KEY_Z,0},{'0',KEY_0,0},{'1',KEY_1,0},{'2',KEY_2,0},{'3',KEY_3,0},
	{'4',KEY_4,0},{'5',KEY_5,0},{'6',KEY_6,0},{'7',KEY_7,0},{'8',KEY_8,0},{'9',KEY_9,0},{'.',KEY_DOT,0},{'/',KEY_SLASH,0},{' ',KEY_SPACE,0},{'-',KEY_MINUS,0},
	{':',KEY_SEMICOLON,1},{'\n',KEY_ENTER,0},{'\t',KEY_TAB,0},
};

static void press(int code, int shift, long t)
{
	if (shift) srv_key(srv, KEY_LEFTSHIFT, 1, t);
	srv_key(srv, code, 1, t);
	srv_key(srv, code, 0, t);
	if (shift) srv_key(srv, KEY_LEFTSHIFT, 0, t);
}

/* damage as frame_clip sees it (hh_damage, below) */
static struct region dmg_now;
static unsigned long long dmg_frames, dmg_area, dmg_max;
static struct rect dmg_maxr;

static void hh_bg(void *ctx);
static void run_step(struct step *st)
{
	long t = now_ms() - t0;
	double x, y;
	if (!strcmp(st->cmd, "shot")) shot(st->arg);
	else if (!strcmp(st->cmd, "clipsave")) clipsave(st->arg);
	else if (!strcmp(st->cmd, "cliptext")) cliptext(st->arg);
	else if (!strcmp(st->cmd, "clippng")) {             /* "clippng FILE": a picture on the clipboard, as the Snipping app leaves it */
		FILE *f = fopen(st->arg, "r");
		unsigned char *b = calloc(1, 1 << 24);
		size_t n = f && b ? fread(b, 1, 1 << 24, f) : 0;
		if (n) seat_set_png(srv, b, n);
		if (f) fclose(f);
		free(b);
	}
	else if (!strcmp(st->cmd, "clipfile")) {            /* the same with a file's text, for a long one */
		FILE *f = fopen(st->arg, "r");
		char *b = calloc(1, 1 << 24);
		if (f && b && fread(b, 1, (1 << 24) - 1, f) > 0) cliptext(b);
		if (f) fclose(f);
		free(b);
	}
	else if (!strcmp(st->cmd, "info")) info();
	else if (!strcmp(st->cmd, "screen")) {
		int active = atoi(st->arg);
		srv_set_active(srv, active);
		fprintf(stderr, "hh: screen %d\n", active);
	} else if (!strcmp(st->cmd, "deadline")) {
		fprintf(stderr, "hh: deadlines %ld %ld\n", srv_next_ms(srv),
		        srv_frame_watch_next_ms(srv, seat_now()));
	}
	else if (!strcmp(st->cmd, "rshot")) {               /* the windows and panels as vcomp's drawing code puts them (gpu_stub.c), physical px */
		if (hh_real_shot(st->arg)) return;                    /* (hg: gpu_real.c) */
		extern uint32_t *hh_rcanvas;
		extern int hh_rw, hh_rh;
		hh_rw = W; hh_rh = H;                               /* (W x H is the screen in physical pixels) */
		hh_rcanvas = calloc((size_t)hh_rw * hh_rh, 4);
		if (hh_rcanvas) {
			struct window *w;
			wl_list_for_each_reverse(w, &srv->windows, link)
				if (w->mapped && w->surf && !w->minimized && surface_has_picture(w->surf)) {
					if (w->an.active) { srv->anim_now = seat_now(); anim_render_window(srv, w); }   /* (as srv.c: where an animation has it) */
					else srv_render_window_plain(srv, w);
				}
			srv->anim_now = seat_now();
			anim_render_ghosts(srv);                         /* windows going away (closed, minimised) */
			panel_render(srv);                              /* the shell's panels, with the pill's live window previews */
			write_ppm_buf(st->arg, hh_rcanvas, hh_rw, hh_rh);
			free(hh_rcanvas);
			hh_rcanvas = NULL;
		}
	} else if (!strcmp(st->cmd, "dmg")) {                 /* damage since the last "dmg" (hh_damage) */
		printf("hh: dmg %s frames %llu area %llu max %llu (%d,%d %dx%d)\n", st->arg, dmg_frames, dmg_area, dmg_max,
		       dmg_maxr.x, dmg_maxr.y, dmg_maxr.w, dmg_maxr.h);
		fflush(stdout);
		dmg_frames = dmg_area = dmg_max = 0;
	} else if (!strcmp(st->cmd, "texmem")) {              /* "texmem LABEL": bytes all textures hold now (HH_GPU_TEX) */
		extern unsigned long long hh_tex_bytes(void);
		printf("hh: texmem %s %llu\n", st->arg, hh_tex_bytes());
		fflush(stdout);
	} else if (!strcmp(st->cmd, "thumb")) {               /* "thumb RRGGBB": the small copies of minimised windows (wm.c), and how
	                                                         many of their pixels have that colour (HH_GPU_TEX, HH_GPU_PIC) */
		unsigned col = (unsigned)strtoul(st->arg, NULL, 16) & 0xffffffu;
		int any = 0;
		struct window *w;
		wl_list_for_each(w, &srv->windows, link) {
			int tw, th;
			const uint32_t *px = w->thumb ? hh_tex(w->thumb, &tw, &th) : NULL;
			if (!px) continue;
			long n = 0;
			for (long i = 0; i < (long)tw * th; i++) n += (px[i] & 0xffffffu) == col;
			printf("hh: thumb '%s' %dx%d colour %ld of %ld\n", w->title, tw, th, n, (long)tw * th);
			any = 1;
		}
		if (!any) printf("hh: thumb none\n");
		fflush(stdout);
	} else if (!strcmp(st->cmd, "texrows")) {             /* rows sent to textures since the last "texrows" (HH_GPU_TEX) */
		extern unsigned long long hh_tex_rows;
		printf("hh: texrows %s %llu\n", st->arg, hh_tex_rows);
		fflush(stdout);
		hh_tex_rows = 0;
	} else if (!strcmp(st->cmd, "titles")) {              /* "titles LABEL": titles drawn and layouts made since the last "titles" */
		extern unsigned long long hh_text_pos_draws, hh_layouts;
		printf("hh: titles %s drawn %llu laid-out %llu\n", st->arg, hh_text_pos_draws, hh_layouts);
		fflush(stdout);
		hh_text_pos_draws = hh_layouts = 0;
	} else if (!strcmp(st->cmd, "texpix")) {              /* pixels sent to textures since the last "texpix" (HH_GPU_TEX) */
		extern unsigned long long hh_tex_px;
		printf("hh: texpix %s %llu\n", st->arg, hh_tex_px);
		fflush(stdout);
		hh_tex_px = 0;
	} else if (!strcmp(st->cmd, "scenecheck")) {          /* "scenecheck X Y W H": srv_render_frame for that part, against everything */
		int cx, cy, cw, ch;                                 /* drawn whole (HH_GPU_TEX; only pictures are drawn by the stub) */
		if (sscanf(st->arg, "%d %d %d %d", &cx, &cy, &cw, &ch) == 4) {
			extern uint32_t *hh_rcanvas;
			extern int hh_rw, hh_rh;
			extern struct rect hh_clip;
			size_t n = (size_t)W * H;
			uint32_t *ref = malloc(n * 4), *got = malloc(n * 4);
			if (ref && got) {
				hh_rw = W; hh_rh = H;
				hh_rcanvas = ref;
				hh_clip = (struct rect){ 0, 0, W, H };
				hh_bg(NULL);
				srv_render(srv, NULL);
				hh_rcanvas = got;
				for (size_t i = 0; i < n; i++) got[i] = 0xffff00ffu;    /* what an old buffer might hold */
				hh_clip = (struct rect){ cx, cy, cw, ch };
				struct window *cov = srv_render_frame(srv, hh_clip, hh_bg, NULL);
				long diff = 0;
				for (int yy = cy; yy < cy + ch && yy < H; yy++)
					for (int xx = cx; xx < cx + cw && xx < W; xx++)
						if (xx >= 0 && yy >= 0 && ref[(size_t)yy * W + xx] != got[(size_t)yy * W + xx]) diff++;
				struct rect holes[4];
				int nh = 0;
				srv_cover(srv, (struct rect){ cx, cy, cw, ch }, holes, &nh);
				printf("hh: scenecheck %d %d %d %d: %s, %d holes, %ld pixels differ\n", cx, cy, cw, ch,
				       cov ? (cov->app_id[0] ? cov->app_id : "?") : "none", nh, diff);
				fflush(stdout);
				hh_clip = (struct rect){ -100000, -100000, 200000, 200000 };
			}
			hh_rcanvas = NULL;
			free(ref); free(got);
		}
	} else if (!strcmp(st->cmd, "cover")) {               /* "cover X Y W H" (physical px): which window srv_cover finds (HH_GPU_TEX) */
		int cx, cy, cw, ch;
		if (sscanf(st->arg, "%d %d %d %d", &cx, &cy, &cw, &ch) == 4) {
			struct rect holes[4];
			int nh = 0;
			struct window *cw_ = srv_cover(srv, (struct rect){ cx, cy, cw, ch }, holes, &nh);
			printf("hh: cover %d %d %d %d: %s", cx, cy, cw, ch, cw_ ? (cw_->app_id[0] ? cw_->app_id : "?") : "none");
			for (int k = 0; k < nh; k++) printf(" hole %d,%d %dx%d", holes[k].x, holes[k].y, holes[k].w, holes[k].h);
			printf("\n");
			fflush(stdout);
		}
	}
	else if (!strcmp(st->cmd, "panelgrid")) panelgrid(st->arg);
	else if (!strcmp(st->cmd, "move") && sscanf(st->arg, "%lf %lf", &x, &y) == 2) srv_pointer_motion(srv, x, y, (uint32_t)t);
	else if (!strcmp(st->cmd, "rel") && sscanf(st->arg, "%lf %lf", &x, &y) == 2) {   /* the mouse moves by X Y, as in main.c (half of it without acceleration) */
		int lw = W / srv->out.scale, lh = H / srv->out.scale;
		double nx = srv->seat.px + x, ny = srv->seat.py + y;
		if (srv_pointer_delta(srv, x, y, x / 2, y / 2, (uint64_t)t * 1000, &nx, &ny)) { nx = srv->seat.px; ny = srv->seat.py; }
		srv_pointer_motion(srv, nx < 0 ? 0 : nx > lw - 1 ? lw - 1 : nx, ny < 0 ? 0 : ny > lh - 1 ? lh - 1 : ny, (uint32_t)t);
	} else if (!strcmp(st->cmd, "pointer")) {             /* "pointer LABEL": where it is, and whether it is shown */
		srv_pointer_warped(srv, &x, &y);
		printf("hh: pointer %s %.1f,%.1f %s%s\n", st->arg, srv->seat.px, srv->seat.py, srv_cursor_kind(srv) == CUR_NONE ? "hidden" : "shown", hold_locked(srv) ? " locked" : "");
	}
	else if (!strcmp(st->cmd, "click") && sscanf(st->arg, "%lf %lf", &x, &y) == 2) {
		srv_pointer_motion(srv, x, y, (uint32_t)t);
		srv_pointer_button(srv, BTN_LEFT, 1, (uint32_t)t);
		srv_pointer_button(srv, BTN_LEFT, 0, (uint32_t)t);
	} else if (!strcmp(st->cmd, "rclick") && sscanf(st->arg, "%lf %lf", &x, &y) == 2) {   /* the right button */
		srv_pointer_motion(srv, x, y, (uint32_t)t);
		srv_pointer_button(srv, BTN_RIGHT, 1, (uint32_t)t);
		srv_pointer_button(srv, BTN_RIGHT, 0, (uint32_t)t);
	} else if (!strcmp(st->cmd, "down") && sscanf(st->arg, "%lf %lf", &x, &y) == 2) {   /* press and hold (drag: down, move..., up) */
		srv_pointer_motion(srv, x, y, (uint32_t)t);
		srv_pointer_button(srv, BTN_LEFT, 1, (uint32_t)t);
	} else if (!strcmp(st->cmd, "up")) {
		srv_pointer_button(srv, BTN_LEFT, 0, (uint32_t)t);
	} else if (!strcmp(st->cmd, "key")) press(atoi(st->arg), 0, t);
	else if (!strcmp(st->cmd, "keydown")) srv_key(srv, atoi(st->arg), 1, t);       /* hold a key (Ctrl during a drag) ... */
	else if (!strcmp(st->cmd, "keyup")) srv_key(srv, atoi(st->arg), 0, t);         /* ... and let it go (2026-12-07) */
	else if (!strcmp(st->cmd, "type")) {
		for (const char *c = st->arg; *c; c++)
			for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++)
				if (keys[i].c == *c) press(keys[i].code, keys[i].shift, t);
	} else if (!strcmp(st->cmd, "chord")) {         /* hold the first key, tap the second */
		int a, b, c;
		int n = sscanf(st->arg, "%d %d %d", &a, &b, &c);
		if (n == 2) { srv_key(srv, a, 1, t); press(b, 0, t); srv_key(srv, a, 0, t); }
		else if (n == 3) { srv_key(srv, a, 1, t); srv_key(srv, b, 1, t); press(c, 0, t); srv_key(srv, b, 0, t); srv_key(srv, a, 0, t); }
	} else if (!strcmp(st->cmd, "finger")) {                 /* two-finger scrolling: a few steps of V pixels, then the fingers lift */
		if (sscanf(st->arg, "%lf", &y) == 1) { for (int i = 0; i < 5; i++) srv_pointer_axis(srv, 0, y, 0, 0, (uint32_t)t + i * 8); srv_pointer_axis(srv, 0, 0, 0, 1, (uint32_t)t + 50); }
	} else if (!strcmp(st->cmd, "wheel")) {
		if (sscanf(st->arg, "%lf", &y) == 1) srv_pointer_axis(srv, 0, y, 1, 0, (uint32_t)t);
	} else if (!strcmp(st->cmd, "fingers")) {                 /* two fingers on the touchpad: x y pixels */
		if (sscanf(st->arg, "%lf %lf", &x, &y) == 2) srv_pointer_axis(srv, x, y, 0, 0, (uint32_t)t);
	} else if (!strcmp(st->cmd, "pinch")) {                   /* two fingers move apart (SCALE > 1) or together in ten steps, then lift */
		if (sscanf(st->arg, "%lf", &y) == 1) {
			srv_pinch_begin(srv, 2, (uint32_t)t);
			for (int i = 1; i <= 10; i++) srv_pinch_update(srv, 0, 0, pow(y, i / 10.0), 0, (uint32_t)t + i * 8);
			srv_pinch_end(srv, 0, (uint32_t)t + 90);
		}
	} else if (!strcmp(st->cmd, "pinchbegin")) srv_pinch_begin(srv, 2, (uint32_t)t);   /* ... or step by step */
	else if (!strcmp(st->cmd, "pinchto")) { if (sscanf(st->arg, "%lf", &y) == 1) srv_pinch_update(srv, 0, 0, y, 0, (uint32_t)t); }
	else if (!strcmp(st->cmd, "pinchend")) srv_pinch_end(srv, 0, (uint32_t)t);
	else if (!strcmp(st->cmd, "noframes")) {                 /* 1: no frame callbacks from here on, as if the screen were stuck */
		noframes = atoi(st->arg);
	} else if (!strcmp(st->cmd, "quit")) quit = 1;
	else fprintf(stderr, "hh: bad script line: %s %s\n", st->cmd, st->arg);
	srv_flush(srv);
}

/* What vcomp would draw (frame_clip in main.c, without the older buffers): per tick, at most 4 parts. "dmg LABEL" prints the ticks
   with damage, the physical pixels of all their parts, and the most in one tick with the box around it, since the last "dmg";
   HH_DMG_LOG=1 prints every part. (Until 2026-12-27 it counted the box around everything, which vcomp has not drawn since 6 Dec.) */
static void hh_damage(void *ctx, struct rect r)
{
	(void)ctx;
	if (r.w <= 0 || r.h <= 0) return;
	hh_real_damage(r);
	region_add(&dmg_now, r);
}

static void dmg_tick(long t)
{
	if (!dmg_now.n) return;
	region_reduce(&dmg_now, 4);
	srv_panel_clips(srv, &dmg_now);
	unsigned long long a = 0;
	struct rect box = dmg_now.r[0];
	for (int i = 0; i < dmg_now.n; i++) {
		struct rect q = dmg_now.r[i];
		a += (unsigned long long)rect_area(q);
		box = rect_union(box, q);
		if (getenv("HH_DMG_LOG")) printf("hh: dmg %ld %d,%d %dx%d\n", t, q.x, q.y, q.w, q.h);
	}
	dmg_frames++; dmg_area += a;
	if (a > dmg_max) { dmg_max = a; dmg_maxr = box; }
	region_clear(&dmg_now);
}

/* The wallpaper for "scenecheck": a fixed pattern over the whole screen, cut by the clip. */
static void hh_bg(void *ctx)
{
	(void)ctx;
	extern uint32_t *hh_rcanvas;
	extern int hh_rw, hh_rh;
	extern struct rect hh_clip;
	for (int y = 0; y < hh_rh; y++)
		for (int x = 0; x < hh_rw; x++)
			if (x >= hh_clip.x && x < hh_clip.x + hh_clip.w && y >= hh_clip.y && y < hh_clip.y + hh_clip.h)
				hh_rcanvas[(size_t)y * hh_rw + x] = 0xff000000u | (uint32_t)((x * 7 + y * 13) & 0xffffff);
}

/* The compositor's side of a frame-watch line (srv_frame_watch). */
static void watch_state(void *ud, char *out, size_t n)
{
	(void)ud;
	snprintf(out, n, "%s", noframes ? "hh: frames stopped by the script" : "hh");
}

static int on_tick(void *data)
{
	(void)data;
	long t = now_ms() - t0;
	srv_tick(srv);
	hh_real_frame();
	dmg_tick(t);
	if (!noframes && !srv->screen_away) srv_frame_done(srv, (uint32_t)t);
	if (!srv->screen_away) srv_frame_watch(srv, seat_now(), watch_state, NULL);
	while (next_step < nsteps && steps[next_step].ms <= t) run_step(&steps[next_step++]);
	wl_event_source_timer_update(tick_src, 16);
	return 0;
}

int main(int argc, char **argv)
{
	if (argc < 4) { fprintf(stderr, "usage: hh SOCKET_DIR FONT_DIR SCRIPT [W H]\n"); return 2; }
	if (argc >= 6) { W = atoi(argv[4]); H = atoi(argv[5]); }
	FILE *fp = fopen(argv[3], "r");
	if (!fp) { perror(argv[3]); return 2; }
	char line[400];
	while (fgets(line, sizeof line, fp) && nsteps < 512) {
		struct step *st = &steps[nsteps];
		char *nl = strchr(line, '\n');
		if (nl) *nl = 0;
		st->arg[0] = 0;
		if (sscanf(line, "%ld %15s %255[^\n]", &st->ms, st->cmd, st->arg) >= 2) nsteps++;
	}
	fclose(fp);
	/* Never the real desktop's app groups or log. A test app belongs to the group of the Terminal the test was started from:
	   until 2026-12-22 this compositor ended that whole group (the real Terminal and all in it) 5 s after a test's last
	   window closed. A test that needs groups makes its own and sets these. */
	char own[512];
	snprintf(own, sizeof own, "%s/no-app-groups", argv[1]);
	setenv("VCOMP_APPS_CGROUP", own, 0);
	setenv("VCOMP_APPS_UIDS", own, 0);
	snprintf(own, sizeof own, "%s/vcomp-debug.log", argv[1]);
	setenv("VCOMP_DEBUG_LOG", own, 0);
	int SC = getenv("HH_SCALE") ? atoi(getenv("HH_SCALE")) : 1;
	struct srv_output out = { .width = W, .height = H, .scale = SC, .refresh_mhz = 60000, .mm_w = 300, .mm_h = 190 };
	snprintf(out.name, sizeof out.name, "HH-1");
	struct srv_hooks hooks = { 0 };
	hooks.damage = hh_damage;
	srv_set_debug(!getenv("HH_NO_DEBUG"));      /* the debug log and the "wm" lines the benches read (off by default in the real compositor) */
	srv = srv_create(&out, &hooks, argv[1], argv[2]);
	if (!srv) { fprintf(stderr, "hh: cannot start the server\n"); return 1; }
	if (getenv("HH_FAKE_DMABUF") || getenv("HH_GPU_TEX")) { srv_set_gpu(srv, hh_gpu(srv, W, H)); }   /* protocol checks of linux-dmabuf; GPU path for shm pictures */
	if (getenv("HH_ANIM") || !getenv("HH_LOOK")) srv_set_animation_ms(srv, getenv("HH_ANIM") ? atoi(getenv("HH_ANIM")) : 0);   /* (HH_LOOK alone: the look's speed) */
	{   /* a look file's folder (animation style...); the tests place floating windows, so new windows open maximised (the
	       look's "openmax", 1 by default since 2026-12-15) only with HH_OPENMAX */
		struct look l;
		if (getenv("HH_LOOK")) look_read(getenv("HH_LOOK"), &l); else look_defaults(&l);
		if (!getenv("HH_OPENMAX")) l.openmax = 0;
		srv_set_look(srv, &l);
	}
	if (!getenv("HH_CAPTURE_POLICY_DEFAULT")) srv_set_capture_policy(srv, hh_allow);     /* (normally only app "snipping" in its control group) */
	if (!getenv("HH_NO_GRAB")) srv_set_grabber(srv, hh_grab, NULL);
	srv_set_launch_socket(srv, getenv("HH_LAUNCH") ? getenv("HH_LAUNCH") : "");
	canvas = calloc((size_t)W * H, 4);
	t0 = now_ms();
	tick_src = wl_event_loop_add_timer(srv->loop, on_tick, NULL);
	wl_event_source_timer_update(tick_src, 16);
	fprintf(stderr, "hh: listening on %s/%s\n", argv[1], srv_socket_name(srv));
	while (!quit) srv_dispatch(srv, 100);     /* as vcomp: flushed after, never from inside libwayland */
	srv_destroy(srv);
	return 0;
}
