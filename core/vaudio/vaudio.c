/* vaudio: the sound mixer. Owns the speakers, mixes the sound of every app that plays, and goes away when nothing plays.

   Apps never open the sound card themselves (the sandbox does not even show it to them): the ALSA plug-in in their
   alsa-lib (pcm_voidix.c) connects to /run/vaudio/sock and writes its samples into a ring of shared memory (proto.h).
   vinit owns that socket and starts vaudio when the first app connects (service file `socket =`); vaudio ends by itself
   five seconds after the last app has left and the speakers have been released.

   How it runs:
   - The selected output opens only while at least one app is playing, and is released one
     second after the last one stopped (writing silence meanwhile, so a pause between two sounds does not click).
   - One period (20 ms) at a time: signed 32-bit samples are accumulated in 64 bits, saturated and converted to the output format.
   - An app whose ring runs dry is marked `xrun` and stopped (like a real sound card that was not fed in time).
   - Output preference is a plugged-in analog headset, a USB audio device, a connected HDMI/DisplayPort audio output, then onboard speakers. ALSA jack checks and kernel sound events update that selection.
   - /run/vaudio/playing lists the apps that are playing (the compositor does not freeze those).
   - It runs as root but gives up every capability at the start; a client can write all of its ring and all of that is
     checked before use.

   Who a client is: the kernel says which user connected (SO_PEERCRED), and that cannot be faked. Every app runs as its
   own user (vapp gives each app id a number from 20001 and writes them down in /var/lib/voidix/apps/uids), so the user
   number names the app. Root is the system itself (the terminal, Voidix's own root apps). The process number is only
   used for root's programs, to find a name for the lists: a process number can be gone or belong to something else by the
   time vaudio looks (review 2026-11-10: with the old way, a connection made by a child that had already ended looked
   like "not an app" and was allowed to record).

   Recording: the same socket takes VA_HELLO_CAPTURE. Microphone clients include sandboxed V-Media, trusted apps (the files in
   /usr/share/voidix/trusted.d and /etc/voidix/trusted, the same list vapp uses) and root's own programs
   (the terminal) may record, and only while vpower says the microphone is on (/run/vpower/mic holds 1); otherwise the
   connection is answered with an error (EACCES, ENODEV) and the app's recording fails. The microphone is opened only while
   an app is recording and released at once when the last one stops. Switching the microphone off ends every recording
   (the rings are marked `gone`: the apps' reads fail). /run/vaudio/recording lists the apps that are recording (the desktop
   shell shows a card when a name appears there). The sound card's microphone is the first capture device whose name has
   DMIC in it, else the first capture device; /etc/voidix/capture-device (one line, for example plughw:0,6) overrides.

   Listening to the mix (2026-12-19): VA_HELLO_MONITOR gives the Screen Recorder app exactly what goes to the speakers, see
   proto.h. The same apps may listen as may record, the microphone switch does not matter, and nothing extra is opened:
   a listener only gets the periods that are played anyway.

   Test options: --listen PATH (make the socket itself), --sink FILE (write the mixed sound to a file at real-time speed
   instead of the sound card), --playing PATH, --device NAME, --app NAME (every client counts as this app), --idle-ms N,
   --linger-ms N; for recording --capture-source FILE (raw 16-bit stereo 48000: played as the microphone, again from the
   start each time the microphone is opened), --capture-device NAME, --mic PATH, --recording PATH, --trusted-dir DIR,
   --trusted-file FILE, --uids FILE. */
#define _GNU_SOURCE
#include "proto.h"
#include <alsa/asoundlib.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/capability.h>
#include <linux/netlink.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/inotify.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define MAX_CLIENTS    32
#define MAX_PERIOD     4096
#define PERIOD         960           /* frames: 20 ms */
#define HW_BUFFER      3840          /* frames: 80 ms in the speakers' buffer */
#define GRACE_PERIODS  12            /* a started app that has not written anything yet gets this long (240 ms) */
#define HELLO_MS       5000          /* an app that connects must say hello within this time */
#define MAX_PER_USER   16            /* connections one user (one app) may hold: half of all, so no app can shut the others out */
#define APP_UID_FIRST  20001         /* the users vapp gives to apps (UID_FIRST and UID_LAST there) */
#define APP_UID_LAST   29999

enum { WHO_ROOT, WHO_APP, WHO_OTHER };   /* the system itself; an app (named by its user number); any other user */

struct client {
	int fd;                          /* -1 = free */
	struct va_ring *ring;            /* NULL until hello */
	size_t maplen;
	uint32_t frames;
	int capture;                     /* 1 = mic, 2 = Mustang USB */
	int monitor;                     /* listens to the mix */
	int wide;                        /* 32-bit playback or monitor ring */
	uid_t uid;                       /* the user that connected (from the kernel) */
	int who;                         /* WHO_* */
	char app[64];                    /* the app's name; "" for root's programs that are not apps, "?" for an app user nobody wrote down */
	int fed, starved;                /* has it written anything since it started; periods waited for it */
	long long since_ms;              /* connected at */
};

static struct client cl[MAX_CLIENTS];
static const char *sink_path, *dev_override, *listen_path, *test_app, *playing_path = VA_PLAYING;
static long long idle_ms = 5000, linger_ms = 1000;
static const char *cap_source_path, *cap_dev_override, *mic_flag_path = VA_MIC_FLAG, *recording_path = VA_RECORDING;
static const char *trusted_dir = "/usr/share/voidix/trusted.d", *trusted_file = "/etc/voidix/trusted";
static const char *capture_dev_file = "/etc/voidix/capture-device";
static const char *uids_file = "/var/lib/voidix/apps/uids";
static volatile sig_atomic_t quitting;

/* the speakers (or the test file) */
static snd_pcm_t *pcm;
static int sink_fd = -1, sink32;
static unsigned sink_chunk; /* test: simulate short hardware writes */
static snd_pcm_format_t hw_format = SND_PCM_FORMAT_S16_LE;
static int external_output, output_volume = 40, output_muted;
static int64_t output_gain = -1;             /* software volume in millionths as the last frame had it; -1 = start at the right one */
static int volume_fd = -1, hotplug_fd = -1;
static unsigned pending_frames, pending_offset;
static int pending_playing;
static long long sink_next_ns;
static unsigned hw_period = PERIOD;
static long long reopen_at, last_open_fail_log;
static char cur_dev[64];                 /* the device open now */
static long long jack_checked;           /* when the HDMI/DP jacks were last looked at */
static int usb_bad = -1;
static int hdmi_bad = -1;                /* an HDMI/DP output that could not be opened (not tried again until unplugged) */
static int idle_periods;
static unsigned hardware_xruns;
static long long xrun_logged;
static char playing_now[512], recording_now[512];

/* the microphone (or, in tests, the file that stands in for it) */
static snd_pcm_t *cpcm;
static int csrc_fd = -1;
static long long csrc_next_ns;
static uint64_t csrc_off;
static unsigned cap_period = PERIOD;
static int capture_kind;
static long long mic_checked_ms;
static int mic_cached;

static long long now_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

static long long now_ns(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000000000LL + t.tv_nsec;
}

static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vfprintf(stdout, fmt, ap);
	va_end(ap);
	fflush(stdout);
}

/* ---- the speakers ------------------------------------------------------------------------------------------------ */

static int be_is_open(void) { return sink_path ? sink_fd >= 0 : pcm != NULL; }

