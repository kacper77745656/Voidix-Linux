/* vpower: lid, power button and hardware keys.
 *
 * - Lid closed: show the lock screen (vterm), disconnect the Wi-Fi, sync
 *   the disks and go to sleep (s2idle). If the lid is still closed when
 *   something wakes the laptop, it goes back to sleep.
 * - Power button (short press): clean power off, like `poweroff`.
 *   A press in the first 2 seconds after waking is ignored (it is the
 *   press that woke the laptop).
 * - Volume up/down (5% steps) and mute, brightness up/down (16 steps):
 *   remembered across restarts. Microphone key: turns the microphones on
 *   or off (they are off at every start). Airplane key: Wi-Fi off or on
 *   (on again at every start).
 * - Sets the battery charge limit to 100% at start.
 * - Tells vterm what to show: the lock screen, and a small level bar.
 * - Is the hub of the desktop shell (vshell): a second socket,
 *   /run/vpower/shell, takes one client (root only for now). It is sent
 *   the volume, brightness, flight mode and Wi-Fi state and the level-bar
 *   requests, and may set volume, mute, brightness, flight mode and the Wi-Fi
 *   switch, and ask for power off or restart (lock and sleep come later).
 *
 * Runs as root, but after start-up it gives up every capability: the
 * files it uses (input devices, sleep switch, backlight, sound controls)
 * are root's own. The only things it talks to are the kernel and three
 * local sockets (vterm's, the shell's, and vwifi's).
 *
 * `kill -USR1` (root only) locks the screen at once without sleeping,
 * which is how the lock screen can be tried (or tested) without the lid.
 *
 * Usage: vpower [--test DIR]
 *   --test DIR  everything lives under DIR (fake /sys, /dev/snd, /run ...)
 *               and nothing real is touched; for the test bench.
 */
#define _GNU_SOURCE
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

#define BRIGHT_STEPS 16
#define VOLUME_STEP 5
#define VOLUME_DEFAULT 40
#define WAKE_IGNORE_POWER_MS 2000

/* ---- paths (moved under a directory in test mode) ---------------------- */

static char p_input[256] = "/dev/input";
static char p_snd[256] = "/dev/snd";
static char p_sys[256] = "/sys";
static char p_power_state[256] = "/sys/power/state";
static char p_sock_dir[256] = "/run/vpower";
static char p_sock[256] = "/run/vpower/vterm";
static char p_shell[256] = "/run/vpower/shell";
static char p_wifi[256] = "/run/vwifi/control";
static char p_state_dir[256] = "/var/lib/voidix/power";
static char p_state[256] = "/var/lib/voidix/power/state";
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
static int bright_step;                 /* 1..BRIGHT_STEPS, 0 = not known yet */
static int have_saved_volume, have_saved_bright;
static long long save_at;               /* when to write the state file (0 = nothing to write) */

static void load_state(void)
{
	FILE *f = fopen(p_state, "r");
	if (!f) return;
	char line[64];
	while (fgets(line, sizeof line, f)) {
		int v;
		if (sscanf(line, "volume %d", &v) == 1 && v >= 0 && v <= 100) { volume = v; have_saved_volume = 1; }
		else if (sscanf(line, "brightness %d", &v) == 1 && v >= 1 && v <= BRIGHT_STEPS) { bright_step = v; have_saved_bright = 1; }
	}
	fclose(f);
}

