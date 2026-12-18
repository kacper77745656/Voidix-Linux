/* Writer (milestone 9b): the word processor. One of Voidix's own apps, so it is trusted and runs as root (it can open and save
 * a file wherever the Files app opened it). It has Inter only, in four looks: regular, bold (Inter SemiBold), italic and bold
 * italic. A document is wdoc.c's: letters with a size, bold, italic, underline and colour; paragraphs with an alignment, a
 * line spacing, a bullet or numbered list or a heading. It opens and saves .vxd (Writer's own) and .txt, and exports .docx
 * for Word (wdocx.c, from the ☰ menu, which also has Save as).
 *
 * This file is the window: the layout of the paragraphs into lines (cached paragraph by paragraph, so typing in a long
 * document does not lay out the whole of it again), the caret and the selection, the keys and the mouse, the toolbar, and the
 * dialogs for saving. Everything is in physical pixels (S(&ui, n) turns logical pixels into them).
 *
 *   vwriter [--secs N] [FILE]       (for tests: VWRITER_HOME, VWRITER_ROOT, VWRITER_DEBUG)
 */
#define _GNU_SOURCE
#include "fops.h"
#include "wdocx.h"
#include "look.h"
#include "ribbon.h"
#include "vui.h"
#include "wdoc.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/input-event-codes.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include <grp.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/wait.h>

#define APPS_GID 20000
#define MAX_FILE (64u << 20)
#define TOK_MAX 400                          /* bytes in one piece of text (the text engine looks at 512 at the most) */

static struct vwin *win;
static struct vui ui;
static struct wdoc *doc;
static const char *root = "";
static char *home = vk_nothing;             /* (paths: vk_set texts of the size they need, 2026-12-06) */
static int dbg;
static long long quit_at;
static char *file_path = vk_nothing;        /* "" for a document that has not been saved */
static int file_kind = WF_VXD;
static int txt_ok;                          /* the person agreed to lose the formatting in this .txt file */
enum { FIND_CLOSED, FIND_TEXT, FIND_REPLACE };
static int find_mode, find_case, find_fid, replace_fid;
static char find_text[256], replace_text[256];
static int dragging, drag_scroll, last_px, last_py;

static void rearm(void);
static int R_(int n) { return n * win->scale; }
static struct vui_rect R(int x, int y, int w, int h) { return (struct vui_rect){ x, y, w, h }; }

/* ---- small helpers ------------------------------------------------------------------------------------------------------ */

/* *d = s. Nothing happens when they are already the same text: a caller can pass file_path or pending_path itself as s
   and keep using it. */
static void set_path(char **d, const char *s)
{
	if (*d != s && strcmp(*d, s)) vk_set(d, "%s", s);
}

static void cp(char *d, size_t n, const char *s)
{
	size_t l = strlen(s);
	if (l >= n) l = n - 1;
	memmove(d, s, l);
	d[l] = 0;
}

static const char *base_of(const char *p)
{
	const char *s = strrchr(p, '/');
	return s ? s + 1 : p;
}

static int has_ctrl(const char *s)
{
	for (; *s; s++) if ((unsigned char)*s < 32 || *s == 127) return 1;
	return 0;
}

static int ext_is(const char *name, const char *ext)
{
	size_t n = strlen(name), e = strlen(ext);
	return n > e && !strcasecmp(name + n - e, ext);
}

static int kind_of(const char *path) { return ext_is(path, ".txt") ? WF_TXT : ext_is(path, ".vxd") ? WF_VXD : file_kind; }

static char status[200];
static long long status_until;
static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(status, sizeof status, fmt, ap);
	va_end(ap);
	status_until = vwin_now_ms() + 4000;
	vwin_redraw(win);
}

/* ---- colours ----------------------------------------------------------------------------------------------------------- */

static const uint32_t pal[WD_NCOLOURS] = { 0x1b1d22, 0x6b7280, 0xc0392b, 0xd97706, 0x2e7d32, 0x1d4ed8, 0x7e22ce, 0xbe185d };
/* Writer's own Light/Dark (maintainer, 2026-11-24): a toggle in the three-dot menu, saved in ~/.config/voidix/writer-theme. Until it
   is first used the page starts as Personalisation's theme (the look file, vcomp/look.h). Dark: dark grey page with the default
   colour (pal[0]) drawn white; the other colours and the saved file stay as they are. */
static int dark;
#define C_PAPER VK_RGB(dark ? LOOK_TILE : 0xffffff)
static uint32_t ink(int k) { k = k >= 0 && k < WD_NCOLOURS ? k : 0; return VK_RGB(dark && k == 0 ? 0xeef0f4 : pal[k]); }

static void theme_path(char *p, size_t n) { snprintf(p, n, "%.4000s/.config/voidix/writer-theme", home); }

static void theme_load(void)
{
	char p[PATH_MAX + 40], b[8] = "";
	theme_path(p, sizeof p);
	FILE *f = fopen(p, "r");
	if (f) { if (!fgets(b, sizeof b, f)) b[0] = 0; fclose(f); }
	if (!strncmp(b, "dark", 4)) dark = 1;
	else if (!strncmp(b, "light", 5)) dark = 0;
	else {
		struct look l;
		const char *r = getenv("VWRITER_ROOT");
		char d[600];
		snprintf(d, sizeof d, "%s%s", r ? r : "", LOOK_DIR);
		look_read(d, &l);
		dark = l.dark;
	}
}

static void theme_toggle(void)
{
	char p[PATH_MAX + 40];
	dark = !dark;
	theme_path(p, sizeof p);
	char *sl = strrchr(p, '/');
	*sl = 0;
	for (char *q = p + 1; *q; q++) if (*q == '/') { *q = 0; mkdir(p, 0755); *q = '/'; }
	mkdir(p, 0755);
	*sl = '/';
	FILE *f = fopen(p, "w");
	if (f) { fputs(dark ? "dark\n" : "light\n", f); fclose(f); }
	vwin_redraw(win);
}
static const int sizes[] = { 8, 9, 10, 11, 12, 14, 16, 18, 20, 24, 28, 32, 36, 48, 72 };
#define NSIZES ((int)(sizeof sizes / sizeof sizes[0]))
static const int head_pt[3] = { 22, 17, 14 };
static const int head_before[3] = { 18, 14, 10 };

/* ---- layout: paragraphs into lines ------------------------------------------------------------------------------------- */

enum { PK_WORD, PK_SPACE, PK_TAB, PK_IMAGE };
/* A4 at 96 logical pixels per inch, matching the section in wdocx. */
enum { PAGE_W = 794, PAGE_H = 1123, MARGIN = 96, GAP = 20, BODY_H = PAGE_H - 2*MARGIN };
static int page_pitch(void) { return R_(PAGE_H+GAP); }
static int pages = 1;
struct skey { int fstyle, px, under, col, image, height; };
struct piece {
	int s, e;                  /* bytes, from the start of the paragraph */
	int x, w;                  /* from the left of the text (alignment and indent included) */
	int kind;
	struct skey k;
};
struct lline {
	int s, e;                  /* bytes from the start of the paragraph: the line is [s, e); e of a wrapped line is the next line's s */
	int p0, p1;                /* its pieces */
	int y, h;                  /* top from the paragraph's top; whole height (with the extra for the line spacing) */
	int asc, th;               /* baseline below the top; height of the letters (ascent + descent) */
};
struct playout {
	uint64_t hash;
	struct lline *lines;
	int nlines;
	struct piece *pieces;
	int npieces;
	int before, h;             /* space above; the whole height of the paragraph with the spaces */
	int indent, avail, row_h;
};
static struct playout *lay;
static int nlay, lay_w, lay_scale;
static unsigned lay_ver = ~0u;
static int *ytop, ytop_cap, total_h;

static struct skey skey_of(const struct wd_para *p, struct wd_style st)
{
	struct skey k = {0};
	k.image = st.image;
	int pt = st.size, bold = st.flags & WD_BOLD;
	if (p->head >= 1 && p->head <= 3) { pt = head_pt[p->head - 1]; bold = 1; }
	k.fstyle = (bold ? VK_SEMIBOLD : 0) | ((st.flags & WD_ITALIC) ? VK_ITALIC : 0);
	k.px = (pt * 4 * win->scale + 1) / 3;                 /* a point is 4/3 of a logical pixel */
	k.under = !!(st.flags & WD_UNDER);
	k.col = st.col;
	return k;
}

static int measure(const struct skey *k, size_t from, size_t to)
{
	char b[TOK_MAX + 8];
	if (to > from + TOK_MAX) to = from + TOK_MAX;
	memcpy(b, doc->buf + from, to - from);
	b[to - from] = 0;
	return vk_text_width(win->font, k->fstyle, k->px, b);
}

static uint64_t fnv(uint64_t h, const void *p, size_t n)
{
	const unsigned char *s = p;
	while (n--) { h ^= *s++; h *= 1099511628211ULL; }
	return h;
}

static uint64_t para_hash(int pi)
{
	size_t ps = (size_t)doc->para[pi].start, pe = wd_para_end(doc, pi);
	uint64_t h = 1469598103934665603ULL;
	h = fnv(h, doc->buf + ps, pe - ps);
	h = fnv(h, doc->sty + ps, (pe - ps + 1) * sizeof *doc->sty);
	h = fnv(h, &doc->para[pi].align, 8);
	int extra[3] = { lay_w, win->scale, pi == 0 };
	return fnv(h, extra, sizeof extra);
}

struct tok { int s, e, kind, w; struct skey k; };

static void *grow_arr(void *p, int *cap, int need, size_t el)
{
	if (need <= *cap) return p;
	int nc = *cap ? *cap : 16;
	while (nc < need) nc *= 2;
	void *q = realloc(p, (size_t)nc * el);
	if (!q) return NULL;
	*cap = nc;
	return q;
}

static void free_playout(struct playout *L) { free(L->lines); free(L->pieces); memset(L, 0, sizeof *L); }

struct lbuild { struct playout *L; int cl, cp; };

static int add_piece(struct lbuild *b, const struct tok *t, int s, int e, int x, int w)
{
	struct piece *np = grow_arr(b->L->pieces, &b->cp, b->L->npieces + 1, sizeof *np);
	if (!np) return -1;
	b->L->pieces = np;
	b->L->pieces[b->L->npieces++] = (struct piece){ s, e, x, w, t->kind, t->k };
	return 0;
}

static void end_line(struct lbuild *b, int lp0, int is_last, const struct wd_para *P, int pe_rel, const struct skey *mark, int y)
{
	struct playout *L = b->L;
	struct lline ln = { 0 };
	ln.p0 = lp0; ln.p1 = L->npieces;
	int asc = 0, desc = 0;
	for (int i = lp0; i < L->npieces; i++) {
		if (L->pieces[i].kind == PK_IMAGE) {
			if (L->pieces[i].k.height > asc) asc = L->pieces[i].k.height;
			continue;
		}
		int a, d;
		vk_text_metrics(win->font, L->pieces[i].k.fstyle, L->pieces[i].k.px, &a, &d);
		if (a > asc) asc = a;
		if (d > desc) desc = d;
	}
	if (L->npieces > lp0) { ln.s = L->pieces[lp0].s; ln.e = L->pieces[L->npieces - 1].e; }
	else { vk_text_metrics(win->font, mark->fstyle, mark->px, &asc, &desc); ln.s = ln.e = pe_rel; }
	/* where the visible text ends: trailing spaces hang over the edge */
	int last = L->npieces - 1;
	while (last >= lp0 && L->pieces[last].kind != PK_WORD && L->pieces[last].kind != PK_IMAGE) last--;
	int vis = last >= lp0 ? L->pieces[last].x + L->pieces[last].w : 0;
	int shift = 0;
	if (last >= lp0) {
		if (P->align == WA_CENTER) shift = (L->avail - vis) / 2;
		else if (P->align == WA_RIGHT) shift = L->avail - vis;
		else if (P->align == WA_JUSTIFY && !is_last && vis < L->avail) {
			int nsp = 0;
			for (int i = lp0; i < last; i++) if (L->pieces[i].kind == PK_SPACE) nsp += L->pieces[i].e - L->pieces[i].s;
			if (nsp > 0) {
				int extra = L->avail - vis, done = 0, add = 0;
				for (int i = lp0; i < L->npieces; i++) {
					struct piece *pc = &L->pieces[i];
					pc->x += add;
					if (pc->kind == PK_SPACE && i < last) {
						int n = pc->e - pc->s, want = (int)((long long)extra * (done + n) / nsp) - (int)((long long)extra * done / nsp);
						pc->w += want;
						add += want;
						done += n;
					}
				}
			}
		}
		if (shift < 0) shift = 0;
	}
	for (int i = lp0; i < L->npieces; i++) L->pieces[i].x += L->indent + shift;
	ln.th = asc + desc;
	ln.h = (ln.th * P->spacing + 50) / 100;
	if (ln.h < ln.th) ln.h = ln.th;
	ln.asc = asc;
	ln.y = y;
	struct lline *nl = grow_arr(L->lines, &b->cl, L->nlines + 1, sizeof *nl);
	if (!nl) return;
	L->lines = nl;
	L->lines[L->nlines++] = ln;
}

static int g_ps;                                         /* start of the paragraph being laid out (for paragraph-relative offsets) */
static int measure_rel(const struct skey *k, int s, int e) { return measure(k, (size_t)(g_ps + s), (size_t)(g_ps + e)); }

static int split_at(const struct tok *t, int room, int force)
{
	/* the longest start of the token that is not wider than `room`; at least one character if `force` */
	int best = 0, i = t->s;
	while (i < t->e) {
		int l = wd_u8len((const unsigned char *)doc->buf + g_ps + i, (size_t)(t->e - i));
		int j = i + (l ? l : 1);
		if (j > t->e) j = t->e;
		if (measure_rel(&t->k, t->s, j) > room) break;
		best = j - t->s;
		i = j;
	}
	if (!best && force) {
		int l = wd_u8len((const unsigned char *)doc->buf + g_ps + t->s, (size_t)(t->e - t->s));
		best = l ? l : 1;
	}
	return best;
}

#define TABSTOP (R_(48))