/* The HDMI/DisplayPort output of `card` that has a screen with sound connected (its jack control is on), -1 if none. */
static int hdmi_pcm(int card)
{
	char name[16];
	snprintf(name, sizeof name, "hw:%d", card);
	snd_ctl_t *ctl;
	if (snd_ctl_open(&ctl, name, SND_CTL_NONBLOCK) < 0) return -1;
	int found = -1;
	snd_ctl_elem_list_t *list;
	if (snd_ctl_elem_list_malloc(&list) == 0) {
		if (snd_ctl_elem_list(ctl, list) == 0) {
			unsigned n = snd_ctl_elem_list_get_count(list);
			if (n && snd_ctl_elem_list_alloc_space(list, n) == 0) {
				if (snd_ctl_elem_list(ctl, list) == 0) {
					unsigned got = snd_ctl_elem_list_get_used(list);
					for (unsigned i = 0; i < got && found < 0; i++) {
						const char *nm = snd_ctl_elem_list_get_name(list, i);
						int dev;
						size_t len = nm ? strlen(nm) : 0;
						if (snd_ctl_elem_list_get_interface(list, i) != SND_CTL_ELEM_IFACE_CARD || len < 6 || strcmp(nm + len - 5, " Jack") ||
						    sscanf(nm, "HDMI/DP,pcm=%d", &dev) != 1 || dev < 1 || dev == hdmi_bad) continue;
						snd_ctl_elem_value_t *v;
						if (snd_ctl_elem_value_malloc(&v)) continue;
						snd_ctl_elem_value_set_numid(v, snd_ctl_elem_list_get_numid(list, i));
						if (snd_ctl_elem_read(ctl, v) == 0 && snd_ctl_elem_value_get_boolean(v, 0)) found = dev;
						snd_ctl_elem_value_free(v);
					}
				}
				snd_ctl_elem_list_free_space(list);
			}
		}
		snd_ctl_elem_list_free(list);
	}
	snd_ctl_close(ctl);
	return found;
}

static int headphone_connected(int card)
{
	char name[16];
	snprintf(name, sizeof name, "hw:%d", card);
	snd_ctl_t *ctl;
	if (snd_ctl_open(&ctl, name, SND_CTL_NONBLOCK) < 0) return 0;
	snd_ctl_elem_value_t *v;
	snd_ctl_elem_value_alloca(&v);
	snd_ctl_elem_value_set_interface(v, SND_CTL_ELEM_IFACE_CARD);
	snd_ctl_elem_value_set_name(v, "Headphone Jack");
	int connected = snd_ctl_elem_read(ctl, v) == 0 && snd_ctl_elem_value_get_boolean(v, 0);
	snd_ctl_close(ctl);
	return connected;
}

static int usb_card(int card)
{
	char path[64];
	snprintf(path, sizeof path, "/proc/asound/card%d/usbid", card);
	return access(path, F_OK) == 0;
}

static int find_device(char *out, size_t n)
{
	if (dev_override) { snprintf(out, n, "%s", dev_override); return 0; }
	if (usb_bad >= 0 && !usb_card(usb_bad)) usb_bad = -1;
	DIR *dir = opendir("/dev/snd");
	int onboard = -1, usb = -1, usb_dev = 0;
	struct dirent *e;
	while (dir && (e = readdir(dir))) {
		int c, d;
		char t;
		if (sscanf(e->d_name, "pcmC%dD%d%c", &c, &d, &t) != 3 || t != 'p') continue;
		if (usb_card(c)) {
			if (c != usb_bad && (usb < 0 || c < usb || (c == usb && d < usb_dev))) { usb = c; usb_dev = d; }
		} else if (d == 0 && (onboard < 0 || c < onboard)) onboard = c;
	}
	if (dir) closedir(dir);
	if (onboard >= 0 && headphone_connected(onboard)) snprintf(out, n, "hw:%d,0", onboard);
	else if (usb >= 0) snprintf(out, n, "hw:%d,%d", usb, usb_dev);
	else if (onboard >= 0) {
		int h = hdmi_pcm(onboard);
		char path[64];
		snprintf(path, sizeof path, "/dev/snd/pcmC%dD%dp", onboard, h);
		snprintf(out, n, "hw:%d,%d", onboard, h > 0 && access(path, F_OK) == 0 ? h : 0);
	} else return -ENODEV;
	return 0;
}

static void read_volume(void)
{
	FILE *f = fopen("/run/vpower/volume", "re");
	int percent, mute;
	if (f) {
		if (fscanf(f, "%d%d", &percent, &mute) == 2 && percent >= 0 && percent <= 100) {
			output_volume = percent;
			output_muted = !!mute;
		}
		fclose(f);
	}
}

static int sound_watch(void)
{
	int fd = socket(AF_NETLINK, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, NETLINK_KOBJECT_UEVENT);
	if (fd < 0) return -1;
	struct sockaddr_nl address = { .nl_family = AF_NETLINK, .nl_groups = 1 };
	if (bind(fd, (struct sockaddr *)&address, sizeof address)) { close(fd); return -1; }
	return fd;
}

static void sound_event(void)
{
	char event[4096];
	for (;;) {
		struct sockaddr_nl source = {0};
		socklen_t len = sizeof source;
		ssize_t n = recvfrom(hotplug_fd, event, sizeof event - 1, 0, (struct sockaddr *)&source, &len);
		if (n <= 0) break;
		if (source.nl_pid) continue;
		event[n] = 0;
		for (ssize_t i = 0; i < n; i += (ssize_t)strlen(event + i) + 1)
			if (!strcmp(event + i, "SUBSYSTEM=sound")) {
				jack_checked = reopen_at = 0;
				usb_bad = -1;
				break;
			}
	}
}

static int hw_open_name(const char *name);
static int hw_open(void)
{
	char name[64];
	int e;
	for (int tries = 0; tries < 3; tries++) {
		if ((e = find_device(name, sizeof name)) < 0) return e;
		int c = -1, d = 0;
		int hardware = sscanf(name, "hw:%d,%d", &c, &d) == 2;
		external_output = hardware && (usb_card(c) || d != 0);
		e = hw_open_name(name);
		if (e < 0 && hardware && usb_card(c)) {
			char plug[64];
			snprintf(plug, sizeof plug, "plughw:%d,%d", c, d);
			e = hw_open_name(plug);
		}
		if (!e) { snprintf(cur_dev, sizeof cur_dev, "%s", name); return 0; }
		if (dev_override || !hardware || !external_output) return e;
		if (usb_card(c)) usb_bad = c;
		else hdmi_bad = d;
		say("vaudio: external sound output unavailable, trying another output\n");
	}
	return e;
}

static int hw_open_name(const char *name)
{
	int e;
	snd_pcm_t *p;
	if ((e = snd_pcm_open(&p, name, SND_PCM_STREAM_PLAYBACK, SND_PCM_NONBLOCK)) < 0) return e;
	snd_pcm_hw_params_t *hw;
	snd_pcm_hw_params_alloca(&hw);
	snd_pcm_uframes_t ps = PERIOD, bs = HW_BUFFER;
	const snd_pcm_format_t formats[] = { SND_PCM_FORMAT_S32_LE, SND_PCM_FORMAT_S24_LE,
	                                     SND_PCM_FORMAT_S24_3LE, SND_PCM_FORMAT_S16_LE };
	for (unsigned i = 0; i < sizeof formats / sizeof formats[0]; i++) {
		ps = capture_kind==2 ? 240 : PERIOD; bs = ps*4;
		if ((e = snd_pcm_hw_params_any(p, hw)) < 0 ||
		    (e = snd_pcm_hw_params_set_access(p, hw, SND_PCM_ACCESS_RW_INTERLEAVED)) < 0 ||
		    (e = snd_pcm_hw_params_set_format(p, hw, formats[i])) < 0 ||
		    (e = snd_pcm_hw_params_set_channels(p, hw, VA_CHANNELS)) < 0 ||
		    (e = snd_pcm_hw_params_set_rate(p, hw, VA_RATE, 0)) < 0 ||
		    (e = snd_pcm_hw_params_set_period_size_near(p, hw, &ps, NULL)) < 0 ||
		    (e = snd_pcm_hw_params_set_buffer_size_near(p, hw, &bs)) < 0 ||
		    (e = snd_pcm_hw_params(p, hw)) < 0) continue;
		hw_format = formats[i];
		break;
	}
	if (e < 0) { snd_pcm_close(p); return e; }
	if (!ps || ps > MAX_PERIOD) { snd_pcm_close(p); return -EINVAL; }
	snd_pcm_sw_params_t *sw;
	snd_pcm_sw_params_alloca(&sw);
	if ((e = snd_pcm_sw_params_current(p, sw)) < 0 ||
	    (e = snd_pcm_sw_params_set_avail_min(p, sw, ps)) < 0 ||
	    (e = snd_pcm_sw_params_set_start_threshold(p, sw, ps * 2 < bs ? ps * 2 : bs)) < 0 ||
	    (e = snd_pcm_sw_params(p, sw)) < 0 ||
	    (e = snd_pcm_prepare(p)) < 0) { snd_pcm_close(p); return e; }
	pcm = p;
	output_gain = -1;
	hw_period = (unsigned)ps;
	say("vaudio: output opened (%s, %s, %d significant bits, period %lu frames, buffer %lu)\n",
	    name, snd_pcm_format_name(hw_format), snd_pcm_hw_params_get_sbits(hw), (unsigned long)ps, (unsigned long)bs);
	return 0;
}