static void save_state(void)
{
	char tmp[300];
	snprintf(tmp, sizeof tmp, "%s.new", p_state);
	FILE *f = fopen(tmp, "w");
	if (!f) { say("cannot save settings: %s", strerror(errno)); return; }
	fprintf(f, "volume %d\nbrightness %d\n", volume, bright_step ? bright_step : BRIGHT_STEPS);
	if (fclose(f) || rename(tmp, p_state)) say("cannot save settings: %s", strerror(errno));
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

static void osd(const char *text, int value, int max) { vterm_send("osd %s|%d|%d", text, value, max); }

/* ---- the desktop shell's connection ------------------------------------- */

static int shell_listen_fd = -1, shell_fd = -1;
static char shell_in[256];
static size_t shell_inlen;
static char wifi_sent[160];             /* the last "wifi ..." line sent: only changes are sent */
static long long wifi_poll_at;

static void shell_send(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void shell_send(const char *fmt, ...)
{
	if (shell_fd < 0) return;
	char b[200];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(b, sizeof b - 1, fmt, ap);
	va_end(ap);
	if (n <= 0) return;
	b[n++] = '\n';
	if (send(shell_fd, b, n, MSG_NOSIGNAL | MSG_DONTWAIT) < 0 && errno != EAGAIN) {
		close(shell_fd);
		shell_fd = -1;
	}
}

/* The level bar of the desktop: a label and a value out of max (nothing for messages without a bar). */
static void shell_osd(const char *label, int value, int max) { if (max > 0) shell_send("osd %s|%d|%d", label, value, max); }
static void shell_volume(void) { shell_send("volume %d %d", volume, muted); }
static void shell_brightness(void) { if (bright_step) shell_send("brightness %d %d", bright_step, BRIGHT_STEPS); }
static void shell_airplane(void) { shell_send("airplane %d", airplane); }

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

/* What the shell is told about the Wi-Fi: "STATE SSID", the name only while connected ("-" otherwise); "unknown -" if vwifi
   cannot be reached. The name arrives hex-encoded and is made printable here. */
static void wifi_line(char *out, size_t size)
{
	char buf[1024], state[24] = "unknown", ssid[40] = "";
	if (wifi_ask("status\n", buf, sizeof buf, 300) < 0) { snprintf(out, size, "unknown -"); return; }
	for (char *l = strtok(buf, "\n"); l; l = strtok(NULL, "\n")) {
		if (!strncmp(l, "state ", 6)) snprintf(state, sizeof state, "%.23s", l + 6);
		else if (!strncmp(l, "network ", 8)) {
			const char *h = l + 8;
			size_t k = 0;
			while (h[0] && h[1] && k < 32 && isxdigit((unsigned char)h[0]) && isxdigit((unsigned char)h[1])) {
				char two[3] = { h[0], h[1], 0 };
				int c = (int)strtol(two, NULL, 16);
				ssid[k++] = c < 32 || c == 127 ? '?' : (char)c;
				h += 2;
			}
			ssid[k] = 0;
		}
	}
	snprintf(out, size, "%s %s", state, !strcmp(state, "connected") && ssid[0] ? ssid : "-");
}

/* Tell the shell the Wi-Fi state if it changed (or always when force). */
static void wifi_publish(int force)
{
	if (shell_fd < 0) return;
	char line[160];
	wifi_line(line, sizeof line);
	if (!force && !strcmp(line, wifi_sent)) return;
	snprintf(wifi_sent, sizeof wifi_sent, "%s", line);
	shell_send("wifi %s", line);
}

static void wifi_pause(const char *why, int on)
{
	char c[48];
	snprintf(c, sizeof c, "%s %s\n", on ? "pause" : "resume", why);
	if (wifi_cmd(c)) say("Wi-Fi (%s %s): not reachable", on ? "pause" : "resume", why);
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

/* Find the first card that has a master volume (called again if none yet). */
static void snd_find(void)
{
	if (snd.fd >= 0) return;
	for (int c = 0; c < 32; c++) {
		char path[300];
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

/* Percent to steps the way amixer counts them (see vsound). */
static long percent_steps(long range, int percent)
{
	long x = range * percent, q = x / 100, r = x % 100;
	if (r > 50 || (r == 50 && (q & 1))) q++;
	if (q == 0 && percent > 0 && range > 0) q = 1;
	return q;
}

static void snd_apply_volume(void)
{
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

/* The volume the card has now, as a multiple of the step (when nothing was saved). */
static void snd_read_volume(void)
{
	snd_find();
	if (snd.fd < 0 || snd.vmax <= snd.vmin) return;
	struct snd_ctl_elem_value val;
	memset(&val, 0, sizeof val);
	val.id.numid = snd.vol_id;
	if (ioctl(snd.fd, SNDRV_CTL_IOCTL_ELEM_READ, &val) < 0) return;
	double pct = 100.0 * (val.value.integer.value[0] - snd.vmin) / (snd.vmax - snd.vmin);
	volume = (int)(pct / VOLUME_STEP + 0.5) * VOLUME_STEP;
	if (volume > 100) volume = 100;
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

static void mic_key(void)
{
	mic_on = !mic_on;
	snd_apply_mic();
	osd(mic_on ? "Microphone on" : "Microphone off", mic_on ? 1 : 0, -1);
	say("microphone %s", mic_on ? "on" : "off");
}

static void set_airplane(int on, int show)
{
	airplane = on;
	wifi_pause("airplane", airplane);
	shell_airplane();
	wifi_poll_at = 0;                                    /* tell the shell what the Wi-Fi did */
	if (show) osd(airplane ? "Airplane mode on: Wi-Fi off" : "Airplane mode off: Wi-Fi on", airplane ? 1 : 0, -1);
	say("airplane mode %s", airplane ? "on" : "off");
}

static void airplane_key(void) { set_airplane(!airplane, 1); }

/* ---- brightness ----------------------------------------------------------- */

static char bl_path[600];               /* .../brightness of the chosen backlight */
static long bl_max;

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

/* Steps are spaced for the eye (square law), the lowest one at least 1%. */
static long bl_value(int step)
{
	double f = (double)step / BRIGHT_STEPS;
	long v = lround(bl_max * f * f);
	long floor_v = bl_max / 100 > 1 ? bl_max / 100 : 1;
	if (v < floor_v) v = floor_v;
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
		bright_step = (int)lround(BRIGHT_STEPS * sqrt((double)cur / bl_max));
		if (bright_step < 1) bright_step = 1;
		if (bright_step > BRIGHT_STEPS) bright_step = BRIGHT_STEPS;
		return;
	}
	char v[24];
	snprintf(v, sizeof v, "%ld", bl_value(bright_step));
	int r = write_file(bl_path, v);
	if (r) say("setting the brightness failed: %s", strerror(-r));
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
	snprintf(t, sizeof t, "Brightness %d/%d", bright_step, BRIGHT_STEPS);
	osd(t, bright_step, BRIGHT_STEPS);
	shell_osd("Brightness", bright_step, BRIGHT_STEPS);
	shell_brightness();
	save_soon();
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

/* Ask process 1 to power off (or restart), once. `who` is named in the log. */
static void request_shutdown(int restart, const char *who)
{
	if (power_off_sent) return;
	power_off_sent = 1;
	say("%s: %s", who, restart ? "restarting" : "powering off");
	save_state();
	if (!testing && kill(1, restart ? SIGTERM : SIGUSR2)) say("cannot ask init to %s: %s", restart ? "restart" : "power off", strerror(errno));
}

static void handle_shell_line(char *line)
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
	} else if (sscanf(line, "%15s %d", word, &v) == 2 && !strcmp(word, "airplane")) {
		if ((v != 0) != airplane) set_airplane(v != 0, 0);
	} else if (!strcmp(line, "wifi on") || !strcmp(line, "wifi off")) {
		wifi_pause("user", line[6] == 'f');
		wifi_poll_at = 0;
	} else if (!strcmp(line, "poweroff")) request_shutdown(0, "desktop shell");
	else if (!strcmp(line, "reboot")) request_shutdown(1, "desktop shell");
	else if (!strcmp(line, "lock") || !strcmp(line, "sleep")) say("the desktop shell asked for %s (not done yet)", line);
}

static void shell_read(void)
{
	if (shell_fd < 0) return;
	ssize_t n = recv(shell_fd, shell_in + shell_inlen, sizeof shell_in - 1 - shell_inlen, MSG_DONTWAIT);
	if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) { close(shell_fd); shell_fd = -1; shell_inlen = 0; say("desktop shell gone"); return; }
	if (n < 0) return;
	shell_inlen += n;
	char *nl;
	while ((nl = memchr(shell_in, '\n', shell_inlen))) {
		*nl = 0;
		handle_shell_line(shell_in);
		size_t used = nl - shell_in + 1;
		memmove(shell_in, shell_in + used, shell_inlen - used);
		shell_inlen -= used;
	}
	if (shell_inlen == sizeof shell_in - 1) shell_inlen = 0;
}

static void accept_shell(void)
{
	int fd = accept4(shell_listen_fd, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);
	if (fd < 0) return;
	struct ucred cr;
	socklen_t l = sizeof cr;
	if (!testing && (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cr, &l) || cr.uid != 0)) { close(fd); return; }
	if (shell_fd >= 0) close(shell_fd);
	shell_fd = fd;
	shell_inlen = 0;
	say("desktop shell connected");
	shell_volume();
	shell_brightness();
	shell_airplane();
	wifi_publish(1);
	wifi_poll_at = now_ms() + 2000;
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
	if (!strcmp(line, "unlocked")) {
		if (locked) say("unlocked");
		locked = 0;
		wifi_pause("sleep", 0);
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
	while ((nl = memchr(vterm_in, '\n', vterm_inlen))) {
		*nl = 0;
		handle_vterm_line(vterm_in);
		size_t used = nl - vterm_in + 1;
		memmove(vterm_in, vterm_in + used, vterm_inlen - used);
		vterm_inlen -= used;
	}
	if (vterm_inlen == sizeof vterm_in - 1) vterm_inlen = 0;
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

static void lid_closed_sleep(void)
{
	say("lid closed: locking and sleeping");
	locked = 1;
	vterm_send("lock");
	/* Give vterm a moment to draw the lock screen before the screen goes. */
	long long until = now_ms() + 1500;
	while (vterm_fd >= 0 && now_ms() < until) {
		struct pollfd p = { .fd = vterm_fd, .events = POLLIN };
		if (poll(&p, 1, 100) > 0) {
			char b[64];
			ssize_t n = recv(vterm_fd, b, sizeof b - 1, MSG_DONTWAIT);
			if (n > 0) { b[n] = 0; if (!strncmp(b, "locked\n", 7)) break; }
			else if (n == 0) { close(vterm_fd); vterm_fd = -1; }
		}
	}
	wifi_pause("sleep", 1);
	struct timespec t = { 0, 150 * 1000 * 1000 };
	nanosleep(&t, NULL);
	for (;;) {
		long long start = now_ms();
		power_pressed_awake = 0;
		int r = freeze();
		if (r) break;
		process_pending_input();
		vterm_send("wake");
		bl_apply();
		if (!lid_closed() || power_pressed_awake) break;
		if (now_ms() - start < 1000) { struct timespec s = { 1, 0 }; nanosleep(&s, NULL); }
		say("woken with the lid still closed: sleeping again");
	}
}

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

static void add_input(const char *name)
{
	if (strncmp(name, "event", 5) || nin >= MAX_IN) return;
	char path[300];
	snprintf(path, sizeof path, "%s/%s", p_input, name);
	int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0) return;
	unsigned long keys[(KEY_MAX + 8 * sizeof(long)) / (8 * sizeof(long))] = { 0 };
	unsigned long sws[(SW_MAX + 8 * sizeof(long)) / (8 * sizeof(long))] = { 0 };
	int want = 0, lid = 0;
	if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof keys), keys) >= 0)
		for (int k = 0; k < KEY_MAX && !want; k++)
			if (test_bit(keys, k) && wanted_key(k)) want = 1;
	if (ioctl(fd, EVIOCGBIT(EV_SW, sizeof sws), sws) >= 0 && test_bit(sws, SW_LID)) lid = 1;
	if (!want && !lid) { close(fd); return; }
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
		request_shutdown(0, "power button");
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

static void handle_event(const struct input_event *ev, int dev)
{
	if (ev->type == EV_KEY && wanted_key(ev->code)) do_key(ev->code, ev->value, dev);
	else if (ev->type == EV_SW && ev->code == SW_LID) do_lid(ev->value);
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
			if (!strcmp(a, "key"))
				for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
					if (!strcmp(b, names[i].n)) do_key(names[i].k, 1, 0);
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
	snprintf(p_sock_dir, sizeof p_sock_dir, "%s/run/vpower", root);
	snprintf(p_sock, sizeof p_sock, "%s/run/vpower/vterm", root);
	snprintf(p_shell, sizeof p_shell, "%s/run/vpower/shell", root);
	snprintf(p_wifi, sizeof p_wifi, "%s/run/vwifi/control", root);
	snprintf(p_state_dir, sizeof p_state_dir, "%s/var/power", root);
	snprintf(p_state, sizeof p_state, "%s/var/power/state", root);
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
}

static volatile sig_atomic_t lock_now;
static void on_usr1(int sig) { (void)sig; lock_now = 1; }

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	signal(SIGUSR1, on_usr1);          /* root only: lock the screen now, no sleep (a test aid) */
	setvbuf(stderr, NULL, _IOLBF, 0);
	umask(077);
	if (argc == 3 && !strcmp(argv[1], "--test")) {
		testing = 1;
		set_paths(argv[2]);
	} else if (argc != 1) {
		fprintf(stderr, "usage: vpower [--test DIR]\n");
		return 2;
	}
	mkdir(p_state_dir, 0700);
	mkdir(p_sock_dir, 0700);
	load_state();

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
	/* Brightness, volume: saved values, or what the machine has now. */
	bl_apply();
	if (have_saved_volume) snd_apply_volume();
	else snd_read_volume();
	snd_apply_mic();
	say("volume %d%%, brightness %d/%d, microphone off", volume, bright_step ? bright_step : 0, BRIGHT_STEPS);
	if (!testing) drop_everything();

	for (;;) {
		struct pollfd p[MAX_IN + 8];
		int n = 0, idx_listen, idx_vterm = -1, idx_ino, idx_fake, idx_slisten, idx_shell = -1;
		for (int i = 0; i < nin; i++) p[n++] = (struct pollfd){ .fd = in_dev[i].fd, .events = POLLIN };
		idx_listen = n; p[n++] = (struct pollfd){ .fd = listen_fd, .events = POLLIN };
		if (vterm_fd >= 0) { idx_vterm = n; p[n++] = (struct pollfd){ .fd = vterm_fd, .events = POLLIN }; }
		idx_slisten = n; p[n++] = (struct pollfd){ .fd = shell_listen_fd, .events = POLLIN };
		if (shell_fd >= 0) { idx_shell = n; p[n++] = (struct pollfd){ .fd = shell_fd, .events = POLLIN }; }
		idx_ino = n; p[n++] = (struct pollfd){ .fd = inotify_fd, .events = POLLIN };
		idx_fake = n; p[n++] = (struct pollfd){ .fd = fake_fd, .events = POLLIN };
		int wait = -1;
		if (save_at) { long long d = save_at - now_ms(); wait = d < 0 ? 0 : (int)d; }
		else if (!bl_path[0] || snd.fd < 0) wait = 5000;    /* keep looking for the screen and the sound card */
		if (shell_fd >= 0) {                           /* the Wi-Fi state is looked at every two seconds while a shell listens */
			long long d = wifi_poll_at - now_ms();
			if (d < 0) d = 0;
			if (wait < 0 || d < wait) wait = (int)d;
		}
		if (wait < 0 || wait > 5000) wait = 5000;      /* wake now and then (also covers a signal that came just before) */
		if (poll(p, n, wait) < 0 && errno != EINTR) { say("poll: %s", strerror(errno)); return 1; }
		if (lock_now) {
			lock_now = 0;
			say("lock requested (signal): locking without sleeping");
			locked = 1;
			vterm_send("lock");
			wifi_pause("sleep", 1);
		}
		for (int i = 0; i < idx_listen; i++)
			if ((p[i].revents & (POLLIN | POLLERR | POLLHUP)) && read_device(i)) break;
		if (p[idx_listen].revents & POLLIN) accept_vterm();
		if (p[idx_slisten].revents & POLLIN) accept_shell();
		if (idx_shell >= 0 && (p[idx_shell].revents & (POLLIN | POLLHUP | POLLERR))) shell_read();
		if (shell_fd >= 0 && now_ms() >= wifi_poll_at) { wifi_publish(0); wifi_poll_at = now_ms() + 2000; }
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
		if (save_at && now_ms() >= save_at) save_state();
		if (!bl_path[0]) { bl_find(); if (bl_path[0]) bl_apply(); }
		if (snd.fd < 0) { snd_find(); if (snd.fd >= 0) { if (have_saved_volume) snd_apply_volume(); snd_apply_mic(); } }
	}
}