static void layout_para(int pi, struct playout *L)
{
	const struct wd_para *P = &doc->para[pi];
	int ps = P->start, pe = (int)wd_para_end(doc, pi), sc = win->scale, pe_rel = pe - ps;
	g_ps = ps;
	memset(L, 0, sizeof *L);
	L->indent = P->list ? 32 * sc : 0;
	L->avail = lay_w - L->indent;
	if (P->cols) {
		int left = lay_w*P->cell/P->cols;
		L->indent += left + 8*sc;
		L->avail = lay_w*(P->cell+1)/P->cols - L->indent - 8*sc;
	}
	if (L->avail < 40 * sc) L->avail = 40 * sc;
	struct skey mark = skey_of(P, doc->sty[pe]);
	/* the tokens: runs of letters, of spaces, single tabs, each in one look */
	struct tok *tk = NULL;
	int ntk = 0, ctk = 0;
	for (int i = ps; i < pe;) {
		unsigned char c = (unsigned char)doc->buf[i];
		int kind = doc->sty[i].image ? PK_IMAGE : c == ' ' ? PK_SPACE : c == '\t' ? PK_TAB : PK_WORD;
		struct skey k = skey_of(P, doc->sty[i]);
		int l = wd_u8len((const unsigned char *)doc->buf + i, (size_t)(pe - i)), j = i + (l ? l : 1);
		while (kind != PK_TAB && kind != PK_IMAGE && j < pe && !doc->sty[j].image) {
			unsigned char c2 = (unsigned char)doc->buf[j];
			int k2 = c2 == ' ' ? PK_SPACE : c2 == '\t' ? PK_TAB : PK_WORD;
			struct skey kk = skey_of(P, doc->sty[j]);
			if (k2 != kind || memcmp(&kk, &k, sizeof k) || (kind == PK_WORD && j - i >= TOK_MAX)) break;
			int l2 = wd_u8len((const unsigned char *)doc->buf + j, (size_t)(pe - j));
			j += l2 ? l2 : 1;
		}
		struct tok *nt = grow_arr(tk, &ctk, ntk + 1, sizeof *nt);
		if (!nt) break;
		tk = nt;
		tk[ntk++] = (struct tok){ i - ps, j - ps, kind, 0, k };
		i = j;
	}
	for (int i = 0; i < ntk; i++) {
		if (tk[i].kind == PK_IMAGE) {
			int w,h;
			wd_image_size(&doc->images[tk[i].k.image-1], L->avail/sc, &w, &h);
			tk[i].w = w*sc;
			tk[i].k.height = h*sc;
		} else if (tk[i].kind != PK_TAB) tk[i].w = measure_rel(&tk[i].k, tk[i].s, tk[i].e);
	}

	struct lbuild b = { L, 0, 0 };
	int x = 0, has_word = 0, lp0 = 0, y = pi > 0 && P->head ? head_before[P->head - 1] * sc : 0;
	L->before = y;
	for (int i = 0; i < ntk;) {
		struct tok *t = &tk[i];
		if (t->kind == PK_IMAGE) {
			if (x && x+t->w > L->avail) {
				end_line(&b,lp0,0,P,pe_rel,&mark,y);
				y += L->lines[L->nlines-1].h;
				lp0 = L->npieces;
				x = 0;
			}
			add_piece(&b,t,t->s,t->e,x,t->w);
			x += t->w; has_word = 1; i++;
			continue;
		}
		if (t->kind != PK_WORD) {
			int w = t->w;
			if (t->kind == PK_TAB) { int stop = TABSTOP; w = stop - x % stop; }
			add_piece(&b, t, t->s, t->e, x, w);
			x += w; i++;
			continue;
		}
		int j = i, gw = 0;
		while (j < ntk && tk[j].kind == PK_WORD) gw += tk[j++].w;
		if (x + gw <= L->avail) {
			for (int k = i; k < j; k++) { add_piece(&b, &tk[k], tk[k].s, tk[k].e, x, tk[k].w); x += tk[k].w; }
			has_word = 1; i = j;
			continue;
		}
		if (L->npieces > lp0 && (has_word || gw <= L->avail)) {              /* the word goes to the next line */
			end_line(&b, lp0, 0, P, pe_rel, &mark, y);
			y += L->lines[L->nlines - 1].h;
			x = 0; has_word = 0; lp0 = L->npieces;
			continue;
		}
		/* a word wider than a whole line: it is cut where the line is full */
		if (x + t->w <= L->avail) { add_piece(&b, t, t->s, t->e, x, t->w); x += t->w; has_word = 1; i++; continue; }
		if (x > 0 || has_word) {
			end_line(&b, lp0, 0, P, pe_rel, &mark, y);
			y += L->lines[L->nlines - 1].h;
			x = 0; has_word = 0; lp0 = L->npieces;
			continue;
		}
		int k = split_at(t, L->avail, 1), w = measure_rel(&t->k, t->s, t->s + k);
		add_piece(&b, t, t->s, t->s + k, 0, w);
		end_line(&b, lp0, 0, P, pe_rel, &mark, y);
		y += L->lines[L->nlines - 1].h;
		x = 0; has_word = 0; lp0 = L->npieces;
		t->s += k;
		t->w = measure_rel(&t->k, t->s, t->e);
	}
	end_line(&b, lp0, 1, P, pe_rel, &mark, y);
	y += L->lines[L->nlines - 1].h;
	L->h = y + (P->head ? 6 * sc : P->list ? 3 * sc : 8 * sc);
	free(tk);
}

static struct { int tb_h, dr_y, dr_h, status_h, paper_x, paper_w, text_x, text_w; } G;


static void geom(void)
{
	int s = win->scale, W = win->w, H = win->h;
	G.tb_h = RIBBON_H * s;
	G.status_h = 28 * s;
	G.dr_y = G.tb_h + (find_mode == FIND_REPLACE ? 80 : find_mode == FIND_TEXT ? 40 : 0) * s;
	G.dr_h = H - G.dr_y - G.status_h;
	if (G.dr_h < 40 * s) G.dr_h = 40 * s;
	G.paper_w = PAGE_W*s;
	G.paper_x = (W - G.paper_w)/2;
	G.text_w = G.paper_w - 2*MARGIN*s;
	if (G.text_w > W - 16*s) G.text_w = W - 16*s;
	G.text_x = (W - G.text_w)/2;
	lay_w = G.text_w;
}

static int fit_page(int y, int h)
{
	int offset = y % page_pitch();
	return offset && offset+h > R_(BODY_H) ? y+page_pitch()-offset : y;
}

/* Recompute positions from intrinsic line heights. Cached lines never accumulate gaps. */
static void paginate(void)
{
	int y = 0;
	for (int i=0; i<nlay;) {
		int cols = doc->para[i].cols, count = cols ? cols : 1;
		if (doc->para[i].page && y) y = (y/page_pitch()+1)*page_pitch();
		int natural = 0;
		for (int j=0; j<count; j++) if (lay[i+j].h > natural) natural = lay[i+j].h;
		if (cols && natural+R_(12) <= R_(BODY_H)) y = fit_page(y,natural+R_(12));
		int bottom = y;
		for (int j=0; j<count; j++) {
			struct playout *L = lay+i+j;
			ytop[i+j] = y;
			int line = y+L->before+(cols ? R_(6) : 0);
			int space = L->h-L->before;
			for (int k=0; k<L->nlines; k++) {
				struct lline *ln = L->lines+k;
				line = fit_page(line,ln->h);
				ln->y = line-y;
				line += ln->h;
				space -= ln->h;
			}
			line += space+(cols ? R_(6) : 0);
			if (line > bottom) bottom = line;
		}
		for (int j=0; j<count; j++) lay[i+j].row_h = bottom-y;
		y = bottom;
		i += count;
	}
	ytop[nlay] = y;
	pages = 1 + (y ? y-1 : 0)/page_pitch();
	total_h = pages*page_pitch();
}

/* Bring the layout up to date. The paragraphs that did not change (same hash) at the start and at the end are kept. */
static void relayout(void)
{
	long long t0 = dbg ? vwin_now_ms() : 0;
	geom();
	if (lay_ver == doc->version && nlay == doc->npara && lay_scale == win->scale && lay && lay[0].avail) {
		/* the width may have changed without the document changing: the hash of the first paragraph tells */
		if (lay[0].hash == para_hash(0)) return;
	}
	int n = doc->npara;
	uint64_t *hn = malloc((size_t)n * sizeof *hn);
	struct playout *nl = calloc((size_t)n, sizeof *nl);
	if (!hn || !nl) { free(hn); free(nl); return; }
	for (int i = 0; i < n; i++) hn[i] = para_hash(i);
	int pre = 0, suf = 0, m = n < nlay ? n : nlay;
	while (pre < m && lay[pre].hash == hn[pre] && lay[pre].lines) pre++;
	while (suf < m - pre && lay[nlay - 1 - suf].hash == hn[n - 1 - suf] && lay[nlay - 1 - suf].lines) suf++;
	for (int i = 0; i < pre; i++) nl[i] = lay[i];
	for (int i = 0; i < suf; i++) nl[n - 1 - i] = lay[nlay - 1 - i];
	for (int i = pre; i < nlay - suf; i++) free_playout(&lay[i]);
	for (int i = pre; i < n - suf; i++) { layout_para(i, &nl[i]); nl[i].hash = hn[i]; }
	free(lay);
	lay = nl; nlay = n;
	free(hn);
	int *ny = grow_arr(ytop, &ytop_cap, n + 1, sizeof *ny);
	if (ny) ytop = ny;
	paginate();
	lay_ver = doc->version;
	lay_scale = win->scale;
	if (dbg) fprintf(stderr, "layout: %d paragraphs, %d reused at the start, %d at the end, %lld ms\n", n, pre, suf, vwin_now_ms() - t0);
}

/* ---- positions and points ---------------------------------------------------------------------------------------------- */

static size_t caret, anchor_;                         /* the caret and the other end of the selection */
static int caret_eol;                                 /* the caret at a line break is shown at the end of the line before */
static int want_x = -1;                               /* where the caret wants to be horizontally while it moves up and down */
static int scroll_y;

static int pad_top(void) { return R_(GAP+MARGIN); }
static int content_h(void) { return total_h + R_(GAP); }
static int max_scroll(void) { int m = content_h() - G.dr_h; return m > 0 ? m : 0; }
static size_t sel_lo(void) { return caret < anchor_ ? caret : anchor_; }
static size_t sel_hi(void) { return caret < anchor_ ? anchor_ : caret; }
static int has_sel(void) { return caret != anchor_; }

static void locate(size_t off, int eol, int *pi, int *li)
{
	int p = wd_para_of(doc, off);
	struct playout *L = &lay[p];
	int rel = (int)(off - (size_t)doc->para[p].start), l = 0;
	for (int i = 0; i < L->nlines; i++) if (L->lines[i].s <= rel) l = i;
	if (eol && l > 0 && rel == L->lines[l].s) l--;
	*pi = p; *li = l;
}

static int prefix_w(const struct piece *pc, int ps, int n)
{
	if (n <= 0) return 0;
	if (n >= pc->e - pc->s) return pc->w;
	if (pc->kind == PK_WORD) return measure(&pc->k, (size_t)(ps + pc->s), (size_t)(ps + pc->s + n));
	if (pc->kind == PK_SPACE) return pc->w * n / (pc->e - pc->s);
	return 0;
}

static int empty_x(const struct playout *L, const struct wd_para *P)
{
	return P->align == WA_CENTER ? L->indent + L->avail / 2 : P->align == WA_RIGHT ? L->indent + L->avail : L->indent;
}

/* x (from the left of the text) of byte `rel` of paragraph pi on its line li */
static int x_in_line(int pi, int li, int rel)
{
	struct playout *L = &lay[pi];
	struct lline *ln = &L->lines[li];
	if (ln->p1 == ln->p0) return empty_x(L, &doc->para[pi]);
	int ps = doc->para[pi].start;
	if (rel <= ln->s) return L->pieces[ln->p0].x;
	for (int k = ln->p0; k < ln->p1; k++) {
		struct piece *pc = &L->pieces[k];
		if (rel < pc->e) return pc->x + prefix_w(pc, ps, rel - pc->s);
		if (k == ln->p1 - 1) return pc->x + pc->w;
	}
	return 0;
}

/* The byte of line li of paragraph pi that is nearest to x (from the left of the text). */
static int rel_at_x(int pi, int li, int x, int *eol)
{
	struct playout *L = &lay[pi];
	struct lline *ln = &L->lines[li];
	int ps = doc->para[pi].start;
	*eol = 0;
	if (ln->p1 == ln->p0) return ln->s;
	if (x <= L->pieces[ln->p0].x) return ln->s;
	for (int k = ln->p0; k < ln->p1; k++) {
		struct piece *pc = &L->pieces[k];
		if (x >= pc->x + pc->w) continue;
		if (pc->kind == PK_TAB || pc->kind == PK_IMAGE) return x < pc->x + pc->w / 2 ? pc->s : pc->e;
		if (pc->kind == PK_SPACE) { int n = pc->e - pc->s; return pc->s + ((x - pc->x) * n * 2 / (pc->w ? pc->w : 1) + 1) / 2; }
		int prev = pc->s, prevw = 0;
		for (int i = pc->s; i < pc->e;) {
			int l = wd_u8len((const unsigned char *)doc->buf + ps + i, (size_t)(pc->e - i)), j = i + (l ? l : 1);
			if (j > pc->e) j = pc->e;
			int w = j == pc->e ? pc->w : measure(&pc->k, (size_t)(ps + pc->s), (size_t)(ps + j));
			if (x - pc->x < w) return (x - pc->x) - prevw < w - (x - pc->x) ? prev : j;
			prev = j; prevw = w; i = j;
		}
		return pc->e;
	}
	if (li < L->nlines - 1) {                         /* past the end of a wrapped line: after its last word, before the spaces that hang */
		int k = ln->p1 - 1;
		while (k > ln->p0 && L->pieces[k].kind != PK_WORD && L->pieces[k].kind != PK_IMAGE) k--;
		return L->pieces[k].e;
	}
	return ln->e;
}

static int cell_at_x(int p, int x)
{
	int cols = doc->para[p].cols;
	if (!cols) return p;
	int col = x < 0 ? 0 : x >= lay_w ? cols-1 : x*cols/lay_w;
	return p + col - doc->para[p].cell;
}

static void line_at_y(int cy, int x, int *pi, int *li)
{
	int lo = 0, hi = nlay - 1;
	if (cy < 0) cy = 0;
	while (lo < hi) {
		int mid = (lo + hi + 1) / 2;
		if (ytop[mid] <= cy) lo = mid; else hi = mid - 1;
	}
	lo = cell_at_x(lo,x);
	struct playout *L = &lay[lo];
	int l = 0, ry = cy - ytop[lo];
	for (int i = 0; i < L->nlines; i++) if (L->lines[i].y <= ry) l = i;
	*pi = lo; *li = l;
}

static int content_origin_y(void) { return G.dr_y + pad_top() - scroll_y; }

static size_t off_at_point(int x, int y, int *eol)
{
	relayout();
	int pi, li;
	line_at_y(y - content_origin_y(), x-G.text_x, &pi, &li);
	int rel = rel_at_x(pi, li, x - G.text_x, eol);
	return (size_t)doc->para[pi].start + (size_t)rel;
}

static void caret_point(size_t off, int eol, int *x, int *y, int *h)
{
	int pi, li;
	locate(off, eol, &pi, &li);
	struct lline *ln = &lay[pi].lines[li];
	*x = G.text_x + x_in_line(pi, li, (int)(off - (size_t)doc->para[pi].start));
	*y = content_origin_y() + ytop[pi] + ln->y;
	*h = ln->th;
}

static void ensure_visible(void)
{
	relayout();
	int x, y, h;
	caret_point(caret, caret_eol, &x, &y, &h);
	int top = G.dr_y, bot = G.dr_y + G.dr_h, pad = R_(24);
	if (y < top + pad) scroll_y -= top + pad - y;
	else if (y + h > bot - pad) scroll_y += y + h - (bot - pad);
	int m = max_scroll();
	if (scroll_y > m) scroll_y = m;
	if (scroll_y < 0) scroll_y = 0;
}

