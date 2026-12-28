/* vpower: lid, power button and hardware keys.
 *
 * - Lid closed: show the lock screen (vterm), disconnect the Wi-Fi, sync
 *   the disks and go to sleep (s2idle). If the lid is still closed when
 *   something wakes the laptop, it goes back to sleep.
 * - Power button (short press): clean power off, like `poweroff`. While documents are not saved the desktop asks first
 *   (ask_shutdown); pressed again, or without an answer from the desktop, it is power off all the same.
 *   A press in the first 2 seconds after waking is ignored (it is the
 *   press that woke the laptop).
 * - Volume up/down (5% steps) and mute, brightness up/down (16 steps):
 *   remembered across restarts. Microphone key: turns the microphones on
 *   or off (they are off at every start). Airplane key: Wi-Fi off or on
 *   (on again at every start).
 * - Sets the battery charge limit to 100% at start, and lets USB devices that have no driver sleep.
 * - Keyboard light: the shell's quick panel has a slider for its level ("kbdlight N"), kept across restarts (2026-12-10).
 *   It stays at its level: the 15 s idle timer was removed.
 * - Screen: dims to 30% of the user's level after the dim time without input (Settings; 2 minutes at first, 0 = never;
 *   not while a sound plays); back at the next input.
 * - Tells vterm what to show: the lock screen, and a small level bar.
 * - Decides who has the screen: the desktop (vcomp, over /run/vpower/desktop) or the terminal (vterm). They give it up
 *   and take it back when asked, and vpower waits for their answers (with a time limit: a desktop that does not answer is
 *   stopped). Ctrl+Alt+F2 asks for the rescue terminal and Ctrl+Alt+F1 for the desktop again; Windows+L locks. vpower
 *   reads the keyboards itself for these, so they work even when the desktop is stuck. If the desktop stops by itself,
 *   vterm shows a countdown and the desktop is started again (not after three stops within a minute).
 * - Is the hub of the desktop shell (vshell): a second socket,
 *   /run/vpower/shell, takes one client (root only for now). It is sent
 *   the volume, brightness, flight mode and Wi-Fi state and the level-bar
 *   requests, and may set volume, mute, brightness, flight mode and the Wi-Fi
 *   switch, and ask for power off, restart, lock and sleep.
 *
 * - Power Saver: a mode selected manually (the desktop shell's quick panel tile or Settings, over the
 *   same socket), kept across restarts: processor energy preference "power", turbo off, every app's processor budget
 *   halved, PCIe and disk links saving as much as they can. Switching it off puts back what was there before.
 *
 * - Microphone: the microphone key, a "mic N" line from the shell or Settings, and the shell's quick panel
 *   tile switch the microphones on or off (off at every start, nothing remembered). The choice is also written to
 *   /run/vpower/mic ("1" or "0"): vaudio, the sound mixer, lets a trusted app record only while it says 1.
 *
 * Runs as root, but after start-up it gives up every capability: the
 * files it uses (input devices, sleep switch, backlight, sound controls)
 * are root's own. The only things it talks to are the kernel and three
 * local sockets (vterm's, the desktop's, the shell's, and vwifi's) and process 1 (to start the desktop again).
 *
 * `kill -USR1` (root only) locks the screen at once without sleeping,
 * which is how the lock screen can be tried (or tested) without the lid.
 *
 * Usage: vpower [--test DIR]
 *   --test DIR  everything lives under DIR (fake /sys, /dev/snd, /run ...)
 *               and nothing real is touched; for the test bench.
 */
#define _GNU_SOURCE
#include "cpu_budget.h"
#include "shutdown.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/capability.h>
#include <linux/input.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/inotify.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#include <sound/asound.h>

#define BRIGHT_STEPS 100                /* 1% per step (was 16 until voidix-core 0.30) */
#define OLD_BRIGHT_STEPS 16             /* the old saved "brightness N" (N of 16) is converted */
#define VOLUME_STEP 5
#define VOLUME_DEFAULT 40
#define WAKE_IGNORE_POWER_MS 2000

/* ---- paths (moved under a directory in test mode) ---------------------- */

static char p_input[256] = "/dev/input";
static char p_snd[256] = "/dev/snd";
static char p_sys[256] = "/sys";
static char p_power_state[256] = "/sys/power/state";
static char p_live[256] = "/run/live/stick";      /* there while Voidix runs from the USB stick: no lock (there is no password), no sleep */
static char p_sock_dir[256] = "/run/vpower";
static char p_sock[256] = "/run/vpower/vterm";
static char p_shell[256] = "/run/vpower/shell";
static char p_desk[256] = "/run/vpower/desktop";
static char p_request[256] = "/run/vinit/request";
static char p_wifi[256] = "/run/vwifi/control";
static char p_state_dir[256] = "/var/lib/voidix/power";
static char p_state[256] = "/var/lib/voidix/power/state";
static char p_asound[256] = "/proc/asound";
static char p_audio_playing[256] = "/run/vaudio/playing";
static char p_init_status[256] = "/run/vinit/status";
static int live;                        /* p_live is there (looked at once, at the start) */
static char p_pc[256] = "/var/lib/voidix/pc";      /* there on a PC that the installer set up: it may be any PC, an old one with a slow disk too */
static int testing;

static long long now_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}

static int write_file(const char *path, const char *text)
{
	int fd = open(path, O_WRONLY | O_TRUNC | O_CLOEXEC);
	if (fd < 0) return -errno;
	ssize_t n = write(fd, text, strlen(text));
	int e = n < 0 ? errno : 0;
	close(fd);
	return -e;
}

static long read_long(const char *path, long dflt)
{
	FILE *f = fopen(path, "r");
	if (!f) return dflt;
	char b[64];
	long v = dflt;
	if (fgets(b, sizeof b, f)) v = strtol(b, NULL, 10);
	fclose(f);
	return v;
}

/* ---- state kept across restarts ---------------------------------------- */

static int volume = VOLUME_DEFAULT;     /* 0-100, in steps of VOLUME_STEP */
static int muted;
static int mic_on;                      /* off at every start */
static int airplane;                    /* off at every start */
static int saver;                       /* Power Saver: kept across restarts */
static int bright_step;                 /* 1..BRIGHT_STEPS, 0 = not known yet */
static int have_saved_volume, have_saved_bright;
static int kbd_saved = -1;              /* the keyboard light level picked with the quick panel's slider, -1 = none yet */
static long long save_at;               /* when to write the state file (0 = nothing to write) */
/* Idle timers (Settings, milestone 9b): lock the screen / go to sleep after this many seconds without a key, the mouse or
   the touchpad (0 = never). Saved with the other settings. Sleep waits while a sound is playing. */
static int idle_lock_s, idle_sleep_s;
static int idle_dim_s = 120;              /* dim the screen after this long (see "dimming"); 0 = never */
static long long last_input;
static long long idle_asked_at;           /* the desktop was asked "idle?" then and has not answered yet (0: not waiting) */
static int idle_answered;                /* its answer has come (and is in last_input): the main loop decides */
#define IDLE_ANSWER_MS 500               /* no answer after this long: go by the keyboards alone */
static int idle_recheck_ms = 30000;      /* sleep put off because a sound plays: look again after this long (1 s in the test) */

static void load_state(void)
{
	FILE *f = fopen(p_state, "r");
	if (!f) return;
	char line[64];
	while (fgets(line, sizeof line, f)) {
		int v;
		if (sscanf(line, "volume %d", &v) == 1 && v >= 0 && v <= 100) { volume = v; have_saved_volume = 1; }
		else if (sscanf(line, "brightness-pct %d", &v) == 1 && v >= 1 && v <= BRIGHT_STEPS) { bright_step = v; have_saved_bright = 1; }
		else if (sscanf(line, "brightness %d", &v) == 1 && v >= 1 && v <= OLD_BRIGHT_STEPS && !have_saved_bright) {
			bright_step = (v * BRIGHT_STEPS + OLD_BRIGHT_STEPS / 2) / OLD_BRIGHT_STEPS;      /* same place on the same curve */
			have_saved_bright = 1;
		}
		else if (sscanf(line, "powersaver %d", &v) == 1) saver = v != 0;
		else if (sscanf(line, "kbd-light %d", &v) == 1 && v >= 0 && v <= 255) kbd_saved = v;
		else if (sscanf(line, "idle-lock %d", &v) == 1 && v >= 0 && v <= 86400) idle_lock_s = v;
		else if (sscanf(line, "idle-sleep %d", &v) == 1 && v >= 0 && v <= 86400) idle_sleep_s = v;
		else if (sscanf(line, "idle-dim %d", &v) == 1 && v >= 0 && v <= 86400) idle_dim_s = v;
	}
	fclose(f);
}

static void save_state(void)
{
	static int reported;
	char tmp[300];
	snprintf(tmp, sizeof tmp, "%s.new", p_state);
	FILE *f = fopen(tmp, "w");
	int error = 0;
	if (!f) error = errno;
	else {
		if (fprintf(f, "volume %d\nbrightness-pct %d\nidle-lock %d\nidle-sleep %d\nidle-dim %d\npowersaver %d\n", volume, bright_step ? bright_step : BRIGHT_STEPS, idle_lock_s, idle_sleep_s, idle_dim_s, saver) < 0) error = errno ? errno : EIO;
		if (kbd_saved >= 0 && fprintf(f, "kbd-light %d\n", kbd_saved) < 0 && !error) error = errno ? errno : EIO;
		if (fclose(f) && !error) error = errno ? errno : EIO;
		if (!error && rename(tmp, p_state)) error = errno;
	}
	if (error) {
		if (!reported) say("cannot save settings: %s", strerror(error));
		reported = 1;
		save_at = now_ms() + 30000;
		return;
	}
	reported = 0;
	save_at = 0;
}

static void save_soon(void) { save_at = now_ms() + 2000; }

/* ---- vterm connection --------------------------------------------------- */

static int listen_fd = -1, vterm_fd = -1;
static int locked;                      /* the lock screen is up (until vterm says it was unlocked) */
static char vterm_in[256];
static size_t vterm_inlen;

