/* The quick panel: Wi-Fi, flight mode and Bluetooth tiles and, in a second row (maintainer, 2026-11-09), the Power Saver and Mic
   tiles above the brightness, keyboard light (maintainer, 2026-12-10) and volume sliders, 360 wide, above the right pill. Opens from the status group (Wi-Fi, volume and battery icons). The tiles and sliders send their changes to vpower.
   See shell.h. */
#include "shell.h"
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define QW 360
#define QH 351                /* 1 + 16 + 84 + 8 + 84 + 21 + 40 + 40 + 40 + 16 + 1 */
#define INNER_X 17
#define INNER_W 326
#define TILE_H 84
static float tile_width(int row)
{
	int columns = row ? 2 : 3;
	return (INNER_W - (columns - 1) * LOOK_GAP) / (float)columns;
}
#define TRACK_X 47            /* 17 + icon 18 + gap 12 */
#define TRACK_W 256           /* up to 12 before the value box (28 wide) */
#define SLIDER_Y0 214         /* 17 + 84 + 8 + 84 + 21 */
#define TILE_ROW_STEP (TILE_H + LOOK_GAP)
#define SL_BRIGHT 6           /* hover/press ids: the tiles are 0..5 (row * 3 + column), the sliders 6, 7 and 8 */
#define SL_KBD 7              /* the keyboard light: under the screen's brightness (maintainer, 2026-12-10) */
#define SL_VOLUME 8
#define SLIDERS 3
#define ROW_H 40

static struct quick *Q(struct shell *sh) { return &sh->quick; }

static int bright_pct(struct shell *sh)
{
	return sh->bright_steps > 0 ? (sh->bright * 100 + sh->bright_steps / 2) / sh->bright_steps : 0;
}

static int wifi_on(struct shell *sh)
{
	return strcmp(sh->wifi_state, "off") && strcmp(sh->wifi_state, "paused") && strcmp(sh->wifi_state, "unknown");
}

static const char *wifi_status(struct shell *sh, char *buf, size_t n)
{
	const char *s = sh->wifi_state;
	if (!strcmp(s, "connected")) { snprintf(buf, n, "%s", sh->wifi_ssid[0] ? sh->wifi_ssid : "Connected"); return buf; }
	if (!strcmp(s, "connecting") || !strcmp(s, "scanning")) return "Connecting";
	if (!strcmp(s, "idle") || !strcmp(s, "waiting")) return "Not connected";
	if (!strcmp(s, "unknown")) return "Not available";
	return "Off";
}

static void tile(struct shell *sh, struct vk_canvas *c, int i, int icon, const char *label, const char *status, int on, int disabled)
{
	struct quick *q = Q(sh);
	int sc = sh->scale;
	float width = tile_width(i / 3);
	float x = (float)INNER_X + (float)(i % 3) * (width + LOOK_GAP), y = (float)(17 + (i / 3) * TILE_ROW_STEP);
	uint32_t fill = disabled ? C_TILE_OFF : on ? C_ACTIVE : C_TILE;
	if (!disabled && q->hover == i) fill = q->down == i || on ? C_PRESSED : VK_RGB(LOOK_BORDER);
	vk_rrect_border(c, x * sc, y * sc, width * sc, TILE_H * sc, LOOK_INSET * sc, 1, fill, C_EDGE);
	uint32_t fg = disabled ? C_DISABLED : C_TEXT;
	vk_icon(c, icon, (int)((x + 12) * (float)sc), (int)((y + 12) * (float)sc), 18 * sc, on && !disabled ? C_LIGHT : fg);
	float maxw = width - 24;
	draw_text(sh, c, VK_SEMIBOLD, 13, x + 12, y + 12 + 18 + 8, 17, label, fg, maxw);
	draw_text(sh, c, VK_REGULAR, 12, x + 12, y + 12 + 18 + 8 + 17, 15, status, disabled ? C_DISABLED : on ? C_ON_TEXT2 : C_TEXT2, maxw);
}

