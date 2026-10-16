/* vsound: sound settings at start-up, run once by vinit.
 *
 * - Every recording (capture) switch on every sound card is turned off,
 *   so nothing can listen until the user turns a microphone on
 *   (for example `amixer set Dmic0 cap`).
 * - Playback starts at a fixed volume: Master at 40% and unmuted, the
 *   speaker and headphone paths fully open (Master sets the level).
 *
 * Talks to the kernel's ALSA control devices (/dev/snd/controlC*)
 * directly; no library needed. The sound card appears when the audio DSP
 * firmware has started, which can be a moment after boot, so vsound waits
 * for it (up to 30 s). It starts as root only to open the control
 * devices, then gives up root (user 65534, no capabilities) before
 * reading anything from them.
 *
 * Usage: vsound [--wait SECONDS] [--volume PERCENT] [--dev DIR]
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <time.h>
#include <unistd.h>
#include <sound/asound.h>

static const char *devdir = "/dev/snd";
static int volume = 40;

static int ends_with(const char *s, const char *tail)
{
	size_t a = strlen(s), b = strlen(tail);
	return a >= b && !strcmp(s + a - b, tail);
}

static int write_values(int fd, const struct snd_ctl_elem_info *in, long v)
{
	struct snd_ctl_elem_value val;
	memset(&val, 0, sizeof val);
	val.id = in->id;
	for (unsigned i = 0; i < in->count && i < 128; i++)
		val.value.integer.value[i] = v;
	return ioctl(fd, SNDRV_CTL_IOCTL_ELEM_WRITE, &val);
}

/* Percent to steps the way amixer counts them (round half to even, and
   never 0 for a non-zero percent), so "40%" means the same in both. */
static long percent_steps(long range, int percent)
{
	long x = range * percent, q = x / 100, r = x % 100;
	if (r > 50 || (r == 50 && (q & 1)))
		q++;
	if (q == 0 && percent > 0 && range > 0)
		q = 1;
	return q;
}

/* What to do with one control; returns 1 if changed, 0 if not ours, -1 on error. */
static int handle(int fd, struct snd_ctl_elem_info *in, int *mics)
{
	const char *name = (const char *)in->id.name;
	int is_bool = in->type == SNDRV_CTL_ELEM_TYPE_BOOLEAN ||
		      (in->type == SNDRV_CTL_ELEM_TYPE_INTEGER && in->value.integer.min == 0 && in->value.integer.max == 1);
	if (!(in->access & SNDRV_CTL_ELEM_ACCESS_WRITE))
		return 0;
	if (is_bool && ends_with(name, "Capture Switch")) {
		(*mics)++;
		return write_values(fd, in, 0) < 0 ? -1 : 1;
	}
	if (in->type != SNDRV_CTL_ELEM_TYPE_INTEGER && in->type != SNDRV_CTL_ELEM_TYPE_BOOLEAN)
		return 0;
	if (!strcmp(name, "Master Playback Switch") || !strcmp(name, "Speaker Playback Switch") ||
	    !strcmp(name, "Headphone Playback Switch"))
		return write_values(fd, in, 1) < 0 ? -1 : 1;
	if (in->type != SNDRV_CTL_ELEM_TYPE_INTEGER)
		return 0;
	long lo = in->value.integer.min, hi = in->value.integer.max;
	if (!strcmp(name, "Master Playback Volume"))
		return write_values(fd, in, lo + percent_steps(hi - lo, volume)) < 0 ? -1 : 1;
	if (!strcmp(name, "Speaker Playback Volume") || !strcmp(name, "Headphone Playback Volume"))
		return write_values(fd, in, hi) < 0 ? -1 : 1;
	return 0;
}

static int setup_card(int fd, const char *path)
{
	struct snd_ctl_card_info card;
	memset(&card, 0, sizeof card);
	ioctl(fd, SNDRV_CTL_IOCTL_CARD_INFO, &card);

	struct snd_ctl_elem_list list;
	memset(&list, 0, sizeof list);
	if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_LIST, &list) < 0) {
		fprintf(stderr, "vsound: %s: listing controls: %s\n", path, strerror(errno));
		return -1;
	}
	unsigned n = list.count;
	struct snd_ctl_elem_id *ids = calloc(n ? n : 1, sizeof *ids);
	if (!ids)
		return -1;
	list.space = n;
	list.pids = ids;
	if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_LIST, &list) < 0) {
		fprintf(stderr, "vsound: %s: listing controls: %s\n", path, strerror(errno));
		free(ids);
		return -1;
	}
	int mics = 0, changed = 0, failed = 0;
	for (unsigned i = 0; i < list.used; i++) {
		struct snd_ctl_elem_info in;
		memset(&in, 0, sizeof in);
		in.id = ids[i];
		if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_INFO, &in) < 0)
			continue;
		int r = handle(fd, &in, &mics);
		if (r > 0)
			changed++;
		else if (r < 0) {
			failed++;
			fprintf(stderr, "vsound: %s: setting \"%s\": %s\n", card.id, (char *)in.id.name, strerror(errno));
		}
	}
	fprintf(stderr, "vsound: card \"%s\" (%s): %d recording switch%s off, volume %d%% (%d of %u controls set)\n",
		(char *)card.id, (char *)card.name, mics, mics == 1 ? "" : "es", volume, changed, list.used);
	free(ids);
	return failed ? -1 : 0;
}

int main(int argc, char **argv)
{
	int wait_s = 30;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--wait") && i + 1 < argc)
			wait_s = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--volume") && i + 1 < argc)
			volume = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--dev") && i + 1 < argc)
			devdir = argv[++i];
		else {
			fprintf(stderr, "usage: vsound [--wait SECONDS] [--volume PERCENT] [--dev DIR]\n");
			return 2;
		}
	}
	if (volume < 0 || volume > 100) {
		fprintf(stderr, "vsound: volume must be 0-100\n");
		return 2;
	}

	/* Wait for the first card, then give any others a moment more. */
	char path[256];
	struct timespec tick = { 0, 200 * 1000 * 1000 };
	int found = 0;
	for (int t = 0; t <= wait_s * 5; t++) {
		snprintf(path, sizeof path, "%s/controlC0", devdir);
		if (access(path, F_OK) == 0) {
			found = 1;
			break;
		}
		nanosleep(&tick, NULL);
	}
	if (!found) {
		fprintf(stderr, "vsound: no sound card after %d s\n", wait_s);
		return 1;
	}
	nanosleep(&tick, NULL);

	int fds[32], bad = 0;
	for (int c = 0; c < 32; c++) {
		snprintf(path, sizeof path, "%s/controlC%d", devdir, c);
		fds[c] = -1;
		if (access(path, F_OK) != 0)
			continue;
		fds[c] = open(path, O_RDWR | O_CLOEXEC);
		if (fds[c] < 0) {
			fprintf(stderr, "vsound: %s: %s\n", path, strerror(errno));
			bad = 1;
		}
	}

	/* Done with root: everything else uses the open descriptors. */
	if (getuid() == 0) {
		if (setgroups(0, NULL) || setresgid(65534, 65534, 65534) || setresuid(65534, 65534, 65534)) {
			fprintf(stderr, "vsound: giving up root: %s\n", strerror(errno));
			return 1;
		}
	}
	prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);

	for (int c = 0; c < 32; c++) {
		if (fds[c] < 0)
			continue;
		snprintf(path, sizeof path, "%s/controlC%d", devdir, c);
		if (setup_card(fds[c], path) < 0)
			bad = 1;
		close(fds[c]);
	}
	return bad;
}