static void vterm_send(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void vterm_send(const char *fmt, ...)
{
	if (vterm_fd < 0) return;
	char b[200];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(b, sizeof b - 1, fmt, ap);
	va_end(ap);
	if (n <= 0) return;
	b[n++] = '\n';
	if (send(vterm_fd, b, n, MSG_NOSIGNAL | MSG_DONTWAIT) < 0 && errno != EAGAIN) {
		close(vterm_fd);
		vterm_fd = -1;
	}
}

/* Who has the screen, and what is going on with the desktop (vcomp). */
enum { OWN_TERM, OWN_DESK };
static int desk_listen_fd = -1, desk_fd = -1;
static pid_t desk_pid;
static char desk_in[128];
static size_t desk_inlen;
static int owner = OWN_TERM;
static int desk_bye;                    /* the desktop said "bye": its ending is no crash */
static int rescue;                      /* the user asked for the rescue terminal (Ctrl+Alt+F2) */
static int crash_hold;                  /* the desktop stopped by itself and is not back yet */
static int crash_count;                 /* stops within the last minute, as last counted */
static long long crash_times[3];
static long long crash_restart_at;      /* the countdown ends then and the desktop is started again (0: no countdown) */
static int crash_restart_now;           /* vterm said the countdown ran out */
static long long start_wait_until;      /* the desktop was asked to start: it must say hello before then */
static int want_settle;                 /* look again at who should have the screen */
static int relock;                      /* vterm said the screen is locked and we did not know: lock properly (see handle_vterm_line) */
static int announce_restart;            /* tell the shell that the desktop came back after a problem */
/* Answers that are waited for (see wait_ack). */
static int ack_locked, ack_hidden, ack_shown, ack_taken, ack_released;

static void osd(const char *text, int value, int max) { if (owner != OWN_DESK) vterm_send("osd %s|%d|%d", text, value, max); }

/* ---- the desktop shell's connection ------------------------------------- */

/* Two clients at most: the desktop shell, which stays, and the Settings app (root, like the shell), which comes and goes.
   Everything sent goes to both; each may send commands. */
#define SHELLS 2
static int shell_listen_fd = -1;
static struct shell_client { int fd; char in[256]; size_t inlen; long long since; int asks; } shells[SHELLS] = { { .fd = -1 }, { .fd = -1 } };
static int shell_connected(void)
{
	for (int i = 0; i < SHELLS; i++) if (shells[i].fd >= 0) return 1;
	return 0;
}
static char wifi_sent[160];             /* the last "wifi ..." line sent: only changes are sent */
static long long wifi_poll_at;

static void shell_send(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void shell_send(const char *fmt, ...)
{
	if (!shell_connected()) return;
	char b[200];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(b, sizeof b - 1, fmt, ap);
	va_end(ap);
	if (n <= 0) return;
	b[n++] = '\n';
	for (int i = 0; i < SHELLS; i++) {
		if (shells[i].fd < 0) continue;
		if (send(shells[i].fd, b, n, MSG_NOSIGNAL | MSG_DONTWAIT) < 0 && errno != EAGAIN) {
			close(shells[i].fd);
			shells[i].fd = -1;
		}
	}
}

/* The level bar of the desktop: a label and a value out of max (nothing for messages without a bar). */
static void shell_osd(const char *label, int value, int max) { if (max > 0) shell_send("osd %s|%d|%d", label, value, max); }
static void shell_volume(void) { shell_send("volume %d %d", volume, muted); }
static void shell_brightness(void) { if (bright_step) shell_send("brightness %d %d", bright_step, BRIGHT_STEPS); }
static void shell_airplane(void) { shell_send("airplane %d", airplane); }
static void shell_idle(void) { shell_send("idle %d %d %d", idle_lock_s, idle_sleep_s, idle_dim_s); }
static void shell_saver(void) { shell_send("powersaver %d", saver); }
static void desk_saver(void);            /* Power Saver to the compositor (below, with the other messages to the desktop) */
static void shell_mic(void) { shell_send("mic %d", mic_on); }
static void shell_kbd(void);             /* the keyboard light's level (below, with the light) */

/* ---- Wi-Fi --------------------------------------------------------------- */

static int wifi_open(int timeout_ms)
{
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0) return -1;
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	if (strlen(p_wifi) >= sizeof a.sun_path) { close(fd); return -1; }
	strcpy(a.sun_path, p_wifi);
	struct timeval tv = { timeout_ms / 1000, (timeout_ms % 1000) * 1000 };
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
	if (connect(fd, (struct sockaddr *)&a, sizeof a)) { close(fd); return -1; }
	return fd;
}

/* Send one command to vwifi and read its answer up to the line "end". Returns the answer's length (the text is in buf), or -1. */
static int wifi_ask(const char *cmd, char *buf, size_t size, int timeout_ms)
{
	int fd = wifi_open(timeout_ms);
	if (fd < 0) return -1;
	if (send(fd, cmd, strlen(cmd), MSG_NOSIGNAL) < 0) { close(fd); return -1; }
	size_t used = 0;
	int ok = -1;
	buf[0] = 0;
	while (used < size - 1) {
		ssize_t n = recv(fd, buf + used, size - 1 - used, 0);
		if (n <= 0) break;
		used += n;
		buf[used] = 0;
		if (strstr(buf, "end\n")) { ok = (int)used; break; }
	}
	close(fd);
	return ok;
}

static int wifi_cmd(const char *cmd)
{
	char buf[256];
	int n = wifi_ask(cmd, buf, sizeof buf, 1000);
	return n >= 0 && strncmp(buf, "ok", 2) == 0 ? 0 : -1;
}

/* The network programs run only while Wi-Fi is on: when
   Wi-Fi is switched off or flight mode goes on, vwifi is paused (it disconnects) and then vwifi, vdhcp, vdns and vtime are
   stopped through vinit; they are started again when Wi-Fi comes back on. At start-up Wi-Fi is always on. */
static int wifi_user_off;               /* the shell's Wi-Fi switch is off */
static int net_running = 1;             /* the network programs are running */
/* Searching has a time limit: Wi-Fi that has been on for 2 minutes without being
   connected is turned off exactly as the quick panel's switch does (the radio and the network programs), and the shell shows
   a card. It stays off until it is switched on again (the Wi-Fi tile or Settings); an unlock or the end of airplane mode does
   not turn it on. */
#define WIFI_SEARCH_S 120
static int wifi_search_s = WIFI_SEARCH_S;  /* (the test sets VPOWER_WIFI_SEARCH_S) */
static long long wifi_search_since;     /* when the current search began (0: not searching: connected, paused or off) */

static void net_services(void)
{
	int want = !airplane && !wifi_user_off;
	if (want == net_running) return;
	net_running = want;
	FILE *f = fopen(p_request, "w");
	if (f) { fprintf(f, "%s vwifi vdhcp vdns vtime\n", want ? "start" : "stop"); fclose(f); }
	else say("cannot write %s: %s", p_request, strerror(errno));
	if (!testing && kill(1, SIGHUP)) say("cannot ask init to %s the network programs: %s", want ? "start" : "stop", strerror(errno));
	say("network programs %s", want ? "started (Wi-Fi on)" : "stopped (Wi-Fi off)");
}

/* What the shell is told about the Wi-Fi: "STATE SSID", the name only while connected ("-" otherwise); "unknown -" while vwifi
   has not said it, "paused -" while the network programs are stopped. */
static char wifi_now[80] = "unknown -";     /* as vwifi last said it (wifi_watch_line) */
static void wifi_line(char *out, size_t size) { snprintf(out, size, "%s", net_running ? wifi_now : "paused -"); }

/* The search's clock (see WIFI_SEARCH_S): runs from the moment vwifi is on and not connected; stops while connected, paused
   (locked or asleep) or with the network programs stopped. */
static void wifi_search_track(const char *line)
{
	int searching = net_running && strncmp(line, "connected ", 10) && strncmp(line, "paused ", 7);
	if (!searching) wifi_search_since = 0;
	else if (!wifi_search_since) wifi_search_since = now_ms();
}

/* Tell the shell the Wi-Fi state if it changed (or always when force). The state is also what the search's clock goes by,
   so it is read on every change from vwifi even with no shell connected. */
static void wifi_publish(int force)
{
	char line[160];
	wifi_line(line, sizeof line);
	wifi_search_track(line);
	if (!shell_connected()) return;
	if (!force && !strcmp(line, wifi_sent)) return;
	snprintf(wifi_sent, sizeof wifi_sent, "%s", line);
	shell_send("wifi %s", line);
}

/* The watch connection: vwifi says "changed" when its state changes. The question what it is now goes over the same connection and
   the answer is read when it comes; vpower does not wait for it. (Until 2026-12-26 it did: vwifi is busy for half a second when it
   switches the card on, which is just when the desktop wants the screen: at start-up and after every unlock.) */
static int wifi_watch_fd = -1;
static long long wifi_watch_retry;
static int wifi_tries;
static char wifi_in[1024];
static size_t wifi_inlen;
static char wifi_state[24], wifi_ssid[40];     /* the answer being read (state empty: none) */

static void wifi_watch_open(void)
{
	if (wifi_watch_fd >= 0 || !net_running || now_ms() < wifi_watch_retry) return;
	wifi_watch_retry = now_ms() + (wifi_tries < 20 ? 100 : 2000);      /* (both programs start at the same moment) */
	wifi_tries++;
	int fd = wifi_open(500);
	if (fd < 0) return;
	if (send(fd, "watch\nstatus\n", 13, MSG_NOSIGNAL) != 13) { close(fd); return; }
	fcntl(fd, F_SETFL, O_NONBLOCK);
	wifi_watch_fd = fd;
	wifi_tries = 0;
	wifi_inlen = 0;
	wifi_state[0] = 0;
}

static void wifi_watch_close(void)
{
	if (wifi_watch_fd >= 0) close(wifi_watch_fd);
	wifi_watch_fd = -1;
	snprintf(wifi_now, sizeof wifi_now, "unknown -");
}

/* One line from vwifi. Returns 1 for "changed". The network's name arrives hex-encoded and is made printable here. */
static int wifi_watch_line(const char *l)
{
	if (!strcmp(l, "changed")) return 1;
	if (!strncmp(l, "state ", 6)) {
		snprintf(wifi_state, sizeof wifi_state, "%.23s", l + 6);
		wifi_ssid[0] = 0;
	} else if (!strncmp(l, "network ", 8)) {
		const char *h = l + 8;
		size_t k = 0;
		while (h[0] && h[1] && k < 32 && isxdigit((unsigned char)h[0]) && isxdigit((unsigned char)h[1])) {
			char two[3] = { h[0], h[1], 0 };
			int c = (int)strtol(two, NULL, 16);
			wifi_ssid[k++] = c < 32 || c == 127 ? '?' : (char)c;
			h += 2;
		}
		wifi_ssid[k] = 0;
	} else if (!strcmp(l, "end") && wifi_state[0]) {
		snprintf(wifi_now, sizeof wifi_now, "%s %s", wifi_state, !strcmp(wifi_state, "connected") && wifi_ssid[0] ? wifi_ssid : "-");
		wifi_state[0] = 0;
		wifi_publish(0);
	}
	return 0;
}

static void wifi_watch_read(void)
{
	ssize_t n = recv(wifi_watch_fd, wifi_in + wifi_inlen, sizeof wifi_in - 1 - wifi_inlen, MSG_DONTWAIT);
	if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) {   /* vwifi stopped or restarted */
		wifi_watch_close();
		wifi_watch_retry = now_ms() + 500;
		wifi_publish(0);
		return;
	}
	if (n < 0) return;
	wifi_inlen += (size_t)n;
	int changed = 0;
	char *nl;
	while ((nl = memchr(wifi_in, '\n', wifi_inlen))) {
		*nl = 0;
		changed |= wifi_watch_line(wifi_in);
		size_t used = (size_t)(nl - wifi_in) + 1;
		memmove(wifi_in, wifi_in + used, wifi_inlen - used);
		wifi_inlen -= used;
	}
	if (wifi_inlen == sizeof wifi_in - 1) wifi_inlen = 0;
	if (changed) send(wifi_watch_fd, "status\n", 7, MSG_NOSIGNAL | MSG_DONTWAIT);
}

static void wifi_pause(const char *why, int on)
{
	if (!net_running) return;                        /* vwifi is stopped (Wi-Fi off): nothing to pause or resume */
	char c[48];
	int n = snprintf(c, sizeof c, "%s %s\n", on ? "pause" : "resume", why), bad;
	if (on) bad = wifi_cmd(c);                       /* waited for: the radio is quiet before the laptop sleeps */
	else {                                           /* not waited for: the desktop comes back meanwhile */
		int fd = wifi_open(200);
		bad = fd < 0 || send(fd, c, (size_t)n, MSG_NOSIGNAL) != n;
		if (fd >= 0) close(fd);
	}
	if (bad) say("Wi-Fi (%s %s): not reachable", on ? "pause" : "resume", why);
}

/* The search found nothing in time: Wi-Fi off as by the switch (vwifi switches the radio off, then the programs stop). */
static void wifi_search_timeout(void)
{
	say("no saved Wi-Fi network found for %d s: Wi-Fi off until it is switched on", wifi_search_s);
	wifi_search_since = 0;
	wifi_user_off = 1;
	wifi_pause("user", 1);
	net_services();
	wifi_poll_at = now_ms();
	shell_send("notice wifi-off %d", (wifi_search_s + 59) / 60);
}

/* ---- sound controls ------------------------------------------------------- */

static struct {
	int fd;
	unsigned vol_id, sw_id;               /* Master Playback Volume / Switch (numid), 0 = none */
	long vmin, vmax;
	unsigned vcount, swcount;
	unsigned cap[32];
	unsigned capcount[32];
	int ncap;
} snd = { .fd = -1 };

static int snd_write(unsigned numid, unsigned count, long v)
{
	struct snd_ctl_elem_value val;
	memset(&val, 0, sizeof val);
	val.id.numid = numid;
	for (unsigned i = 0; i < count && i < 128; i++) val.value.integer.value[i] = v;
	return ioctl(snd.fd, SNDRV_CTL_IOCTL_ELEM_WRITE, &val);
}

static int ends_with(const char *s, const char *tail)
{
	size_t a = strlen(s), b = strlen(tail);
	return a >= b && !strcmp(s + a - b, tail);
}

static void snd_setup_all(void);

/* Find the first card that has a master volume (called again if none yet). */
static void snd_find(void)
{
	snd_setup_all();
	if (snd.fd >= 0) return;
	for (int c = 0; c < 32; c++) {
		char path[300];
		snprintf(path, sizeof path, "%s/card%d/usbid", p_asound, c);
		if (!access(path, F_OK)) continue; /* vaudio controls external USB playback volume */
		snprintf(path, sizeof path, "%s/controlC%d", p_snd, c);
		int fd = open(path, O_RDWR | O_CLOEXEC);
		if (fd < 0) continue;
		struct snd_ctl_elem_list list;
		memset(&list, 0, sizeof list);
		if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_LIST, &list) < 0 || !list.count) { close(fd); continue; }
		unsigned n = list.count;
		struct snd_ctl_elem_id *ids = calloc(n, sizeof *ids);
		if (!ids) { close(fd); continue; }
		list.space = n;
		list.pids = ids;
		if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_LIST, &list) < 0) { free(ids); close(fd); continue; }
		unsigned vol = 0, sw = 0, vcount = 0, swcount = 0;
		long vmin = 0, vmax = 0;
		int ncap = 0;
		unsigned cap[32], capcount[32];
		for (unsigned i = 0; i < list.used; i++) {
			struct snd_ctl_elem_info in;
			memset(&in, 0, sizeof in);
			in.id = ids[i];
			if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_INFO, &in) < 0 || !(in.access & SNDRV_CTL_ELEM_ACCESS_WRITE)) continue;
			const char *name = (const char *)in.id.name;
			int is_bool = in.type == SNDRV_CTL_ELEM_TYPE_BOOLEAN;
			if (in.type == SNDRV_CTL_ELEM_TYPE_INTEGER && !strcmp(name, "Master Playback Volume")) {
				vol = in.id.numid; vcount = in.count; vmin = in.value.integer.min; vmax = in.value.integer.max;
			} else if (is_bool && !strcmp(name, "Master Playback Switch")) {
				sw = in.id.numid; swcount = in.count;
			} else if (is_bool && ends_with(name, "Capture Switch") && ncap < 32) {
				cap[ncap] = in.id.numid; capcount[ncap] = in.count; ncap++;
			}
		}
		free(ids);
		if (!vol) { close(fd); continue; }
		snd.fd = fd;
		snd.vol_id = vol; snd.vcount = vcount; snd.vmin = vmin; snd.vmax = vmax;
		snd.sw_id = sw; snd.swcount = swcount;
		memcpy(snd.cap, cap, sizeof cap);
		memcpy(snd.capcount, capcount, sizeof capcount);
		snd.ncap = ncap;
		say("sound card %d: master volume%s, %d recording switch%s", c, sw ? " and mute" : "", ncap, ncap == 1 ? "" : "es");
		return;
	}
}

/* What vsound did once at start-up, now done here (code review 2026-11-08: one program fewer): on every sound card, every
   recording (capture) switch off, and the speaker and headphone paths fully open (Master sets the level). Done once per
   card, when it appears. */
static unsigned snd_cards_done;                 /* bit per card already set up */