/* A slider row: the knob at pct (0..100) and the number shown at the right (the keyboard light shows its level 0-3, not a
   percentage). A disabled row (no keyboard light) has a grey track, no knob and "-". */
static void slider(struct shell *sh, struct vk_canvas *c, int row, int icon, int pct, int shown, int disabled)
{
	int sc = sh->scale;
	float y = (float)(SLIDER_Y0 + row * ROW_H);
	vk_icon(c, icon, INNER_X * sc, (int)((y + 11) * (float)sc), 18 * sc, disabled ? C_DISABLED : C_TEXT2);
	float ty = y + 18;                                   /* the track is 4 high, in the middle of the row */
	vk_rrect(c, (float)(TRACK_X * sc), ty * (float)sc, (float)(TRACK_W * sc), (float)(4 * sc), (float)(2 * sc), C_BORDER);
	char v[16];
	if (disabled) snprintf(v, sizeof v, "-");
	else {
		float fw = (float)TRACK_W * (float)pct / 100.0f;
		if (fw > 0) vk_rrect(c, (float)(TRACK_X * sc), ty * (float)sc, fw * (float)sc, (float)(4 * sc), (float)(2 * sc), C_ACCENT);
		float kx = (float)TRACK_X + fw, ky = ty + 2;
		vk_circle(c, kx * (float)sc, ky * (float)sc, (float)(8 * sc), C_ACCENT);
		vk_circle(c, kx * (float)sc, ky * (float)sc, (float)(5 * sc), C_TEXT);
		snprintf(v, sizeof v, "%d", shown);
	}
	int w = text_w(sh, VK_REGULAR, 12, v);
	draw_text(sh, c, VK_REGULAR, 12, (float)(INNER_X + INNER_W) - (float)w, y, ROW_H, v, disabled ? C_DISABLED : C_TEXT2, 28);
}

static int kbd_pct(struct shell *sh) { return sh->kbd_max > 0 ? sh->kbd_light * 100 / sh->kbd_max : 0; }

/* The keyboard light's level: the knob snaps to the nearest of its levels (4 on the laptop: off, 1, 2, 3). */
static void set_kbd(struct shell *sh, int level)
{
	if (sh->kbd_max <= 0) return;
	if (level < 0) level = 0;
	if (level > sh->kbd_max) level = sh->kbd_max;
	if (level != sh->kbd_light) { sh->kbd_light = level; power_send(sh, "kbdlight %d", level); }
}

static void quick_draw(struct panel *p, struct vk_canvas *c)
{
	struct shell *sh = p->data;
	int sc = sh->scale;
	vk_rrect_border(c, 0, 0, (float)(QW * sc), (float)(QH * sc), (float)(LOOK_INSET * sc), 1, C_MENU, C_EDGE);
	char st[96];
	tile(sh, c, 0, wifi_on(sh) ? VK_ICON_WIFI : VK_ICON_WIFI_OFF, "Wi-Fi", wifi_status(sh, st, sizeof st), wifi_on(sh) && strcmp(sh->wifi_state, "idle") && strcmp(sh->wifi_state, "waiting"), 0);
	tile(sh, c, 1, VK_ICON_FLIGHT, "Flight mode", sh->airplane ? "On" : "Off", sh->airplane, 0);
	tile(sh, c, 2, VK_ICON_BLUETOOTH, "Bluetooth", "Not available", 0, 1);   /* "Not available yet" did not fit (cut off on the laptop) */
	tile(sh, c, 3, VK_ICON_BATTERY, "Power saver", sh->saver ? "On" : "Off", sh->saver, 0);   /* the battery icon: no icon of its own yet */
	tile(sh, c, 4, VK_ICON_MIC, "Microphone", sh->mic ? "On" : "Off", sh->mic, 0);             /* off at every start: only the user switches it on */
	slider(sh, c, 0, VK_ICON_BRIGHTNESS, bright_pct(sh), bright_pct(sh), 0);
	slider(sh, c, 1, VK_ICON_KEYBOARD, kbd_pct(sh), sh->kbd_light, sh->kbd_max <= 0);
	int vol = sh->muted ? 0 : sh->volume;
	slider(sh, c, 2, (sh->muted || sh->volume == 0) ? VK_ICON_VOLUME_MUTE : VK_ICON_VOLUME, vol, vol, 0);
}

