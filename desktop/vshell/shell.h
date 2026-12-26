/* vshell: the desktop shell (milestone 7, step 6): the pills at the bottom, the home menu, the quick panel, the level bar
 * and the notification cards. An unprivileged Wayland client of vcomp; its surfaces are "panels" (voidix-shell-v1).
 * Everything is drawn with vkit. Sizes below are LOGICAL pixels; the drawing code multiplies them by the screen scale.
 *
 * Files: main.c (start, event loop, Wayland input), panel.c (panels and their buffers), data.c (apps, windows, pins, battery,
 * clock, the link to vpower, launching), bar.c (the pills), home.c (home menu), quick.c (quick panel), cards.c (level bar and
 * cards), ctx.c (right-click menus), ask.c (the question before shutting down with unsaved work).
 */
#ifndef VSHELL_SHELL_H
#define VSHELL_SHELL_H
#include <poll.h>
#include <stdint.h>
#include <stddef.h>
#include <wayland-client.h>
#include "voidix-shell-v1-client-protocol.h"
#include "vk.h"
#include "vk_dmg.h"
#include "look.h"

/* The four personalisation colours seed the shell's surfaces and active states. */
struct shcol {
	uint32_t pill, pborder, pedge;     /* the pills or bar, their dividers, their outer edge */
	uint32_t btext, btext2;            /* text and icons on the pills or bar, and the quieter ones (date, dots) */
	uint32_t menu, card, border, edge, quiet, tile, tile_off, field;   /* menus and panels (start menu, quick panel, previews, cards) */
	uint32_t accent, active, light;    /* the accent; selection and hover fill; the focused-app mark */
};
extern struct shcol shcol;
void shell_colours(const struct look *l);
#define C_PILL      shcol.pill
#define C_PBORDER   shcol.pborder      /* the dividers in the pills */
#define C_PEDGE     shcol.pedge        /* the outer edge of the pills or bar */
#define C_BTEXT     shcol.btext
#define C_BTEXT2    shcol.btext2
#define C_CARD      shcol.card         /* previews, cards, the level card */
#define C_BORDER    shcol.border       /* slider tracks, scroll bars */
#define C_EDGE      shcol.edge         /* the outer edge of menus, panels and cards */
#define C_QUIET     shcol.quiet        /* quiet borders, dividers inside menus */
#define C_MENU      shcol.menu         /* home menu, quick panel, right-click menus */
#define C_ACTIVE    shcol.active       /* selection, "active" fill, hover */
#define C_PRESSED   shcol.accent       /* pressed; also the slider */
#define C_ACCENT    shcol.accent
#define C_LIGHT     shcol.light        /* focused-app mark, card icons */
#define C_TEXT      VK_RGB(LOOK_TEXT)
#define C_TEXT2     VK_RGB(LOOK_MUTED)   /* secondary text */
#define C_DISABLED  VK_RGB(LOOK_DISABLED)
#define C_TILE      shcol.tile
#define C_TILE_OFF  shcol.tile_off     /* disabled tile */
#define C_FIELD     shcol.field        /* search field */
#define C_ON_TEXT2  VK_RGB(LOOK_TEXT)   /* status text on a lit tile */

/* The pill's height is the look's size now (Personalisation, 2026-11-22: 40 to 80, the mock-up's 56 by default); everything in
   it grows and shrinks with it (struct barm). The pills float 12 from the screen's edges; the bar lies on the bottom edge. */
#define PILL_MARGIN 12
#define MENU_GAP LOOK_INSET                                                 /* menus sit 13 above the pills (or the bar) */

#define MAX_PINNED 32                  /* (the tables themselves grow as they fill: vk_grow, desktop review 2026-12-06) */
#define MAX_CARDS 32

struct shell;
struct panel;

/* ---- panels (panel.c) -------------------------------------------------------------------------------------------------- */

struct panel_ops {
	void (*draw)(struct panel *p, struct vk_canvas *c);              /* draw everything (the canvas is cleared before) */
	void (*enter)(struct panel *p, int x, int y);                    /* pointer positions in logical pixels of the panel */
	void (*leave)(struct panel *p);
	void (*motion)(struct panel *p, int x, int y);
	void (*button)(struct panel *p, int x, int y, unsigned button, int down);
	void (*axis)(struct panel *p, int x, int y, double value);       /* scrolling: positive = down */
	void (*key)(struct panel *p, unsigned code, int down);           /* while the panel has the keyboard (grab) */
	void (*dismissed)(struct panel *p);                              /* click outside the shell while grabbed */
};