static void snd_setup_card(int fd, int usb)
{
	struct snd_ctl_elem_list list;
	memset(&list, 0, sizeof list);
	if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_LIST, &list) < 0 || !list.count) return;
	struct snd_ctl_elem_id *ids = calloc(list.count, sizeof *ids);
	if (!ids) return;
	list.space = list.count;
	list.pids = ids;
	if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_LIST, &list) < 0) { free(ids); return; }
	int mics = 0;
	for (unsigned i = 0; i < list.used; i++) {
		struct snd_ctl_elem_info in;
		memset(&in, 0, sizeof in);
		in.id = ids[i];
		if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_INFO, &in) < 0 || !(in.access & SNDRV_CTL_ELEM_ACCESS_WRITE)) continue;
		const char *name = (const char *)in.id.name;
		int is_bool = in.type == SNDRV_CTL_ELEM_TYPE_BOOLEAN ||
		              (in.type == SNDRV_CTL_ELEM_TYPE_INTEGER && in.value.integer.min == 0 && in.value.integer.max == 1);
		struct snd_ctl_elem_value val;
		memset(&val, 0, sizeof val);
		val.id = in.id;
		long v;
		if (is_bool && ends_with(name, "Capture Switch")) { v = 0; mics++; }
		else if (usb) continue;
		else if ((in.type == SNDRV_CTL_ELEM_TYPE_INTEGER || in.type == SNDRV_CTL_ELEM_TYPE_BOOLEAN) &&
		         (!strcmp(name, "Speaker Playback Switch") || !strcmp(name, "Headphone Playback Switch"))) v = 1;
		else if (in.type == SNDRV_CTL_ELEM_TYPE_INTEGER &&
		         (!strcmp(name, "Speaker Playback Volume") || !strcmp(name, "Headphone Playback Volume"))) v = in.value.integer.max;
		else continue;
		for (unsigned k = 0; k < in.count && k < 128; k++) val.value.integer.value[k] = v;
		ioctl(fd, SNDRV_CTL_IOCTL_ELEM_WRITE, &val);
	}
	free(ids);
	say("sound card set up: %d recording switch%s off, speaker and headphone paths open", mics, mics == 1 ? "" : "es");
}

static void snd_setup_all(void)
{
	for (int c = 0; c < 32; c++) {
		if (snd_cards_done & (1u << c)) continue;
		char path[300];
		snprintf(path, sizeof path, "%s/controlC%d", p_snd, c);
		int fd = open(path, O_RDWR | O_CLOEXEC);
		if (fd < 0) continue;
		snprintf(path, sizeof path, "%s/card%d/usbid", p_asound, c);
		snd_setup_card(fd, !access(path, F_OK));
		close(fd);
		snd_cards_done |= 1u << c;
	}
}

/* Percent to steps the way amixer counts them. */
static long percent_steps(long range, int percent)
{
	long x = range * percent, q = x / 100, r = x % 100;
	if (r > 50 || (r == 50 && (q & 1))) q++;
	if (q == 0 && percent > 0 && range > 0) q = 1;
	return q;
}

static void snd_apply_volume(void)
{
	char path[320], tmp[330];
	snprintf(path, sizeof path, "%s/volume", p_sock_dir);
	snprintf(tmp, sizeof tmp, "%s.new", path);
	FILE *f = fopen(tmp, "w");
	if (f) {
		fprintf(f, "%d %d\n", volume, muted);
		if (!fclose(f)) rename(tmp, path);
	}
	snd_find();
	if (snd.fd < 0) return;
	snd_write(snd.vol_id, snd.vcount, snd.vmin + percent_steps(snd.vmax - snd.vmin, volume));
	if (snd.sw_id) snd_write(snd.sw_id, snd.swcount, muted ? 0 : 1);
}

static void snd_apply_mic(void)
{
	snd_find();
	if (snd.fd < 0) return;
	for (int i = 0; i < snd.ncap; i++) snd_write(snd.cap[i], snd.capcount[i], mic_on ? 1 : 0);
}

static void show_volume(void)
{
	char t[48];
	if (muted) snprintf(t, sizeof t, "Volume: muted");
	else snprintf(t, sizeof t, "Volume %d%%", volume);
	osd(t, muted ? 0 : volume, 100);
	shell_osd("Volume", muted ? 0 : volume, 100);
	shell_volume();
}

static void volume_key(int key)
{
	snd_find();
	if (key == KEY_MUTE) {
		muted = !muted;
	} else if (key == KEY_VOLUMEUP) {
		muted = 0;                      /* up unmutes, then steps */
		if (volume < 100) volume += VOLUME_STEP;
	} else if (volume > 0) {
		volume -= VOLUME_STEP;
		if (volume < 0) volume = 0;
	}
	snd_apply_volume();
	show_volume();
	save_soon();
}

/* /run/vpower/mic: "1" while the microphones are on, "0" otherwise (vaudio reads it; replaced as a whole, never half written). */
static void mic_flag(void)
{
	char path[320], tmp[330];
	snprintf(path, sizeof path, "%s/mic", p_sock_dir);
	snprintf(tmp, sizeof tmp, "%s.new", path);
	FILE *f = fopen(tmp, "w");
	if (!f) return;
	fputs(mic_on ? "1\n" : "0\n", f);
	if (fclose(f) == 0) rename(tmp, path);
}

static void mic_set(int on)
{
	if ((on != 0) == mic_on) return;
	mic_on = on != 0;
	snd_apply_mic();
	mic_flag();
	shell_mic();
	say("microphone %s", mic_on ? "on" : "off");
}

static void mic_key(void)
{
	mic_set(!mic_on);
	osd(mic_on ? "Microphone on" : "Microphone off", mic_on ? 1 : 0, -1);
}

static void net_services(void);

static void set_airplane(int on, int show)
{
	airplane = on;
	if (net_running) wifi_pause("airplane", airplane);
	net_services();
	shell_airplane();
	wifi_poll_at = now_ms();                                    /* tell the shell what the Wi-Fi did */
	if (show) osd(airplane ? "Airplane mode on: Wi-Fi off" : "Airplane mode off: Wi-Fi on", airplane ? 1 : 0, -1);
	say("airplane mode %s", airplane ? "on" : "off");
}

static void airplane_key(void) { set_airplane(!airplane, 1); }

/* ---- brightness ----------------------------------------------------------- */

static char bl_path[600];               /* .../brightness of the chosen backlight */
static long bl_max;
static int dimmed;                      /* the screen is dimmed for idleness (see "dimming" below); bl_apply ends it */

static void bl_find(void)
{
	if (bl_path[0]) return;
	char dir[300];
	snprintf(dir, sizeof dir, "%s/class/backlight", p_sys);
	DIR *d = opendir(dir);
	if (!d) return;
	struct dirent *e;
	int best = -1;
	char best_name[256] = "";
	while ((e = readdir(d))) {
		if (e->d_name[0] == '.') continue;
		char p[600], type[32] = "";
		snprintf(p, sizeof p, "%s/%s/type", dir, e->d_name);
		FILE *f = fopen(p, "r");
		if (f) { if (fgets(type, sizeof type, f)) type[strcspn(type, "\n")] = 0; fclose(f); }
		int rank = !strcmp(type, "raw") ? 3 : !strcmp(type, "platform") ? 2 : 1;
		if (rank > best) { best = rank; snprintf(best_name, sizeof best_name, "%s", e->d_name); }
	}
	closedir(d);
	if (best < 0) return;
	snprintf(bl_path, sizeof bl_path, "%s/%s/brightness", dir, best_name);
	char p[600];
	snprintf(p, sizeof p, "%s/%s/max_brightness", dir, best_name);
	bl_max = read_long(p, 0);
	if (bl_max < 1) { bl_path[0] = 0; return; }
	say("backlight %s (0-%ld)", best_name, bl_max);
}

/* Steps are spaced for the eye (square law) between the lowest level (1% of the maximum, at least 1) and the maximum, so
   with 100 steps the low ones are still different from each other (as far as the hardware's own steps allow). */
static long bl_floor(void) { return bl_max / 100 > 1 ? bl_max / 100 : 1; }

static long bl_value(int step)
{
	double f = (double)step / BRIGHT_STEPS;
	long lo = bl_floor();
	long v = lround(lo + (double)(bl_max - lo) * f * f);
	if (v < lo) v = lo;
	if (v > bl_max) v = bl_max;
	return v;
}

static void bl_apply(void)
{
	bl_find();
	if (!bl_path[0]) return;
	if (!bright_step) {                     /* first run: start from where the screen is now */
		char p[600];
		snprintf(p, sizeof p, "%s", bl_path);
		long cur = read_long(p, bl_max);
		long lo = bl_floor();
		double f = bl_max > lo && cur > lo ? sqrt((double)(cur - lo) / (double)(bl_max - lo)) : 0;
		bright_step = (int)lround(BRIGHT_STEPS * f);
		if (bright_step < 1) bright_step = 1;
		if (bright_step > BRIGHT_STEPS) bright_step = BRIGHT_STEPS;
		return;
	}
	long target = bl_value(bright_step);
	if (read_long(bl_path, -1) != target) {
		char v[24];
		snprintf(v, sizeof v, "%ld", target);
		int r = write_file(bl_path, v);
		if (r) say("setting the brightness failed: %s", strerror(-r));
	}
	dimmed = 0;                             /* the user's level is on the screen (again) */
}

static void bright_key(int key)
{
	bl_find();
	if (!bl_path[0]) { osd("No screen brightness control", -1, -1); return; }
	if (!bright_step) bl_apply();
	if (key == KEY_BRIGHTNESSUP && bright_step < BRIGHT_STEPS) bright_step++;
	else if (key == KEY_BRIGHTNESSDOWN && bright_step > 1) bright_step--;
	bl_apply();
	char t[48];
	snprintf(t, sizeof t, "Brightness %d%%", bright_step);
	osd(t, bright_step, BRIGHT_STEPS);
	shell_osd("Brightness", bright_step, BRIGHT_STEPS);
	shell_brightness();
	save_soon();
}

/* ---- keyboard light ------------------------------------------------------------------------------------------------ */

/* The light is the kernel's "*::kbd_backlight" LED, the usual name on laptops. vpower sets it only from the quick panel's
   slider and the saved level at start; it no longer turns it off when idle. */
static char kbd_path[600];              /* .../brightness of the keyboard light, "" = none (yet) */
static long kbd_max;                    /* its max_brightness (3 on the Galaxy Book5 Pro: off, 1, 2, 3) */

static void kbd_find(void)
{
	if (kbd_path[0]) return;
	char dir[300];
	snprintf(dir, sizeof dir, "%s/class/leds", p_sys);
	DIR *d = opendir(dir);
	if (!d) return;
	struct dirent *e;
	while ((e = readdir(d))) {
		size_t n = strlen(e->d_name), s = strlen("::kbd_backlight");
		if (n <= s || strcmp(e->d_name + n - s, "::kbd_backlight")) continue;
		snprintf(kbd_path, sizeof kbd_path, "%s/%s/brightness", dir, e->d_name);
		char p[700];
		snprintf(p, sizeof p, "%s/%s/max_brightness", dir, e->d_name);
		kbd_max = read_long(p, 0);
		say("keyboard light %s (0-%ld)", e->d_name, kbd_max);
		break;
	}
	closedir(d);
	if (kbd_path[0] && kbd_saved >= 0 && kbd_max > 0) {      /* the level picked with the slider, kept across restarts */
		char t[24];
		snprintf(t, sizeof t, "%ld", kbd_saved > kbd_max ? kbd_max : (long)kbd_saved);
		int r = write_file(kbd_path, t);
		if (r) say("keyboard light: %s", strerror(-r));
	}
	if (kbd_path[0]) shell_kbd();
}

/* The quick panel's slider: "kbdlight N" sets the level now (0 = off), it is saved and comes back at
   the next start. "kbdlight get" (the panel opening) only asks: the light key may have changed it. */
static void kbd_set(long v)
{
	kbd_find();
	if (!kbd_path[0] || kbd_max <= 0) return;
	v = v < 0 ? 0 : v > kbd_max ? kbd_max : v;
	char t[24];
	snprintf(t, sizeof t, "%ld", v);
	int r = write_file(kbd_path, t);
	if (r) { say("keyboard light: %s", strerror(-r)); shell_kbd(); return; }
	last_input = now_ms();                  /* moving the slider is the user doing something */
	kbd_saved = (int)v;
	save_soon();
	shell_kbd();
}

/* The level for the quick panel's slider and the most it can be ("kbdlight LEVEL MAX"); nothing while there is no light. */
static void shell_kbd(void)
{
	if (!kbd_path[0] || kbd_max <= 0) return;
	long v = read_long(kbd_path, 0);
	shell_send("kbdlight %ld %ld", v < 0 ? 0 : v > kbd_max ? kbd_max : v, kbd_max);
}

/* ---- dimming ------------------------------------------------------------------------------------------------------ */

/* After idle_dim_s without a key, the mouse or the touchpad the screen dims to 30% of the user's level; the next input
   puts the level back. vpower reads only the keyboards, so the desktop is asked first how long the user has really done nothing
   (as for the lock), and while dimmed it is asked to say when the next input comes ("watch-input"; it answers "input").
   Not while a sound plays (a video): looked at again later, like the sleep timer. The saved level is not changed.
   The time is picked in Settings (Display and sound), "Never" turns it off. */
static int dim_test_ms;                 /* VPOWER_DIM_IDLE_MS in test mode: used in place of a dim time that is not 0 */
static int dim_done;                    /* looked at since the last input (or waking): nothing more until the next one */
static long long dim_wait_until;        /* a sound was playing: not before then */
static void desk_send(const char *word);
static int audio_playing(void);

static long long dim_due(void)
{
	if (!idle_dim_s || !bl_path[0] || !bright_step || dimmed || dim_done) return 0;
	long long d = last_input + (dim_test_ms > 0 ? dim_test_ms : idle_dim_s * 1000LL);
	return d > dim_wait_until ? d : dim_wait_until;
}

static void dim_now(void)
{
	if (audio_playing()) { dim_wait_until = now_ms() + idle_recheck_ms; return; }
	dim_done = 1;
	long v = bl_value(bright_step) * 3 / 10;
	if (v < bl_floor()) v = bl_floor();
	if (read_long(bl_path, -1) != v) {
		char t[24];
		snprintf(t, sizeof t, "%ld", v);
		int r = write_file(bl_path, t);
		if (r) { say("dimming the screen failed: %s", strerror(-r)); return; }
	}
	dimmed = 1;
	desk_send("watch-input");
}