static int be_open(void)
{
	if (sink_path) {
		sink_fd = open(sink_path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
		if (sink_fd < 0) return -errno;
		hw_period = capture_kind==2 ? 240 : PERIOD;
		sink_next_ns = now_ns() - 2LL * hw_period * 1000000000LL / VA_RATE;     /* the first three periods go out at once, like a buffer fill */
		return 0;
	}
	return hw_open();
}

static void be_close(void)
{
	if (sink_path) {
		if (sink_fd >= 0) close(sink_fd);
		sink_fd = -1;
	} else if (pcm) {
		snd_pcm_drop(pcm);
		snd_pcm_close(pcm);
		pcm = NULL;
		say("vaudio: speakers released\n");
	}
	idle_periods = 0;
}

/* 1 = a period can be written now, 0 = not yet, -1 = the speakers are gone. */
static void hardware_xrun(void)
{
	hardware_xruns++;
	long long now = now_ms();
	if (!xrun_logged || now - xrun_logged >= 5000) {
		say("vaudio: hardware playback underruns: %u\n", hardware_xruns);
		xrun_logged = now;
	}
}

static int be_room(unsigned need)
{
	if (sink_path) return now_ns() >= sink_next_ns;
	snd_pcm_sframes_t a = snd_pcm_avail_update(pcm);
	if (a == -EPIPE) {                                  /* ran empty (we were late): start over */
		hardware_xrun();
		if (snd_pcm_prepare(pcm) < 0) return -1;
		a = snd_pcm_avail_update(pcm);
	} else if (a == -ESTRPIPE) {
		int r;
		r = snd_pcm_resume(pcm);
		if (r == -EAGAIN) return 0;
		if (r < 0) snd_pcm_prepare(pcm);
		a = snd_pcm_avail_update(pcm);
	}
	if (a < 0) return -1;
	return a >= (snd_pcm_sframes_t)need;
}

static int32_t sample24(int32_t v)
{
	int64_t rounded = ((int64_t)v + 128) >> 8;
	return rounded > 8388607 ? 8388607 : (int32_t)rounded;
}

static int16_t sample16(int32_t v)
{
	int64_t rounded = ((int64_t)v + 32768) >> 16;
	return rounded > 32767 ? 32767 : rounded < -32768 ? -32768 : (int16_t)rounded;
}

/* For a 16-bit device: what does not fit in 16 bits turns into faint even noise (triangular dither) instead of
   distortion that follows the music. Samples that fit, silence included, stay as they are. */
static int16_t dither16(int32_t v)
{
	static uint32_t seed = 0x9e3779b9;
	if (!(v & 0xffff)) return sample16(v);
	seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5;
	int64_t w = (int64_t)v + (int32_t)(seed & 0xffff) - (int32_t)(seed >> 16);
	return sample16(w > INT32_MAX ? INT32_MAX : w < INT32_MIN ? INT32_MIN : (int32_t)w);
}

/* Write only what the device accepted. The caller retains the rest of the
   mixed period, without advancing the input rings again. */
static int be_write(const int32_t *buf, unsigned frames)
{
	union { int32_t i32[MAX_PERIOD * 2]; int16_t i16[MAX_PERIOD * 2]; unsigned char packed[MAX_PERIOD * 6]; } out;
	if (sink_path) {
		if (sink_chunk && frames > sink_chunk) frames = sink_chunk;
		const void *data = buf;
		size_t len = (size_t)frames * VA_FRAME32;
		if (!sink32) {
			for (unsigned i = 0; i < frames * 2; i++) out.i16[i] = sample16(buf[i]);
			data = out.i16;
			len = (size_t)frames * VA_FRAME;
		}
		const char *p = data;
		while (len) {
			ssize_t n = write(sink_fd, p, len);
			if (n < 0 && errno == EINTR) continue;
			if (n <= 0) return -1;
			p += n; len -= n;
		}
		sink_next_ns += (long long)frames * 1000000000LL / VA_RATE;
		return (int)frames;
	}
	/* The onboard codec implements Master volume in hardware. USB and HDMI
	   may have no such control. Apply the system volume before conversion, and
	   glide to a new one (10 ms from end to end): a jump clicks. */
	int64_t gain = external_output ? (output_muted ? 0 : output_volume * output_volume * output_volume) : 1000000;
	enum { GLIDE = 1000000 / 480 };
	int64_t from = output_gain < 0 ? gain : output_gain, now = from;
	for (unsigned i = 0; i < frames * 2; i++) {
		if (!(i & 1) && now != gain) now = now < gain ? (gain - now > GLIDE ? now + GLIDE : gain) : now - gain > GLIDE ? now - GLIDE : gain;
		int32_t sample = (int32_t)((int64_t)buf[i] * now / 1000000);
		if (hw_format == SND_PCM_FORMAT_S32_LE) out.i32[i] = sample;
		else if (hw_format == SND_PCM_FORMAT_S24_LE) out.i32[i] = sample24(sample);
		else if (hw_format == SND_PCM_FORMAT_S24_3LE) {
			uint32_t v = (uint32_t)sample24(sample);
			out.packed[3 * i] = v; out.packed[3 * i + 1] = v >> 8; out.packed[3 * i + 2] = v >> 16;
		} else out.i16[i] = dither16(sample);
	}
	snd_pcm_sframes_t n = snd_pcm_writei(pcm, &out, frames);
	if (n == -EPIPE) {
		hardware_xrun();
		if (snd_pcm_prepare(pcm) < 0) return -1;
		n = snd_pcm_writei(pcm, &out, frames);
	}
	if (n == -EAGAIN || n == -EINTR) return 0;
	if (n < 0) return -1;
	int64_t moved = n * GLIDE;                                      /* only as far as the frames the device took */
	output_gain = from < gain ? (gain - from > moved ? from + moved : gain) : from - gain > moved ? from - moved : gain;
	return (int)n;
}

static unsigned be_latency(void)
{
	if (sink_path || !pcm) return 0;
	snd_pcm_sframes_t d = 0;
	if (snd_pcm_delay(pcm, &d) < 0 || d < 0) return 0;
	return (unsigned)d;
}

/* ---- the clients -------------------------------------------------------------------------------------------------- */

static void app_of_pid(pid_t pid, char *out, size_t n)
{
	out[0] = 0;
	char p[64], line[256];
	snprintf(p, sizeof p, "/proc/%d/cgroup", (int)pid);
	FILE *f = fopen(p, "re");
	if (!f) return;
	while (fgets(line, sizeof line, f)) {
		const char *a = strstr(line, "/apps/");
		if (!a) continue;
		a += 6;
		size_t l = strcspn(a, "/\n");
		if (l && l < n) { memcpy(out, a, l); out[l] = 0; }
		break;
	}
	fclose(f);
}

/* Who connected (see the top of the file). */
static void identify(struct client *c, const struct ucred *uc)
{
	c->uid = uc->uid;
	c->app[0] = 0;
	if (test_app) {                                 /* tests: every client counts as this app */
		c->who = WHO_APP;
		snprintf(c->app, sizeof c->app, "%s", test_app);
	} else if (uc->uid == 0) {
		c->who = WHO_ROOT;
		app_of_pid(uc->pid, c->app, sizeof c->app); /* Voidix's own root apps run in an app group; the terminal does not */
	} else if (uc->uid >= APP_UID_FIRST && uc->uid <= APP_UID_LAST) {
		c->who = WHO_APP;
		FILE *f = fopen(uids_file, "re");
		char line[256], a[64];
		unsigned u;
		while (f && fgets(line, sizeof line, f))
			if (sscanf(line, "%63s %u", a, &u) == 2 && u == uc->uid) { snprintf(c->app, sizeof c->app, "%s", a); break; }
		if (f) fclose(f);
		if (!c->app[0]) snprintf(c->app, sizeof c->app, "?");
	} else c->who = WHO_OTHER;
}

static void drop_client(struct client *c)
{
	if (c->ring) munmap(c->ring, c->maplen);
	if (c->fd >= 0) close(c->fd);
	memset(c, 0, sizeof *c);
	c->fd = -1;
}

static int nclients(void)
{
	int n = 0;
	for (int i = 0; i < MAX_CLIENTS; i++) if (cl[i].fd >= 0) n++;
	return n;
}

static void send_msg(int fd, uint32_t type, uint32_t a, uint32_t b, int pass_fd)
{
	struct va_msg m = { type, a, b };
	struct iovec iov = { &m, sizeof m };
	char ctl[CMSG_SPACE(sizeof(int))] = { 0 };
	struct msghdr mh = { .msg_iov = &iov, .msg_iovlen = 1 };
	if (pass_fd >= 0) {
		mh.msg_control = ctl;
		mh.msg_controllen = sizeof ctl;
		struct cmsghdr *cm = CMSG_FIRSTHDR(&mh);
		cm->cmsg_level = SOL_SOCKET;
		cm->cmsg_type = SCM_RIGHTS;
		cm->cmsg_len = CMSG_LEN(sizeof(int));
		memcpy(CMSG_DATA(cm), &pass_fd, sizeof(int));
	}
	sendmsg(fd, &mh, MSG_DONTWAIT | MSG_NOSIGNAL);
}

static void tick(struct client *c)
{
	if (atomic_exchange(&c->ring->tick_pending, 1) == 0) send_msg(c->fd, VA_TICK, 0, 0, -1);
}

static int mic_is_on(void);
static int may_record(const struct client *c);

static void hello(struct client *c, const struct va_msg *m, int capture, int monitor, int wide)
{
	if (m->a != VA_VERSION) { send_msg(c->fd, VA_ERR, EPROTO, 0, -1); return; }
	if (monitor && !may_record(c)) {
		if (c->who == WHO_OTHER) say("vaudio: a program of user %u asked to listen to the mix: refused (not an app, not the system)\n", (unsigned)c->uid);
		else say("vaudio: %s asked to listen to the mix: refused (not a trusted app)\n", c->app);
		send_msg(c->fd, VA_ERR, EACCES, 0, -1);
		return;
	}
	if (capture) {
		if (capture==2 && (c->who!=WHO_APP || strcmp(c->app,"vmedia"))) {
			send_msg(c->fd, VA_ERR, EACCES, 0, -1); return;
		}
		if (!may_record(c) && !(c->who == WHO_APP && !strcmp(c->app, "vmedia"))) {
			if (c->who == WHO_OTHER) say("vaudio: a program of user %u asked to record: refused (not an app, not the system)\n", (unsigned)c->uid);
			else say("vaudio: %s asked to record: refused (not a trusted app)\n", c->app);
			send_msg(c->fd, VA_ERR, EACCES, 0, -1);
			return;
		}
		if (!mic_is_on()) {
			say("vaudio: %s asked to record: refused (the microphone is off)\n", c->app[0] ? c->app : "-");
			send_msg(c->fd, VA_ERR, ENODEV, 0, -1);
			return;
		}
	}
	/* Only one capture source may feed the shared engine at a time. */
	if (capture) for (int i=0;i<MAX_CLIENTS;i++) {
		struct client *other=&cl[i];
		if (other->fd>=0 && other->ring && other->capture && other->capture!=capture &&
		    !atomic_load(&other->ring->gone)) {
			send_msg(c->fd,VA_ERR,EBUSY,0,-1); return;
		}
	}
	uint32_t frames = m->b < VA_RING_MIN ? VA_RING_MIN : m->b > VA_RING_MAX ? VA_RING_MAX : m->b;
	size_t len = VA_HDR + (size_t)frames * (wide ? VA_FRAME32 : VA_FRAME);
	int mfd = memfd_create("vaudio-ring", MFD_CLOEXEC | MFD_ALLOW_SEALING);
	if (mfd < 0) { send_msg(c->fd, VA_ERR, (uint32_t)errno, 0, -1); return; }
	void *map = MAP_FAILED;
	if (ftruncate(mfd, (off_t)len) == 0) map = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, mfd, 0);
	if (map == MAP_FAILED || fcntl(mfd, F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_SEAL) < 0) {
		uint32_t e = (uint32_t)errno;
		if (map != MAP_FAILED) munmap(map, len);
		close(mfd);
		send_msg(c->fd, VA_ERR, e, 0, -1);
		return;
	}
	c->ring = map;
	c->maplen = len;
	c->frames = frames;
	c->capture = capture;
	c->monitor = monitor;
	c->wide = wide;
	if (monitor) say("vaudio: %s listens to the mix\n", c->app[0] ? c->app : "-");
	c->ring->magic = VA_MAGIC;
	c->ring->frames = frames;
	send_msg(c->fd, VA_OK, frames, capture ? PERIOD : hw_period, mfd);    /* a listener: the size of the periods it gets now */
	close(mfd);
}