/* ---- the look now (for the toolbar and for typing) --------------------------------------------------------------------- */

static struct wd_style pend;
static int pend_on;
static long long blink0;

struct info { int flags, size, col, align, spacing, list, head; };

static struct info look(void)
{
	struct info in;
	struct wd_style st = pend_on && !has_sel() ? pend : wd_style_at(doc, caret);
	in.flags = st.flags; in.size = st.size; in.col = st.col;
	if (has_sel() && !pend_on) {
		size_t lo = sel_lo(), hi = sel_hi();
		int fl = 7, sz = -2, co = -2, any = 0;
		for (size_t i = lo; i < hi; i++) {
			if (doc->buf[i] == '\n' || ((unsigned char)doc->buf[i] & 0xc0) == 0x80) continue;
			any = 1;
			fl &= doc->sty[i].flags;
			if (sz == -2) sz = doc->sty[i].size; else if (sz != doc->sty[i].size) sz = -1;
			if (co == -2) co = doc->sty[i].col; else if (co != doc->sty[i].col) co = -1;
		}
		if (any) { in.flags = fl; in.size = sz; in.col = co; }
	}
	int p0, p1;
	wd_para_range(doc, sel_lo(), sel_hi(), &p0, &p1);
	const struct wd_para *P = &doc->para[p0];
	in.align = P->align; in.spacing = P->spacing; in.list = P->list; in.head = P->head;
	return in;
}

static void touch(void) { blink0 = vwin_now_ms(); vwin_redraw(win); }

/* ---- editing ----------------------------------------------------------------------------------------------------------- */

static struct { char *text; struct wd_style *sty; size_t n; } rclip;

static void set_caret(size_t to, int extend, int eol)
{
	if (to > doc->len - 1) to = doc->len - 1;
	caret = to;
	if (!extend) anchor_ = to;
	caret_eol = eol;
	pend_on = 0;
	wd_undo_break(doc);
	touch();
}

static void checkpoint(int key) { wd_checkpoint(doc, caret, anchor_, key); }

static void delete_selection(void)
{
	if (!has_sel()) return;
	size_t lo = sel_lo(), hi = sel_hi();
	wd_delete(doc, lo, hi);
	caret = anchor_ = lo > doc->len - 1 ? doc->len - 1 : lo;
	caret_eol = 0;
}

static struct wd_style typing_style(void) { return pend_on ? pend : wd_style_at(doc, caret); }

static void insert_text(const char *t, size_t n, int key)
{
	struct wd_style st = typing_style();
	checkpoint(has_sel() ? 0 : key);
	delete_selection();
	int m = wd_insert(doc, caret, t, n, &st, 0);
	if (m < 0) { say("The document is too big to add more."); return; }
	caret = anchor_ = caret + (size_t)m;
	caret_eol = 0;
	want_x = -1;
	touch();
	ensure_visible();
}

/* A document ending inside a table still needs an exit on Enter. */
static int after_table(void)
{
	if (wd_insert(doc,doc->len-1,"\n",1,&WD_DEFAULT_STYLE,0)==1) return 1;
	say("The document is too big to add more.");
	return 0;
}

static void insert_table(int rows, int cols)
{
	int p = wd_para_of(doc,caret);
	size_t pos = caret;
	checkpoint(0);
	if (doc->para[p].cols) {
		cols = doc->para[p].cols;
		p += cols-doc->para[p].cell;
		if (p >= doc->npara && !after_table()) return;
		pos = doc->para[p].start;
		rows = 1;
	}
	int start = wd_table(doc,pos,rows,cols);
	if (start < 0) { say("Cannot add a table here."); return; }
	txt_ok = 0;
	set_caret(start,0,0);
	want_x = -1;
	ensure_visible();
}

static int table_step(int back, int extend_table)
{
	int p = wd_para_of(doc,caret);
	if (!doc->para[p].cols) return 0;
	int next = p+(back ? -1 : 1);
	if (!back && extend_table && (next == doc->npara || !doc->para[next].cols)) insert_table(1,doc->para[p].cols);
	else if (next>=0) {
		if (next==doc->npara) {
			checkpoint(0);
			if (!after_table()) return 1;
		}
		set_caret(doc->para[next].start,0,0);
		want_x = -1;
		ensure_visible();
	}
	return 1;
}

static void page_break(void)
{
	if (doc->para[wd_para_of(doc,caret)].cols) { say("Insert a page break outside the table."); return; }
	checkpoint(0);
	if (wd_break(doc,caret)) { say("Cannot add a page break."); return; }
	txt_ok = 0;
	set_caret(caret+1,0,0);
	ensure_visible();
}

static void do_enter(void)
{
	int pi = wd_para_of(doc, caret);
	if (table_step(0,0)) return;
	if (!has_sel() && doc->para[pi].list && (size_t)doc->para[pi].start == wd_para_end(doc, pi)) {      /* Enter on an empty list item ends the list */
		checkpoint(0);
		wd_para_set(doc, pi, pi, WP_LIST, WL_NONE);
		touch();
		return;
	}
	insert_text("\n", 1, 0);
}

static void do_backspace(int ctrl)
{
	if (has_sel()) { checkpoint(0); delete_selection(); touch(); ensure_visible(); return; }
	int pi = wd_para_of(doc, caret);
	if (caret == (size_t)doc->para[pi].start && (doc->para[pi].list || doc->para[pi].head)) {          /* at the start of a list item or heading: plain paragraph */
		checkpoint(0);
		wd_para_set(doc, pi, pi, WP_LIST, WL_NONE);
		wd_para_set(doc, pi, pi, WP_HEAD, 0);
		touch();
		return;
	}
	if (!caret) return;
	size_t from = ctrl ? wd_word_prev(doc, caret) : wd_prev(doc, caret);
	if (wd_para_of(doc,from) != pi && (doc->para[pi].cols || doc->para[pi-1].cols)) return;
	checkpoint(ctrl ? 0 : 2);
	wd_delete(doc, from, caret);
	caret = anchor_ = from;
	caret_eol = 0; pend_on = 0; want_x = -1;
	touch();
	ensure_visible();
}

static void do_delete(int ctrl)
{
	if (has_sel()) { checkpoint(0); delete_selection(); touch(); ensure_visible(); return; }
	if (caret >= doc->len - 1) return;
	size_t to = ctrl ? wd_word_next(doc, caret) : wd_next(doc, caret);
	int pi = wd_para_of(doc,caret);
	if (wd_para_of(doc,to) != pi && (doc->para[pi].cols || doc->para[pi+1].cols)) return;
	checkpoint(ctrl ? 0 : 3);
	wd_delete(doc, caret, to);
	pend_on = 0;
	touch();
	ensure_visible();
}

static void copy_sel(void)
{
	if (!has_sel()) return;
	size_t n;
	char *t = wd_text(doc, sel_lo(), sel_hi(), &n);
	if (!t) return;
	free(rclip.text); free(rclip.sty);
	rclip.text = t;
	rclip.n = n;
	rclip.sty = malloc(n * sizeof *rclip.sty);
	if (rclip.sty) memcpy(rclip.sty, doc->sty + sel_lo(), n * sizeof *rclip.sty);
	vwin_clip_set(win, t);
}

static void insert_picture_data(const unsigned char *data, size_t len, int replace);

static void paste(void)
{
	if (vwin_clip_has_png(win)) {
		size_t len, limit = WD_MEDIA_MAX - doc->media_bytes;
		unsigned char *data = vwin_clip_png(win, limit, &len);
		if (!data && len <= limit) say("Could not read the picture from the clipboard.");
		else insert_picture_data(data, len, 1);
		free(data);
		return;
	}
	char *s = vwin_clip_get(win);
	if (!s) return;
	size_t n = strlen(s);
	if (n) {
		checkpoint(0);
		struct wd_style st = typing_style();
		delete_selection();
		int m;
		if (rclip.text && rclip.sty && rclip.n == n && !memcmp(rclip.text, s, n)) m = wd_insert(doc, caret, s, n, rclip.sty, 1);
		else m = wd_insert(doc, caret, s, n, &st, 0);
		if (m < 0) say("The document is too big to paste that.");
		else { caret = anchor_ = caret + (size_t)m; caret_eol = 0; want_x = -1; pend_on = 0; touch(); ensure_visible(); }
	}
	free(s);
}

static void select_all(void) { anchor_ = 0; caret = doc->len - 1; caret_eol = 0; pend_on = 0; wd_undo_break(doc); touch(); }

static int find_step(int backward, int include_selection)
{
	if (!*find_text) return 0;
	size_t start = backward || include_selection ? sel_lo() : sel_hi();
	size_t found = wd_find(doc, find_text, start, find_case, backward);
	if (found == SIZE_MAX)
		found = wd_find(doc, find_text, backward ? doc->len : 0, find_case, backward);
	if (found == SIZE_MAX) { say("No matches for “%s”.", find_text); return 0; }
	anchor_ = found;
	set_caret(found + strlen(find_text), 1, 0);
	want_x = -1;
	ensure_visible();
	say("Match selected.");
	return 1;
}

static void find_open(int mode)
{
	if (find_mode == FIND_CLOSED && has_sel() && sel_hi() - sel_lo() < sizeof find_text) {
		size_t n = sel_hi() - sel_lo();
		if (!memchr(doc->buf + sel_lo(), '\n', n)) {
			memcpy(find_text, doc->buf + sel_lo(), n);
			find_text[n] = 0;
		}
	}
	find_mode = mode;
	dragging = drag_scroll = 0;
	vui_focus_next(&ui);
	ensure_visible();
	vwin_redraw(win);
}

static void find_close(void)
{
	find_mode = FIND_CLOSED;
	vui_focus(&ui, -1);
	ensure_visible();
	vwin_redraw(win);
}

static void replace_match(int all)
{
	if (!*find_text) return;
	int count = wd_replace(doc, find_text, replace_text, find_case, all, &caret, &anchor_);
	if (count < 0) { say("Could not replace the text. Check the text and document size."); return; }
	if (count == 0) {
		if (all) say("No matches for “%s”.", find_text);
		else find_step(0, 1);
		return;
	}
	caret_eol = pend_on = 0;
	want_x = -1;
	touch();
	ensure_visible();
	if (!all) find_step(0, 0);
	say("Replaced %d occurrence%s.", count, count == 1 ? "" : "s");
}

/* ---- formatting -------------------------------------------------------------------------------------------------------- */

static void toggle_flag(int f)
{
	struct info in = look();
	int on = !(in.flags & f);
	if (has_sel()) {
		checkpoint(0);
		wd_apply(doc, sel_lo(), sel_hi(), on ? WD_FLAG_ON : WD_FLAG_OFF, f);
		pend_on = 0;
	} else {
		int pi = wd_para_of(doc, caret);
		if ((size_t)doc->para[pi].start == wd_para_end(doc, pi)) {            /* an empty paragraph: its mark carries the look */
			checkpoint(0);
			wd_apply(doc, caret, caret + 1, on ? WD_FLAG_ON : WD_FLAG_OFF, f);
		} else {
			pend = typing_style();
			if (on) pend.flags |= (uint8_t)f; else pend.flags &= (uint8_t)~f;
			pend_on = 1;
		}
	}
	touch();
}

static void set_size(int pt)
{
	if (has_sel()) { checkpoint(0); wd_apply(doc, sel_lo(), sel_hi(), WD_SIZE, pt); pend_on = 0; }
	else {
		int pi = wd_para_of(doc, caret);
		if ((size_t)doc->para[pi].start == wd_para_end(doc, pi)) { checkpoint(0); wd_apply(doc, caret, caret + 1, WD_SIZE, pt); }
		else { pend = typing_style(); pend.size = (uint8_t)pt; pend_on = 1; }
	}
	touch();
	ensure_visible();
}

static void step_size(int dir)
{
	struct info in = look();
	int cur = in.size > 0 ? in.size : WD_DEF_SIZE, i = 0;
	if (dir > 0) { while (i < NSIZES && sizes[i] <= cur) i++; if (i >= NSIZES) return; }
	else { i = NSIZES - 1; while (i >= 0 && sizes[i] >= cur) i--; if (i < 0) return; }
	set_size(sizes[i]);
}

static void set_colour(int c)
{
	if (has_sel()) { checkpoint(0); wd_apply(doc, sel_lo(), sel_hi(), WD_COLOUR, c); pend_on = 0; }
	else {
		int pi = wd_para_of(doc, caret);
		if ((size_t)doc->para[pi].start == wd_para_end(doc, pi)) { checkpoint(0); wd_apply(doc, caret, caret + 1, WD_COLOUR, c); }
		else { pend = typing_style(); pend.col = (uint8_t)c; pend_on = 1; }
	}
	touch();
}

static void para_set(int what, int val)
{
	int p0, p1;
	wd_para_range(doc, sel_lo(), sel_hi(), &p0, &p1);
	checkpoint(0);
	wd_para_set(doc, p0, p1, what, val);
	touch();
	ensure_visible();
}

static void toggle_list(int kind)
{
	struct info in = look();
	para_set(WP_LIST, in.list == kind ? WL_NONE : kind);
}

/* ---- moving ------------------------------------------------------------------------------------------------------------ */

static void move_vertical(int dir, int extend)
{
	relayout();
	int pi, li;
	locate(caret, caret_eol, &pi, &li);
	if (want_x < 0) want_x = x_in_line(pi, li, (int)(caret - (size_t)doc->para[pi].start));
	int np = pi, nl = li + dir;
	if (nl < 0 || nl >= lay[pi].nlines) {
		const struct wd_para *a = doc->para+pi;
		np = pi - a->cell + (dir < 0 ? -1 : a->cols ? a->cols : 1);
		if (np < 0 || np >= nlay) {
			set_caret(np < 0 ? 0 : doc->len-1,extend,0);
			ensure_visible();
			return;
		}
		np = cell_at_x(np,want_x);
		nl = dir < 0 ? lay[np].nlines-1 : 0;
	}
	int eol;
	int rel = rel_at_x(np, nl, want_x, &eol);
	int wx = want_x;
	set_caret((size_t)doc->para[np].start + (size_t)rel, extend, eol);
	want_x = wx;
	ensure_visible();
}

static void move_page(int dir, int extend)
{
	relayout();
	int x, y, h;
	caret_point(caret, caret_eol, &x, &y, &h);
	int step = G.dr_h - R_(60), eol;
	if (want_x < 0) want_x = x - G.text_x;
	int wx = want_x;
	int ty = y + h / 2 + dir * step - content_origin_y();
	scroll_y += dir * step;
	int pi, li;
	line_at_y(ty, wx, &pi, &li);
	size_t off = (size_t)doc->para[pi].start + (size_t)rel_at_x(pi, li, wx, &eol);
	set_caret(off, extend, eol);
	want_x = wx;
	ensure_visible();
}