/* Any input (a key here, or the desktop's "input"). */
static void dim_input(void)
{
	dim_done = 0;
	if (dimmed) bl_apply();
}

/* ---- the processor's energy preference ----------------------------------------------------------------------- */

/* The same on battery and on the charger, like Apple: "balance_performance" (Intel's balanced
   setting: boosts when something is done, settles when idle). Battery saving comes later with a Power Saver mode. */
static void cpu_epp(const char *value, int *done, int *failed);
static int sys_put(const char *rel, const char *value);

/* The processor's top speed in normal mode: 85 % on a computer with a battery. Turbo boost stays on, it only
   stops short of the hottest part. Power Saver does not touch this (it switches turbo off on top). A computer without a
   battery has a bigger cooler and no battery to spare: all of it. */
#define NORMAL_MAX_PERF "85"

static int has_battery(void)
{
	char dir[300];
	snprintf(dir, sizeof dir, "%s/class/power_supply", p_sys);
	DIR *d = opendir(dir);
	struct dirent *e;
	int found = 0;
	while (d && !found && (e = readdir(d))) {
		char p[600], type[32] = "", scope[32] = "";
		if (e->d_name[0] == '.') continue;
		snprintf(p, sizeof p, "%s/%s/type", dir, e->d_name);
		FILE *f = fopen(p, "re");
		if (f) { if (!fgets(type, sizeof type, f)) type[0] = 0; fclose(f); }
		snprintf(p, sizeof p, "%s/%s/scope", dir, e->d_name);
		if ((f = fopen(p, "re"))) { if (!fgets(scope, sizeof scope, f)) scope[0] = 0; fclose(f); }
		found = !strncmp(type, "Battery", 7) && strncmp(scope, "Device", 6);     /* ("Device": a wireless mouse's battery) */
	}
	if (d) closedir(d);
	return found;
}

static void cpu_energy(void)
{
	int done, failed;
	cpu_epp("balance_performance", &done, &failed);
	if (done || failed) say("processor energy preference: balanced on %d cores%s", done, failed ? " (some refused)" : "");
	const char *top = has_battery() ? NORMAL_MAX_PERF : "100";
	if (!sys_put("devices/system/cpu/intel_pstate/max_perf_pct", top)) say("processor top speed: %s %%", top);
	else say("processor top speed: could not be set (no intel_pstate max_perf_pct)");
}

/* USB devices that no driver serves may sleep. The kernel keeps every USB
   device that is not a hub awake unless told otherwise (other systems tell it with udev rules); on the laptop the fingerprint
   reader and the Bluetooth chip have no driver in Voidix, and while they were awake the USB controller never slept. A device
   is let sleep (power/control "auto") when it is not a hub and none of its interfaces has a driver; one with a driver is
   left to it. At start only (the laptop's own devices). */
static void usb_sleep_unused(void)
{
	char dir[400];
	snprintf(dir, sizeof dir, "%s/bus/usb/devices", p_sys);
	DIR *d = opendir(dir);
	if (!d) return;
	struct dirent *e;
	char done[256] = "";
	int n = 0;
	while ((e = readdir(d))) {
		const char *name = e->d_name;
		if (name[0] == '.' || strchr(name, ':') || !strncmp(name, "usb", 3) || strlen(name) > 32) continue;   /* (interfaces, root hubs) */
		char p[800], b[16] = "";
		snprintf(p, sizeof p, "%s/%s/bDeviceClass", dir, name);
		FILE *f = fopen(p, "r");
		if (!f) continue;
		if (!fgets(b, sizeof b, f)) b[0] = 0;
		fclose(f);
		if (!strncmp(b, "09", 2)) continue;                                    /* a hub */
		int iface = 0, driven = 0;
		size_t len = strlen(name);
		DIR *d2 = opendir(dir);
		struct dirent *i;
		while (d2 && (i = readdir(d2))) {
			if (strncmp(i->d_name, name, len) || i->d_name[len] != ':') continue;
			iface++;
			snprintf(p, sizeof p, "%s/%s/driver", dir, i->d_name);
			if (!access(p, F_OK)) driven = 1;
		}
		if (d2) closedir(d2);
		if (!iface || driven) continue;
		snprintf(p, sizeof p, "%s/%s/power/control", dir, name);
		f = fopen(p, "r");
		if (!f) continue;
		if (!fgets(b, sizeof b, f)) b[0] = 0;
		fclose(f);
		if (strncmp(b, "on", 2) || write_file(p, "auto")) continue;
		n++;
		if (strlen(done) + len + 2 < sizeof done) { if (done[0]) strcat(done, " "); strcat(done, name); }
	}
	closedir(d);
	if (n) say("USB devices without a driver may sleep: %s", done);
}

/* ---- Power Saver ----------------------------------------------------------------------------------------------- */

/* a mode that selected manually (the quick panel tile or Settings) and that stays selected.
   What it changes (supported features):
     - the processor's energy preference "power" instead of "balance_performance" (what power-profiles-daemon uses too);
     - turbo boost off (intel_pstate no_turbo; cpufreq/boost with AMD's and the older drivers);
     - the processor budget of every app halved (cpu.max: 2 cores' worth instead of 4 of the 8, or of all for a game); vapp gives the lower budget to apps
       that start while the flag file exists;
     - the PCIe links and the disk saving as much as they can: the ASPM policy "powersupersave", and runtime power
       management "auto" for the PCI devices that had it "on".
   (Wi-Fi power saving is on all the time in this kernel, so it is not part of it.) Before it changes anything vpower writes
   down what was there in a file under /run (it survives a restart of vpower, not a reboot); switching Power Saver off puts
   exactly that back. Every part is tried on its own, and a part the machine refuses is only noted in the log. */

#define GAME_BUDGET   "max 100000"          /* (the others: lib/cpu_budget.h, the same as in vapp) */
static long threads;                        /* the processor's; a test may say how many */

static void saver_path(char *out, size_t n, const char *name) { snprintf(out, n, "%s/%s", p_sock_dir, name); }

static int sys_put(const char *rel, const char *value)
{
	char p[500];
	snprintf(p, sizeof p, "%s/%s", p_sys, rel);
	return write_file(p, value);
}

/* The processor's energy preference on every core (as many as took it, and as many as refused). */
static void cpu_epp(const char *value, int *done, int *failed)
{
	*done = *failed = 0;
	for (int c = 0; c < 256; c++) {
		char p[400];
		snprintf(p, sizeof p, "%s/devices/system/cpu/cpu%d/cpufreq/energy_performance_preference", p_sys, c);
		if (access(p, F_OK)) { if (c > 64) break; continue; }
		if (write_file(p, value)) (*failed)++; else (*done)++;
	}
}

/* The word in [brackets] of the ASPM policy file ("default performance [powersave] powersupersave"). */
static int aspm_current(char *out, size_t n)
{
	char p[400], b[200];
	snprintf(p, sizeof p, "%s/module/pcie_aspm/parameters/policy", p_sys);
	FILE *f = fopen(p, "r");
	if (!f) return -1;
	int ok = 0;
	if (fgets(b, sizeof b, f)) {
		char *s = strchr(b, '['), *e = s ? strchr(s, ']') : NULL;
		if (s && e && (size_t)(e - s - 1) < n) { memcpy(out, s + 1, (size_t)(e - s - 1)); out[e - s - 1] = 0; ok = 1; }
	}
	fclose(f);
	return ok ? 0 : -1;
}

/* Write down what is there now, unless that was done before (Power Saver is already on, or vpower was restarted). */
static void saver_note_before(void)
{
	char np[300];
	saver_path(np, sizeof np, "saver-before");
	if (!access(np, F_OK)) return;
	FILE *f = fopen(np, "w");
	if (!f) { say("power saver: cannot write down the settings it changes: %s", strerror(errno)); return; }
	char w[64], p[800];
	if (!aspm_current(w, sizeof w)) fprintf(f, "aspm %s\n", w);
	snprintf(p, sizeof p, "%s/devices/system/cpu/intel_pstate/no_turbo", p_sys);
	long t = read_long(p, -1);
	if (t == 0 || t == 1) fprintf(f, "turbo %ld\n", t);
	snprintf(p, sizeof p, "%s/devices/system/cpu/cpufreq/boost", p_sys);
	t = read_long(p, -1);
	if (t == 0 || t == 1) fprintf(f, "boost %ld\n", t);
	char dir[400];
	snprintf(dir, sizeof dir, "%s/bus/pci/devices", p_sys);
	DIR *d = opendir(dir);
	struct dirent *e;
	while (d && (e = readdir(d))) {
		if (e->d_name[0] == '.' || strlen(e->d_name) > 32) continue;
		snprintf(p, sizeof p, "%s/%s/power/control", dir, e->d_name);
		FILE *c = fopen(p, "r");
		if (!c) continue;
		char b[16] = "";
		if (fgets(b, sizeof b, c) && !strncmp(b, "on", 2)) fprintf(f, "pci %s\n", e->d_name);
		fclose(c);
	}
	if (d) closedir(d);
	fclose(f);
}

/* Does the app's .app file say `cpu = all` together with `user = root`? Then vapp gave its group no processor budget and Power Saver leaves it so (vapp checks that a root app is one of the packages' own; an
   app that only claims it runs as its own user with the normal budget, which this does not change back). `cpu = game`: a game, which
   has the whole processor while Power Saver is off. Looked for as vapp does it: the system's apps first, then those of the Apps app. */
enum { CPU_NORMAL, CPU_UNLIMITED, CPU_GAME };
static int app_cpu(const char *id)
{
	char p[400], line[256];
	const char *dir = getenv("VPOWER_APPS") ? getenv("VPOWER_APPS") : "/usr/share/apps";
	const char *add = getenv("VPOWER_ADDONS") ? getenv("VPOWER_ADDONS") : "/var/apps";
	snprintf(p, sizeof p, "%s/%.64s.app", dir, id);
	FILE *f = fopen(p, "re");
	if (!f) { snprintf(p, sizeof p, "%s/%.64s.app", add, id); f = fopen(p, "re"); }
	if (!f) return CPU_NORMAL;
	int all = 0, game = 0, root = 0;
	while (fgets(line, sizeof line, f)) {
		char k[32], v[32];
		if (sscanf(line, " %31[a-z] = %31s", k, v) != 2) continue;
		if (!strcmp(k, "cpu")) { all = !strcmp(v, "all"); game = !strcmp(v, "game"); }
		if (!strcmp(k, "user")) root = !strcmp(v, "root");
	}
	fclose(f);
	return all && root ? CPU_UNLIMITED : game ? CPU_GAME : CPU_NORMAL;
}

/* The apps' processor budget (cpu.max of every app's group). */
static int saver_budgets(int saver)
{
	char dir[400];
	snprintf(dir, sizeof dir, "%s/fs/cgroup/apps", p_sys);
	DIR *d = opendir(dir);
	if (!d) return 0;
	struct dirent *e;
	int n = 0;
	while ((e = readdir(d))) {
		int kind = e->d_name[0] == '.' ? CPU_UNLIMITED : app_cpu(e->d_name);
		if (kind == CPU_UNLIMITED) continue;
		char p[800];
		snprintf(p, sizeof p, "%s/%s/cpu.max", dir, e->d_name);
		if (!write_file(p, kind == CPU_GAME && !saver ? GAME_BUDGET : cpu_budget_text(threads, saver))) n++;
	}
	closedir(d);
	return n;
}

/* The settings written down by saver_note_before: call back for each line. */
static void saver_each_note(void (*fn)(const char *key, const char *val, void *arg), void *arg)
{
	char np[300];
	saver_path(np, sizeof np, "saver-before");
	FILE *f = fopen(np, "r");
	if (!f) return;
	char line[128];
	while (fgets(line, sizeof line, f)) {
		char key[16], val[96];
		if (sscanf(line, "%15s %95s", key, val) == 2) fn(key, val, arg);
	}
	fclose(f);
}

static void saver_apply_note(const char *key, const char *val, void *arg)
{
	int *n = arg;
	if (!strcmp(key, "pci")) {                       /* the devices that had it "on" */
		char rel[200];
		snprintf(rel, sizeof rel, "bus/pci/devices/%s/power/control", val);
		if (!sys_put(rel, "auto")) (*n)++;
	}
}

static void saver_restore_note(const char *key, const char *val, void *arg)
{
	int *n = arg;
	if (!strcmp(key, "pci")) {
		char rel[200];
		snprintf(rel, sizeof rel, "bus/pci/devices/%s/power/control", val);
		if (!sys_put(rel, "on")) (*n)++;
	} else if (!strcmp(key, "aspm")) sys_put("module/pcie_aspm/parameters/policy", val);
	else if (!strcmp(key, "turbo")) sys_put("devices/system/cpu/intel_pstate/no_turbo", val);
	else if (!strcmp(key, "boost")) sys_put("devices/system/cpu/cpufreq/boost", val);
}

/* The processor's part of Power Saver. Returns whether turbo boost is off; the cores that took the preference are counted. */
static int saver_processor(int *done, int *failed)
{
	cpu_epp("power", done, failed);
	int turbo = !sys_put("devices/system/cpu/intel_pstate/no_turbo", "1");
	return turbo | !sys_put("devices/system/cpu/cpufreq/boost", "0");
}

/* Power Saver makes the password check on the lock screen take almost twice as long. So the processor's part of it pauses while vterm checks
   one: that costs the battery half a joule more, and a person waits for it. It comes back when vterm says so, and in any case after 5 s. */
static long long full_speed_until;          /* 0: no pause */

static void full_speed_note(const char *key, const char *val, void *arg)
{
	(void)arg;
	if (!strcmp(key, "turbo")) sys_put("devices/system/cpu/intel_pstate/no_turbo", val);
	else if (!strcmp(key, "boost")) sys_put("devices/system/cpu/cpufreq/boost", val);
}