/* The client never supplies a path. Only the first available raw MIDI input
   is opened, on an explicit request from the V-Media application UID. */
static void midi_input(struct client *c,const struct va_msg *m)
{
	if (m->a!=VA_VERSION || c->who!=WHO_APP || strcmp(c->app,"vmedia")) {
		send_msg(c->fd,VA_ERR,EACCES,0,-1);
		return;
	}
	DIR *dir=opendir("/dev/snd");
	int input=-1;
	if (dir) {
		struct dirent *entry;
		while ((entry=readdir(dir))) {
			unsigned card,device;
			char extra;
			if (sscanf(entry->d_name,"midiC%uD%u%c",&card,&device,&extra)!=2) continue;
			input=openat(dirfd(dir),entry->d_name,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
			if (input<0) continue;
			struct stat st;
			if (!fstat(input,&st) && S_ISCHR(st.st_mode)) break;
			close(input);
			input=-1;
		}
		closedir(dir);
	}
	if (input<0) send_msg(c->fd,VA_ERR,ENODEV,0,-1);
	else {
		send_msg(c->fd,VA_OK,0,0,input);
		close(input);
	}
}

/* A program that stops in the middle of a sound (pause, the next song) ends it with a step, and that clicks. So the first
   FADE frames that were to come are taken along, fading away, and go into the next period. They still count as not played. */
enum { FADE = 480 };                         /* 10 ms */
static int64_t tail[FADE * 2];
static int tail_frames;

static void fade_out(struct client *c)
{
	struct va_ring *r = c->ring;
	if (!r || !c->fed || c->capture || c->monitor) return;
	c->fed = c->starved = 0;
	uint64_t w = atomic_load(&r->written), p = atomic_load(&r->played);
	if (w <= p || w - p > c->frames) return;                       /* nothing left: it ended by itself */
	int n = w - p < FADE ? (int)(w - p) : FADE;
	const void *d = (const char *)r + VA_HDR;
	for (int k = 0; k < n; k++) {
		uint64_t idx = (p + (uint64_t)k) % c->frames;
		int64_t t = n - k, level = t * t * (3LL * (n + 1) - 2 * t) * 65536 / ((int64_t)(n + 1) * (n + 1) * (n + 1));     /* without corners */
		for (int ch = 0; ch < 2; ch++) {
			int64_t v = c->wide ? ((const int32_t *)d)[2 * idx + ch] : (int64_t)((const int16_t *)d)[2 * idx + ch] * 65536;
			tail[2 * k + ch] += v * level / 65536;
		}
	}
	if (n > tail_frames) tail_frames = n;
}

/* Read what a client sent. Returns 0, or -1 if it has gone (the client is dropped). */
static void client_messages(struct client *c)
{
	for (int left = 32; left > 0; left--) {             /* what is still there comes next time: an app that never stops sending must not hold up the others */
		struct va_msg m;
		ssize_t r = recv(c->fd, &m, sizeof m, MSG_DONTWAIT);
		if (r == 0 || (r < 0 && errno != EAGAIN && errno != EINTR)) { drop_client(c); return; }
		if (r < 0) {
			if (errno == EINTR) continue;
			return;
		}
		if (r != sizeof m) continue;
		switch (m.type) {
		case VA_MIDI_INPUT:
			midi_input(c,&m);
			break;
		case VA_HELLO:
			if (!c->ring) hello(c, &m, 0, 0, 0);
			break;
		case VA_HELLO_GUITAR:
			if (!c->ring) hello(c, &m, 2, 0, 0);
			break;
		case VA_HELLO_CAPTURE:
			if (!c->ring) hello(c, &m, 1, 0, 0);
			break;
		case VA_HELLO_MONITOR:
			if (!c->ring) hello(c, &m, 0, 1, 0);
			break;
		case VA_HELLO_PLAYBACK32:
			if (!c->ring) hello(c, &m, 0, 0, 1);
			break;
		case VA_HELLO_MONITOR32:
			if (!c->ring) hello(c, &m, 0, 1, 1);
			break;
		case VA_STOP:
			if (c->ring) {
				atomic_store(&c->ring->run, 0);
				fade_out(c);                            /* (before the answer: after it the program writes there) */
				c->fed = c->starved = 0;
			}
			send_msg(c->fd, VA_ACK, 0, 0, -1);
			break;
		default:                                    /* VA_KICK: nothing to do, the loop looks at every ring anyway */
			break;
		}
	}
}

static void accept_clients(int lfd)
{
	for (;;) {
		int fd = accept4(lfd, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);
		if (fd < 0) return;
		struct ucred uc;
		socklen_t l = sizeof uc;
		if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &uc, &l)) { close(fd); continue; }   /* (nobody we could name) */
		struct client *c = NULL;
		int same = 0;
		for (int i = 0; i < MAX_CLIENTS; i++) {
			if (cl[i].fd < 0) { if (!c) c = &cl[i]; }
			else if (cl[i].uid == uc.uid) same++;
		}
		if (!c || (same >= MAX_PER_USER && uc.uid != 0)) { close(fd); continue; }   /* (root is the system itself: not counted) */
		memset(c, 0, sizeof *c);
		c->fd = fd;
		c->since_ms = now_ms();
		identify(c, &uc);
	}
}