static void line_edge(int end, int extend)
{
	relayout();
	int pi, li;
	locate(caret, caret_eol, &pi, &li);
	struct lline *ln = &lay[pi].lines[li];
	int last = li == lay[pi].nlines - 1;
	size_t ps = (size_t)doc->para[pi].start;
	if (end && !last) {                                /* the end of a wrapped line: after its last word */
		int k = ln->p1 - 1;
		while (k > ln->p0 && lay[pi].pieces[k].kind != PK_WORD) k--;
		set_caret(ps + (size_t)(ln->p1 > ln->p0 ? lay[pi].pieces[k].e : ln->e), extend, 0);
	} else if (end) set_caret(ps + (size_t)ln->e, extend, 0);
	else set_caret(ps + (size_t)ln->s, extend, 0);
	ensure_visible();
}

/* ---- files ------------------------------------------------------------------------------------------------------------- */

enum { M_NONE, M_SAVEAS, M_UNSAVED, M_TXTWARN, M_OVERWRITE, M_MESSAGE };
static int modal, modal_fresh;
static char modal_title[80], modal_text[500], name_buf[256];
static int folder_sel, nfolders;
static char *folders[3] = { vk_nothing, vk_nothing, vk_nothing };
static char folder_label[3][40];
static int after_quit;                       /* quit when the save is done */
static char *pending_path = vk_nothing;
static int overwrite_ok;
static int name_fid = -1;

static void show_message(const char *title, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void show_message(const char *title, const char *fmt, ...)
{
	va_list ap;
	cp(modal_title, sizeof modal_title, title);
	va_start(ap, fmt);
	vsnprintf(modal_text, sizeof modal_text, fmt, ap);
	va_end(ap);
	modal = M_MESSAGE;
	if (dbg) fprintf(stderr, "message: %s | %s\n", modal_title, modal_text);
	vwin_redraw(win);
}

static char *read_file(const char *path, size_t *n, char *err, size_t el)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOCTTY | O_NONBLOCK);
	if (fd < 0) { snprintf(err, el, "%s", strerror(errno)); return NULL; }
	struct stat st;
	if (fstat(fd, &st) || !S_ISREG(st.st_mode)) { snprintf(err, el, "That is not a file."); close(fd); return NULL; }
	if ((unsigned long long)st.st_size > MAX_FILE) { snprintf(err, el, "The file is too big for Writer."); close(fd); return NULL; }
	char *b = malloc((size_t)st.st_size + 1);
	if (!b) { snprintf(err, el, "Out of memory."); close(fd); return NULL; }
	size_t got = 0;
	while (got < (size_t)st.st_size) {
		ssize_t r = read(fd, b + got, (size_t)st.st_size - got);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) break;
		got += (size_t)r;
	}
	close(fd);
	b[got] = 0;
	*n = got;
	return b;
}

static void update_title(void)
{
	static char last[400];
	char t[400];
	snprintf(t, sizeof t, "%.200s%s - Writer", file_path[0] ? base_of(file_path) : "Untitled", doc->modified ? " *" : "");
	if (strcmp(t, last)) { cp(last, sizeof last, t); vwin_set_title(win, t); }
}

/* Decode outside the privileged editor. Only the requested pixel buffer and
 * dimensions cross back. Keep scaled pictures only while they are visible. */
struct preview { struct vk_image image; int visible, failed; };
static struct preview previews[WD_IMAGES];

static int decode_picture(const unsigned char *data, size_t len, int w, int h, int *width, int *height, uint32_t *pixels)
{
	size_t size = 8 + (size_t)w*h*4;
	uint32_t *shared = mmap(NULL,size,PROT_READ|PROT_WRITE,MAP_SHARED|MAP_ANONYMOUS,-1,0);
	if (shared == MAP_FAILED) return -1;
	pid_t pid = fork();
	if (!pid) {
		close_range(0,~0u,0);
		if (getuid()==0 && (setgroups(0,NULL) || setgid(65534) || setuid(65534))) _exit(1);
		if (prctl(PR_SET_NO_NEW_PRIVS,1,0,0,0)) _exit(1);
		struct rlimit limit = { 5,5 };
		setrlimit(RLIMIT_CPU,&limit);
		char err[128];
		struct vk_image *im = data[0]==0xff ? vk_jpeg_decode(data,len,8192,err,sizeof err) :
		                                     vk_png_decode_big(data,len,err,sizeof err);
		if (!im) _exit(1);
		shared[0] = im->w; shared[1] = im->h;
		if (pixels) {
			struct vk_image *scaled = vk_image_scaled(im,w,h);
			if (!scaled) _exit(1);
			memcpy(shared+2,scaled->pix,size-8);
		}
		_exit(0);
	}
	int status, ok = 0;
	if (pid>0) {
		pid_t done;
		do done = waitpid(pid,&status,0); while (done < 0 && errno == EINTR);
		ok = done == pid && WIFEXITED(status) && !WEXITSTATUS(status) &&
		     shared[0] && shared[0]<=8192 && shared[1] && shared[1]<=8192;
		if (ok) {
			if (pixels) memcpy(pixels,shared+2,size-8);
			else { *width = shared[0]; *height = shared[1]; }
		}
	}
	munmap(shared,size);
	return ok ? 0 : -1;
}

static void draw_picture(struct vk_canvas *c, int id, int x, int y, int w, int h)
{
	struct preview *p = &previews[id-1];
	const struct wd_image *src = &doc->images[id-1];
	p->visible = 1;
	if (p->image.w != w || p->image.h != h) {
		free(p->image.pix);
		p->image = (struct vk_image){w,h,malloc((size_t)w*h*4)};
		p->failed = !p->image.pix || decode_picture(src->data,src->len,w,h,NULL,NULL,p->image.pix);
	}
	if (p->failed) vk_rrect(c,x,y,w,h,0,C_OFF);
	else vk_image_draw(c,&p->image,x,y);
}

static void insert_picture_data(const unsigned char *data, size_t len, int replace)
{
	int w,h;
	if (len > WD_MEDIA_MAX-doc->media_bytes)
		show_message("Picture too large","Embedded images can use up to 24 MiB per document.");
	else if (len<8 || decode_picture(data,len,0,0,&w,&h,NULL))
		show_message("Cannot insert picture","Choose a supported PNG or baseline JPEG.");
	else {
		checkpoint(0);
		/* Insert after the selection first so failure leaves its contents intact. */
		if (wd_picture(doc,replace ? sel_hi() : caret,data,len,w,h)) say("Cannot add more pictures.");
		else {
			if (replace) delete_selection();
			txt_ok = 0;
			set_caret(caret+3,0,0);
			ensure_visible();
		}
	}
}

static void insert_picture(const char *path)
{
	char err[200];
	size_t len;
	char *data = read_file(path,&len,err,sizeof err);
	if (!data) { show_message("Cannot insert picture","%s",err); return; }
	insert_picture_data((const unsigned char *)data, len, 0);
	free(data);
}

static void clear_previews(int all)
{
	for (int i=0; i<WD_IMAGES; i++) {
		struct preview *p = &previews[i];
		if (all || !p->visible) { free(p->image.pix); *p = (struct preview){0}; }
		p->visible = 0;
	}
}

static int open_path(const char *path)
{
	char err[300], abs[PATH_MAX];
	if (path[0] != '/') {
		char cwd[PATH_MAX];
		if (!getcwd(cwd, sizeof cwd)) cwd[0] = 0;
		size_t cl = strlen(cwd), pl = strlen(path);
		if (cl + 1 + pl < sizeof abs) {          /* (a name too long for that stays as it was given) */
			memcpy(abs, cwd, cl);
			abs[cl] = '/';
			memcpy(abs + cl + 1, path, pl + 1);
			path = abs;
		}
	}
	size_t n;
	char *data = read_file(path, &n, err, sizeof err);
	if (!data) { show_message("Cannot open the file", "%s: %s", base_of(path), err); return -1; }
	int kind = ext_is(path, ".vxd") ? WF_VXD : ext_is(path, ".txt") ? WF_TXT : (n >= 4 && !memcmp(data, "VXD", 3)) ? WF_VXD : WF_TXT;
	if (kind == WF_TXT && memchr(data, 0, n < 4096 ? n : 4096)) {
		free(data);
		show_message("Cannot open the file", "%s does not look like a text file.", base_of(path));
		return -1;
	}
	if (wd_load(doc, data, n, kind, err, sizeof err)) {
		free(data);
		show_message("Cannot open the file", "%s: %s", base_of(path), err);
		return -1;
	}
	free(data);
	clear_previews(1);
	free(rclip.text); free(rclip.sty);
	rclip.text = NULL; rclip.sty = NULL; rclip.n = 0;
	for (int i=0; i<nlay; i++) lay[i].hash = 0;
	lay_ver = ~0u;
	set_path(&file_path, path);
	file_kind = kind;
	txt_ok = 0;
	caret = anchor_ = 0;
	caret_eol = 0; pend_on = 0; scroll_y = 0; want_x = -1;
	touch();
	return 0;
}

static int write_atomic(const char *path, const char *data, size_t n, char *err, size_t el)
{
	char real[PATH_MAX], tmp[PATH_MAX + 40];
	if (!realpath(path, real)) cp(real, sizeof real, path);
	struct stat st;
	int have = !stat(real, &st);
	if (have && !S_ISREG(st.st_mode)) { snprintf(err, el, "%.100s is not a plain file.", base_of(real)); return -1; }
	char dir[PATH_MAX];
	cp(dir, sizeof dir, real);
	char *sl = strrchr(dir, '/');
	if (sl) { if (sl == dir) dir[1] = 0; else *sl = 0; } else cp(dir, sizeof dir, ".");
	snprintf(tmp, sizeof tmp, "%s/.%s.writer-%d", dir, base_of(real), (int)getpid());
	int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, have ? (st.st_mode & 07777) | 0600 : 0644);
	if (fd < 0) { snprintf(err, el, "%s", strerror(errno)); return -1; }
	size_t done = 0;
	while (done < n) {
		ssize_t w = write(fd, data + done, n - done);
		if (w < 0 && errno == EINTR) continue;
		if (w <= 0) { snprintf(err, el, "%s", strerror(errno)); close(fd); unlink(tmp); return -1; }
		done += (size_t)w;
	}
	if (have) { (void)!fchown(fd, st.st_uid, st.st_gid); (void)!fchmod(fd, st.st_mode & 07777); }
	if (fsync(fd)) { snprintf(err, el, "%s", strerror(errno)); close(fd); unlink(tmp); return -1; }
	close(fd);
	if (rename(tmp, real)) { snprintf(err, el, "%s", strerror(errno)); unlink(tmp); return -1; }
	return 0;
}

static void do_write(const char *path, int kind)
{
	size_t n;
	char *data = wd_save(doc, kind, &n), err[300];
	if (!data) { show_message("Cannot save", "Out of memory."); after_quit = 0; return; }
	if (n > MAX_FILE) {
		free(data);
		show_message("Cannot save", "This file would exceed Writer's 64 MiB limit.");
		after_quit = 0;
		return;
	}
	if (write_atomic(path, data, n, err, sizeof err)) {
		free(data);
		show_message("Cannot save", "%s: %s", base_of(path), err);
		after_quit = 0;
		return;
	}
	free(data);
	char dl[PATH_MAX];
	snprintf(dl, sizeof dl, "%.4000s/Downloads", home);
	if (fops_inside(dl, path)) fops_share(path, APPS_GID);
	if (strcmp(path, file_path)) txt_ok = 0;
	set_path(&file_path, path);
	file_kind = kind;
	doc->modified = 0;
	say("Saved %s.", base_of(path));
	if (after_quit) vwin_quit(win);
}

/* Export to Word (maintainer, 2026-11-24): a copy of the document as .docx; the document itself, its file and "saved" stay as
   they were. exporting is set while the Export dialog (and its "Replace the file?") is open. */
static int exporting;

static void do_export(const char *path)
{
	exporting = 0;
	size_t n;
	unsigned char *data = wd_docx(doc, pal, head_pt, &n);
	char err[300];
	if (!data) { show_message("Cannot export", "Out of memory."); return; }
	if (write_atomic(path, (const char *)data, n, err, sizeof err)) {
		free(data);
		show_message("Cannot export", "%s: %s", base_of(path), err);
		return;
	}
	free(data);
	char dl[PATH_MAX];
	snprintf(dl, sizeof dl, "%.4000s/Downloads", home);
	if (fops_inside(dl, path)) fops_share(path, APPS_GID);
	say("Exported %s.", base_of(path));
}

static void finish_target(const char *path)
{
	int kind = kind_of(path);
	struct stat st;
	if ((exporting || strcmp(path, file_path)) && !overwrite_ok && !lstat(path, &st)) {
		set_path(&pending_path, path);
		cp(modal_title, sizeof modal_title, "Replace the file?");
		snprintf(modal_text, sizeof modal_text, "A file called %s is already there. %s will replace it.", base_of(path), exporting ? "Exporting" : "Saving");
		modal = M_OVERWRITE;
		return;
	}
	overwrite_ok = 0;
	if (exporting) { modal = M_NONE; do_export(path); return; }
	if (kind == WF_TXT && !txt_ok && wd_has_format(doc)) {
		set_path(&pending_path, path);
		cp(modal_title, sizeof modal_title, "Plain text keeps no formatting");
		snprintf(modal_text, sizeof modal_text, "Plain text loses images, table layout, page breaks and formatting. Save as a Writer document (.vxd) instead, or as plain text?");
		modal = M_TXTWARN;
		return;
	}
	modal = M_NONE;
	do_write(path, kind);
}

static void load_folders(void)
{
	nfolders = 0;
	if (file_path[0]) {
		char d[PATH_MAX];
		cp(d, sizeof d, file_path);
		char *sl = strrchr(d, '/');
		if (sl && sl != d) {
			*sl = 0;
			vk_set(&folders[nfolders], "%s", d);
			cp(folder_label[nfolders], sizeof folder_label[0], base_of(d));
			nfolders++;
		}
	}
	const char *names[2] = { "Documents", "Downloads" };
	for (int i = 0; i < 2; i++) {
		vk_set(&folders[nfolders], "%s/%s", home, names[i]);
		int dup = 0;
		for (int k = 0; k < nfolders; k++) if (!strcmp(folders[k], folders[nfolders])) dup = 1;
		if (dup) continue;
		cp(folder_label[nfolders], sizeof folder_label[0], names[i]);
		nfolders++;
	}
	folder_sel = 0;
	if (!file_path[0]) for (int i = 0; i < nfolders; i++) if (!strcmp(folder_label[i], "Documents")) folder_sel = i;
}

static void open_saveas(void)
{
	exporting = 0;
	load_folders();
	cp(name_buf, sizeof name_buf, file_path[0] ? base_of(file_path) : "Untitled.vxd");
	cp(modal_title, sizeof modal_title, "Save as");
	modal_text[0] = 0;
	modal = M_SAVEAS;
	modal_fresh = 1;
	vui_focus_next(&ui);
	vwin_redraw(win);
}

static void open_export(void)
{
	open_saveas();
	exporting = 1;
	char nm[300];
	cp(nm, sizeof nm, file_path[0] ? base_of(file_path) : "Untitled.vxd");
	char *dot = strrchr(nm, '.');
	if (dot && dot != nm) *dot = 0;
	snprintf(name_buf, sizeof name_buf, "%.200s.docx", nm);
	cp(modal_title, sizeof modal_title, "Export to Word (.docx)");
}