/* ---- the pointer ------------------------------------------------------------------------------------------------------------- */

static int tile_at(int x, int y)
{
	for (int row = 0; row < 2; row++) {
		int y0 = 17 + row * TILE_ROW_STEP;
		if (y < y0 || y >= y0 + TILE_H) continue;
		float width = tile_width(row);
		for (int col = 0; col < (row ? 2 : 3); col++) {
			int id = row * 3 + col;
			if (id == 2) continue;
			float bx = (float)INNER_X + (float)col * (width + LOOK_GAP);
			if ((float)x >= bx && (float)x < bx + width) return id;
		}
	}
	return -1;
}

static int slider_at(int x, int y)
{
	if (x < INNER_X || x >= INNER_X + INNER_W) return -1;
	for (int r = 0; r < SLIDERS; r++)
		if (y >= SLIDER_Y0 + r * ROW_H && y < SLIDER_Y0 + (r + 1) * ROW_H) return SL_BRIGHT + r;
	return -1;
}

static void set_slider(struct shell *sh, int which, int x)
{
	int pct = (x - TRACK_X) * 100 / TRACK_W;
	if (pct < 0) pct = 0;
	if (pct > 100) pct = 100;
	if (which == SL_BRIGHT) {
		int steps = sh->bright_steps > 0 ? sh->bright_steps : 16;
		int step = (pct * steps + 50) / 100;
		if (step < 1) step = 1;
		if (step != sh->bright) { sh->bright = step; power_send(sh, "brightness %d", step); }
	} else if (which == SL_KBD) {
		set_kbd(sh, (pct * sh->kbd_max + 50) / 100);
	} else {
		if (pct != sh->volume || sh->muted) { sh->volume = pct; sh->muted = 0; power_send(sh, "volume %d", pct); }
	}
	panel_damage(Q(sh)->p);
	bar_redraw(sh);
}

static void quick_motion(struct panel *p, int x, int y)
{
	struct shell *sh = p->data;
	struct quick *q = Q(sh);
	if (q->dragging) { set_slider(sh, q->dragging, x); return; }
	int h = tile_at(x, y);
	if (h < 0) h = slider_at(x, y);
	if (h != q->hover) { q->hover = h; panel_damage(p); }
}

static void quick_leave(struct panel *p)
{
	struct shell *sh = p->data;
	struct quick *q = Q(sh);
	if (q->dragging) return;                                /* the pointer stays with the panel while a button is held */
	if (q->hover != -1 || q->down != -1) { q->hover = -1; q->down = -1; panel_damage(p); }
}

static void quick_button(struct panel *p, int x, int y, unsigned button, int down)
{
	struct shell *sh = p->data;
	struct quick *q = Q(sh);
	if (button != BTN_LEFT) return;
	int t = tile_at(x, y), s = slider_at(x, y);
	if (s == SL_KBD && sh->kbd_max <= 0) s = -1;          /* no keyboard light: the row does nothing */
	if (down) {
		if (s >= 0 && x >= INNER_X + 18 + 12 - 8 && x < TRACK_X + TRACK_W + 8) {
			q->dragging = s;
			q->down = s;
			set_slider(sh, s, x);
		} else if (s == SL_VOLUME && x < INNER_X + 18 + 4) {            /* the speaker: mute or not */
			sh->muted = !sh->muted;
			power_send(sh, "mute %d", sh->muted);
			panel_damage(p);
			bar_redraw(sh);
		} else { q->down = t; panel_damage(p); }
		return;
	}
	int was = q->down, drag = q->dragging;
	q->dragging = 0;
	q->down = -1;
	panel_damage(p);
	if (drag) return;
	if (t >= 0 && t == was) {
		if (t == 0) power_send(sh, "wifi %s", wifi_on(sh) ? "off" : "on");
		else if (t == 1) power_send(sh, "airplane %d", !sh->airplane);
			else if (t == 3) power_send(sh, "powersaver %d", !sh->saver);   /* Power Saver (vpower answers with the state) */
			else if (t == 4) power_send(sh, "mic %d", !sh->mic);            /* the microphone (the same: vpower answers) */
	}
}