/* ---- mixing -------------------------------------------------------------------------------------------------------- */

/* Mix the next period of every playing client into out. Returns how many clients are (still) playing. */
static int mix(int32_t *out)
{
	static int64_t acc[MAX_PERIOD * 2];
	int playing = 0;
	memset(acc, 0, (size_t)hw_period * 2 * sizeof acc[0]);
	for (int i = 0; i < MAX_CLIENTS; i++) {
		struct client *c = &cl[i];
		if (c->fd < 0 || !c->ring || c->capture || c->monitor) continue;
		struct va_ring *r = c->ring;
		if (!atomic_load(&r->run)) { fade_out(c); c->fed = c->starved = 0; continue; }
		uint64_t w = atomic_load(&r->written), p = atomic_load(&r->played);
		if (w < p || w - p > c->frames) { drop_client(c); continue; }                /* the app wrote nonsense */
		uint32_t n = w - p < hw_period ? (uint32_t)(w - p) : hw_period;
		if (n == 0) {
			if (!c->fed && ++c->starved <= GRACE_PERIODS) { playing++; continue; }
			atomic_store(&r->xrun, 1);                                               /* ran dry */
			atomic_store(&r->run, 0);
			c->fed = c->starved = 0;
			tick(c);
			continue;
		}
		c->fed = 1;
		playing++;
		const void *d = (const char *)r + VA_HDR;
		for (uint32_t k = 0; k < n; k++) {
			uint64_t idx = (p + k) % c->frames;
			if (c->wide) {
				const int32_t *v = d;
				acc[2 * k] += v[2 * idx];
				acc[2 * k + 1] += v[2 * idx + 1];
			} else {
				const int16_t *v = d;
				acc[2 * k] += (int32_t)v[2 * idx] * 65536;
				acc[2 * k + 1] += (int32_t)v[2 * idx + 1] * 65536;
			}
		}
		atomic_store(&r->played, p + n);
		tick(c);
	}
	if (tail_frames) {
		unsigned n = (unsigned)tail_frames < hw_period ? (unsigned)tail_frames : hw_period;
		for (unsigned k = 0; k < n * 2; k++) acc[k] += tail[k];
		memset(tail, 0, sizeof tail);
		tail_frames = 0;
		playing++;
	}
	for (unsigned k = 0; k < hw_period * 2; k++) out[k] = acc[k] > INT32_MAX ? INT32_MAX : acc[k] < INT32_MIN ? INT32_MIN : (int32_t)acc[k];
	return playing;
}

static int any_running(void)
{
	for (int i = 0; i < MAX_CLIENTS; i++) if (cl[i].fd >= 0 && cl[i].ring && !cl[i].capture && !cl[i].monitor && atomic_load(&cl[i].ring->run)) return 1;
	return 0;
}

static int cap_is_open(void) { return cap_source_path ? csrc_fd >= 0 : cpcm != NULL; }

/* /run/vaudio/playing: the apps that are playing, so that the compositor does not freeze them; and /run/vaudio/recording: the
   apps that are recording ("-" for a program that is not an app), so that the shell can say so. One name per line, each once. */
static void publish_apps(int capture, int force)
{
	char text[sizeof playing_now] = "";
	char *state = capture ? recording_now : playing_now;
	const char *path = capture ? recording_path : playing_path;
	size_t len = 0;
	for (int i = 0; i < MAX_CLIENTS; i++) {
		struct client *c = &cl[i];
		if (c->fd < 0 || !c->ring || !!(c->capture || c->monitor) != !!capture ||
		    (!atomic_load(&c->ring->run) && (capture || !c->wide || !atomic_load(&c->ring->intent)))) continue;
		const char *name = c->app;
		if (c->monitor) {
			if (!name[0]) name = "-";
		} else if (capture) {
			if (atomic_load(&c->ring->gone) || atomic_load(&c->ring->xrun) || !cap_is_open()) continue;
			if (!name[0]) name = "-";
		} else if (!name[0]) name = "-";
		char key[80];                                                 /* a name only once */
		snprintf(key, sizeof key, "%s\n", name);
		int dup = 0;
		for (const char *f = text; (f = strstr(f, key)); f++) if (f == text || f[-1] == '\n') { dup = 1; break; }
		if (dup) continue;
		len += (size_t)snprintf(text + len, sizeof text - len, "%s\n", name);
		if (len >= sizeof text) { len = sizeof text - 1; break; }
	}
	if (!force && !strcmp(text, state)) return;
	snprintf(state, sizeof playing_now, "%s", text);
	char tmp[300];
	snprintf(tmp, sizeof tmp, "%s.new", path);
	FILE *f = fopen(tmp, "w");
	if (!f) return;
	fputs(text, f);
	if (fclose(f) == 0) rename(tmp, path);
}

/* ---- the microphone ------------------------------------------------------------------------------------------------ */

/* Does vpower say the microphone is on? (the file holds 1) */
static int mic_is_on(void)
{
	FILE *f = fopen(mic_flag_path, "re");
	int on = 0;
	if (f) {
		on = fgetc(f) == '1';
		fclose(f);
	}
	return on;
}

/* Does a list file name this app? One app id per line; '#' starts a comment (the same files vapp reads). */
static int listed_in(const char *path, const char *id)
{
	FILE *f = fopen(path, "re");
	if (!f) return 0;
	char line[256];
	int yes = 0;
	while (!yes && fgets(line, sizeof line, f)) {
		char *h = strchr(line, '#');
		if (h) *h = 0;
		for (char *t = strtok(line, " \t\r\n"); t; t = strtok(NULL, " \t\r\n"))
			if (!strcmp(t, id)) { yes = 1; break; }
	}
	fclose(f);
	return yes;
}

/* May this client record? Root's own programs may (the terminal, Voidix's root apps: root could open the sound card itself
   anyway). An app may if it is trusted (the packages' own apps and the user's list); hello handles the separate V-Media
   microphone permission. Other sandboxed clients cannot record. (In tests, an app with no name stands for "not an app".) */
static int may_record(const struct client *c)
{
	const char *app = c->app;
	if (c->who == WHO_ROOT) return 1;
	if (c->who != WHO_APP) return 0;
	if (!app[0]) return test_app != NULL;
	DIR *d = opendir(trusted_dir);
	if (d) {
		struct dirent *e;
		while ((e = readdir(d))) {
			if (e->d_name[0] == '.') continue;
			char p[600];
			snprintf(p, sizeof p, "%s/%s", trusted_dir, e->d_name);
			if (listed_in(p, app)) { closedir(d); return 1; }
		}
		closedir(d);
	}
	return listed_in(trusted_file, app);
}

/* The microphone: /etc/voidix/capture-device if it names one, else the first capture device whose name has DMIC in it, else the
   first capture device (as "plughw:C,D": alsa-lib converts what the hardware gives to 16-bit stereo 48000). */