static int valid_name(const char *n)
{
	size_t l = strlen(n);
	return l && l < 200 && !strchr(n, '/') && strcmp(n, ".") && strcmp(n, "..") && !has_ctrl(n);
}

static void saveas_ok(void)
{
	if (!valid_name(name_buf)) { snprintf(modal_text, sizeof modal_text, "That name cannot be used: it is empty, has a slash in it or has odd characters."); return; }
	char name[300];
	cp(name, sizeof name, name_buf);
	if (exporting) { if (!ext_is(name, ".docx")) snprintf(name + strlen(name), sizeof name - strlen(name), ".docx"); }
	else if (!ext_is(name, ".vxd") && !ext_is(name, ".txt")) snprintf(name + strlen(name), sizeof name - strlen(name), ".vxd");
	char path[PATH_MAX + 300];
	snprintf(path, sizeof path, "%s/%s", folders[folder_sel], name);
	if (strlen(path) >= PATH_MAX - 1) { snprintf(modal_text, sizeof modal_text, "That name is too long."); return; }
	struct stat st;
	if (stat(folders[folder_sel], &st) || !S_ISDIR(st.st_mode)) { snprintf(modal_text, sizeof modal_text, "That folder is not there."); return; }
	overwrite_ok = 0;
	modal = M_NONE;
	if (ui.focus >= 0) vui_focus(&ui, -1);
	finish_target(path);
}

static void cmd_save(int as)
{
	if (as || !file_path[0]) { open_saveas(); return; }
	overwrite_ok = 1;
	finish_target(file_path);
}

/* ---- starting other windows -------------------------------------------------------------------------------------------- */

static int launch_fd = -1;
static char launch_buf[300];
static size_t launch_len;

static void launch_cb(struct vwin *w, int fd, void *ud)
{
	(void)w; (void)ud;
	char tmp[200];
	ssize_t n = read(fd, tmp, sizeof tmp);
	if (n > 0) {
		for (ssize_t i = 0; i < n && launch_len < sizeof launch_buf - 1; i++) launch_buf[launch_len++] = tmp[i];
		char *nl = memchr(launch_buf, '\n', launch_len);
		if (!nl) return;
		*nl = 0;
	} else if (n < 0 && (errno == EINTR || errno == EAGAIN)) return;
	else launch_buf[launch_len] = 0;
	vwin_unwatch_fd(win, fd);
	close(fd);
	launch_fd = -1;
	if (strncmp(launch_buf, "ok", 2)) show_message("Cannot start the app", "%s", !strncmp(launch_buf, "error ", 6) ? launch_buf + 6 : "The app did not start.");
}

/* Start an app through process 1 (/run/vinit/apps), with a file for it to open (NULL: none). */
static void launch_with(const char *id, const char *file)
{
	if (launch_fd >= 0) { vwin_unwatch_fd(win, launch_fd); close(launch_fd); launch_fd = -1; }
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0) { show_message("Cannot start the app", "%s", strerror(errno)); return; }
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	snprintf(a.sun_path, sizeof a.sun_path, "%s/run/vinit/apps", root);
	char req[PATH_MAX + 100];
	int rl = file ? snprintf(req, sizeof req, "launch %s %s\n", id, file) : snprintf(req, sizeof req, "launch %s\n", id);
	if (rl < 0 || (size_t)rl >= sizeof req) { close(fd); show_message("Cannot start the app", "The file's name is too long."); return; }
	if (connect(fd, (struct sockaddr *)&a, sizeof a) || write(fd, req, (size_t)rl) != rl) {
		show_message("Cannot start the app", "The app launcher does not answer (%s).", strerror(errno));
		close(fd);
		return;
	}
	launch_fd = fd;
	launch_len = 0;
	vwin_watch_fd(win, fd, launch_cb, NULL);
}

static void launch_app(const char *id) { launch_with(id, NULL); }

/* ---- Open: the Files app picks the document (maintainer, 2026-11-23) ------------------------------------------------------------
   "When i click open files loads up and when i press a document to open it opens but the files app and the blank document
   remain, they should be closed unless the ducucument has writing on it then only files closes"; and the Files window opened
   for this shows only folders and documents Writer can open ("Show only documents").
   Open makes a socket /run/vwriter/open-PID (once; the folder only root can enter) and starts Files with that socket as the
   file to open: Files then lists only folders, .vxd and .txt files, and when a document is opened there it sends
   "open PATH" here and closes. This window opens the document itself if it is still an empty, unsaved one (it is replaced, so
   no blank window is left); otherwise the document gets a new Writer window. Only root (Files runs as root) may talk to it. */
static int open_lfd = -1, picture_lfd = -1;
static char picture_sock[sizeof ((struct sockaddr_un *)0)->sun_path];
static char open_sock[sizeof ((struct sockaddr_un *)0)->sun_path];   /* (the longest a socket's path can be) */

static void open_conn(struct vwin *w, int fd, void *ud);

static int open_socket(int picture)
{
	int *listener = picture ? &picture_lfd : &open_lfd;
	char *name = picture ? picture_sock : open_sock;
	if (*listener >= 0) return 0;
	char dir[PATH_MAX];
	snprintf(dir, sizeof dir, "%s/run/vwriter", root);
	if (mkdir(dir, 0700) && errno != EEXIST) return -1;
	struct stat st;
	if (lstat(dir, &st) || !S_ISDIR(st.st_mode) || st.st_uid != getuid()) return -1;
	int n = snprintf(name, sizeof open_sock, "%s/%s-%d", dir, picture ? "picture" : "open", (int)getpid());
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	if (n < 0 || (size_t)n >= sizeof a.sun_path) { name[0] = 0; return -1; }
	memcpy(a.sun_path,name,(size_t)n+1);
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	if (fd < 0) return -1;
	unlink(name);
	if (bind(fd,(struct sockaddr *)&a,sizeof a) || listen(fd,4)) { close(fd); unlink(name); return -1; }
	*listener = fd;
	vwin_watch_fd(win, fd, open_conn, NULL);
	return 0;
}

static void open_socket_gone(void)
{
	if (picture_lfd >= 0) { close(picture_lfd); unlink(picture_sock); }
	if (open_lfd < 0) return;
	close(open_lfd);
	open_lfd = -1;
	if (open_sock[0]) unlink(open_sock);
}

/* A document with no writing on it (only spaces and empty lines, if anything) that was never saved or opened: what Open
   replaces. */
static int doc_blank(void)
{
	if (file_path[0] || wd_has_format(doc)) return 0;
	for (size_t i = 0; i < doc->len; i++) if (!isspace((unsigned char)doc->buf[i])) return 0;
	return 1;
}

static int drop_file(struct vwin *w, const char *path)
{
	int empty = modal == M_NONE && !doc->modified && doc->len == 1 && doc_blank();
	if (!path) return empty;
	if (!empty) launch_with("writer", path);
	else if (!open_path(path)) { update_title(); vwin_redraw(w); }
	return 0;
}

static void open_conn(struct vwin *w, int lfd, void *ud)
{
	(void)w; (void)ud;
	int c = accept4(lfd, NULL, NULL, SOCK_CLOEXEC);
	if (c < 0) return;
	struct ucred cr;
	socklen_t cl = sizeof cr;
	char line[PATH_MAX + 16];
	size_t n = 0;
	if (getsockopt(c, SOL_SOCKET, SO_PEERCRED, &cr, &cl) || cr.uid != getuid()) { close(c); return; }
	struct pollfd p = { c, POLLIN, 0 };
	while (n < sizeof line - 1 && poll(&p, 1, 1000) > 0) {     /* Files writes its line at once */
		ssize_t r = read(c, line + n, sizeof line - 1 - n);
		if (r <= 0) break;
		n += (size_t)r;
		if (memchr(line, '\n', n)) break;
	}
	line[n] = 0;
	char *nl = strchr(line, '\n');
	if (!nl || strncmp(line, "open /", 6)) { close(c); return; }
	*nl = 0;
	const char *path = line + 5;
	if (lfd == picture_lfd) {
		(void)!write(c,"ok\n",3);
		close(c);
		if (modal == M_NONE) insert_picture(path);
		else say("Close the dialog before inserting a picture.");
		return;
	}
	if (dbg) fprintf(stderr, "vwriter: Files picked %s (%s)\n", path, doc_blank() ? "opened here" : "a new window");
	if (doc_blank()) {
		if (open_path(path) == 0) { update_title(); vwin_redraw(win); }
	} else launch_with("writer", path);
	(void)!write(c, "ok\n", 3);
	close(c);
}

static void cmd_open(void)
{
	if (open_socket(0)) { if (dbg) fprintf(stderr, "vwriter: no socket for Open (%s)\n", strerror(errno)); launch_app("files"); return; }
	launch_with("files", open_sock);
}

/* ---- the toolbar ------------------------------------------------------------------------------------------------------- */

#define BTN 34

enum { P_NONE, P_COLOUR, P_SPACE, P_MENU };   /* P_MENU: the ☰ menu (Save as, Export; maintainer, 2026-11-24) */
static int popup;
static struct vui_rect pop_anchor;

/* A toolbar button: always a widget (so the widget numbers do not change), drawn without the pointer if it is off. */
static int tool_btn(struct vui_rect r, int active, int enabled)
{
	int smx = ui.mx, smy = ui.my;
	if (!enabled) ui.mx = ui.my = -1;
	int c = vui_row(&ui, r, active, (float)R_(8));
	ui.mx = smx; ui.my = smy;
	return enabled ? c : 0;
}

static void draw_bars(struct vk_canvas *c, int x, int y, int w, int h, int kind)
{
	/* four lines of text: kind 0 left, 1 centre, 2 right, 3 justified */
	static const int lens[4] = { 100, 70, 100, 55 };
	int th = (3 * win->scale + 1) / 2, gap = (h - 4 * th) / 3;
	for (int i = 0; i < 4; i++) {
		int l = w * lens[i] / 100;
		if (kind == 3) l = i == 3 ? w * 60 / 100 : w;
		int lx = kind == 1 ? x + (w - l) / 2 : kind == 2 ? x + w - l : x;
		vk_rrect(c, (float)lx, (float)(y + i * (th + gap)), (float)l, (float)th, 0, C_TEXT);
	}
}

static void jump_heading(int direction)
{
	int p = wd_para_of(doc, caret);
	for (p += direction; p >= 0 && p < doc->npara; p += direction) {
		if (!doc->para[p].head) continue;
		set_caret((size_t)doc->para[p].start, 0, 0);
		want_x = -1;
		ensure_visible();
		return;
	}
	say(direction > 0 ? "No later heading." : "No earlier heading.");
}

static void cut_selection(void)
{
	if (has_sel()) { copy_sel(); checkpoint(0); delete_selection(); touch(); ensure_visible(); }
}

static void history_step(int redo)
{
	size_t c = caret, a = anchor_;
	if (redo ? wd_redo(doc,&c,&a) : wd_undo(doc,&c,&a)) {
		caret = c; anchor_ = a; caret_eol = 0; pend_on = 0; want_x = -1; touch(); ensure_visible();
	}
}