static void full_speed(int on)
{
	int done, failed;
	if (on ? !saver : !full_speed_until) return;
	full_speed_until = on ? now_ms() + (testing ? 1000 : 5000) : 0;
	if (!on) { if (saver) saver_processor(&done, &failed); return; }
	cpu_epp("balance_performance", &done, &failed);
	saver_each_note(full_speed_note, NULL);
}

static void saver_enter(void)
{
	saver_note_before();
	char flag[300];
	saver_path(flag, sizeof flag, "saver");
	int fd = open(flag, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);   /* first: apps that start from now on get the lower budget */
	if (fd >= 0) close(fd);
	int done, failed, turbo = saver_processor(&done, &failed);
	int apps = saver_budgets(1);
	int aspm = !sys_put("module/pcie_aspm/parameters/policy", "powersupersave");
	int pci = 0;
	saver_each_note(saver_apply_note, &pci);
	say("power saver on: processor preference \"power\" on %d cores%s, turbo %s, %d apps limited, PCIe link saving %s, %d PCI devices on auto",
	    done, failed ? " (some refused)" : "", turbo ? "off" : "(refused)", apps, aspm ? "on" : "(refused)", pci);
}

static void saver_leave(void)
{
	char flag[300], np[300];
	saver_path(flag, sizeof flag, "saver");
	saver_path(np, sizeof np, "saver-before");
	unlink(flag);                                     /* first: apps that start from now on get the normal budget */
	int done, failed;
	cpu_epp("balance_performance", &done, &failed);
	int had_note = !access(np, F_OK);
	int pci = 0;
	saver_each_note(saver_restore_note, &pci);
	if (!had_note) { sys_put("devices/system/cpu/intel_pstate/no_turbo", "0"); sys_put("devices/system/cpu/cpufreq/boost", "1"); }
	int apps = saver_budgets(0);
	unlink(np);
	say("power saver off: processor balanced on %d cores%s, %d apps back to the normal budget, %d PCI devices back on", done,
	    failed ? " (some refused)" : "", apps, pci);
}

/* ---- battery -------------------------------------------------------------- */

static void battery_limit(void)
{
	char dir[300];
	snprintf(dir, sizeof dir, "%s/class/power_supply", p_sys);
	DIR *d = opendir(dir);
	int done = 0;
	if (d) {
		struct dirent *e;
		while ((e = readdir(d))) {
			if (e->d_name[0] == '.') continue;
			char p[600];
			snprintf(p, sizeof p, "%s/%s/charge_control_end_threshold", dir, e->d_name);
			if (access(p, F_OK)) continue;
			int r = write_file(p, "100");
			if (r) say("battery %s: charge limit not set: %s", e->d_name, strerror(-r));
			else { say("battery %s: charge limit 100%%", e->d_name); done = 1; }
		}
		closedir(d);
	}
	if (!done) say("no battery charge limit control found");
}

/* ---- what the desktop shell may ask ------------------------------------------ */

static int power_off_sent;

/* Ask process 1 to power off (or restart), once. `who` is named in the log. by_click: the person clicked it in the desktop, so
   this start counts as a good one, even within its first seconds (lib/shutdown.h). */
static void request_shutdown(int restart, const char *who, int by_click)
{
	if (power_off_sent) return;
	power_off_sent = 1;
	say("%s: %s%s", who, restart ? "restarting" : "powering off", by_click ? " (by a click: this start worked)" : "");
	save_state();
	int sig = restart ? SIGTERM : SIGUSR2;
	if (testing || (by_click && !sigqueue(1, sig, (union sigval){ .sival_int = SHUTDOWN_BY_CLICK }))) return;
	if (kill(1, sig)) say("cannot ask init to %s: %s", restart ? "restart" : "power off", strerror(errno));
}

/* Documents that are not saved: only the desktop shell knows of them (it sees the windows' titles) and it can ask. So the power
   button and Settings go through it ("ask poweroff"). It answers at once: "poweroff" or "reboot" (nothing to ask about),
   or "asking": its question is on the screen, "asked" when that closes without going on. No answer: the button works anyway,
   as it does when nobody can see a question: the lock screen, the rescue terminal, no desktop. */
#define ASK_ANSWER_MS 1500
static long long ask_until;             /* the shell must have answered by then (0: nothing asked) */
static int ask_restart, ask_shown;      /* what was asked for; its question is on the screen: the button, pressed again, goes ahead */
static int ask_button;                  /* asked by the power button */

static void ask_shutdown(int restart, const char *who, int button)
{
	int can = 0;
	for (int i = 0; i < SHELLS; i++) can |= shells[i].fd >= 0 && shells[i].asks;
	if (!can || locked || owner != OWN_DESK || (button && (ask_until || ask_shown))) { request_shutdown(restart, who, 0); return; }
	if (power_off_sent || ask_until) return;
	ask_restart = restart;
	ask_button = button;
	ask_until = now_ms() + ASK_ANSWER_MS;
	say("%s: the desktop looks for work that is not saved", who);
	shell_send("ask %s%s", restart ? "reboot" : "poweroff", button ? " button" : "");
}

static void lock_screen(const char *why);
static void sleep_now(int for_lid);

static void handle_shell_line(struct shell_client *c, char *line)
{
	int v;
	char word[16];
	if (sscanf(line, "%15s %d", word, &v) == 2 && !strcmp(word, "volume")) {
		volume = v < 0 ? 0 : v > 100 ? 100 : v;
		muted = 0;                                       /* moving the slider unmutes */
		snd_find();
		snd_apply_volume();
		shell_volume();
		save_soon();
	} else if (sscanf(line, "%15s %d", word, &v) == 2 && !strcmp(word, "mute")) {
		muted = v != 0;
		snd_find();
		snd_apply_volume();
		shell_volume();
		save_soon();
	} else if (sscanf(line, "%15s %d", word, &v) == 2 && !strcmp(word, "brightness")) {
		bl_find();
		if (!bl_path[0]) return;
		bright_step = v < 1 ? 1 : v > BRIGHT_STEPS ? BRIGHT_STEPS : v;
		bl_apply();
		shell_brightness();
		save_soon();
	} else if (sscanf(line, "%15s %d", word, &v) == 2 && !strcmp(word, "kbdlight")) {
		kbd_set(v);
	} else if (!strcmp(line, "kbdlight get")) {
		kbd_find();
		shell_kbd();
	} else if (sscanf(line, "%15s %d", word, &v) == 2 && !strcmp(word, "airplane")) {
		if ((v != 0) != airplane) set_airplane(v != 0, 0);
	} else if (sscanf(line, "%15s %d", word, &v) == 2 && !strcmp(word, "mic")) {
		mic_set(v != 0);
	} else if (sscanf(line, "%15s %d", word, &v) == 2 && !strcmp(word, "powersaver")) {
		if ((v != 0) != saver) {
			saver = v != 0;
			if (saver) saver_enter(); else saver_leave();
			shell_saver();
			desk_saver();
			save_soon();
		}
	} else if (sscanf(line, "idle lock %d", &v) == 1 || sscanf(line, "idle sleep %d", &v) == 1 || sscanf(line, "idle dim %d", &v) == 1) {
		v = v < 0 ? 0 : v > 86400 ? 86400 : v;
		if (!strncmp(line, "idle lock", 9)) idle_lock_s = v;
		else if (!strncmp(line, "idle dim", 8)) {
			idle_dim_s = v;
			dim_wait_until = 0;
			dim_done = 0;                            /* counts again from now (last_input, below) */
			if (!v && dimmed) bl_apply();            /* turned off while dimmed: the user's level at once */
		}
		else idle_sleep_s = v;
		last_input = now_ms();                           /* the new time counts from now */
		shell_idle();
		save_soon();
	} else if (!strcmp(line, "wifi on") || !strcmp(line, "wifi off")) {
		wifi_user_off = line[6] == 'f';
		if (net_running) wifi_pause("user", wifi_user_off);
		net_services();
		wifi_poll_at = now_ms();
	} else if (!strcmp(line, "poweroff") || !strcmp(line, "reboot")) {
		/* Home, Settings, or the shell's question: a click. But not the shell's answer to the power button, which comes by itself
		   when there is nothing to ask about: people press that button too when the screen stays black. */
		request_shutdown(line[0] == 'r', "desktop shell", !(ask_until && ask_button));
	}
	else if (!strcmp(line, "ask poweroff") || !strcmp(line, "ask reboot")) ask_shutdown(line[4] == 'r', "Settings", 0);
	else if (!strcmp(line, "asks")) c->asks = 1;
	else if (!strcmp(line, "asking")) { ask_until = 0; ask_shown = 1; }
	else if (!strcmp(line, "asked")) ask_shown = 0;
	else if (!strcmp(line, "lock")) { if (!locked) lock_screen("desktop shell"); }
	else if (!strcmp(line, "sleep")) sleep_now(0);
}

static void shell_read(int i)
{
	struct shell_client *c = &shells[i];
	if (c->fd < 0) return;
	ssize_t n = recv(c->fd, c->in + c->inlen, sizeof c->in - 1 - c->inlen, MSG_DONTWAIT);
	if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) { close(c->fd); c->fd = -1; c->inlen = 0; if (c->asks) c->asks = ask_shown = 0; say("desktop client %d gone", i); return; }
	if (n < 0) return;
	c->inlen += n;
	char *nl;
	while (c->fd >= 0 && (nl = memchr(c->in, '\n', c->inlen))) {
		char line[sizeof c->in];                       /* out of the buffer first: handling a line may read more, or close the connection */
		size_t used = nl - c->in + 1;
		memcpy(line, c->in, used);
		line[used - 1] = 0;
		memmove(c->in, c->in + used, c->inlen - used);
		c->inlen -= used;
		handle_shell_line(c, line);
	}
	if (c->fd >= 0 && c->inlen == sizeof c->in - 1) c->inlen = 0;
}

static void accept_shell(void)
{
	int fd = accept4(shell_listen_fd, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);
	if (fd < 0) return;
	struct ucred cr;
	socklen_t l = sizeof cr;
	if (!testing && (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cr, &l) || cr.uid != 0)) { close(fd); return; }
	int slot = -1;
	for (int i = 0; i < SHELLS && slot < 0; i++) if (shells[i].fd < 0) slot = i;
	if (slot < 0) {                                  /* both taken: the older one goes (a restarted shell replaces its dead one) */
		slot = shells[0].since <= shells[1].since ? 0 : 1;
		close(shells[slot].fd);
	}
	shells[slot].fd = fd;
	shells[slot].inlen = 0;
	if (shells[slot].asks) shells[slot].asks = ask_shown = 0;
	shells[slot].since = now_ms();
	say("desktop client connected");
	shell_volume();
	shell_brightness();
	shell_airplane();
	shell_idle();
	shell_saver();
	shell_mic();
	shell_kbd();
	wifi_publish(1);
	wifi_poll_at = 0;
	if (announce_restart) { shell_send("notice restarted"); announce_restart = 0; }
}

/* ---- sleep and lock -------------------------------------------------------- */

static int lid_fd = -1;
static long long woke_at;               /* when the last sleep ended */
static int power_pressed_awake;         /* a power press arrived on waking */

static int lid_closed(void)
{
	if (lid_fd < 0) return 0;
	unsigned long sw[(SW_MAX + 8 * sizeof(long)) / (8 * sizeof(long))] = { 0 };
	if (ioctl(lid_fd, EVIOCGSW(sizeof sw), sw) < 0) return 0;
	return (sw[SW_LID / (8 * sizeof(long))] >> (SW_LID % (8 * sizeof(long)))) & 1;
}

static void handle_vterm_line(char *line)
{
	if (!strcmp(line, "checking")) full_speed(1);
	else if (!strcmp(line, "checked")) full_speed(0);       /* a wrong password */
	else if (!strcmp(line, "unlocked")) {
		if (full_speed_until) full_speed_until = now_ms() + 300;      /* the desktop's first picture is made at full speed too */
		if (locked) say("unlocked");
		locked = 0;
		last_input = now_ms();                          /* typing the password is the user doing something: the idle times start again */
		wifi_pause("sleep", 0);
		want_settle = 1;                                /* the desktop may come back now */
		if (crash_hold && !crash_restart_at && desk_fd < 0) vterm_send("crash %d 0", crash_count);
	} else if (!strcmp(line, "locked")) {
		ack_locked = 1;
		if (!locked) {                                  /* vterm is showing the lock screen and we did not know (vpower was restarted) */
			locked = 1;
			ack_hidden = -1;                            /* an answer to "hide": no */
			relock = 1;                                 /* the main loop makes sure of the rest (the desktop off the screen, Wi-Fi paused) */
			say("vterm says the screen is locked");
		}
	} else if (!strcmp(line, "hidden")) ack_hidden = 1;
	else if (!strcmp(line, "shown") || !strcmp(line, "failed")) ack_shown = 1;
	else if (!strcmp(line, "restart")) crash_restart_now = 1;
	else if (!strcmp(line, "stay")) {
		if (crash_restart_at) say("a key was pressed: the desktop stays stopped (vinit restart vcomp starts it)");
		crash_restart_at = 0;
	}
}

/* Read what vterm sent (non-blocking). */
static void vterm_read(void)
{
	if (vterm_fd < 0) return;
	ssize_t n = recv(vterm_fd, vterm_in + vterm_inlen, sizeof vterm_in - 1 - vterm_inlen, MSG_DONTWAIT);
	if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) { close(vterm_fd); vterm_fd = -1; vterm_inlen = 0; return; }
	if (n < 0) return;
	vterm_inlen += n;
	char *nl;
	while (vterm_fd >= 0 && (nl = memchr(vterm_in, '\n', vterm_inlen))) {
		char line[sizeof vterm_in];                    /* out of the buffer first (see shell_read) */
		size_t used = nl - vterm_in + 1;
		memcpy(line, vterm_in, used);
		line[used - 1] = 0;
		memmove(vterm_in, vterm_in + used, vterm_inlen - used);
		vterm_inlen -= used;
		handle_vterm_line(line);
	}
	if (vterm_inlen == sizeof vterm_in - 1) vterm_inlen = 0;
}