struct pbuf { struct panel *p; struct wl_buffer *buf; uint32_t *pix; int busy; };

struct panel {
	struct shell *sh;
	int layer;
	struct wl_surface *surf;
	struct wl_callback *frame;
	struct voidix_panel *vp;
	int x, y, w, h;                    /* where it is and its size, logical */
	int pend_x, pend_y, pend_animate, pend_move;
	int shown;                         /* show was asked for (and hide not yet) */
	int dirty;
	int bw, bh;                        /* size of the buffer made, physical (0: none; a hidden panel has none) */
	void *map;
	size_t map_size;
	struct pbuf b;
	struct vk_dmg dmg;                 /* what changed since the last picture given (vkit/vk_dmg.c) */
	const struct panel_ops *ops;
	void *data;
	int grabbed;
	int ptr_in;                        /* the pointer is over it */
};

struct panel *panel_new(struct shell *sh, int layer, const struct panel_ops *ops, void *data);
void panel_destroy(struct panel *p);
void panel_resize(struct panel *p, int w, int h);
void panel_move(struct panel *p, int x, int y, int animate);
void panel_damage(struct panel *p);
void panel_next_frame(struct panel *p);
void panel_flush(struct panel *p);                 /* draw and commit now if it is dirty */
void panel_flush_all(struct shell *sh);
void panel_damage_all(struct shell *sh);
void panel_show(struct panel *p, unsigned effect);
void panel_hide(struct panel *p, unsigned effect);
void panel_grab(struct panel *p);
void panel_ungrab(struct panel *p);

/* ---- apps, windows ------------------------------------------------------------------------------------------------------ */

struct app {
	/* (2026-12-06: the four texts are one block of the size they need, id\0name\0command\0icon\0, owned by id; before, 672 bytes
	   of each record were for them, about 100 used) */
	char *id;                          /* the file name without ".app": also what windows report as app_id (at most 63 bytes) */
	char *name;
	char *command;
	char *icon;                        /* a PNG file, or "vk:NAME" for a drawing of vkit's */
	int trusted, network, many;
	int join;                          /* `join = yes`: a second start runs inside the running app (else only one copy) */
	long long starting_until;          /* asked to start and no window yet: more clicks start nothing until then (0: not) */
	int vk_icon;                       /* vkit icon, VK_ICON_NONE if it is a file */
	struct vk_image *img;              /* the PNG at img_px (loaded when first drawn) */
	int img_px, img_tried;
};

struct win {
	int used;
	uint32_t id;
	char *app_id;                      /* (vk_set texts of the size they need, 2026-12-06; vk_nothing in a free place. Cut as */
	char *title;                       /* before: app_id at 127 bytes, like the bar's and preview's copies it is compared with; title 255) */
	uint32_t flags;                    /* voidix_shell window_flag bits */
	unsigned stamp;                    /* larger = was active more recently */
	int icon_x, icon_y, icon_w, icon_h; /* its app's button as last told to the compositor (set_window_icon) */
};

/* ---- the parts ----------------------------------------------------------------------------------------------------------- */

/* The pill's window previews (preview.c): one card per window of the app under the pointer. */
#define PREVIEW_MAX 8
struct preview {
	struct panel *p;
	int open, item, n;                 /* item: the bar item it belongs to */
	char app_id[128];
	uint32_t ids[PREVIEW_MAX];         /* the windows, oldest first */
	int hover, hover_close, down;      /* card under the pointer (-1 none), on its ×, pressed */
	long long open_at, close_at;       /* pending open (hovered long enough) and close (pointer gone), 0 = none */
};

struct bar_item { int kind; int app; char app_id[128]; int nwin; int focused; int running; int pinned; int x, w; };
enum { ITEM_HOME, ITEM_DIVIDER, ITEM_APP };

/* The sizes inside the pill or bar, worked out from its height (bar.c, bar_metrics): logical pixels. */
struct barm {
	float k;                           /* height / 56 */
	int h;                             /* the pill's or bar's height */
	int item, icon, pad, gap, div_h;   /* a button of the centre group, its icon, padding, gap, a divider's height */
	int grp_h, sicon, sgap, bat;       /* the status group: its height, icon size, gap, battery icon width */
	int t_time, t_date, t_bat;         /* text sizes */
};

