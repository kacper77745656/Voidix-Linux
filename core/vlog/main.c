/* vlog: keeps the logs of the last 10 startups on disk.
   Everything (kernel messages, vinit and service output) goes into the
   kernel's in-memory log; vlog copies it to /var/log/voidix/current.log.
   At start the old current.log becomes previous.log, previous.log becomes
   previous-2.log and so on up to previous-9.log (2026-12-06: with only two
   kept, the boots that made generations 70 and 71 roll back could not be
   looked at). A startup's log is usually about 90 KB; each file is capped
   at 512 KB (the oldest half is dropped), so 5 MB at most in all. Writes
   happen only when messages arrive, batched for a second. Runs as its own
   user with one capability (reading the kernel log). */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define DIR_ "/var/log/voidix"
#define CUR DIR_ "/current.log"
#define PREV DIR_ "/previous.log"
#define CAP (512 * 1024)
#define KEEP 10                          /* startups kept: current, previous, previous-2 ... previous-(KEEP-1) */

static void move(const char *from, const char *to)
{
	if (rename(from, to) && errno != ENOENT) fprintf(stderr, "vlog: %s -> %s: %s\n", from, to, strerror(errno));
}

/* Each kept log one startup older; the oldest goes. */
static void shift_logs(void)
{
	char a[64], b[64];
	snprintf(a, sizeof a, DIR_ "/previous-%d.log", KEEP - 1);
	if (unlink(a) && errno != ENOENT) fprintf(stderr, "vlog: %s: %s\n", a, strerror(errno));
	for (int i = KEEP - 2; i >= 2; i--) {
		snprintf(a, sizeof a, DIR_ "/previous-%d.log", i);
		snprintf(b, sizeof b, DIR_ "/previous-%d.log", i + 1);
		move(a, b);
	}
	move(PREV, DIR_ "/previous-2.log");
	move(CUR, PREV);
}

static int out = -1;
static off_t size;

static void trim_oldest_half(void)
{
	size_t keep = CAP / 2;
	char *buf = malloc(keep);
	if (!buf) return;
	ssize_t r = pread(out, buf, keep, size - keep);
	if (r > 0) {
		char *start = memchr(buf, '\n', r);       /* start on a whole line */
		start = start ? start + 1 : buf;
		size_t n = r - (start - buf);
		const char *note = "[vlog: older messages from this startup were dropped to stay under the size limit]\n";
		if (ftruncate(out, 0) == 0) {
			pwrite(out, note, strlen(note), 0);
			pwrite(out, start, n, strlen(note));
			size = strlen(note) + n;
			lseek(out, size, SEEK_SET);
		}
	}
	free(buf);
}

static void emit(const char *s, size_t n)
{
	if (size + (off_t)n > CAP) trim_oldest_half();
	if (write(out, s, n) == (ssize_t)n) size += n;
}

/* /dev/kmsg record: "prio,seq,usec,flags;text\n" then " KEY=value" lines. */
static void format(char *rec, size_t len)
{
	rec[len] = 0;
	char *semi = strchr(rec, ';');
	if (!semi) return;
	unsigned long long usec = 0;
	sscanf(rec, "%*u,%*u,%llu", &usec);
	char *text = semi + 1, *nl = strchr(text, '\n');
	if (nl) *nl = 0;
	char line[1200];
	int n = snprintf(line, sizeof line, "[%5llu.%06llu] %s\n", usec / 1000000, usec % 1000000, text);
	if (n > (int)sizeof line - 1) n = sizeof line - 1;
	emit(line, n);
}

int main(void)
{
	int k = open("/dev/kmsg", O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	if (k < 0) { perror("vlog: /dev/kmsg"); return 1; }
	shift_logs();
	out = open(CUR, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0640);
	if (out < 0) { perror("vlog: " CUR); return 1; }
	time_t t = time(NULL);
	struct tm tm;
	localtime_r(&t, &tm);
	char head[200], when[64];
	strftime(when, sizeof when, "%A %d %B %Y, %H:%M:%S %Z", &tm);
	const char *g = getenv("VOIDIX_GENERATION");
	int hn = snprintf(head, sizeof head, "Voidix startup log: vlog started %s, system version (generation) %s\n",
			  when, g ? g : "?");
	emit(head, hn);

	int dirty = 0;
	char rec[8192];
	for (;;) {
		struct pollfd p = { .fd = k, .events = POLLIN };
		int r = poll(&p, 1, dirty ? 1000 : -1);
		if (r == 0) { fdatasync(out); dirty = 0; continue; }
		for (;;) {
			ssize_t n = read(k, rec, sizeof rec - 1);
			if (n > 0) { format(rec, n); dirty = 1; continue; }
			if (n < 0 && errno == EPIPE) {        /* older messages were overwritten in memory */
				const char *m = "[vlog: some messages were lost before they could be saved]\n";
				emit(m, strlen(m));
				continue;
			}
			break;
		}
	}
}