/* ---- who has the screen ------------------------------------------------------------------------------ */

static void desk_send(const char *word)
{
	if (desk_fd < 0) return;
	char b[32];
	int n = snprintf(b, sizeof b, "%s\n", word);
	if (send(desk_fd, b, n, MSG_NOSIGNAL | MSG_DONTWAIT) < 0 && errno != EAGAIN) say("cannot talk to the desktop: %s", strerror(errno));
}

/* Ask process 1 to start the desktop (again). */
static void restart_desktop(void)
{
	crash_restart_at = 0;
	crash_restart_now = 0;
	say("starting the desktop again");
	FILE *f = fopen(p_request, "w");
	if (f) { fputs("restart vcomp\n", f); fclose(f); }
	else say("cannot write %s: %s", p_request, strerror(errno));
	if (!testing && kill(1, SIGHUP)) say("cannot ask init to start the desktop: %s", strerror(errno));
	start_wait_until = now_ms() + 15000;
	announce_restart = 1;
}

/* The desktop is gone: it said "bye" (clean), or it just vanished or was stopped (a crash). */
static void desktop_gone(int clean, const char *why)
{
	if (desk_fd >= 0) close(desk_fd);
	desk_fd = -1;
	desk_pid = 0;
	desk_inlen = 0;
	int had_screen = owner == OWN_DESK;
	owner = OWN_TERM;
	if (clean) {
		say("the desktop ended");
		if (had_screen && !locked) vterm_send("show");
		return;
	}
	long long t = now_ms();
	int recent = 0;
	for (int i = 0; i < 3; i++) {
		if (crash_times[i] && t - crash_times[i] < 60000) recent++;
		else crash_times[i] = 0;
	}
	crash_times[2] = crash_times[1];
	crash_times[1] = crash_times[0];
	crash_times[0] = t;
	recent++;
	crash_count = recent;
	crash_hold = 1;
	rescue = 0;
	start_wait_until = 0;
	say("the desktop %s (%d within a minute)", why, recent);
	if (locked) {                                      /* nobody sees the screen: start it again at once; it waits for the unlock */
		if (recent < 3) restart_desktop();
		else crash_restart_at = 0;
		return;
	}
	if (recent >= 3) {
		crash_restart_at = 0;
		say("not starting the desktop again by itself (vinit restart vcomp does)");
		vterm_send("crash %d 0", recent);
	} else {
		crash_restart_at = now_ms() + 6500;
		vterm_send("crash %d 5", recent);
	}
}

static void kill_desktop(const char *why);
static void idle_answer(long long ms);

/* Power Saver to the desktop: the compositor then draws at most 60 frames a second (the panel offers
   only its 120 Hz mode). Sent when the desktop says hello and whenever Power Saver changes. */
static void desk_saver(void) { desk_send(saver ? "saver 1" : "saver 0"); }

static void handle_desk_line(char *line)
{
	if (!strncmp(line, "hello ", 6)) {
		start_wait_until = 0;
		crash_hold = 0;
		crash_restart_at = 0;
		desk_bye = 0;
		if (!strcmp(line + 6, "active")) {               /* vpower started after the desktop did */
			if (owner != OWN_DESK) { owner = OWN_DESK; vterm_send("hide"); }   /* (vterm refuses if its lock screen is up, and says so) */
		} else owner = OWN_TERM;
		say("desktop says hello (%s)", line + 6);
		desk_saver();
		want_settle = 1;
	} else if (!strcmp(line, "taken")) {
		ack_taken = 1;
		if (owner != OWN_DESK) {                          /* it took the screen without being asked */
			if (locked) { kill_desktop("took the screen while it was locked and was stopped"); return; }
			owner = OWN_DESK;
			vterm_send("hide");
		}
	} else if (!strcmp(line, "failed")) ack_taken = -1;
	else if (!strcmp(line, "released")) ack_released = 1;
	else if (!strcmp(line, "bye")) desk_bye = 1;
	else if (!strncmp(line, "idle ", 5)) idle_answer(atoll(line + 5));
	else if (!strcmp(line, "input")) {                   /* the next input after "watch-input" (the mouse or touchpad, say) */
		last_input = now_ms();
		dim_input();
	}
}

static void desk_read(void)
{
	if (desk_fd < 0) return;
	ssize_t n = recv(desk_fd, desk_in + desk_inlen, sizeof desk_in - 1 - desk_inlen, MSG_DONTWAIT);
	if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) { desktop_gone(desk_bye, "stopped by itself"); return; }
	if (n < 0) return;
	desk_inlen += n;
	char *nl;
	while (desk_fd >= 0 && (nl = memchr(desk_in, '\n', desk_inlen))) {
		/* Out of the buffer first: handling a line may stop the desktop (which empties the buffer; the old order then
		   moved a "negative" amount of memory and vpower crashed: found by the review's memory checker, 2026-11). */
		char line[sizeof desk_in];
		size_t used = nl - desk_in + 1;
		memcpy(line, desk_in, used);
		line[used - 1] = 0;
		memmove(desk_in, desk_in + used, desk_inlen - used);
		desk_inlen -= used;
		handle_desk_line(line);
	}
	if (desk_inlen == sizeof desk_in - 1) desk_inlen = 0;
}

/* Wait until *flag is set by an answer from vterm or the desktop, at most ms. Stops early if *conn (the connection
   the answer should come on) closes. Returns 1 if the answer came. */
static int wait_ack(int *flag, int *conn, int ms)
{
	long long until = now_ms() + ms;
	while (!*flag && *conn >= 0) {
		long long d = until - now_ms();
		if (d <= 0) return 0;
		struct pollfd p[2];
		int n = 0;
		if (vterm_fd >= 0) p[n++] = (struct pollfd){ .fd = vterm_fd, .events = POLLIN };
		if (desk_fd >= 0) p[n++] = (struct pollfd){ .fd = desk_fd, .events = POLLIN };
		if (!n) return 0;
		poll(p, n, d > 100 ? 100 : (int)d);
		vterm_read();
		desk_read();
	}
	return *flag != 0;
}

/* A desktop that does not do what it is asked is stopped: a stuck desktop must never keep the screen or the keys. */
static void kill_desktop(const char *why)
{
	if (desk_pid > 1 && desk_pid != getpid()) kill(desk_pid, SIGKILL);
	desktop_gone(0, why);
}

/* Take the screen from the desktop (for the terminal, the lock screen): it lets go, or it is stopped. */
static void release_desktop(void)
{
	if (owner != OWN_DESK) return;
	if (desk_fd < 0) { owner = OWN_TERM; return; }
	ack_released = 0;
	desk_send("release");
	if (!wait_ack(&ack_released, &desk_fd, 2000) && desk_fd >= 0) kill_desktop("did not give up the screen in time and was stopped");
	owner = OWN_TERM;
}

/* The terminal closes its display, the desktop takes the screen. */
static void give_to_desktop(void)
{
	say("giving the screen to the desktop");
	if (vterm_fd >= 0) {
		ack_hidden = 0;
		vterm_send("hide");
		if (!wait_ack(&ack_hidden, &vterm_fd, 1000)) say("vterm did not answer to hide: going on");
		if (ack_hidden < 0 || locked) { say("the screen is locked: the desktop waits for the password"); return; }
	}
	ack_taken = 0;
	owner = OWN_DESK;                                   /* from now on the screen is the desktop's (undone if it fails) */
	desk_send("take");
	/* From the stick the programs are read slowly, and graphics drivers may still be starting. */
	if (wait_ack(&ack_taken, &desk_fd, live ? 90000 : access(p_pc, F_OK) == 0 ? 60000 : 10000) && ack_taken > 0) say("the desktop has the screen");
	else if (desk_fd >= 0) kill_desktop("did not take the screen and was stopped");
	/* else it went away meanwhile: desktop_gone has told vterm */
}

/* Who should have the screen now? Called when something changed. */
static void settle(void)
{
	static int busy;
	if (busy) return;
	busy = 1;
	want_settle = 0;
	if (desk_fd >= 0 && owner == OWN_TERM && !locked && !rescue && !crash_hold) give_to_desktop();
	busy = 0;
}

/* Lock now: the desktop gives up the screen and vterm shows the lock screen. */
static void lock_screen(const char *why)
{
	if (live) { say("%s: not from the USB stick", why); return; }
	say("%s: locking", why);
	locked = 1;
	release_desktop();
	ack_locked = 0;
	vterm_send("lock");
	wait_ack(&ack_locked, &vterm_fd, 1500);
	wifi_pause("sleep", 1);
}

/* Ctrl+Alt+F2 (to_terminal) and Ctrl+Alt+F1: the rescue terminal by hand. Not while the screen is locked. */
static void rescue_key(int to_terminal)
{
	if (locked) { say("screen is locked: the rescue keys are ignored"); return; }
	if (to_terminal) {
		if (rescue && owner == OWN_TERM) return;
		say("rescue terminal asked for");
		rescue = 1;
		if (owner == OWN_DESK) {
			release_desktop();
			if (owner == OWN_TERM && !crash_hold) { ack_shown = 0; vterm_send("show"); wait_ack(&ack_shown, &vterm_fd, 1000); }
		} else if (!crash_hold) vterm_send("show");           /* (at start-up vterm still waits for the desktop) */
	} else if (rescue) {
		say("desktop asked for");
		rescue = 0;
		want_settle = 1;
	}
}

static void accept_desktop(void)
{
	int fd = accept4(desk_listen_fd, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);
	if (fd < 0) return;
	struct ucred cr;
	socklen_t l = sizeof cr;
	if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cr, &l) || (!testing && cr.uid != 0)) { close(fd); return; }
	if (desk_fd >= 0) close(desk_fd);                    /* a second desktop replaces the first */
	desk_fd = fd;
	desk_pid = cr.pid;
	desk_inlen = 0;
	desk_bye = 0;
	say("desktop connected (process %d)", (int)cr.pid);
}

static void process_pending_input(void);

static int freeze(void)
{
	sync();
	long long t0 = now_ms();
	int r = write_file(p_power_state, "freeze");
	woke_at = now_ms();
	if (r) say("could not sleep: %s", strerror(-r));
	else say("woke up after %lld s", (woke_at - t0) / 1000);
	return r;
}

/* Lock, then sleep. With the lid (for_lid) it goes back to sleep if something wakes it while the lid is still closed. */
static void sleep_now(int for_lid)
{
	if (live) { say("%s: not from the USB stick", for_lid ? "lid closed" : "sleep asked for"); return; }      /* (it may be pulled out while asleep, or be installing) */
	lock_screen(for_lid ? "lid closed: locking and sleeping" : "sleep asked for: locking and sleeping");
	/* Give vterm a moment to draw the lock screen before the screen goes. */
	struct timespec t = { 0, 150 * 1000 * 1000 };
	nanosleep(&t, NULL);
	for (;;) {
		long long start = now_ms();
		power_pressed_awake = 0;
		int r = freeze();
		if (r) break;
		process_pending_input();
		dim_done = 0;
		vterm_send("wake");
		bl_apply();
		if (saver) saver_enter();                        /* the kernel may have put some settings back while asleep */
		if (!for_lid || !lid_closed() || power_pressed_awake) break;
		if (now_ms() - start < 1000) { struct timespec s = { 1, 0 }; nanosleep(&s, NULL); }
		say("woken with the lid still closed: sleeping again");
	}
}

static void lid_closed_sleep(void) { sleep_now(1); }

/* ---- input ------------------------------------------------------------------ */

#define MAX_IN 24
static struct { int fd; int is_lid; } in_dev[MAX_IN];
static int nin;
static int inotify_fd = -1;
static int fake_fd = -1;                /* test mode: text lines instead of evdev */

static int test_bit(const unsigned long *a, int bit) { return (a[bit / (8 * sizeof(long))] >> (bit % (8 * sizeof(long)))) & 1; }

static int wanted_key(int k)
{
	switch (k) {
	case KEY_POWER: case KEY_VOLUMEUP: case KEY_VOLUMEDOWN: case KEY_MUTE:
	case KEY_BRIGHTNESSUP: case KEY_BRIGHTNESSDOWN: case KEY_MICMUTE:
	case KEY_RFKILL: case KEY_WLAN:
		return 1;
	}
	return 0;
}

/* What a device can do, from /sys (hex words, the highest first). -1: not readable. */
static int caps(const char *event, const char *what, unsigned long *bits, size_t words)
{
	char p[600], b[1024];
	snprintf(p, sizeof p, "%s/class/input/%s/device/capabilities/%s", p_sys, event, what);
	int fd = open(p, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	ssize_t n = read(fd, b, sizeof b - 1);
	close(fd);
	if (n <= 0) return -1;
	b[n] = 0;
	memset(bits, 0, words * sizeof *bits);
	for (size_t w = 0; w < words; w++) {
		while (n > 0 && (b[n - 1] == ' ' || b[n - 1] == '\n')) b[--n] = 0;
		if (!n) break;
		while (n > 0 && b[n - 1] != ' ') n--;
		bits[w] = strtoul(b + n, NULL, 16);
	}
	return 0;
}

/* Keyboards too: the rescue keys and Windows+L are read here, not in the desktop, so they work when it is stuck. */
static int useful(const unsigned long *keys, const unsigned long *sws)
{
	for (int k = 0; k < KEY_MAX; k++)
		if (test_bit(keys, k) && wanted_key(k)) return 1;
	return test_bit(sws, SW_LID) || (test_bit(keys, KEY_LEFTCTRL) && test_bit(keys, KEY_F2) && test_bit(keys, KEY_L));
}

static void add_input(const char *name)
{
	if (strncmp(name, "event", 5) || nin >= MAX_IN) return;
	unsigned long keys[(KEY_MAX + 8 * sizeof(long)) / (8 * sizeof(long))] = { 0 };
	unsigned long sws[(SW_MAX + 8 * sizeof(long)) / (8 * sizeof(long))] = { 0 };
	/* Not opened just to look: closing an input device again takes the kernel 13 to 60 ms, 0.2 s for all of them. */
	if (!caps(name, "key", keys, sizeof keys / sizeof *keys) && !caps(name, "sw", sws, sizeof sws / sizeof *sws) && !useful(keys, sws)) return;
	char path[300];
	snprintf(path, sizeof path, "%s/%s", p_input, name);
	int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0) return;
	memset(keys, 0, sizeof keys);
	memset(sws, 0, sizeof sws);
	ioctl(fd, EVIOCGBIT(EV_KEY, sizeof keys), keys);
	ioctl(fd, EVIOCGBIT(EV_SW, sizeof sws), sws);
	if (!useful(keys, sws)) { close(fd); return; }
	int lid = test_bit(sws, SW_LID);
	char dev[80] = "?";
	ioctl(fd, EVIOCGNAME(sizeof dev), dev);
	in_dev[nin].fd = fd;
	in_dev[nin].is_lid = lid;
	if (lid && lid_fd < 0) lid_fd = fd;
	nin++;
	say("input: %s%s", dev, lid ? " (lid)" : "");
}