struct bar {
	struct panel *mid, *right;
	struct panel *back;                /* the bar across the bottom (style "bar"): behind mid and right; NULL with the pills */
	struct barm m;
	struct bar_item *items, *prev;     /* the pills; the ones before the last rebuild (to see whether anything changed) */
	int nitems, items_cap, prev_cap;
	int mid_hover, mid_down;           /* item index or -1 */
	int right_hover, right_down;       /* the status group */
	int mid_w, right_w;
	int group_w, clock_w;
	int hidden;                        /* a full-screen window covers the screen, or auto-hide (bar_autohide) */
	int reveal_in;                     /* auto-hide: the pointer is where the pill or bar sits (the compositor's "reveal") */
	int rv[4];                         /* the reveal rectangle last sent (x, y, w, h; w 0: none) */
};

struct home {
	struct panel *p;
	int open;
	char query[128];
	int sel, offset;                   /* displayed list origin in logical pixels, including rebound */
	double scroll;
	struct look_recoil recoil;
	int *list, n, list_cap;            /* indices of the apps shown */
	int hover_btn, down_btn;           /* power buttons 0..3 or -1 */
	int down_row;
	int rows;                          /* rows shown at the moment (at least 1) */
};

struct quick {
	struct panel *p;
	int open;
	int hover, down;                   /* 0..5 tiles, 6 brightness slider, 7 keyboard light slider, 8 volume slider, -1 */
	int dragging;                      /* 6, 7 or 8 while a slider is dragged (0 = none) */
};

struct card { int used; unsigned id; char icon[32]; char title[96]; char detail[256]; struct panel *p; int h, line_n; char lines[3][128]; long long expire_at; int hover_close, down_close;
              int ask; char ask_app[64]; int hover_btn, down_btn; };   /* ask: an "Allow internet for APP?" card (buttons 1 Allow, 2 Don't allow);
                                                                 expire_at: when a plain card closes by itself (0 = never) */

struct cards {
	struct card *c;                    /* newest first (index 0); at most MAX_CARDS */
	int n, cap;
	int expanded;
	struct panel *more;                /* the "+ N more" bar */
	int more_hover, more_down;
	struct panel *level;
	char level_text[64];
	int level_value, level_max, level_icon;
	long long level_hide_at;
	unsigned next_id;
};

struct ctx_item { char label[96]; int action; char arg[128]; uint32_t num; int separator, active; };
#define CTX_ITEMS 24
enum { CTX_NONE, CTX_PIN, CTX_UNPIN, CTX_CLOSE_WINDOW, CTX_NEW_WINDOW, CTX_ACTIVATE };

struct ctx {
	struct panel *p;
	int open;
	struct ctx_item *item;             /* at most CTX_ITEMS */
	int n, cap, hover, down;
	int return_to_home;                /* give the keyboard back to the home menu when it closes */
};

/* "Shut down?" while documents are not saved (ask.c). */
#define ASK_ROWS 5
struct ask {
	struct panel *p;
	int open, restart, by_button;      /* restart: not off; by_button: the laptop's power button asked */
	uint32_t ids[ASK_ROWS];            /* the documents shown (their windows) */
	int n;                             /* all of them */
	int hover, down, key;              /* what is under the pointer and held; the button chosen with the keyboard; -1 none */
	uint32_t review;                   /* "Save first": the window that was asked to close (0: none) ... */
	long long review_until;            /* ... and until when its closing counts */
	long long go_at;                   /* the end of the countdown (0: none) */
	int shown_s;                       /* the seconds last drawn */
};

/* ---- the shell --------------------------------------------------------------------------------------------------------- */

#define MAX_LAUNCHES 4
struct launch { int fd; char id[64]; long long until; };   /* a start asked of vinit, its answer not read yet (fd 0: free) */

struct shell {
	struct launch launches[MAX_LAUNCHES];
	struct wl_display *dpy;
	struct wl_registry *reg;
	struct wl_compositor *comp;
	struct wl_shm *shm;
	struct wl_seat *seat;
	struct wl_pointer *ptr;
	struct wl_keyboard *kbd;
	struct voidix_shell *vs;
	int W, H, scale;                   /* the screen: logical size and scale */
	struct vk_font *font;
	int running, test;

