/* Records what vaudio plays into a WAV with the Screen Recorder's own code (desktop/vapps/rec_sound.c), for run-mon.sh.
     wavrec OUT.wav SECS      ($VAUDIO_SOCKET names the socket) */
#include "../../desktop/vapps/rec_sound.h"
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	if (argc < 3) return 2;
	struct rs s;
	struct wav w;
	long long t0 = rs_now_ns(), end = t0 + (long long)(atof(argv[2]) * 1e9);
	unsigned bits = argc > 3 ? (unsigned)atoi(argv[3]) : 16;
	int e = bits == 16 ? rs_open(&s, t0) : rs_open32(&s, t0);
	if (e) { printf("open failed %d\n", -e); return 3; }
	int fd = open(argv[1], O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0 || wav_begin_bits(&w, fd, bits)) return 1;
	for (;;) {
		long long left = (end - rs_now_ns()) / 1000000;
		if (left <= 0) break;
		struct pollfd p = { s.fd, POLLIN, 0 };
		poll(&p, 1, (int)left);
		if (bits == 16 ? rs_take(&s, wav_put, &w) : rs_take32(&s, wav_put32, &w)) { printf("vaudio went away\n"); break; }
	}
	if (bits == 16) { rs_take(&s, wav_put, &w); rs_pad_to(&s, rs_now_ns(), wav_put, &w); }
	else { rs_take32(&s, wav_put32, &w); rs_pad_to32(&s, rs_now_ns(), wav_put32, &w); }
	printf("frames %llu lost %d\n", (unsigned long long)s.out, s.lost);
	rs_close(&s);
	return wav_end(&w) ? 1 : 0;
}
