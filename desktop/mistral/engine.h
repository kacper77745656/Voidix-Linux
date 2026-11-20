/* Mistral's engine: the part that loads and draws a web page (2026-11-15). The window, the tabs row and the address bar are
 * ours (mistral.c, drawn with vkit like every Voidix app); the page is drawn by WebKit (engine_wpe.c) into a part of our
 * window: a surface of its own under ours (a Wayland subsurface) that gets WebKit's finished pictures as GPU memory
 * (dma-bufs), so the compositor shows them without a copy. engine_fake.c is a stand-in without WebKit for the tests in the
 * workspace (WebKit cannot be built there).
 *
 * All positions and sizes are physical pixels, like everything in vwin.
 */
#ifndef MISTRAL_ENGINE_H
#define MISTRAL_ENGINE_H
#include <stdint.h>
#include "vwin.h"

struct engine;                         /* one page (a tab) */

struct engine_events {
	void (*changed)(void *ud);         /* the address, the title, the progress or back/forward changed */
	/* The page opens a new one (a link to a new window, window.open, a middle click on a link): the app makes a tab with
	   engine_new(..., related = this page) and returns it, and the engine loads it there; NULL: it loads in this page. */
	struct engine *(*open)(void *ud);
	void (*closed)(void *ud);          /* the page closed itself (window.close(), e.g. a sign-in window when it is done) */
};

/* Once, after the window exists: the compositor's parts a page needs. 0, or -1 with the reason printed. `data_dir`: where
   cookies and sign-ins are kept (nothing else is ever written). */
int engine_init(struct vwin *w, const char *data_dir);
void engine_exit(void);

/* related: the page that asked for this one (its `open`), or NULL; a related page shares its process and can talk to its
   opener (sign-in windows need that). */
struct engine *engine_new(const struct engine_events *ev, void *ud, struct engine *related);
void engine_free(struct engine *e);
/* Where the page is in the window; shown or hidden (a tab that is not the current one). */
void engine_place(struct engine *e, int x, int y, int w, int h);
void engine_show(struct engine *e, int on);

void engine_load(struct engine *e, const char *uri);
void engine_back(struct engine *e);
void engine_forward(struct engine *e);
void engine_reload(struct engine *e);
void engine_stop(struct engine *e);
const char *engine_uri(struct engine *e);       /* "" before the first page */
const char *engine_title(struct engine *e);     /* "" if the page has none */
int engine_progress(struct engine *e);          /* 0..100 */
int engine_loading(struct engine *e);
int engine_can_back(struct engine *e);
int engine_can_forward(struct engine *e);

/* What the user does, for the page that has the keys or is under the pointer. x, y: inside the page. */
void engine_pointer(struct engine *e, int what, int x, int y, int button);     /* VW_PTR_... */
void engine_scroll(struct engine *e, int x, int y, int dx, int dy);
void engine_key(struct engine *e, unsigned code, int pressed);
void engine_focus(struct engine *e, int has);      /* the keys go to the page / do not */
void engine_window_active(int active);             /* our window is the active one / is not */
void engine_scale(int scale);
/* What the pages have drawn since the last report (for `pkill -USR1 mistral`): one line on stderr (/run/vapp/mistral.log). */
void engine_report(void);

/* From vwin's raw callbacks (the same for every page). */
void engine_keymap(int fd, uint32_t size);
void engine_mods(uint32_t depressed, uint32_t latched, uint32_t locked, uint32_t group);
void engine_selection(int has_text, int ours);

#endif