	/* configuration (command line) */
	const char *font_dir, *apps_dir, *addons_dir, *state_dir, *run_dir, *sys_dir, *power_path, *launch_path;

	/* input */
	int scroll_wheel;
	struct panel *ptr_panel, *kbd_panel, *grab_panel;     /* grab_panel: the one panel that has the keyboard grab */
	int mod_shift, mod_ctrl, mod_alt, mod_altgr, caps;
	unsigned rep_code;
	long long rep_at;
	int rep_rate, rep_delay;
	int ptr_x, ptr_y;

	/* apps and windows */
	struct app *apps;
	int napps, apps_cap;
	struct win *wins;                  /* slots (used or free) below nwins */
	int nwins, wins_cap;
	unsigned stamp;
	char (*pinned)[64];
	int npinned, pinned_cap;
	int fullscreen;

	/* the system */
	int live;                           /* running from the USB stick (LIVE_FILE): no lock, no sleep, the installer opens by itself */
	int have_power, power_fd;
	long long power_retry_at;
	int power_retry_ms;                 /* how long after a failed try the next one comes: 2 s, doubling up to 30 s */
	char power_in[512];
	size_t power_inlen;
	int volume, muted, bright, bright_steps, airplane, saver, mic;
	int kbd_light, kbd_max;                  /* the keyboard light's level, 0..kbd_max (0 max = no light, or vpower has not said) */
	char wifi_state[24], wifi_ssid[80];
	int have_battery, battery_pct, battery_charging;
	int battery_warned;                                  /* 0: none shown, 1: "low" (15%) shown, 2: "very low" (5%) shown */
	long long battery_at;
	int bat_fd, bat_again;                               /* the battery is being read (data.c): its answer comes here, -1 if not; read once more after it */
	int ue_fd;                                           /* the kernel's device events (NETLINK_KOBJECT_UEVENT): the charger going in
	                                                        or out is shown at once (2026-12-15), -1 = none */
	char clock_time[16], clock_date[16];
	int clock_fd;                                        /* a timer that fires at every full minute of the wall clock, -1 = none */
	long long clock_at;                                  /* (only without that timer: when the clock is looked at again) */
	long long apps_stamp;                                /* what the app files looked like when they were last read */
	int ctl_fd;
	int rec_fd;                                          /* inotify on the list of apps that are recording (vaudio), -1 = not watching */
	const char *rec_path;
	char rec_names[6][64];                               /* the apps that were recording when the list was last read */
	int rec_n;

	/* the look (Settings' Personalisation page; vcomp/look.h), read at start and when its folder changes */
	struct look look;
	const char *look_dir;
	int look_fd;                                         /* inotify on look_dir, -1 = not watching */

	struct bar bar;
	struct home home;
	struct quick quick;
	struct cards cards;
	struct preview preview;
	struct ctx ctx;
	struct ask ask;
};

long long now_ms(void);
#define S(sh) ((sh)->scale)
#define PX(sh, v) ((int)((v) * (sh)->scale))