static int cap_find_device(char *out, size_t n)
{
	if (cap_dev_override) { snprintf(out, n, "%s", cap_dev_override); return 0; }
	FILE *f = fopen(capture_dev_file, "re");
	if (f) {
		char line[80];
		int found = 0;
		while (!found && fgets(line, sizeof line, f)) {
			line[strcspn(line, "\r\n")] = 0;
			if (line[0] && line[0] != '#') { snprintf(out, n, "%s", line); found = 1; }
		}
		fclose(f);
		if (found) return 0;
	}
	DIR *d = opendir("/dev/snd");
	int bc = -1, bd = -1, bscore = 0;
	struct dirent *e;
	while (d && (e = readdir(d))) {
		int c, dv;
		char t;
		if (sscanf(e->d_name, "pcmC%dD%d%c", &c, &dv, &t) != 3 || t != 'c') continue;
		char p[96], info[256] = "";
		snprintf(p, sizeof p, "/proc/asound/card%d/pcm%dc/info", c, dv);
		FILE *i = fopen(p, "re");
		if (i) {
			size_t r = fread(info, 1, sizeof info - 1, i);
			info[r] = 0;
			fclose(i);
		}
		int score = strcasestr(info, "dmic") ? 2 : 1;
		if (bc < 0 || score > bscore || (score == bscore && (c < bc || (c == bc && dv < bd)))) { bc = c; bd = dv; bscore = score; }
	}
	if (d) closedir(d);
	if (bc < 0) return -ENODEV;
	snprintf(out, n, "plughw:%d,%d", bc, bd);
	return 0;
}

/* Only accept a USB capture PCM on a matching card. Neither an arbitrary
   client-supplied path nor the normal microphone is a fallback. */
static int mustang_card(int card)
{
	if (!usb_card(card)) return 0;
	const char *paths[]={"/proc/asound/card%d/stream0","/sys/class/sound/card%d/device/../product"};
	for (unsigned i=0;i<sizeof paths/sizeof *paths;i++) {
		char path[128],line[512];
		snprintf(path,sizeof path,paths[i],card);
		FILE *f=fopen(path,"re");
		if (!f) continue;
		int ok=fgets(line,sizeof line,f) && strcasestr(line,"micro") && strcasestr(line,"mustang");
		fclose(f);
		if (ok) return 1;
	}
	return 0;
}

static int find_guitar(char *out,size_t n)
{
	DIR *dir=opendir("/dev/snd");
	if (!dir) return -ENODEV;
	int card=-1,device=-1;
	struct dirent *e;
	while ((e=readdir(dir))) {
		int c,d;
		char direction,trailing;
		if (sscanf(e->d_name,"pcmC%dD%d%c%c",&c,&d,&direction,&trailing)!=3 ||
		    direction!='c' || !mustang_card(c)) continue;
		if (card<0 || c<card || (c==card && d<device)) { card=c; device=d; }
	}
	closedir(dir);
	if (card<0) return -ENODEV;
	snprintf(out,n,"plughw:%d,%d",card,device);
	return 0;
}

static int cap_hw_open(void)
{
	char name[96];
	int e = capture_kind==2 ? find_guitar(name,sizeof name) : cap_find_device(name, sizeof name);
	if (e < 0) return e;
	snd_pcm_t *p;
	if ((e = snd_pcm_open(&p, name, SND_PCM_STREAM_CAPTURE, SND_PCM_NONBLOCK)) < 0) return e;
	snd_pcm_hw_params_t *hw;
	snd_pcm_hw_params_alloca(&hw);
	snd_pcm_uframes_t ps = capture_kind==2 ? 240 : PERIOD, bs = ps*4;
	if ((e = snd_pcm_hw_params_any(p, hw)) < 0 ||
	    (e = snd_pcm_hw_params_set_access(p, hw, SND_PCM_ACCESS_RW_INTERLEAVED)) < 0 ||
	    (e = snd_pcm_hw_params_set_format(p, hw, SND_PCM_FORMAT_S16_LE)) < 0 ||
	    (e = snd_pcm_hw_params_set_channels(p, hw, VA_CHANNELS)) < 0 ||
	    (e = snd_pcm_hw_params_set_rate(p, hw, VA_RATE, 0)) < 0 ||
	    (e = snd_pcm_hw_params_set_period_size_near(p, hw, &ps, NULL)) < 0 ||
	    (e = snd_pcm_hw_params_set_buffer_size_near(p, hw, &bs)) < 0 ||
	    (e = snd_pcm_hw_params(p, hw)) < 0) { snd_pcm_close(p); return e; }
	if (ps == 0 || ps > MAX_PERIOD) { snd_pcm_close(p); return -EINVAL; }
	snd_pcm_sw_params_t *sw;
	snd_pcm_sw_params_alloca(&sw);
	if ((e = snd_pcm_sw_params_current(p, sw)) < 0 ||
	    (e = snd_pcm_sw_params_set_avail_min(p, sw, ps)) < 0 ||
	    (e = snd_pcm_sw_params(p, sw)) < 0 ||
	    (e = snd_pcm_prepare(p)) < 0 ||
	    (e = snd_pcm_start(p)) < 0) { snd_pcm_close(p); return e; }
	cpcm = p;
	cap_period = (unsigned)ps;
	say("vaudio: microphone opened (%s, period %lu frames, buffer %lu)\n", name, (unsigned long)ps, (unsigned long)bs);
	return 0;
}

static int cap_open(void)
{
	if (cap_source_path) {
		csrc_fd = open(cap_source_path, O_RDONLY | O_CLOEXEC);
		if (csrc_fd < 0) return -errno;
		cap_period = capture_kind==2 ? 240 : PERIOD;
		csrc_off = 0;
		csrc_next_ns = now_ns() + (long long)cap_period * 1000000000LL / VA_RATE;
		say("vaudio: microphone opened (test source %s)\n", cap_source_path);
		return 0;
	}
	return cap_hw_open();
}

static void cap_close(void)
{
	if (cap_source_path) {
		if (csrc_fd < 0) return;
		close(csrc_fd);
		csrc_fd = -1;
	} else if (cpcm) {
		snd_pcm_drop(cpcm);
		snd_pcm_close(cpcm);
		cpcm = NULL;
	} else return;
	say("vaudio: microphone released\n");
}

/* Frames read into buf (0 = none yet), or -1 if the microphone is gone. */
static int cap_read(int16_t *buf)
{
	if (cap_source_path) {
		if (now_ns() < csrc_next_ns) return 0;
		csrc_next_ns += (long long)cap_period * 1000000000LL / VA_RATE;
		off_t size = lseek(csrc_fd, 0, SEEK_END);
		size_t need = (size_t)cap_period * VA_FRAME, got = 0;
		if (size < (off_t)VA_FRAME) { memset(buf, 0, need); return (int)cap_period; }
		size -= size % VA_FRAME;
		while (got < need) {
			ssize_t r = pread(csrc_fd, (char *)buf + got, need - got < (size_t)(size - (off_t)csrc_off) ? need - got : (size_t)(size - (off_t)csrc_off), (off_t)csrc_off);
			if (r <= 0) return -1;
			got += (size_t)r;
			csrc_off = (csrc_off + (uint64_t)r) % (uint64_t)size;
		}
		return (int)cap_period;
	}
	snd_pcm_sframes_t a = snd_pcm_avail_update(cpcm);
	if (a == -EPIPE) {                                      /* we were late: start over */
		snd_pcm_prepare(cpcm);
		snd_pcm_start(cpcm);
		return 0;
	} else if (a == -ESTRPIPE) {
		int r;
		while ((r = snd_pcm_resume(cpcm)) == -EAGAIN) usleep(1000);
		if (r < 0) { snd_pcm_prepare(cpcm); snd_pcm_start(cpcm); }
		return 0;
	}
	if (a < 0) return -1;
	if (a < (snd_pcm_sframes_t)cap_period) return 0;
	snd_pcm_sframes_t n = snd_pcm_readi(cpcm, buf, cap_period);
	if (n == -EPIPE) { snd_pcm_prepare(cpcm); snd_pcm_start(cpcm); return 0; }
	if (n == -EAGAIN) return 0;
	return n < 0 ? -1 : (int)n;
}