static void toolbar(struct vk_canvas *c, int blocked)
{
	(void)blocked;
	int s = win->scale, bw = BTN*s;
	static int tab = 1;
	static const char *const tabs[] = { "File", "Home", "Insert", "Layout", "Review" };
	int action = rb_header(&ui,"Writer",base_of(file_path),doc->modified,doc->nundo,doc->nredo,tabs,5,&tab,"Word (.docx)");
	switch (action) {
	case RB_SAVE: cmd_save(0); break;
	case RB_UNDO: case RB_REDO: history_step(action == RB_REDO); break;
	case RB_NEW: launch_app("writer"); break;
	case RB_OPEN: cmd_open(); break;
	case RB_AS: cmd_save(1); break;
	case RB_EXPORT: open_export(); break;
	}
	struct vui_rect menu = R(c->w-44*s,7*s,bw,bw);
	if (vui_kebab(&ui,menu,popup == P_MENU)) { popup = popup == P_MENU ? P_NONE : P_MENU; pop_anchor = menu; }
	if (!tab) return;
	struct info in = look();
	int head = in.head != 0;
	int wide = c->w >= 970*s;
	if (tab == 2) {
		int p = wd_para_of(doc,caret);
		int in_table = doc->para[p].cols;
		rb_group(&ui,0,124,"Pages");
		if (rb_cmd(&ui,8,-1,108,VK_ICON_TEXT,"Page break",0,!in_table)) page_break();
		rb_group(&ui,124,310,"Tables");
		if (rb_cmd(&ui,134,-1,86,VK_ICON_SHEET,"2 × 2",0,!in_table)) insert_table(2,2);
		if (rb_cmd(&ui,222,-1,86,VK_ICON_SHEET,"3 × 3",0,!in_table)) insert_table(3,3);
		if (rb_cmd(&ui,310,0,118,VK_ICON_PLUS,"Add row",0,in_table)) insert_table(1,in_table);
		if (rb_cmd(&ui,310,1,118,VK_ICON_TRASH,"Delete row",0,in_table)) {
			int first = p-doc->para[p].cell;
			size_t pos = doc->para[first].start;
			int next = first+in_table;
			checkpoint(0);
			wd_delete(doc,pos,next < doc->npara ? (size_t)doc->para[next].start : doc->len-1);
			set_caret(pos,0,0);
			ensure_visible();
		}
		rb_group(&ui,434,134,"Illustrations");
		if (rb_cmd(&ui,444,-1,114,VK_ICON_IMAGE,"Picture",0,1)) {
			if (open_socket(1)) say("Cannot start the picture picker.");
			else launch_with("files",picture_sock);
		}
		return;
	}
	if (tab == 4) {
		rb_group(&ui,0,240,"Editing");
		if (rb_cmd(&ui,10,-1,68,VK_ICON_SEARCH,"Find",0,1)) find_open(FIND_TEXT);
		if (rb_cmd(&ui,80,-1,76,VK_ICON_RENAME,"Replace",0,1)) find_open(FIND_REPLACE);
		if (rb_cmd(&ui,158,-1,74,VK_ICON_TEXT,"Select all",0,1)) select_all();
		rb_group(&ui,240,224,"Search results");
		if (rb_cmd(&ui,250,-1,96,VK_ICON_UP,"Previous",0,*find_text)) find_step(1,0);
		if (rb_cmd(&ui,350,-1,96,VK_ICON_DOWNLOAD,"Next",0,*find_text)) find_step(0,0);
		rb_group(&ui,464,136,"Headings");
		if (rb_cmd(&ui,474,0,116,VK_ICON_UP,"Previous",0,1)) jump_heading(-1);
		if (rb_cmd(&ui,474,1,116,VK_ICON_DOWNLOAD,"Next",0,1)) jump_heading(1);
		return;
	}
	int left = tab == 1 && wide ? 158 : 0;
	if (left) {
		rb_group(&ui,0,left,"Clipboard");
		if (rb_cmd(&ui,6,-1,64,VK_ICON_PASTE,"Paste",0,1)) paste();
		if (rb_cmd(&ui,72,0,80,VK_ICON_CUT,"Cut",0,has_sel())) cut_selection();
		if (rb_cmd(&ui,72,1,80,VK_ICON_COPY,"Copy",0,has_sel())) copy_sel();
	}
	if (tab == 1) {
		rb_group(&ui,left,182,"Font");
		/* B I U */
		{
			int x = (left+10)*s, y = 123*s;
			static const int fl[3] = { WD_BOLD, WD_ITALIC, WD_UNDER };
			static const char *const lab[3] = { "B", "I", "U" };
			for (int i = 0; i < 3; i++) {
				struct vui_rect r = R(x, y, bw, bw);
				int en = !(head && i == 0);
				if (tool_btn(r, (in.flags & fl[i]) != 0, en)) toggle_flag(fl[i]);
				int st = i == 0 ? VK_SEMIBOLD : i == 1 ? VK_ITALIC : VK_REGULAR;
				int px = 16 * s, tw = vk_text_width(ui.font, st, px, lab[i]);
				vk_text(c, ui.font, st, px, r.x + (r.w - tw) / 2, r.y, r.h, lab[i], en ? C_TEXT : C_OFF, tw + 4);
				if (i == 2) vk_rrect(c, (float)(r.x + (r.w - tw) / 2), (float)(r.y + r.h / 2 + 9 * s), (float)tw, (float)s * 3 / 2, 0, C_TEXT);
				x += bw + 4 * s;
			}
		}
		/* size */
		{
			int x = (left+10)*s, y = 86*s, en = !head;
			struct vui_rect rm = R(x, y, bw, bw), rp = R(x + bw + 4 * s + 46 * s + 4 * s, y, bw, bw);
			if (tool_btn(rm, 0, en)) step_size(-1);
			vk_rrect(c, (float)(rm.x + 10 * s), (float)(rm.y + bw / 2 - s), (float)(14 * s), (float)(2 * s), (float)s, en ? C_TEXT : C_OFF);
			if (tool_btn(rp, 0, en)) step_size(1);
			vk_rrect(c, (float)(rp.x + 10 * s), (float)(rp.y + bw / 2 - s), (float)(14 * s), (float)(2 * s), (float)s, en ? C_TEXT : C_OFF);
			vk_rrect(c, (float)(rp.x + bw / 2 - s), (float)(rp.y + 10 * s), (float)(2 * s), (float)(14 * s), (float)s, en ? C_TEXT : C_OFF);
			char lab[16];
			if (head) snprintf(lab, sizeof lab, "%d", head_pt[in.head - 1]);
			else if (in.size > 0) snprintf(lab, sizeof lab, "%d", in.size);
			else snprintf(lab, sizeof lab, "-");
			int px = 15 * s, tw = vk_text_width(ui.font, VK_REGULAR, px, lab);
			vk_rrect_border(c, (float)(x + bw + 4 * s), (float)y, (float)(46 * s), (float)bw, (float)(8 * s), 1, C_FIELD, C_BORDER);
			vk_text(c, ui.font, VK_REGULAR, px, x + bw + 4 * s + (46 * s - tw) / 2, y, bw, lab, en ? C_TEXT : C_OFF, 46 * s);
		}
		/* colour */
		{
			struct vui_rect r = R((left+130)*s, 123*s, 40 * s, bw);
			if (tool_btn(r, popup == P_COLOUR, 1)) { popup = popup == P_COLOUR ? P_NONE : P_COLOUR; pop_anchor = r; }
			int px = 16 * s, tw = vk_text_width(ui.font, VK_SEMIBOLD, px, "A");
			vk_text(c, ui.font, VK_SEMIBOLD, px, r.x + (r.w - tw) / 2, r.y - 2 * s, r.h, "A", C_TEXT, tw + 4);
			int cc = in.col >= 0 && in.col < WD_NCOLOURS ? in.col : 0;
			vk_rrect(c, (float)(r.x + 9 * s), (float)(r.y + r.h - 11 * s), (float)(r.w - 18 * s), (float)(4 * s), (float)(2 * s), in.col == -1 ? C_OFF : VK_RGB(pal[cc] == 0x1b1d22 ? LOOK_TEXT : pal[cc]));
		}
	}
	int para = tab == 1 ? left+182 : 0;
	rb_group(&ui,para,170,"Paragraph");
	/* alignment */
	{
		int x = (para+10)*s, y = 86*s;
		for (int i = 0; i < 4; i++) {
			struct vui_rect r = R(x, y, bw, bw);
			if (tool_btn(r, in.align == i, 1)) para_set(WP_ALIGN, i);
			draw_bars(c, r.x + 9 * s, r.y + 9 * s, bw - 18 * s, bw - 18 * s, i);
			x += bw + 4 * s;
		}
	}
	/* line spacing */
	{
		struct vui_rect r = R((para+96)*s, 123*s, 56 * s, bw);
		if (tool_btn(r, popup == P_SPACE, 1)) { popup = popup == P_SPACE ? P_NONE : P_SPACE; pop_anchor = r; }
		char lab[16];
		snprintf(lab, sizeof lab, "%d.%02d", in.spacing / 100, in.spacing % 100);
		if (in.spacing % 100 == 0) snprintf(lab, sizeof lab, "%d.0", in.spacing / 100);
		else if (in.spacing % 10 == 0) snprintf(lab, sizeof lab, "%d.%d", in.spacing / 100, in.spacing % 100 / 10);
		int px = 14 * s, tw = vk_text_width(ui.font, VK_REGULAR, px, lab);
		vk_text(c, ui.font, VK_REGULAR, px, r.x + 8 * s, r.y, r.h, lab, C_TEXT, tw + 4);
		float cx = (float)(r.x + r.w - 12 * s), cy = (float)(r.y + bw / 2);
		vk_line(c, cx - 4 * s, cy - s, cx, cy + 3 * s, (float)(3 * s) / 2, C_TEXT2);
		vk_line(c, cx, cy + 3 * s, cx + 4 * s, cy - s, (float)(3 * s) / 2, C_TEXT2);
	}
	/* lists */
	{
		int x = (para+10)*s, y = 123*s;
		for (int i = 0; i < 2; i++) {
			struct vui_rect r = R(x, y, bw, bw);
			if (tool_btn(r, in.list == (i ? WL_NUMBER : WL_BULLET), 1)) toggle_list(i ? WL_NUMBER : WL_BULLET);
			int th = (3 * s + 1) / 2;
			for (int k = 0; k < 3; k++) {
				int ly = r.y + 9 * s + k * 7 * s;
				if (i == 0) vk_circle(c, (float)(r.x + 10 * s), (float)ly + (float)th / 2, (float)(2 * s), C_TEXT);
				else {
					char d[2] = { (char)('1' + k), 0 };
					vk_text(c, ui.font, VK_REGULAR, 8 * s, r.x + 7 * s, ly - 3 * s, 8 * s, d, C_TEXT, 8 * s);
				}
				vk_rrect(c, (float)(r.x + 16 * s), (float)ly, (float)(10 * s), (float)th, 0, C_TEXT);
			}
			x += bw + 4 * s;
		}
	}
	int styles = para+170;
	int cols = c->w/s >= styles+(tab == 3 ? 590 : 410) ? 4 : 2;
	int sw = cols == 4 ? 98 : 106;
	rb_group(&ui,styles,sw*cols+16,"Styles");
	static const char *const names[] = { "Normal", "Heading 1", "Heading 2", "Heading 3" };
	for (int i=0; i<4; i++) {
		struct vui_rect r = rb_rect(&ui,styles+8+(i%cols)*sw,86+(i/cols)*37,sw-4,cols == 4 ? 71 : 34);
		if (vui_row(&ui,r,in.head == i,6*s)) para_set(WP_HEAD,i);
		rb_label(&ui,r,names[i],i ? 19-2*i : 14,i ? VK_SEMIBOLD : VK_REGULAR,in.head == i ? C_LIGHT : C_TEXT);
	}
	int end = styles+sw*cols+16;
	if (tab == 3) {
		static const int spacing[] = {100,115,150,200};
		static const char *const labels[] = {"Single","1.15","1.5","Double"};
		rb_group(&ui,end,178,"Line spacing");
		for (int i=0; i<4; i++)
			if (rb_cmd(&ui,end+8+(i/2)*80,i%2,78,VK_ICON_NONE,labels[i],in.spacing==spacing[i],1))
				para_set(WP_SPACING,spacing[i]);
	} else if (c->w/s >= end+114) {
		rb_group(&ui,end,114,"Editing");
		if (rb_cmd(&ui,end+6,0,102,VK_ICON_SEARCH,"Find",0,1)) find_open(FIND_TEXT);
		if (rb_cmd(&ui,end+6,1,102,VK_ICON_RENAME,"Replace",0,1)) find_open(FIND_REPLACE);
	}
}

/* ---- drawing the document ---------------------------------------------------------------------------------------------- */

static void marker_label(int pi, char *out, size_t n)
{
	if (doc->para[pi].list == WL_BULLET) { cp(out, n, "\xe2\x80\xa2"); return; }
	int k = 1;
	for (int i = pi - 1; i >= 0 && doc->para[i].list == WL_NUMBER; i--) k++;
	snprintf(out, n, "%d.", k);
}

static void draw_doc(struct vk_canvas *c, int focused)
{
	relayout();
	int s = win->scale;
	struct vui_rect dr = R(0, G.dr_y, c->w, G.dr_h);
	int m = max_scroll();
	if (scroll_y > m) scroll_y = m;
	if (scroll_y < 0) scroll_y = 0;
	int oy = content_origin_y(), top = dr.y, bot = dr.y + dr.h;
	for (int i=scroll_y/page_pitch(); i<pages; i++) {
		int y = oy-R_(MARGIN)+i*page_pitch();
		if (y >= bot) break;
		vk_rrect(c,G.paper_x,y,G.paper_w,R_(PAGE_H),0,C_PAPER);
	}
	int p0, l0;
	line_at_y(top - oy, 0, &p0, &l0);
	size_t lo = sel_lo(), hi = sel_hi();
	for (int pi = p0; pi < nlay; pi++) {
		struct playout *L = &lay[pi];
		int py = oy + ytop[pi];
		if (py > bot) break;
		const struct wd_para *para = doc->para+pi;
		if (para->cols) {
			int x = G.text_x + lay_w*para->cell/para->cols;
			int right = G.text_x + lay_w*(para->cell+1)/para->cols;
			uint32_t rule = VK_RGB(dark ? 0x566477 : 0x9eacbf);
			for (int start = ytop[pi]; start < ytop[pi]+L->row_h; start = (start/page_pitch()+1)*page_pitch()) {
				int end = start-start%page_pitch()+R_(BODY_H);
				if (end > ytop[pi]+L->row_h) end = ytop[pi]+L->row_h;
				if (end <= start || oy+end < top) continue;
				if (oy+start >= bot) break;
				vk_rrect(c,x,oy+start,right-x,s,0,rule);
				vk_rrect(c,x,oy+end-s,right-x,s,0,rule);
				vk_rrect(c,x,oy+start,s,end-start,0,rule);
				if (para->cell+1 == para->cols) vk_rrect(c,right-s,oy+start,s,end-start,0,rule);
			}
		}
		size_t ps = (size_t)doc->para[pi].start;
		for (int li = 0; li < L->nlines; li++) {
			struct lline *ln = &L->lines[li];
			int ly = py + ln->y;
			if (ly + ln->h < top) continue;
			if (ly > bot) break;
			int baseline = ly + ln->asc;
			/* the selection */
			if (hi > lo) {
				size_t a = ps + (size_t)ln->s, b = ps + (size_t)ln->e;
				int last = li == L->nlines - 1;
				if (lo < b + (last ? 1 : 0) && hi > a) {
					size_t sa = lo > a ? lo : a, sb = hi < b ? hi : b;
					int x0 = G.text_x + x_in_line(pi, li, (int)(sa - ps)), x1 = G.text_x + x_in_line(pi, li, (int)(sb - ps));
					if (last && hi > b) x1 += 6 * s;                            /* the paragraph's mark is selected too */
					if (!last && hi >= b && lo < b) x1 = G.text_x + x_in_line(pi, li, ln->e);
					if (x1 > x0) {
						int y0 = ly < top ? top : ly, y1 = ly + ln->h > bot ? bot : ly + ln->h;
						vk_rrect(c, (float)x0, (float)y0, (float)(x1 - x0), (float)(y1 - y0), 0, VK_RGBA(C_ACCENT, 0x80));
					}
				}
			}
			/* the letters */
			for (int k = ln->p0; k < ln->p1; k++) {
				struct piece *pc = &L->pieces[k];
				int x = G.text_x + pc->x;
				uint32_t col = ink(pc->k.col);
				if (pc->kind == PK_IMAGE) {
					draw_picture(c,pc->k.image,x,baseline-pc->k.height,pc->w,pc->k.height);
					if (lo <= ps+pc->s && hi >= ps+pc->e)
						vk_rrect(c,x,baseline-pc->k.height,pc->w,pc->k.height,0,VK_RGBA(C_ACCENT,0x66));
				} else if (pc->kind == PK_WORD) {
					char b[TOK_MAX + 8];
					int n = pc->e - pc->s;
					if (n > TOK_MAX) n = TOK_MAX;
					memcpy(b, doc->buf + ps + (size_t)pc->s, (size_t)n);
					b[n] = 0;
					vk_text_at(c, ui.font, pc->k.fstyle, pc->k.px, x, baseline, b, col, 0, top, c->w, dr.h);
				}
				if (pc->k.under && pc->kind != PK_TAB) {
					int th = pc->k.px / 16 > 1 ? pc->k.px / 16 : 1, uy = baseline + pc->k.px / 9 + 1;
					if (uy >= top && uy + th <= bot) vk_rrect(c, (float)x, (float)uy, (float)pc->w, (float)th, 0, col);
				}
			}
			/* the bullet or the number */
			if (li == 0 && doc->para[pi].list) {
				char lab[24];
				marker_label(pi, lab, sizeof lab);
				struct skey mk = L->npieces ? L->pieces[0].k : skey_of(&doc->para[pi], doc->sty[wd_para_end(doc, pi)]);
				mk.fstyle &= ~VK_SEMIBOLD;
				int tw = vk_text_width(ui.font, mk.fstyle, mk.px, lab);
				vk_text_at(c, ui.font, mk.fstyle, mk.px, G.text_x + L->indent - 8 * s - tw, baseline, lab, ink(mk.col), 0, top, c->w, dr.h);
			}
		}
	}
	clear_previews(0);
	/* the caret */
	if (focused && !has_sel() && modal == M_NONE) {
		int x, y, h;
		caret_point(caret, caret_eol, &x, &y, &h);
		if (y + h > top && y < bot) {
			int y0 = y < top ? top : y, y1 = y + h > bot ? bot : y + h;
			if (vui_caret_on(blink0))
				vk_rrect(c, (float)x, (float)y0, (float)(s + s / 2 + 1), (float)(y1 - y0), 0, VK_RGB(dark ? 0xeef0f4 : 0x111318));
			vwin_redraw_rows_at(win, vui_caret_next(blink0), y0, y1);   /* its next blink: only these rows (review 2026-12-06) */
		}
	}
	/* a thin scroll bar */
	if (m > 0) {
		int th = (int)((long long)dr.h * dr.h / content_h());
		if (th < 30 * s) th = 30 * s;
		int ty = dr.y + (int)((long long)scroll_y * (dr.h - th) / m);
		vk_rrect(c, (float)(c->w - 8 * s), (float)ty, (float)(4 * s), (float)th, (float)(2 * s), VK_RGBA(LOOK_MUTED, 0x80));
	}
}

