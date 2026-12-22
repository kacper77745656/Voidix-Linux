/* What services print, through process 1 (forward_output in core/vinit/main.c), without being process 1:
     1  a service that never stops printing: process 1 is back within a moment, not never
     2  a service that ended with its pipe full: every line is passed on, also a last one without a line break
   Build and run: gcc -Icore/vinit -Icore -DBUILD_TIME=0LL -o output-test tests/vinit/output-test.c core/vinit/{service,launch,stop}.c && ./output-test */
#define main vinit_main
#include "../../core/vinit/main.c"
#undef main
#include <sys/mman.h>

static int lines(int fd, const char *with)
{
	off_t n = lseek(fd, 0, SEEK_END);
	char *b = malloc((size_t)n + 1);
	int c = 0;
	pread(fd, b, (size_t)n, 0);
	b[n] = 0;
	for (char *p = b; (p = strstr(p, with)); p++) c++;
	free(b);
	return c;
}

int main(void)
{
	static struct service s;
	int p[2], bad = 0;
	snprintf(s.name, sizeof s.name, "test");
	kmsg = memfd_create("log", MFD_CLOEXEC);
	pipe2(p, O_CLOEXEC);
	fcntl(p[0], F_SETFL, O_NONBLOCK);
	s.out = p[0];
	pid_t kid = fork();
	if (!kid) for (;;) write(p[1], "again and again\n", 16);
	usleep(50000);
	alarm(5);                                   /* (never back: the test is ended) */
	long long t = now_ms(), worst = 0;
	for (int i = 0; i < 20; i++) { forward_output(&s, 0); long long n = now_ms(); if (n - t > worst) worst = n - t; t = n; }
	kill(kid, SIGKILL);
	waitpid(kid, NULL, 0);
	alarm(0);
	int ok = worst < 500;
	printf("%s  a service that never stops printing: process 1 is back after %lld ms at most\n", ok ? "PASS" : "FAIL", worst);
	bad |= !ok;
	close(p[0]); close(p[1]);

	ftruncate(kmsg, 0);
	lseek(kmsg, 0, SEEK_SET);
	s.buflen = 0;
	pipe2(p, O_CLOEXEC | O_NONBLOCK);
	s.out = p[0];
	char line[700];
	int put = 0, n;
	do {                                        /* lines of every length, until the pipe is full */
		n = snprintf(line, sizeof line, "line %d %0*d\n", put, 1 + put * 37 % 600, 0);
	} while (write(p[1], line, (size_t)n) == n && ++put);
	while (read(p[0], line, 1) == 1 && line[0] != '\n') ;       /* room for the last words */
	write(p[1], "LAST WORDS", 10);
	close(p[1]);
	forward_output(&s, 1);
	ok = lines(kmsg, "]: line ") == put - 1 && lines(kmsg, "LAST WORDS") == 1;
	printf("%s  a service that ended with its pipe full: %d of %d lines and its last words\n", ok ? "PASS" : "FAIL", lines(kmsg, "]: line "), put - 1);
	return bad | !ok;
}