static void quick_axis(struct panel *p, int x, int y, double v)
{
	(void)x;
	struct shell *sh = p->data;
	int s = slider_at(INNER_X, y);
	if (s < 0 || v == 0) return;
	int dir = v > 0 ? -1 : 1;                               /* scrolling down lowers */
	if (s == SL_BRIGHT) {
		int steps = sh->bright_steps > 0 ? sh->bright_steps : 16, step = sh->bright + dir;
		if (step < 1) step = 1;
		if (step > steps) step = steps;
		if (step != sh->bright) { sh->bright = step; power_send(sh, "brightness %d", step); }
	} else if (s == SL_KBD) {
		set_kbd(sh, sh->kbd_light + dir);
	} else {
		int vol = sh->volume + dir * 5;
		if (vol < 0) vol = 0;
		if (vol > 100) vol = 100;
		if (vol != sh->volume) { sh->volume = vol; sh->muted = 0; power_send(sh, "volume %d", vol); }
	}
	panel_damage(p);
	bar_redraw(sh);
}

static void quick_key(struct panel *p, unsigned code, int down)
{
	struct shell *sh = p->data;
	if (down && code == KEY_ESC) quick_close(sh);
}

static void quick_dismissed(struct panel *p)
{
	struct shell *sh = p->data;
	if (Q(sh)->open) quick_close(sh);
}

static const struct panel_ops quick_ops = {
	.draw = quick_draw, .motion = quick_motion, .enter = quick_motion, .leave = quick_leave, .button = quick_button,
	.axis = quick_axis, .key = quick_key, .dismissed = quick_dismissed,
};

/* ---- opening and closing ------------------------------------------------------------------------------------------------------ */

void quick_init(struct shell *sh)
{
	struct quick *q = Q(sh);
	q->hover = q->down = -1;
	q->p = panel_new(sh, VOIDIX_SHELL_LAYER_MENU, &quick_ops, sh);
	quick_place(sh);
}

void quick_place(struct shell *sh)
{
	struct quick *q = Q(sh);
	if (!q->p) return;
	panel_resize(q->p, QW, QH);
	panel_move(q->p, sh->W - PILL_MARGIN - QW, shell_menu_bottom(sh) - QH, 0);
	panel_damage(q->p);
}

void quick_open(struct shell *sh)
{
	struct quick *q = Q(sh);
	if (q->open) return;
	shell_close_menus(sh, q->p);
	q->open = 1;
	q->hover = q->down = -1;
	q->dragging = 0;
	battery_update(sh);
	power_send(sh, "kbdlight get");                       /* the light key may have changed the level since */
	panel_damage(q->p);
	panel_show(q->p, VOIDIX_PANEL_EFFECT_RISE);
	panel_grab(q->p);
	bar_redraw(sh);
}

void quick_close(struct shell *sh)
{
	struct quick *q = Q(sh);
	if (!q->open) return;
	q->open = 0;
	q->dragging = 0;
	panel_ungrab(q->p);
	panel_hide(q->p, VOIDIX_PANEL_EFFECT_RISE);
	bar_redraw(sh);
}

void quick_toggle(struct shell *sh)
{
	if (Q(sh)->open) quick_close(sh); else quick_open(sh);
}

void quick_state_changed(struct shell *sh)
{
	if (Q(sh)->p && Q(sh)->open) panel_damage(Q(sh)->p);
}