static size_t wc_cache; static unsigned wc_ver = ~0u;

static void status_bar(struct vk_canvas *c)
{
	int s = win->scale, y = c->h - G.status_h;
	vk_rrect(c, 0, (float)y, (float)c->w, (float)G.status_h, 0, C_PANEL);
	vk_rrect(c, 0, (float)y, (float)c->w, 1, 0, C_LINE);
	char left[PATH_MAX + 64];
	if (status[0]) snprintf(left, sizeof left, "%s", status);
	else snprintf(left, sizeof left, "%s%s", file_path[0] ? base_of(file_path) : "Not saved yet", doc->modified ? "  -  unsaved changes" : "");
	vui_text(&ui, 16 * s, y, G.status_h, left, 13 * s, status[0] ? C_LIGHT : C_TEXT2, VK_REGULAR, c->w / 2);
	if (wc_ver != doc->version) { wc_cache = wd_words(doc); wc_ver = doc->version; }
	char right[64];
	/* A visible insertion point wins over the centre of the viewport. */
	int current = 1 + (scroll_y + G.dr_h/2)/page_pitch();
	if (lay_ver == doc->version) {
		int cx, cy, ch;
		caret_point(caret,caret_eol,&cx,&cy,&ch);
		if (cy < y && cy+ch > G.dr_y) current = 1 + (cy-content_origin_y())/page_pitch();
	}
	if (current > pages) current = pages;
	snprintf(right, sizeof right, "Page %d of %d     %zu word%s", current, pages, wc_cache, wc_cache == 1 ? "" : "s");
	int tw = vk_text_width(ui.font, VK_REGULAR, 13 * s, right);
	vui_text(&ui, c->w - 16 * s - tw, y, G.status_h, right, 13 * s, C_TEXT2, VK_REGULAR, tw + 4);
}

/* ---- popups and dialogs ------------------------------------------------------------------------------------------------ */

/* The size of the open popup (not the colours'), in pixels. */
static void pop_size(int *pw, int *ph, int *n)
{
	int s = win->scale;
	*n = popup == P_MENU ? 5 : 4;
	*pw = (popup == P_SPACE ? 90 : popup == P_MENU ? 220 : 170) * s;
	*ph = *n * 36 * s + 8 * s;
}

static void draw_popup(struct vk_canvas *c)
{
	if (popup == P_NONE) return;
	int s = win->scale;
	struct info in = look();
	struct vui_rect pa = pop_anchor;
	if (popup == P_COLOUR) {
		int sw = 30 * s, pw = 4 * sw + 5 * 6 * s, ph = 2 * sw + 3 * 6 * s;
		int px = pa.x, py = pa.y + pa.h + 4 * s;
		if (px + pw > c->w - 6 * s) px = c->w - pw - 6 * s;
		vk_rrect_border(c, (float)px, (float)py, (float)pw, (float)ph, (float)(10 * s), 1, C_TILE, C_BORDER);
		int pick = -1;
		for (int i = 0; i < WD_NCOLOURS; i++) {
			struct vui_rect r = R(px + 6 * s + (i % 4) * (sw + 6 * s), py + 6 * s + (i / 4) * (sw + 6 * s), sw, sw);
			if (vui_row(&ui, r, in.col == i, (float)(8 * s))) pick = i;
			vk_rrect(c, (float)(r.x + 5 * s), (float)(r.y + 5 * s), (float)(sw - 10 * s), (float)(sw - 10 * s), (float)(6 * s), VK_RGB(pal[i]));
		}
		if (pick >= 0) { popup = P_NONE; set_colour(pick); }
	} else {
		int n, pw, ph, ih = 36 * s;
		pop_size(&pw, &ph, &n);
		int px = pa.x, py = pa.y + pa.h + 4 * s;
		if (px + pw > c->w - 6 * s) px = c->w - pw - 6 * s;
		vk_rrect_border(c, (float)px, (float)py, (float)pw, (float)ph, (float)(10 * s), 1, C_TILE, C_BORDER);
		int pick = -1;
		for (int i = 0; i < n; i++) {
			struct vui_rect r = R(px + 4 * s, py + 4 * s + i * ih, pw - 8 * s, ih);
			int cur = popup == P_SPACE ? (i == 0 ? 100 : i == 1 ? 115 : i == 2 ? 150 : 200) == in.spacing : 0;
			if (vui_row(&ui, r, cur, (float)(6 * s))) pick = i;
			if (popup == P_MENU) {
				const char *l[] = { "Save as...", "Export to Word (.docx)...", dark ? "Light mode" : "Dark mode",
				                    "Find…   Ctrl+F", "Replace…   Ctrl+H" };
				vui_text(&ui, r.x + 12 * s, r.y, r.h, l[i], 14 * s, C_TEXT, VK_REGULAR, r.w - 16 * s);
			} else {
				static const char *const l[4] = { "1.0", "1.15", "1.5", "2.0" };
				vui_text(&ui, r.x + 12 * s, r.y, r.h, l[i], 14 * s, C_TEXT, VK_REGULAR, r.w - 16 * s);
			}
		}
		if (pick >= 0) {
			int which = popup;
			popup = P_NONE;
			if (which == P_MENU) {
				if (pick == 0) open_saveas();
				else if (pick == 1) open_export();
				else if (pick == 2) theme_toggle();
				else find_open(pick == 3 ? FIND_TEXT : FIND_REPLACE);
			}
			else para_set(WP_SPACING, pick == 0 ? 100 : pick == 1 ? 115 : pick == 2 ? 150 : 200);
		}
	}
}

static void draw_find(struct vk_canvas *c)
{
	if (find_mode == FIND_CLOSED) return;
	int s = win->scale, y = G.tb_h, x = c->w - 264 * s, h = 30 * s;
	vk_rrect(c, 0, (float)y, (float)c->w, (float)(G.dr_y - y), 0, C_PANEL);
	char previous[sizeof find_text];
	memcpy(previous, find_text, sizeof previous);
	find_fid = ui.nid;
	int entered = vui_field(&ui, R(12 * s, y + 5 * s, x - 20 * s, h), find_text, sizeof find_text, 0, "Find text");
	int prev = vui_button(&ui, R(x, y + 5 * s, 60 * s, h), "Previous", 0, *find_text != 0);
	int next = vui_button(&ui, R(x + 64 * s, y + 5 * s, 52 * s, h), "Next", 0, *find_text != 0);
	int match_case = vui_button(&ui, R(x + 120 * s, y + 5 * s, 88 * s, h), "Match case", find_case, 1);
	int close = vui_button(&ui, R(x + 212 * s, y + 5 * s, 40 * s, h), "×", 0, 1);
	if (match_case) find_case = !find_case;
	if (entered < 0 || close) { find_close(); return; }
	if (entered > 0 || prev || next) find_step(prev, 0);
	else if (match_case || strcmp(find_text, previous)) find_step(0, 1);
	if (find_mode != FIND_REPLACE) return;
	replace_fid = ui.nid;
	int replaced = vui_field(&ui, R(12 * s, y + 45 * s, x - 20 * s, h), replace_text, sizeof replace_text, 0, "Replace with");
	int one = vui_button(&ui, R(x, y + 45 * s, 100 * s, h), "Replace", 0, *find_text != 0);
	int all = vui_button(&ui, R(x + 104 * s, y + 45 * s, 104 * s, h), "Replace all", 0, *find_text != 0);
	if (replaced < 0) find_close();
	else if (replaced > 0 || one || all) replace_match(all);
}

/* ---- word wrap for the dialogs' text (as in the Files app) ------------------------------------------------------------- */

struct wline { int off, len; };

static int text_w(const char *s, size_t n, int px)
{
	char b[600];
	if (n > sizeof b - 1) n = sizeof b - 1;
	memcpy(b, s, n);
	b[n] = 0;
	return vk_text_width(ui.font, VK_REGULAR, px, b);
}

static int wrap_text(const char *t, int maxw, int px, struct wline *out, int max)
{
	int n = 0;
	size_t pos = 0, len = strlen(t);
	for (;;) {
		const char *eol = memchr(t + pos, '\n', len - pos);
		size_t pend = eol ? (size_t)(eol - t) : len, start = pos;
		if (pend == start && n < max) out[n++] = (struct wline){ (int)start, 0 };
		while (start < pend && n < max) {
			size_t end = pend;
			if (text_w(t + start, pend - start, px) > maxw) {
				size_t lastsp = 0, fit = start;
				for (size_t i = start + 1; i <= pend; i++) {
					if (text_w(t + start, i - start, px) > maxw) break;
					fit = i;
					if (i == pend || t[i] == ' ') lastsp = i;
				}
				end = lastsp ? lastsp : fit > start ? fit : start + 1;
				while (end > start + 1 && end < pend && ((unsigned char)t[end] & 0xc0) == 0x80) end--;
			}
			out[n++] = (struct wline){ (int)start, (int)(end - start) };
			start = end;
			while (start < pend && t[start] == ' ') start++;
		}
		if (!eol) break;
		pos = pend + 1;
	}
	return n;
}

static void modal_cancel(void)
{
	modal = M_NONE;
	exporting = 0;
	after_quit = 0;
	if (ui.focus >= 0) vui_focus(&ui, -1);
	vwin_redraw(win);
}

static void modal_default(void)
{
	switch (modal) {
	case M_UNSAVED: modal = M_NONE; after_quit = 1; cmd_save(0); break;
	case M_OVERWRITE: modal = M_NONE; overwrite_ok = 1; finish_target(pending_path); break;
	case M_TXTWARN: {
		char np[PATH_MAX];
		cp(np, sizeof np, pending_path);
		char *dot = strrchr(np, '.');
		if (dot && dot > strrchr(np, '/')) *dot = 0;
		if (strlen(np) + 5 < sizeof np) strcat(np, ".vxd");
		modal = M_NONE; overwrite_ok = 0; finish_target(np);
		break; }
	case M_MESSAGE: modal = M_NONE; break;
	default: break;
	}
	vwin_redraw(win);
}

static void draw_modal(struct vk_canvas *c)
{
	if (modal == M_NONE) return;
	int s = win->scale;
	vk_rrect(c, 0, 0, (float)c->w, (float)c->h, 0, VK_RGBA(0x000000, 150));
	int cw = 480 * s;
	if (cw > c->w - 24 * s) cw = c->w - 24 * s;
	struct wline wl[10];
	int lines = modal_text[0] ? wrap_text(modal_text, cw - 48 * s, 14 * s, wl, 10) : 0;
	int ch = 150 * s + (lines ? lines * 22 * s + 6 * s : 0);
	if (modal == M_SAVEAS) ch = 236 * s + lines * 22 * s;
	struct vui_rect cr = R((c->w - cw) / 2, (c->h - ch) / 2, cw, ch);
	vk_rrect_border(c, (float)cr.x, (float)cr.y, (float)cr.w, (float)cr.h, (float)(14 * s), 1, C_TILE, C_BORDER);
	vui_text(&ui, cr.x + 24 * s, cr.y + 18 * s, 28 * s, modal_title, 16 * s, C_TEXT, VK_SEMIBOLD, cr.w - 48 * s);
	int ty = cr.y + 58 * s;
	int bw = 110 * s, bh = 36 * s, by = cr.y + ch - 24 * s - bh, rx = cr.x + cr.w - 24 * s;
	if (modal == M_SAVEAS) {
		name_fid = ui.nid;
		int r = vui_field(&ui, R(cr.x + 24 * s, ty, cr.w - 48 * s, 40 * s), name_buf, sizeof name_buf, 0, "Name");
		if (modal_fresh) {
			modal_fresh = 0;
			const char *dot = strrchr(name_buf, '.');
			ui.anchor = 0;
			ui.cursor = dot && dot != name_buf ? (int)(dot - name_buf) : (int)strlen(name_buf);
			vwin_redraw(win);                 /* the field is drawn already: the next picture shows the name selected */
		}
		vui_text(&ui, cr.x + 24 * s, ty + 48 * s, 22 * s, "Save in", 13 * s, C_TEXT2, VK_REGULAR, cr.w - 48 * s);
		int fw = (cr.w - 48 * s - (nfolders - 1) * 8 * s) / (nfolders ? nfolders : 1);
		for (int i = 0; i < nfolders; i++) {
			struct vui_rect fr = R(cr.x + 24 * s + i * (fw + 8 * s), ty + 74 * s, fw, 36 * s);
			if (vui_row(&ui, fr, i == folder_sel, (float)(8 * s))) folder_sel = i;
			vk_rrect_border(c, (float)fr.x, (float)fr.y, (float)fr.w, (float)fr.h, (float)(8 * s), (float)s, VK_RGBA(0x000000, 0), i == folder_sel ? C_ACCENT : C_BORDER);
			int tw = vk_text_width(ui.font, VK_REGULAR, 14 * s, folder_label[i]);
			if (tw > fr.w - 12 * s) tw = fr.w - 12 * s;
			vui_text(&ui, fr.x + (fr.w - tw) / 2, fr.y, fr.h, folder_label[i], 14 * s, C_TEXT, VK_REGULAR, fr.w - 12 * s);
		}
		int ey = ty + 120 * s;
		for (int i = 0; i < lines; i++) {
			char tmp[500];
			snprintf(tmp, sizeof tmp, "%.*s", wl[i].len, modal_text + wl[i].off);
			vui_text(&ui, cr.x + 24 * s, ey, 22 * s, tmp, 14 * s, C_DANGER, VK_REGULAR, cr.w - 48 * s);
			ey += 22 * s;
		}
		int ok = r == 1;
		if (vui_button(&ui, R(rx - bw, by, bw, bh), exporting ? "Export" : "Save", 1, 1)) ok = 1;
		if (vui_button(&ui, R(rx - 2 * bw - 8 * s, by, bw, bh), "Cancel", 0, 1) || r == -1) modal_cancel();
		else if (ok) saveas_ok();
		return;
	}
	for (int i = 0; i < lines; i++) {
		char tmp[500];
		snprintf(tmp, sizeof tmp, "%.*s", wl[i].len, modal_text + wl[i].off);
		vui_text(&ui, cr.x + 24 * s, ty, 22 * s, tmp, 14 * s, C_TEXT2, VK_REGULAR, cr.w - 48 * s);
		ty += 22 * s;
	}
	int act = 0, cancel = 0;
	if (modal == M_UNSAVED) {
		if (vui_button(&ui, R(rx - bw, by, bw, bh), "Save", 1, 1)) act = 1;
		if (vui_button(&ui, R(rx - 2 * bw - 28 * s, by, bw + 20 * s, bh), "Don't save", 2, 1)) { vwin_quit(win); return; }
		if (vui_button(&ui, R(rx - 3 * bw - 36 * s, by, bw, bh), "Cancel", 0, 1)) cancel = 1;
	} else if (modal == M_TXTWARN) {
		if (vui_button(&ui, R(rx - bw - 40 * s, by, bw + 40 * s, bh), "Save as .vxd", 1, 1)) act = 1;
		if (vui_button(&ui, R(rx - 2 * bw - 48 * s, by, bw, bh), "Plain text", 0, 1)) {
			txt_ok = 1; modal = M_NONE;
			do_write(pending_path, WF_TXT);
			return;
		}
		if (vui_button(&ui, R(rx - 3 * bw - 56 * s, by, bw, bh), "Cancel", 0, 1)) cancel = 1;
	} else if (modal == M_OVERWRITE) {
		if (vui_button(&ui, R(rx - bw, by, bw, bh), "Replace", 2, 1)) act = 1;
		if (vui_button(&ui, R(rx - 2 * bw - 8 * s, by, bw, bh), "Cancel", 0, 1)) cancel = 1;
	} else if (modal == M_MESSAGE) {
		if (vui_button(&ui, R(rx - bw, by, bw, bh), "OK", 1, 1)) act = 1;
	}
	if (cancel) modal_cancel();
	else if (act) modal_default();
}

