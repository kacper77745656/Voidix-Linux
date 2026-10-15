/* luks-tool: workspace helper around the Voidix LUKS2 code (tests and the
   test-image builder). Not part of the installed system.
     luks-tool dump DEV                  show what the unlocker understands
     luks-tool key DEV                   password on stdin -> volume key (hex)
     luks-tool encrypt DEV PLAIN LIST    password on stdin; encrypt the 4096-byte
                                         blocks of PLAIN listed in LIST ("start count"
                                         per line) into DEV's data segment
     luks-tool decrypt DEV OUT           password on stdin; decrypt the data
                                         segment into OUT (all-zero sectors, never
                                         written, are left as holes)
     luks-tool xts KEYHEX SECTOR IV STEP enc|dec   stdin -> stdout (tests) */
#define _GNU_SOURCE
#include "../luks/crypto.h"
#include "../luks/luks2.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void die(const char *m)
{
	fprintf(stderr, "luks-tool: %s\n", m);
	exit(1);
}

static size_t read_pw(char *pw, size_t max)
{
	size_t n = fread(pw, 1, max - 1, stdin);
	while (n && (pw[n - 1] == '\n' || pw[n - 1] == '\r')) n--;
	pw[n] = 0;
	return n;
}

static int open_unlock(const char *dev, int flags, struct luks2 *h, uint8_t *key)
{
	int fd = open(dev, flags);
	if (fd < 0) die("cannot open device");
	char err[128];
	if (luks2_read(fd, h, err, sizeof err)) die(err);
	char pw[512];
	size_t n = read_pw(pw, sizeof pw);
	int r = luks2_unlock(fd, h, pw, n, key, NULL);
	wipe(pw, sizeof pw);
	if (r == 0) die("wrong password");
	if (r < 0) die("unlock failed");
	return fd;
}

static int hexbytes(const char *s, uint8_t *out, size_t max)
{
	size_t n = strlen(s) / 2;
	if (n > max) return -1;
	for (size_t i = 0; i < n; i++) {
		unsigned v;
		if (sscanf(s + 2 * i, "%2x", &v) != 1) return -1;
		out[i] = v;
	}
	return n;
}

int main(int argc, char **argv)
{
	if (argc < 3) die("usage: see the comment at the top of luks-tool.c");
	if (crypto_init()) die("crypto init failed");
	const char *cmd = argv[1];
	struct luks2 h;
	uint8_t key[LUKS2_MAX_KEY];

	if (!strcmp(cmd, "dump")) {
		int fd = open(argv[2], O_RDONLY);
		char err[128];
		if (fd < 0) die("cannot open device");
		if (luks2_read(fd, &h, err, sizeof err)) die(err);
		printf("uuid %s\nlabel %s\nheader %llu\nsegment offset %llu size %llu iv_tweak %llu sector %u cipher %s\n",
		       h.uuid, h.label, (unsigned long long)h.hdr_size, (unsigned long long)h.seg_offset,
		       (unsigned long long)h.seg_size, (unsigned long long)h.iv_tweak, h.sector_size, h.cipher);
		for (int i = 0; i < h.nslots; i++) {
			struct luks2_slot *s = &h.slot[i];
			printf("slot %d key %u kdf %s t=%u m=%u p=%u it=%u stripes %u area %llu+%llu\n", s->id, s->key_size,
			       s->kdf == 2 ? "argon2id" : s->kdf == 1 ? "argon2i" : "pbkdf2", s->time, s->memory, s->cpus,
			       s->iterations, s->stripes, (unsigned long long)s->area_offset, (unsigned long long)s->area_size);
		}
		return 0;
	}
	if (!strcmp(cmd, "key")) {
		open_unlock(argv[2], O_RDONLY, &h, key);
		for (unsigned i = 0; i < h.slot[0].key_size; i++) printf("%02x", key[i]);
		printf("\n");
		return 0;
	}
	if (!strcmp(cmd, "encrypt") && argc == 5) {
		int fd = open_unlock(argv[2], O_RDWR, &h, key);
		int pf = open(argv[3], O_RDONLY);
		FILE *lf = fopen(argv[4], "r");
		if (pf < 0 || !lf) die("cannot open plain image or block list");
		struct xts x;
		if (xts_init(&x, key, h.slot[0].key_size)) die("bad key");
		size_t bufsz = 1 << 20;
		uint8_t *buf = malloc(bufsz);
		unsigned long long start, count, total = 0;
		while (fscanf(lf, "%llu %llu", &start, &count) == 2) {
			uint64_t off = start * 4096, len = count * 4096;
			while (len) {
				size_t n = len < bufsz ? len : bufsz;
				if (pread(pf, buf, n, off) != (ssize_t)n) die("short read from plain image");
				uint64_t iv = h.iv_tweak + off / 512;
				if (xts_crypt(&x, 1, buf, n, h.sector_size, iv, h.sector_size / 512)) die("encrypt failed");
				if (pwrite(fd, buf, n, h.seg_offset + off) != (ssize_t)n) die("write failed");
				off += n; len -= n; total += n;
			}
		}
		xts_free(&x);
		if (fsync(fd)) die("fsync failed");
		fprintf(stderr, "luks-tool: encrypted %llu MiB\n", total >> 20);
		return 0;
	}
	if (!strcmp(cmd, "decrypt") && argc == 4) {
		int fd = open_unlock(argv[2], O_RDONLY, &h, key);
		int of = open(argv[3], O_WRONLY | O_CREAT | O_TRUNC, 0600);
		struct stat st;
		if (of < 0 || fstat(fd, &st)) die("cannot open output");
		uint64_t len = (h.seg_size ? h.seg_size : (uint64_t)st.st_size - h.seg_offset);
		len -= len % h.sector_size;
		if (ftruncate(of, len)) die("truncate failed");
		struct xts x;
		if (xts_init(&x, key, h.slot[0].key_size)) die("bad key");
		uint8_t *buf = malloc(h.sector_size), *zero = calloc(1, h.sector_size);
		for (uint64_t off = 0; off < len; off += h.sector_size) {
			if (pread(fd, buf, h.sector_size, h.seg_offset + off) != (ssize_t)h.sector_size) die("read failed");
			if (!memcmp(buf, zero, h.sector_size)) continue;
			if (xts_crypt(&x, 0, buf, h.sector_size, h.sector_size, h.iv_tweak + off / 512, 1)) die("decrypt failed");
			if (pwrite(of, buf, h.sector_size, off) != (ssize_t)h.sector_size) die("write failed");
		}
		xts_free(&x);
		return 0;
	}
	if (!strcmp(cmd, "xts") && argc == 7) {
		int kl = hexbytes(argv[2], key, sizeof key);
		unsigned sector = atoi(argv[3]);
		struct xts x;
		if (kl <= 0 || xts_init(&x, key, kl)) die("bad key");
		static uint8_t buf[1 << 20];
		size_t n = fread(buf, 1, sizeof buf, stdin);
		if (xts_crypt(&x, !strcmp(argv[6], "enc"), buf, n, sector, strtoull(argv[4], 0, 10), strtoull(argv[5], 0, 10)))
			die("xts failed");
		fwrite(buf, 1, n, stdout);
		return 0;
	}
	die("unknown command");
}