static void scan_inputs(void)
{
	DIR *d = opendir(p_input);
	if (!d) return;
	struct dirent *e;
	while ((e = readdir(d))) add_input(e->d_name);
	closedir(d);
}

/* Two devices can report the same key press (keyboard and ACPI video, say). */
static struct { long long t; int dev; } last_press[KEY_MAX + 1];

static void do_key(int key, int value, int dev)
{
	if (value == 0) return;
	long long t = now_ms();
	if (value == 1) {
		if (key <= KEY_MAX && last_press[key].t && last_press[key].dev != dev && t - last_press[key].t < 40) return;
		if (key <= KEY_MAX) { last_press[key].t = t; last_press[key].dev = dev; }
	}
	switch (key) {
	case KEY_POWER:
		if (value != 1) return;
		power_pressed_awake = 1;
		if (woke_at && t - woke_at < WAKE_IGNORE_POWER_MS) { say("power button right after waking: ignored"); return; }
		ask_shutdown(0, "power button", 1);
		break;
	case KEY_VOLUMEUP: case KEY_VOLUMEDOWN: volume_key(key); break;
	case KEY_MUTE: if (value == 1) volume_key(key); break;
	case KEY_BRIGHTNESSUP: case KEY_BRIGHTNESSDOWN: bright_key(key); break;
	case KEY_MICMUTE: if (value == 1) mic_key(); break;
	case KEY_RFKILL: case KEY_WLAN: if (value == 1) airplane_key(); break;
	}
}

static void do_lid(int closed)
{
	if (closed) lid_closed_sleep();
	else say("lid opened");
}

/* Which keys are down, over all keyboards: for the combinations. */
static unsigned char kdown[KEY_MAX + 1];

/* Ctrl+Alt+F2: rescue terminal. Ctrl+Alt+F1: desktop again. Windows+L: lock. Only on the press, not on repeat. */
static void hotkeys(int code, int value)
{
	if (code < 0 || code > KEY_MAX || value == 2) return;
	kdown[code] = value != 0;
	if (value != 1) return;
	int ctrl = kdown[KEY_LEFTCTRL] || kdown[KEY_RIGHTCTRL];
	int alt = kdown[KEY_LEFTALT];
	int meta = kdown[KEY_LEFTMETA] || kdown[KEY_RIGHTMETA];
	if (ctrl && alt && code == KEY_DELETE) request_shutdown(1, "Ctrl+Alt+Delete", 0);   /* (vterm no longer reads the keys while hidden) */
	else if (ctrl && alt && code == KEY_F2) rescue_key(1);
	else if (ctrl && alt && code == KEY_F1) rescue_key(0);
	else if (meta && !alt && !ctrl && code == KEY_L) { if (!locked) lock_screen("Windows+L"); }
}

static void handle_event(const struct input_event *ev, int dev)
{
	if (ev->type == EV_KEY || ev->type == EV_REL || ev->type == EV_ABS) last_input = now_ms();
	if (ev->type == EV_KEY) {
		if (ev->value == 1) dim_input();
		hotkeys(ev->code, ev->value);
		if (wanted_key(ev->code)) do_key(ev->code, ev->value, dev);
	} else if (ev->type == EV_SW && ev->code == SW_LID) do_lid(ev->value);
}

/* Returns 1 if the device went away (the list changed). */
static int read_device(int i)
{
	struct input_event ev[32];
	for (;;) {
		ssize_t n = read(in_dev[i].fd, ev, sizeof ev);
		if (n < 0 && errno == EINTR) continue;
		if (n < 0 && errno == ENODEV) {            /* unplugged */
			if (in_dev[i].fd == lid_fd) lid_fd = -1;
			close(in_dev[i].fd);
			in_dev[i] = in_dev[--nin];
			return 1;
		}
		if (n <= 0) return 0;
		for (size_t k = 0; k < n / sizeof ev[0]; k++) handle_event(&ev[k], i);
	}
}

/* After waking: take in what arrived while asleep (a lid close that is
   already over, key presses). Lid events are ignored here; the caller
   reads the switch itself. */
static void process_pending_input(void)
{
	memset(kdown, 0, sizeof kdown);                      /* keys may have been let go while asleep */
	for (int i = 0; i < nin; i++) {
		struct input_event ev[32];
		for (;;) {
			ssize_t n = read(in_dev[i].fd, ev, sizeof ev);
			if (n <= 0) break;
			for (size_t k = 0; k < n / sizeof ev[0]; k++)
				if (ev[k].type == EV_KEY && ev[k].code == KEY_POWER && ev[k].value == 1) power_pressed_awake = 1;
		}
	}
}

/* Test mode: lines "key NAME [repeat]", "lid close|open", "unlocked". */
static void read_fake(void)
{
	static char buf[512];
	static size_t used;
	ssize_t n = read(fake_fd, buf + used, sizeof buf - 1 - used);
	if (n <= 0) return;
	used += n;
	char *nl;
	while ((nl = memchr(buf, '\n', used))) {
		*nl = 0;
		static const struct { const char *n; int k; } names[] = {
			{ "volumeup", KEY_VOLUMEUP }, { "volumedown", KEY_VOLUMEDOWN }, { "mute", KEY_MUTE },
			{ "brightnessup", KEY_BRIGHTNESSUP }, { "brightnessdown", KEY_BRIGHTNESSDOWN },
			{ "micmute", KEY_MICMUTE }, { "rfkill", KEY_RFKILL }, { "power", KEY_POWER },
		};
		char a[32], b[32];
		if (sscanf(buf, "%31s %31s", a, b) == 2) {
			if (!strcmp(a, "key")) {
				if (!strcmp(b, "a")) {                   /* an ordinary key, as the keyboard sends it */
					struct input_event e = { .type = EV_KEY, .code = KEY_A, .value = 1 };
					handle_event(&e, 0);
					e.value = 0;
					handle_event(&e, 0);
				}
				for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
					if (!strcmp(b, names[i].n)) do_key(names[i].k, 1, 0);
				/* combinations, typed as real key events */
				static const struct { const char *n; int mods[2]; int k; } combos[] = {
					{ "rescue", { KEY_LEFTCTRL, KEY_LEFTALT }, KEY_F2 }, { "desktop", { KEY_LEFTCTRL, KEY_LEFTALT }, KEY_F1 },
					{ "lockkeys", { KEY_LEFTMETA, 0 }, KEY_L },
				};
				for (size_t i = 0; i < sizeof combos / sizeof combos[0]; i++)
					if (!strcmp(b, combos[i].n)) {
						for (int m = 0; m < 2; m++) if (combos[i].mods[m]) hotkeys(combos[i].mods[m], 1);
						hotkeys(combos[i].k, 1);
						hotkeys(combos[i].k, 0);
						for (int m = 0; m < 2; m++) if (combos[i].mods[m]) hotkeys(combos[i].mods[m], 0);
					}
			}
			if (!strcmp(a, "lid")) do_lid(!strcmp(b, "close"));
		}
		size_t u = nl - buf + 1;
		memmove(buf, buf + u, used - u);
		used -= u;
	}
}

/* ---- start up ---------------------------------------------------------------- */

static void drop_everything(void)
{
	prctl(PR_SET_DUMPABLE, 0);
	for (int c = 0; c <= CAP_LAST_CAP + 8; c++) prctl(PR_CAPBSET_DROP, c, 0, 0, 0);
	struct __user_cap_header_struct h = { .version = _LINUX_CAPABILITY_VERSION_3 };
	struct __user_cap_data_struct d[2];
	memset(d, 0, sizeof d);
	if (syscall(SYS_capset, &h, d)) say("dropping capabilities failed: %s", strerror(errno));
	prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);
}

static void set_paths(const char *root)
{
	snprintf(p_input, sizeof p_input, "%s/input", root);
	snprintf(p_snd, sizeof p_snd, "%s/snd", root);
	snprintf(p_sys, sizeof p_sys, "%s/sys", root);
	snprintf(p_power_state, sizeof p_power_state, "%s/sys/power/state", root);
	snprintf(p_live, sizeof p_live, "%s/run/live/stick", root);
	snprintf(p_pc, sizeof p_pc, "%s/var/lib/voidix/pc", root);
	snprintf(p_sock_dir, sizeof p_sock_dir, "%s/run/vpower", root);
	snprintf(p_sock, sizeof p_sock, "%s/run/vpower/vterm", root);
	snprintf(p_shell, sizeof p_shell, "%s/run/vpower/shell", root);
	snprintf(p_desk, sizeof p_desk, "%s/run/vpower/desktop", root);
	snprintf(p_request, sizeof p_request, "%s/run/vinit/request", root);
	snprintf(p_wifi, sizeof p_wifi, "%s/run/vwifi/control", root);
	snprintf(p_state_dir, sizeof p_state_dir, "%s/var/power", root);
	snprintf(p_state, sizeof p_state, "%s/var/power/state", root);
	snprintf(p_asound, sizeof p_asound, "%s/asound", root);
	snprintf(p_audio_playing, sizeof p_audio_playing, "%s/run/vaudio/playing", root);
	snprintf(p_init_status, sizeof p_init_status, "%s/run/vinit/status", root);
}

static void accept_vterm(void)
{
	int fd = accept4(listen_fd, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);
	if (fd < 0) return;
	struct ucred cr;
	socklen_t l = sizeof cr;
	if (!testing && (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cr, &l) || cr.uid != 0)) { close(fd); return; }
	if (vterm_fd >= 0) close(vterm_fd);
	vterm_fd = fd;
	vterm_inlen = 0;
	say("vterm connected");
	if (locked) vterm_send("lock");        /* vterm restarted while locked */
	else if (owner == OWN_DESK) vterm_send("hide");   /* ... or while the desktop has the screen */
}

static long long look_until;            /* the sound card and backlight are looked for until then */
static volatile sig_atomic_t lock_now;
static sigset_t waitmask;
static void on_usr1(int sig) { (void)sig; lock_now = 1; }

/* Ignore a stale playback file after a crashed or stopped mixer. */
static int mixer_running(void)
{
	FILE *f = fopen(p_init_status, "r");
	if (!f) return 0;
	char line[512], name[64], state[32];
	int pid = 0;
	while (fgets(line, sizeof line, f)) {
		if (sscanf(line, "%63s %31s %d", name, state, &pid) == 3 &&
		    !strcmp(name, "vaudio") && !strcmp(state, "running") && pid > 1) break;
		pid = 0;
	}
	fclose(f);
	if (!pid) return 0;
	char path[64], comm[64];
	snprintf(path, sizeof path, "/proc/%d/comm", pid);
	f = fopen(path, "r");
	if (!f) return 0;
	int valid = fgets(comm, sizeof comm, f) != NULL && !strcmp(comm, "vaudio\n");
	fclose(f);
	return valid;
}

/* The mixer publishes active playback; direct ALSA streams are a fallback. */
static int audio_playing(void)
{
	FILE *f = fopen(p_audio_playing, "r");
	if (f) {
		int playing = fgetc(f) != EOF;
		fclose(f);
		if (playing && mixer_running()) return 1;
	}
	DIR *cards = opendir(p_asound);
	if (!cards) return 0;
	struct dirent *card;
	int playing = 0;
	while (!playing && (card = readdir(cards))) {
		if (strncmp(card->d_name, "card", 4)) continue;
		char path[1024];
		snprintf(path, sizeof path, "%s/%s", p_asound, card->d_name);
		DIR *pcms = opendir(path);
		if (!pcms) continue;
		struct dirent *pcm;
		while (!playing && (pcm = readdir(pcms))) {
			size_t len = strlen(pcm->d_name);
			if (len < 5 || strncmp(pcm->d_name, "pcm", 3) || pcm->d_name[len - 1] != 'p') continue;
			snprintf(path, sizeof path, "%s/%s/%s", p_asound, card->d_name, pcm->d_name);
			DIR *subs = opendir(path);
			if (!subs) continue;
			struct dirent *sub;
			while (!playing && (sub = readdir(subs))) {
				if (strncmp(sub->d_name, "sub", 3)) continue;
				snprintf(path, sizeof path, "%s/%s/%s/%s/status", p_asound, card->d_name, pcm->d_name, sub->d_name);
				f = fopen(path, "r");
				if (!f) continue;
				char line[64];
				if (fgets(line, sizeof line, f) && !strncmp(line, "state: RUNNING", 14)) playing = 1;
				fclose(f);
			}
			closedir(subs);
		}
		closedir(pcms);
	}
	closedir(cards);
	return playing;
}