/* Put n frames of the microphone into the ring of every app that is recording. */
static void cap_deliver(const int16_t *buf, uint32_t n)
{
	for (int i = 0; i < MAX_CLIENTS; i++) {
		struct client *c = &cl[i];
		if (c->fd < 0 || !c->ring || !c->capture) continue;
		struct va_ring *r = c->ring;
		if (!atomic_load(&r->run) || atomic_load(&r->gone)) continue;
		uint64_t w = atomic_load(&r->written), p = atomic_load(&r->played);
		if (w < p || w - p > c->frames) { drop_client(c); continue; }                  /* the app wrote nonsense */
		uint32_t win = atomic_load(&r->window);
		uint32_t lim = win >= 1 && win < c->frames ? win : c->frames;
		if (w - p + n > lim) {                                                          /* the app did not read: overflow */
			atomic_store(&r->xrun, 1);
			atomic_store(&r->run, 0);
			tick(c);
			continue;
		}
		char *dst = (char *)r + VA_HDR;
		uint32_t pos = (uint32_t)(w % c->frames);
		size_t first = c->frames - pos < n ? c->frames - pos : n;
		memcpy(dst + (size_t)pos * VA_FRAME, buf, first * VA_FRAME);
		if (n > first) memcpy(dst, (const char *)buf + first * VA_FRAME, (n - first) * VA_FRAME);
		atomic_store(&r->written, w + n);
		tick(c);
	}
}

/* Listening to the mix: each period that goes to the speakers is copied, untouched, to every listener's ring, with where it
   sits in the ring and when it reaches the speakers (now plus what is still in their buffer). A listener that does not read
   in time loses that period (`xrun` is set and stays set until the app clears it) and keeps listening. */
static void mon_deliver(const int32_t *buf, uint32_t n, long long at)
{
	static int16_t narrow[MAX_PERIOD * 2];
	int converted = 0;
	for (int i = 0; i < MAX_CLIENTS; i++) {
		struct client *c = &cl[i];
		if (c->fd < 0 || !c->ring || !c->monitor) continue;
		struct va_ring *r = c->ring;
		if (!atomic_load(&r->run)) continue;
		uint64_t w = atomic_load(&r->written), p = atomic_load(&r->played);
		if (w < p || w - p > c->frames) { drop_client(c); continue; }
		uint32_t win = atomic_load(&r->window);
		uint32_t lim = win >= 1 && win < c->frames ? win : c->frames;
		if (w - p + n > lim) { atomic_store(&r->xrun, 1); tick(c); continue; }
		const void *samples = buf;
		unsigned frame = VA_FRAME32;
		if (!c->wide) {
			if (!converted) {
				for (uint32_t k = 0; k < 2 * n; k++) narrow[k] = sample16(buf[k]);
				converted = 1;
			}
			samples = narrow;
			frame = VA_FRAME;
		}
		char *dst = (char *)r + VA_HDR;
		uint32_t pos = (uint32_t)(w % c->frames);
		size_t first = c->frames - pos < n ? c->frames - pos : n;
		memcpy(dst + (size_t)pos * frame, samples, first * frame);
		if (n > first) memcpy(dst, (const char *)samples + first * frame, (n - first) * frame);
		atomic_store(&r->stamp_pos, w);
		atomic_store(&r->stamp_ns, at);
		atomic_store(&r->written, w + n);
		tick(c);
	}
}

/* Every recording ends: the microphone is off or cannot be read. The apps' reads fail from now on. */
static void cap_end_all(const char *why, int only_running)
{
	for (int i = 0; i < MAX_CLIENTS; i++) {
		struct client *c = &cl[i];
		if (c->fd < 0 || !c->ring || !c->capture || atomic_load(&c->ring->gone)) continue;
		if (only_running && !atomic_load(&c->ring->run)) continue;
		atomic_store(&c->ring->gone, 1);
		atomic_store(&c->ring->run, 0);
		tick(c);
		say("vaudio: %s: recording ended (%s)\n", c->app[0] ? c->app : "-", why);
	}
}

static void cap_cycle(long long now)
{
	int have = 0, running = 0, kind = 0;
	for (int i = 0; i < MAX_CLIENTS; i++) {
		struct client *c = &cl[i];
		if (c->fd < 0 || !c->ring || !c->capture || atomic_load(&c->ring->gone)) continue;
		have++;
		if (atomic_load(&c->ring->run)) { running++; kind=c->capture; }
	}
	if (have && now - mic_checked_ms >= 100) { mic_checked_ms = now; mic_cached = mic_is_on(); }
	if (have && !mic_cached) {                              /* switched off: every recording ends, the microphone is let go */
		cap_end_all("the microphone was switched off", 0);
		cap_close(); capture_kind=0;
		return;
	}
	if (!running) { cap_close(); capture_kind=0; return; }                  /* nobody records: the microphone is let go at once */
	if (kind!=capture_kind) { cap_close(); capture_kind=kind; }
	if (!cap_is_open()) {
		int e = cap_open();
		if (e < 0) {
			say("vaudio: cannot open the microphone: %s\n", snd_strerror(e));
			cap_end_all("the microphone cannot be opened", 1);
			return;
		}
	}
	static int16_t buf[MAX_PERIOD * 2];
	for (int guard = 0; guard < 8; guard++) {
		int n = cap_read(buf);
		if (n < 0) {
			say("vaudio: the microphone stopped answering\n");
			cap_close();
			cap_end_all("the microphone stopped answering", 1);
			return;
		}
		if (n == 0) break;
		cap_deliver(buf, (uint32_t)n);
	}
}

static void cycle(long long now)
{
	if (!be_is_open()) {
		if (pending_frames && !any_running()) {
			int connected = 0;
			for (int i = 0; i < MAX_CLIENTS; i++)
				if (cl[i].fd >= 0 && cl[i].ring && !cl[i].capture && !cl[i].monitor) connected = 1;
			if (!connected) pending_frames = pending_offset = 0;
		}
		if ((!any_running() && !pending_frames) || now < reopen_at) return;
		int e = be_open();
		jack_checked = now;
		if (e < 0) {
			if (now - last_open_fail_log > 30000) { say("vaudio: cannot open the speakers: %s\n", snd_strerror(e)); last_open_fail_log = now; }
			reopen_at = now + 1000;
			return;
		}
		idle_periods = 0;
	}
	if (!sink_path && !dev_override && now - jack_checked >= 500) {   /* a screen with sound plugged in or out? */
		jack_checked = now;
		char want[64];
		int c, d;
		if (hdmi_bad >= 0 && sscanf(cur_dev, "hw:%d,%d", &c, &d) == 2 && !usb_card(c)) {
			int saved = hdmi_bad;
			hdmi_bad = -1;
			if (hdmi_pcm(c) != saved) saved = -1;              /* the screen that refused is gone: it may be tried again */
			hdmi_bad = saved;
		}
		if (find_device(want, sizeof want) == 0 && strcmp(want, cur_dev)) {
			say("vaudio: sound output changed\n");
			be_close();
			reopen_at = now;
			return;
		}
	}
	static int32_t buf[MAX_PERIOD * 2];
	for (int guard = 0; guard < 16; guard++) {
		unsigned need = pending_frames ? pending_frames - pending_offset : hw_period;
		if (need > hw_period) need = hw_period;
		int room = be_room(need);
		if (room < 0) { say("vaudio: the speakers stopped answering, will try again\n"); be_close(); reopen_at = now + 500; return; }
		if (!room) break;
		if (!pending_frames) {
			pending_playing = mix(buf);
			pending_frames = hw_period;
			pending_offset = 0;
		}
		long long at = now_ns() + (long long)be_latency() * 1000000000LL / VA_RATE;
		int wrote = be_write(buf + 2 * pending_offset, need);
		if (wrote < 0) { say("vaudio: cannot write to the speakers\n"); be_close(); reopen_at = now + 500; return; }
		if (!wrote) break;
		mon_deliver(buf + 2 * pending_offset, (uint32_t)wrote, at);
		pending_offset += (unsigned)wrote;
		if (pending_offset < pending_frames) continue;
		pending_frames = pending_offset = 0;
		idle_periods = pending_playing ? 0 : idle_periods + 1;
		if ((long long)idle_periods * hw_period * 1000 / VA_RATE >= linger_ms) { be_close(); return; }
	}
	unsigned lat = be_latency() + (pending_frames ? pending_frames - pending_offset : 0);
	for (int i = 0; i < MAX_CLIENTS; i++) if (cl[i].fd >= 0 && cl[i].ring && !cl[i].capture && !cl[i].monitor) atomic_store(&cl[i].ring->latency, lat);
}