/* ---- the window -------------------------------------------------------------------------------------------------------- */


static void draw(struct vwin *w, struct vk_canvas *c)
{
	int finding = find_mode != FIND_CLOSED && (ui.focus == -2 ||
		(ui.focus >= 0 && (ui.focus == find_fid || ui.focus == replace_fid)));
	vui_begin(&ui, c);
	name_fid = -1;
	find_fid = replace_fid = -1;
	relayout();
	vk_fill(c, C_BG);
	int smx = ui.mx, smy = ui.my;
	int blocked = modal != M_NONE || popup != P_NONE;
	if (blocked) ui.mx = ui.my = -1;
	int popup_before = popup;
	draw_doc(c, w->kbd && !finding);
	toolbar(c, blocked);
	if (modal == M_NONE) draw_find(c);
	int opened_now = popup != popup_before;               /* the press that opened it is not "outside" */
	status_bar(c);
	if (blocked) { ui.mx = smx; ui.my = smy; }
	if (modal == M_NONE) {
		int was = popup;
		draw_popup(c);
		if (was != P_NONE && popup == was && ui.press && !opened_now) {                /* a press outside the popup closes it */
			int s = win->scale, pw, ph, px = pop_anchor.x, py = pop_anchor.y + pop_anchor.h + 4 * s;
			if (popup == P_COLOUR) { pw = 4 * 30 * s + 5 * 6 * s; ph = 2 * 30 * s + 3 * 6 * s; }
			else { int n; pop_size(&pw, &ph, &n); }
			if (px + pw > c->w - 6 * s) px = c->w - pw - 6 * s;
			if (!(ui.mx >= px && ui.mx < px + pw && ui.my >= py && ui.my < py + ph)) popup = P_NONE;
		}
	}
	draw_modal(c);
	if (ui.focus >= 0 && ui.focus != name_fid && ui.focus != find_fid && ui.focus != replace_fid) ui.focus = -1;
	update_title();
	vui_end(&ui);
	rearm();
}

static void rearm(void)
{
	long long now = vwin_now_ms(), next = 0;
#define NEXT(t) do { long long t_ = (t); if (t_ && (!next || t_ < next)) next = t_; } while (0)
	NEXT(status_until);
	NEXT(quit_at);
	if (dragging && drag_scroll) NEXT(now + 30);
	/* (the carets' blinks are not here: draw_doc and vui_end ask vwin for a picture of their rows) */
#undef NEXT
	if (next) vwin_wake_at(win, next);
}

static void drag_to(int x, int y)
{
	int bot = G.dr_y + G.dr_h, ty = y;
	if (y < G.dr_y) { drag_scroll = -(R_(8) + (G.dr_y - y) / 3); ty = G.dr_y; }
	else if (y > bot) { drag_scroll = R_(8) + (y - bot) / 3; ty = bot - 1; }
	else drag_scroll = 0;
	int eol;
	size_t off = off_at_point(x, ty, &eol);
	if (off != caret || eol != caret_eol) { caret = off; caret_eol = eol; pend_on = 0; wd_undo_break(doc); }
	touch();
}

static void on_timer(struct vwin *w)
{
	(void)w;
	long long now = vwin_now_ms();
	if (quit_at && now >= quit_at) { vwin_quit(win); return; }
	if (status_until && now >= status_until) { status[0] = 0; status_until = 0; }
	if (dragging && drag_scroll) {
		scroll_y += drag_scroll;
		int m = max_scroll();
		if (scroll_y < 0) scroll_y = 0;
		if (scroll_y > m) scroll_y = m;
		drag_to(last_px, last_py);
	}
	vwin_redraw(win);
	rearm();
}

static int nclicks;
static long long click_ms;
static int click_x, click_y;

static void on_pointer(struct vwin *w, int what, int x, int y, int button)
{
	if (dbg) fprintf(stderr, "pointer %d at %d,%d button %d\n", what, x, y, button);
	vui_pointer(&ui, what, x, y, button);
	if (what == VW_PTR_UP && button == BTN_LEFT) { dragging = 0; drag_scroll = 0; }
	if (modal != M_NONE || popup != P_NONE) { if (what == VW_PTR_DOWN) dragging = 0; return; }
	last_px = x; last_py = y;
	if (button == BTN_LEFT && what == VW_PTR_DOWN && y >= G.dr_y && y < G.dr_y + G.dr_h) {
		int eol;
		size_t off = off_at_point(x, y, &eol);
		long long t = vwin_now_ms();
		if (t - click_ms < 450 && abs(x - click_x) < R_(6) && abs(y - click_y) < R_(6)) nclicks++;
		else nclicks = 1;
		click_ms = t; click_x = x; click_y = y;
		want_x = -1;
		if (w->mods & VW_SHIFT) set_caret(off, 1, eol);
		else if (nclicks == 2) {
			size_t a, b;
			wd_word_at(doc, off, &a, &b);
			anchor_ = a; caret = b; caret_eol = 0; pend_on = 0; wd_undo_break(doc); touch();
		} else if (nclicks >= 3) {
			int pi = wd_para_of(doc, off);
			size_t pe = wd_para_end(doc, pi);
			anchor_ = (size_t)doc->para[pi].start;
			caret = pe + 1 <= doc->len - 1 ? pe + 1 : pe;
			caret_eol = 0; pend_on = 0; wd_undo_break(doc); touch();
		} else set_caret(off, 0, eol);
		dragging = nclicks == 1 || (w->mods & VW_SHIFT);
		return;
	}
	if (what == VW_PTR_MOVE && dragging) drag_to(x, y);
}

static void on_scroll(struct vwin *w, int x, int y, int dy)
{
	(void)w; (void)x; (void)y;
	if (modal != M_NONE) return;
	scroll_y += dy * 2;
	int m = max_scroll();
	if (scroll_y < 0) scroll_y = 0;
	if (scroll_y > m) scroll_y = m;
	vwin_redraw(win);
}

static void on_resized(struct vwin *w) { ui.s = w->scale; }
static void on_focus(struct vwin *w, int has) { (void)w; (void)has; touch(); }

static int on_close(struct vwin *w)
{
	(void)w;
	if (modal != M_NONE) return 0;
	if (!doc->modified) return 1;
	cp(modal_title, sizeof modal_title, "Save your changes?");
	snprintf(modal_text, sizeof modal_text, "%.200s has changes that are not saved. They are lost if you close without saving.", file_path[0] ? base_of(file_path) : "This document");
	modal = M_UNSAVED;
	vwin_redraw(win);
	return 0;
}

static void on_key(struct vwin *w, unsigned code, uint32_t ch, int mods)
{
	(void)w;
	int ctrl = mods & VW_CTRL, shift = mods & VW_SHIFT, alt = mods & VW_ALT;
	if (dbg) fprintf(stderr, "key %u ch %u mods %d modal %d focus %d\n", code, ch, mods, modal, ui.focus);
	if (modal != M_NONE) {
		if (modal == M_SAVEAS) {
			if (code == KEY_ESC && ui.focus < 0) modal_cancel();
			else if ((code == KEY_ENTER || code == KEY_KPENTER) && ui.focus < 0) { saveas_ok(); vwin_redraw(win); }
			else vui_key(&ui, code, ch, mods);
			return;
		}
		if (code == KEY_ESC) { if (modal == M_MESSAGE) modal = M_NONE; else modal_cancel(); }
		else if (code == KEY_ENTER || code == KEY_KPENTER) modal_default();
		vwin_redraw(win);
		return;
	}
	if (popup != P_NONE) { popup = P_NONE; vwin_redraw(win); if (code == KEY_ESC) return; }
	if (ctrl && (mods & VW_ALT) && code >= KEY_1 && code <= KEY_3 && find_mode == FIND_CLOSED) {
		para_set(WP_HEAD,code-KEY_1+1);
		return;
	}
	if (ctrl && (code == KEY_F || code == KEY_H)) { find_open(code == KEY_H ? FIND_REPLACE : FIND_TEXT); return; }
	if (code == KEY_F3) { if (*find_text) find_step(shift, 0); else find_open(FIND_TEXT); return; }
	if (find_mode != FIND_CLOSED) {
		if (code == KEY_ESC) { find_close(); return; }
		if (ui.focus == -2 || (ui.focus >= 0 && (ui.focus == find_fid || ui.focus == replace_fid))) {
			if (code == KEY_TAB && find_mode == FIND_REPLACE) vui_focus(&ui, ui.focus == find_fid ? replace_fid : find_fid);
			else if (code == KEY_ENTER && shift && ui.focus == find_fid) find_step(1, 0);
			else vui_key(&ui, code, ch, mods);
			vwin_redraw(win);
			return;
		}
	}
	relayout();
	if (ctrl) {
		switch (code) {
		case KEY_ENTER: case KEY_KPENTER: page_break(); return;
		case KEY_S: if (shift || doc->modified) cmd_save(shift); return;
		case KEY_N: launch_app("writer"); return;
		case KEY_O: cmd_open(); return;
		case KEY_W: case KEY_Q: if (on_close(win)) vwin_quit(win); return;
		case KEY_Z: case KEY_Y: history_step(code == KEY_Y || shift); return;
		case KEY_A: select_all(); return;
		case KEY_C: copy_sel(); return;
		case KEY_X: cut_selection(); return;
		case KEY_V: paste(); return;
		case KEY_B: toggle_flag(WD_BOLD); return;
		case KEY_I: toggle_flag(WD_ITALIC); return;
		case KEY_U: toggle_flag(WD_UNDER); return;
		case KEY_L: para_set(WP_ALIGN, WA_LEFT); return;
		case KEY_E: para_set(WP_ALIGN, WA_CENTER); return;
		case KEY_R: para_set(WP_ALIGN, WA_RIGHT); return;
		case KEY_J: para_set(WP_ALIGN, WA_JUSTIFY); return;
		case KEY_HOME: set_caret(0, shift, 0); ensure_visible(); return;
		case KEY_END: set_caret(doc->len - 1, shift, 0); ensure_visible(); return;
		case KEY_LEFT: want_x = -1; set_caret(wd_word_prev(doc, caret), shift, 0); ensure_visible(); return;
		case KEY_RIGHT: want_x = -1; set_caret(wd_word_next(doc, caret), shift, 0); ensure_visible(); return;
		case KEY_BACKSPACE: do_backspace(1); return;
		case KEY_DELETE: do_delete(1); return;
		default: return;
		}
	}
	switch (code) {
	case KEY_LEFT:
		want_x = -1;
		if (has_sel() && !shift) set_caret(sel_lo(), 0, 0);
		else set_caret(wd_prev(doc, caret), shift, 0);
		ensure_visible();
		return;
	case KEY_RIGHT:
		want_x = -1;
		if (has_sel() && !shift) set_caret(sel_hi(), 0, 0);
		else set_caret(wd_next(doc, caret), shift, 0);
		ensure_visible();
		return;
	case KEY_UP: move_vertical(-1, shift); return;
	case KEY_DOWN: move_vertical(1, shift); return;
	case KEY_PAGEUP: move_page(-1, shift); return;
	case KEY_PAGEDOWN: move_page(1, shift); return;
	case KEY_HOME: want_x = -1; line_edge(0, shift); return;
	case KEY_END: want_x = -1; line_edge(1, shift); return;
	case KEY_BACKSPACE: do_backspace(0); return;
	case KEY_DELETE: do_delete(0); return;
	case KEY_ENTER: case KEY_KPENTER: do_enter(); return;
	case KEY_TAB: if (!table_step(shift,1)) insert_text("\t", 1, 1); return;
	case KEY_ESC: if (has_sel()) set_caret(caret, 0, caret_eol); return;
	default: break;
	}
	if (ch >= 32 && ch != 127 && !ctrl && !alt) {
		char u[8];
		int n = vk_utf8(ch, u, sizeof u);
		if (n > 0) insert_text(u, (size_t)n, 1);
	}
}

static const struct vwin_ops ops = { .drop = drop_file, .draw = draw, .pointer = on_pointer, .scroll = on_scroll, .key = on_key, .timer = on_timer,
	.resized = on_resized, .focus = on_focus, .close = on_close };

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	if (getenv("VWRITER_ROOT")) root = getenv("VWRITER_ROOT");
	dbg = getenv("VWRITER_DEBUG") != NULL;
	const char *h = getenv("VWRITER_HOME");
	if (!h || !*h) h = getenv("HOME");
	if (!h || !*h) { struct passwd *pw = getpwuid(getuid()); h = pw ? pw->pw_dir : "/root"; }
	char *rh = realpath(h, NULL);
	if (rh) home = rh;
	else vk_set(&home, "%s", h);
	int secs = 0, lw = LOOK_WIDTH(720), lh = 720;
	const char *file = NULL;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--secs") && i + 1 < argc) secs = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--size") && i + 2 < argc) { lw = atoi(argv[++i]); lh = atoi(argv[++i]); }
		else if (argv[i][0] != '-') file = argv[i];
	}
	if (fops_prepare_home(home, APPS_GID)) fprintf(stderr, "vwriter: cannot prepare %s: %s\n", home, strerror(errno));
	doc = wd_new();
	if (!doc) return 1;
	win = vwin_create("Untitled - Writer", "writer", lw, lh, 600, 420, &ops, NULL);
	if (!win) return 1;
	vui_init(&ui, win);
	ui.rows_ok = 1;                    /* a hover or a caret blink redraws only its rows (review 2026-12-06) */
	theme_load();
	blink0 = vwin_now_ms();
	if (file) open_path(file);
	if (secs) quit_at = vwin_now_ms() + secs * 1000L;
	vwin_redraw(win);
	rearm();
	vwin_run(win);
	if (dbg) fprintf(stderr, "vwriter: leaving\n");
	open_socket_gone();
	vwin_destroy(win);
	clear_previews(1);
	wd_free(doc);
	return 0;
}