/* data.c */
void data_init(struct shell *sh);
int data_load_apps(struct shell *sh);                           /* 1 if the list was read again (the files had changed) */
struct app *app_by_id(struct shell *sh, const char *id);
int app_index(struct shell *sh, const char *id);
int is_pinned(struct shell *sh, const char *id);
void pin_app(struct shell *sh, const char *id);
void unpin_app(struct shell *sh, const char *id);
void draw_app_icon(struct shell *sh, struct vk_canvas *c, struct app *a, const char *fallback_name, int x, int y, int size);
void window_event(struct shell *sh, uint32_t id, const char *app_id, const char *title, uint32_t flags);
void window_closed(struct shell *sh, uint32_t id);
struct win *window_find(struct shell *sh, uint32_t id);
struct win *window_active(struct shell *sh);
struct win *window_latest_of(struct shell *sh, const char *app_id);
int windows_of(struct shell *sh, const char *app_id);
int app_starting(struct shell *sh, const char *app_id);
int app_trusted(const char *id);
int launches_pollfds(struct shell *sh, struct pollfd *pf, int *idx, int np);
void launches_events(struct shell *sh, const struct pollfd *pf, const int *idx);
long long launches_deadline(struct shell *sh);
void launches_tick(struct shell *sh, long long now);
void clock_update(struct shell *sh, long long now);
void clock_event(struct shell *sh);                             /* the minute timer fired (or the clock was set) */
void battery_begin(struct shell *sh);                          /* at start, before the compositor is there */
void battery_update(struct shell *sh);                         /* read it again; battery_answer gets what came */
void battery_answer(struct shell *sh);
void battery_event(struct shell *sh);                           /* a device event came: re-read the battery if it was a power one */
void power_connect(struct shell *sh);
void power_read(struct shell *sh);
void power_send(struct shell *sh, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
int launch_app(struct shell *sh, struct app *a);              /* asks about the internet first if it was never asked */
int launch_app_now(struct shell *sh, struct app *a);
int net_decide(const char *id, int allow);                      /* remembered in /etc/voidix/network */
long long data_next_deadline(struct shell *sh);
void data_tick(struct shell *sh, long long now);

/* bar.c */
void bar_init(struct shell *sh);
void bar_metrics(struct shell *sh);                             /* the sizes in struct barm from the look */
void bar_apply_look(struct shell *sh);                          /* the look changed: pill or bar, size, opacity, the apps' place */
int shell_reserved(struct shell *sh);                           /* the strip at the bottom kept free of maximised windows */
int shell_menu_bottom(struct shell *sh);                        /* where the menus' bottom edge sits (y, logical) */
void look_init(struct shell *sh);                               /* read the look and watch its folder */
void look_event(struct shell *sh);                              /* the folder changed */
void bar_rebuild(struct shell *sh, int force);
void bar_redraw(struct shell *sh);                              /* the right pill: status icons and the clock */
void bar_set_hidden(struct shell *sh, int hidden);
void bar_autohide(struct shell *sh);                           /* hides or shows the pill or bar for auto-hide and full screen */
void bar_item_rect(struct shell *sh, int idx, int *x, int *y, int *w, int *h);  /* on screen, logical */
void bar_activate_app(struct shell *sh, const char *app_id, int app);

/* home.c */
void home_init(struct shell *sh);
void home_open(struct shell *sh);
void home_close(struct shell *sh);
void home_toggle(struct shell *sh);
void home_refilter(struct shell *sh);
void home_launch_selected(struct shell *sh);
void home_place(struct shell *sh);                              /* where it opens (the look may have changed) */

/* quick.c */
void quick_init(struct shell *sh);
void quick_open(struct shell *sh);
void quick_close(struct shell *sh);
void quick_toggle(struct shell *sh);
void quick_state_changed(struct shell *sh);
void quick_place(struct shell *sh);

/* preview.c */
void preview_hover(struct shell *sh, int item);
void preview_close(struct shell *sh);
void preview_windows_changed(struct shell *sh);
long long preview_next_deadline(struct shell *sh);
void preview_tick(struct shell *sh, long long now);

/* cards.c */
void cards_init(struct shell *sh);
void cards_notify(struct shell *sh, const char *icon, const char *title, const char *detail);
void rec_init(struct shell *sh);                          /* watches /run/vaudio/recording: a card when an app starts recording */
void rec_event(struct shell *sh);
void cards_ask_network(struct shell *sh, struct app *a);       /* milestone 9: asked once, at an app's first start */
void cards_level(struct shell *sh, const char *text, int value, int max);
void cards_tick(struct shell *sh, long long now);
long long cards_next_deadline(struct shell *sh);

/* ctx.c */
void ctx_init(struct shell *sh);
void ctx_open_pill(struct shell *sh, int item, int x, int y);
void ctx_open_home_row(struct shell *sh, int app, int x, int y);
void ctx_close(struct shell *sh);

/* ask.c */
void ask_init(struct shell *sh);
void ask_power(struct shell *sh, int restart, int by_button);   /* off or restart: at once, or after the question */
void ask_close(struct shell *sh);
void ask_window_closed(struct shell *sh, uint32_t id);
void ask_windows_changed(struct shell *sh);
long long ask_next_deadline(struct shell *sh);
void ask_tick(struct shell *sh, long long now);

/* main.c */
void shell_close_menus(struct shell *sh, struct panel *except);
void shell_fullscreen(struct shell *sh, int active);
void shell_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* text helpers shared by the parts */
int text_w(struct shell *sh, int weight, int px_logical, const char *s);
int draw_text(struct shell *sh, struct vk_canvas *c, int weight, int px_logical, float x, float top, float box_h, const char *s, uint32_t col, float maxw);

#endif