/* ---- start-up ------------------------------------------------------------------------------------------------------ */

static void on_signal(int s) { (void)s; quitting = 1; }

static void drop_privileges(void)
{
	prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);
	for (int c = 0; c < 64; c++) prctl(PR_CAPBSET_DROP, c, 0, 0, 0);
	struct __user_cap_header_struct h = { .version = _LINUX_CAPABILITY_VERSION_3 };
	struct __user_cap_data_struct d[2] = { { 0 }, { 0 } };
	syscall(SYS_capset, &h, d);
}

static int make_listener(const char *path)
{
	int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	snprintf(a.sun_path, sizeof a.sun_path, "%s", path);
	unlink(path);
	if (fd < 0 || bind(fd, (struct sockaddr *)&a, sizeof a) || chmod(path, 0666) || listen(fd, 16)) { perror(path); return -1; }
	return fd;
}

int main(int argc, char **argv)
{
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--listen") && i + 1 < argc) listen_path = argv[++i];
		else if (!strcmp(argv[i], "--sink") && i + 1 < argc) sink_path = argv[++i];
		else if (!strcmp(argv[i], "--sink32") && i + 1 < argc) { sink_path = argv[++i]; sink32 = 1; }
		else if (!strcmp(argv[i], "--sink-chunk") && i + 1 < argc) sink_chunk = (unsigned)atoi(argv[++i]);
		else if (!strcmp(argv[i], "--device") && i + 1 < argc) dev_override = argv[++i];
		else if (!strcmp(argv[i], "--playing") && i + 1 < argc) playing_path = argv[++i];
		else if (!strcmp(argv[i], "--app") && i + 1 < argc) test_app = argv[++i];
		else if (!strcmp(argv[i], "--idle-ms") && i + 1 < argc) idle_ms = atoll(argv[++i]);
		else if (!strcmp(argv[i], "--linger-ms") && i + 1 < argc) linger_ms = atoll(argv[++i]);
		else if (!strcmp(argv[i], "--capture-source") && i + 1 < argc) cap_source_path = argv[++i];
		else if (!strcmp(argv[i], "--capture-device") && i + 1 < argc) cap_dev_override = argv[++i];
		else if (!strcmp(argv[i], "--mic") && i + 1 < argc) mic_flag_path = argv[++i];
		else if (!strcmp(argv[i], "--recording") && i + 1 < argc) recording_path = argv[++i];
		else if (!strcmp(argv[i], "--trusted-dir") && i + 1 < argc) trusted_dir = argv[++i];
		else if (!strcmp(argv[i], "--trusted-file") && i + 1 < argc) trusted_file = argv[++i];
		else if (!strcmp(argv[i], "--uids") && i + 1 < argc) uids_file = argv[++i];
		else {
			fprintf(stderr, "usage: vaudio [--listen PATH] [--sink FILE|--sink32 FILE] [--sink-chunk N] [--device NAME] [--playing PATH] [--app NAME] [--idle-ms N] [--linger-ms N]\n"
			                "              [--capture-source FILE] [--capture-device NAME] [--mic PATH] [--recording PATH] [--trusted-dir DIR] [--trusted-file FILE] [--uids FILE]\n");
			return 2;
		}
	}
	for (int i = 0; i < MAX_CLIENTS; i++) cl[i].fd = -1;
	struct sigaction sa = { .sa_handler = on_signal };
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	signal(SIGPIPE, SIG_IGN);

	int lfd;
	if (listen_path) lfd = make_listener(listen_path);
	else {
		const char *n = getenv("LISTEN_FDS");
		lfd = n && atoi(n) == 1 ? 3 : -1;                 /* vinit hands over the listening socket as descriptor 3 */
		if (lfd < 0) fprintf(stderr, "vaudio: started without a socket (vinit starts it)\n");
	}
	if (lfd < 0) return 1;
	drop_privileges();
	if (!sink_path) {
		read_volume();
		hotplug_fd = sound_watch();
		volume_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
		if (volume_fd >= 0 && inotify_add_watch(volume_fd, "/run/vpower", IN_MOVED_TO | IN_CLOSE_WRITE) < 0) {
			close(volume_fd); volume_fd = -1;
		}
	}
	publish_apps(0, 1);
	publish_apps(1, 1);
	long long idle_since = now_ms();               /* since when nothing is connected and the speakers are released; -1 = busy */

	while (!quitting) {
		struct pollfd p[3 + MAX_CLIENTS + 8];
		int who[3 + MAX_CLIENTS + 8];
		int n = 0;
		p[n] = (struct pollfd){ .fd = lfd, .events = POLLIN };
		who[n++] = -1;
		if (volume_fd >= 0) { p[n] = (struct pollfd){ volume_fd, POLLIN, 0 }; who[n++] = -4; }
		if (hotplug_fd >= 0) { p[n] = (struct pollfd){ hotplug_fd, POLLIN, 0 }; who[n++] = -5; }
		for (int i = 0; i < MAX_CLIENTS; i++)
			if (cl[i].fd >= 0) { p[n] = (struct pollfd){ .fd = cl[i].fd, .events = POLLIN }; who[n++] = i; }
		int nhw = 0;
		if (pcm) {
			nhw = snd_pcm_poll_descriptors(pcm, p + n, 4);
			if (nhw < 0) nhw = 0;
			for (int k = 0; k < nhw; k++) who[n + k] = -2;
			n += nhw;
		}
		if (cpcm) {
			int nc = snd_pcm_poll_descriptors(cpcm, p + n, 4);
			if (nc < 0) nc = 0;
			for (int k = 0; k < nc; k++) who[n + k] = -3;
			n += nc;
		}
		long long now = now_ms(), to = -1;
#define WAKE(t) do { long long _t = (t); if (_t < 0) _t = 0; if (to < 0 || _t < to) to = _t; } while (0)
		if (be_is_open()) {
			if (sink_path) WAKE((sink_next_ns - now_ns()) / 1000000 + 1);
			else WAKE(200);
		} else if (any_running() || pending_frames) WAKE(reopen_at - now);
		else if (!nclients() && !cap_is_open() && idle_since >= 0) WAKE(idle_since + idle_ms - now);
		if (cap_is_open()) WAKE(cap_source_path ? (csrc_next_ns - now_ns()) / 1000000 + 1 : 100);      /* also: looks at the microphone switch */
		for (int i = 0; i < MAX_CLIENTS; i++) if (cl[i].fd >= 0 && !cl[i].ring) WAKE(cl[i].since_ms + HELLO_MS - now);
		if (poll(p, (nfds_t)n, (int)to) < 0 && errno != EINTR) break;
		now = now_ms();

		if (p[0].revents & POLLIN) accept_clients(lfd);
		for (int k = 1; k < n; k++) if (p[k].revents & POLLIN) {
			if (who[k] == -4) {
				char events[4096];
				while (read(volume_fd, events, sizeof events) > 0) {}
				read_volume();
			} else if (who[k] == -5) sound_event();
		}
		for (int k = 1; k < n; k++)
			if (who[k] >= 0 && (p[k].revents & (POLLIN | POLLHUP | POLLERR))) client_messages(&cl[who[k]]);
		for (int i = 0; i < MAX_CLIENTS; i++)
			if (cl[i].fd >= 0 && !cl[i].ring && now - cl[i].since_ms >= HELLO_MS) drop_client(&cl[i]);
		cycle(now);
		cap_cycle(now);
		publish_apps(0, 0);
		publish_apps(1, 0);
		if (be_is_open() || cap_is_open() || nclients()) idle_since = -1;
		else if (idle_since < 0) idle_since = now;
		else if (now - idle_since >= idle_ms) break;
	}
	be_close();
	cap_close();
	if (volume_fd >= 0) close(volume_fd);
	if (hotplug_fd >= 0) close(hotplug_fd);
	for (int i = 0; i < MAX_CLIENTS; i++) if (cl[i].fd >= 0) drop_client(&cl[i]);
	unlink(playing_path);
	unlink(recording_path);
	return 0;
}
