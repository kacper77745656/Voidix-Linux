/* vlog: keeps the log of the current and previous startup on disk.
   Everything (kernel messages, vinit and service output) goes into the
   kernel's in-memory log; vlog copies it to /var/log/voidix/current.log.
   At start the old current.log becomes previous.log. Each file is capped
   at 512 KB (the oldest half is dropped), about 1 MB in total. Writes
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
	if (access(CUR, F_OK) == 0 && rename(CUR, PREV)) perror("vlog: rename");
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