/* When the next idle action is due (ms, monotonic), 0 if none. */
static long long idle_due(void)
{
	long long due = 0;
	if (idle_lock_s && !locked && !live) due = last_input + idle_lock_s * 1000LL;
	if (idle_sleep_s && !live) {
		long long d = last_input + idle_sleep_s * 1000LL;
		if (!due || d < due) due = d;
	}
	long long k = dim_due();
	if (k && (!due || k < due)) due = k;
	return due;
}

static void idle_tick(void)
{
	long long now = now_ms();
	if (dim_due() && now >= dim_due()) dim_now();
	if (idle_sleep_s && !live && now >= last_input + idle_sleep_s * 1000LL) {
		if (audio_playing()) last_input = now - idle_sleep_s * 1000LL + idle_recheck_ms;      /* look again later */
		else {
			say("idle for %d s: sleeping", idle_sleep_s);
			sleep_now(0);
			last_input = now_ms();
			return;
		}
	}
	if (idle_lock_s && !locked && !live && now >= last_input + idle_lock_s * 1000LL) {
		lock_screen("idle");              /* `locked` stops it repeating; the sleep timer keeps counting from the last input */
	}
}

/* The lock or sleep time is up as far as the keyboards go. vpower reads only the keyboards (reading the mouse and touchpad
   too would wake it at every movement), so before anything happens the desktop, which sees them, is asked how long the
   user has really done nothing (review 2026-11: before, moving the mouse did not count, and the screen locked while
   one was reading and scrolling). */
static void idle_check(void)
{
	long long now = now_ms();
	long long due = idle_due();
	if (idle_answered) {                                      /* the desktop's time is counted in: lock or sleep if still due */
		idle_answered = 0;
		if (due && now >= due) idle_tick();
		return;
	}
	if (idle_asked_at) {
		if (now < idle_asked_at + IDLE_ANSWER_MS) return;     /* still waiting for the answer */
		idle_asked_at = 0;                                    /* none came: act */
		if (due && now >= due) idle_tick();
		return;
	}
	if (!due || now < due) return;
	if (owner == OWN_DESK && desk_fd >= 0) { desk_send("idle?"); idle_asked_at = now; }
	else idle_tick();
}

/* (Called while the desktop's lines are being read: it only takes note; idle_check, in the main loop, acts.) */
static void idle_answer(long long ms)
{
	if (!idle_asked_at) return;
	idle_asked_at = 0;
	idle_answered = 1;
	long long seen = now_ms() - (ms < 0 ? 0 : ms);            /* when the desktop last saw the user do something */
	if (seen > last_input) last_input = seen;
}

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	signal(SIGUSR1, on_usr1);          /* root only: lock the screen now, no sleep (a test aid) */
	sigset_t usr1;                     /* SIGUSR1 only arrives inside ppoll, so it can never be missed between the check and the wait */
	sigemptyset(&usr1);
	sigaddset(&usr1, SIGUSR1);
	sigprocmask(SIG_BLOCK, &usr1, &waitmask);
	setvbuf(stderr, NULL, _IOLBF, 0);
	umask(077);
	if (argc == 3 && !strcmp(argv[1], "--test")) {
		testing = 1;
		idle_recheck_ms = 1000;
		if (getenv("VPOWER_WIFI_SEARCH_S")) wifi_search_s = atoi(getenv("VPOWER_WIFI_SEARCH_S"));
		if (getenv("VPOWER_DIM_IDLE_MS")) dim_test_ms = atoi(getenv("VPOWER_DIM_IDLE_MS"));
		if (getenv("VPOWER_THREADS")) threads = atol(getenv("VPOWER_THREADS"));
		set_paths(argv[2]);
	} else if (argc != 1) {
		fprintf(stderr, "usage: vpower [--test DIR]\n");
		return 2;
	}
	if (threads <= 0) threads = cpu_threads();
	live = access(p_live, F_OK) == 0;
	mkdir(p_state_dir, 0700);
	mkdir(p_sock_dir, 0700);
	load_state();
	last_input = now_ms();

	listen_fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	if (strlen(p_sock) >= sizeof a.sun_path) { say("socket path too long"); return 1; }
	strcpy(a.sun_path, p_sock);
	unlink(p_sock);
	if (listen_fd < 0 || bind(listen_fd, (struct sockaddr *)&a, sizeof a) || listen(listen_fd, 2)) {
		say("socket %s: %s", p_sock, strerror(errno));
		return 1;
	}
	chmod(p_sock, 0600);

	shell_listen_fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	struct sockaddr_un sa = { .sun_family = AF_UNIX };
	if (strlen(p_shell) >= sizeof sa.sun_path) { say("socket path too long"); return 1; }
	strcpy(sa.sun_path, p_shell);
	unlink(p_shell);
	if (shell_listen_fd < 0 || bind(shell_listen_fd, (struct sockaddr *)&sa, sizeof sa) || listen(shell_listen_fd, 2)) {
		say("socket %s: %s", p_shell, strerror(errno));
		return 1;
	}
	chmod(p_shell, 0600);

	desk_listen_fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	struct sockaddr_un da = { .sun_family = AF_UNIX };
	if (strlen(p_desk) >= sizeof da.sun_path) { say("socket path too long"); return 1; }
	strcpy(da.sun_path, p_desk);
	unlink(p_desk);
	if (desk_listen_fd < 0 || bind(desk_listen_fd, (struct sockaddr *)&da, sizeof da) || listen(desk_listen_fd, 2)) {
		say("socket %s: %s", p_desk, strerror(errno));
		return 1;
	}
	chmod(p_desk, 0600);

	scan_inputs();
	inotify_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	if (inotify_fd >= 0 && inotify_add_watch(inotify_fd, p_input, IN_CREATE) < 0) { close(inotify_fd); inotify_fd = -1; }
	if (testing) {
		char fp[300];
		snprintf(fp, sizeof fp, "%s/events", argv[2]);
		fake_fd = open(fp, O_RDWR | O_NONBLOCK | O_CLOEXEC);      /* a FIFO the test writes to */
	}
	if (!nin && fake_fd < 0) say("no lid switch or hardware keys found (yet)");

	battery_limit();
	cpu_energy();
	usb_sleep_unused();
	if (saver) saver_enter();
	/* Brightness, volume: saved values, or what the machine has now. */
	bl_apply();
	snd_apply_volume();                 /* the saved volume, or 40% (what vsound used to set at every start) */
	snd_apply_mic();
	kbd_find();
	mic_flag();                         /* "0": vaudio lets nothing record */
	say("volume %d%%, brightness %d%%, microphone off", volume, bright_step ? bright_step : 0);
	if (!testing) drop_everything();
	look_until = now_ms() + 120000;

	for (;;) {
		struct pollfd p[MAX_IN + 12];
		int n = 0, idx_listen, idx_vterm = -1, idx_ino, idx_fake, idx_slisten, idx_dlisten, idx_desk = -1;
		for (int i = 0; i < nin; i++) p[n++] = (struct pollfd){ .fd = in_dev[i].fd, .events = POLLIN };
		idx_listen = n; p[n++] = (struct pollfd){ .fd = listen_fd, .events = POLLIN };
		if (vterm_fd >= 0) { idx_vterm = n; p[n++] = (struct pollfd){ .fd = vterm_fd, .events = POLLIN }; }
		idx_dlisten = n; p[n++] = (struct pollfd){ .fd = desk_listen_fd, .events = POLLIN };
		if (desk_fd >= 0) { idx_desk = n; p[n++] = (struct pollfd){ .fd = desk_fd, .events = POLLIN }; }
		idx_slisten = n; p[n++] = (struct pollfd){ .fd = shell_listen_fd, .events = POLLIN };
		int idx_shell[SHELLS];
		for (int i = 0; i < SHELLS; i++) {
			idx_shell[i] = -1;
			if (shells[i].fd >= 0) { idx_shell[i] = n; p[n++] = (struct pollfd){ .fd = shells[i].fd, .events = POLLIN }; }
		}
		idx_ino = n; p[n++] = (struct pollfd){ .fd = inotify_fd, .events = POLLIN };
		idx_fake = n; p[n++] = (struct pollfd){ .fd = fake_fd, .events = POLLIN };
		int idx_wifi = -1;
		if (wifi_watch_fd >= 0) { idx_wifi = n; p[n++] = (struct pollfd){ .fd = wifi_watch_fd, .events = POLLIN }; }
		int wait = -1;
		if (save_at) { long long d = save_at - now_ms(); wait = d < 0 ? 0 : (int)d; }
		else if ((!bl_path[0] || snd.fd < 0 || !kbd_path[0]) && now_ms() < look_until) wait = 5000;   /* look for the screen, sound card and keyboard light (2 minutes) */
		if (wifi_poll_at && shell_connected()) {           /* the shell's Wi-Fi line is due (after a switch, or right after it connected) */
			long long d = wifi_poll_at - now_ms();
			if (d < 0) d = 0;
			if (wait < 0 || d < wait) wait = (int)d;
		}
		if (net_running && wifi_watch_fd < 0) {       /* vwifi is (re)starting: look for it again soon */
			long long d = wifi_watch_retry - now_ms();
			if (d < 0) d = 0;
			if (wait < 0 || d < wait) wait = (int)d;
		}
		{
			long long due = idle_asked_at ? idle_asked_at + IDLE_ANSWER_MS : idle_due();
			if (due) { long long d = due - now_ms(); if (d < 0) d = 0; if (wait < 0 || d < wait) wait = (int)d; }
		}
		if (wifi_search_since && net_running) {         /* the search's time limit */
			long long d = wifi_search_since + wifi_search_s * 1000LL - now_ms();
			if (d < 0) d = 0;
			if (wait < 0 || d < wait) wait = (int)d;
		}
		if (crash_restart_at) { long long d = crash_restart_at - now_ms(); if (d < 0) d = 0; if (wait < 0 || d < wait) wait = (int)d; }
		if (start_wait_until) { long long d = start_wait_until - now_ms(); if (d < 0) d = 0; if (wait < 0 || d < wait) wait = (int)d; }
		if (full_speed_until) { long long d = full_speed_until - now_ms(); if (d < 0) d = 0; if (wait < 0 || d < wait) wait = (int)d; }
		if (ask_until) { long long d = ask_until - now_ms(); if (d < 0) d = 0; if (wait < 0 || d < wait) wait = (int)d; }
		if (want_settle || relock || idle_answered) wait = 0;
		/* No wake-ups when nothing is pending (the old 5 s heartbeat is gone; ppoll lets SIGUSR1 in only while waiting). */
		struct timespec ts = { wait / 1000, (wait % 1000) * 1000000L };
		if (ppoll(p, n, wait < 0 ? NULL : &ts, &waitmask) < 0 && errno != EINTR) { say("poll: %s", strerror(errno)); return 1; }
		if (lock_now) {
			lock_now = 0;
			lock_screen("lock requested (signal): locking without sleeping");
		}
		if (relock) {
			relock = 0;
			lock_screen("the screen was locked before vpower started");
		}
		for (int i = 0; i < idx_listen; i++)
			if ((p[i].revents & (POLLIN | POLLERR | POLLHUP)) && read_device(i)) break;
		if (p[idx_listen].revents & POLLIN) accept_vterm();
		if (p[idx_dlisten].revents & POLLIN) accept_desktop();
		if (idx_desk >= 0 && (p[idx_desk].revents & (POLLIN | POLLHUP | POLLERR))) desk_read();
		if (p[idx_slisten].revents & POLLIN) accept_shell();
		for (int i = 0; i < SHELLS; i++)
			if (idx_shell[i] >= 0 && (p[idx_shell[i]].revents & (POLLIN | POLLHUP | POLLERR))) shell_read(i);
		if (shell_connected() && wifi_poll_at && now_ms() >= wifi_poll_at) { wifi_publish(0); wifi_poll_at = 0; }
		if (idx_wifi >= 0 && (p[idx_wifi].revents & (POLLIN | POLLHUP | POLLERR))) wifi_watch_read();
		idle_check();
		if (wifi_watch_fd < 0) wifi_watch_open();
		if (!net_running && wifi_watch_fd >= 0) wifi_watch_close();
		if (idx_vterm >= 0 && (p[idx_vterm].revents & (POLLIN | POLLHUP | POLLERR))) vterm_read();
		if (inotify_fd >= 0 && (p[idx_ino].revents & POLLIN)) {
			char b[4096];
			ssize_t r = read(inotify_fd, b, sizeof b);
			for (char *q = b; r > 0 && q < b + r;) {
				struct inotify_event *e = (struct inotify_event *)q;
				if (e->len) {
					struct timespec s = { 0, 100 * 1000 * 1000 };
					nanosleep(&s, NULL);                /* let the device node settle */
					add_input(e->name);
				}
				q += sizeof *e + e->len;
			}
		}
		if (fake_fd >= 0 && (p[idx_fake].revents & POLLIN)) read_fake();
		if (crash_restart_now) { crash_restart_now = 0; if (crash_hold && desk_fd < 0) restart_desktop(); }
		if (crash_restart_at && now_ms() >= crash_restart_at) { if (crash_hold && desk_fd < 0) restart_desktop(); else crash_restart_at = 0; }
		if (start_wait_until && now_ms() >= start_wait_until) { start_wait_until = 0; desktop_gone(0, "did not start"); }
		if (wifi_search_since && net_running && now_ms() >= wifi_search_since + wifi_search_s * 1000LL) wifi_search_timeout();
		if (ask_until && now_ms() >= ask_until) { ask_until = 0; request_shutdown(ask_restart, "no answer from the desktop", 0); }
		if (want_settle) settle();
		if (full_speed_until && now_ms() >= full_speed_until) full_speed(0);
		if (save_at && now_ms() >= save_at) save_state();
		if (!bl_path[0] && now_ms() < look_until) { bl_find(); if (bl_path[0]) bl_apply(); }
		if (!kbd_path[0] && now_ms() < look_until) kbd_find();
		if (snd.fd < 0 && now_ms() < look_until) { snd_find(); if (snd.fd >= 0) { snd_apply_volume(); snd_apply_mic(); } }
	}
}
