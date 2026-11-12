/* SHA-256 through Mbed TLS (PSA crypto API). We don't write our own crypto. */
#include "vx.h"

#include <fcntl.h>
#include <psa/crypto.h>
#include <string.h>
#include <unistd.h>

_Static_assert(sizeof(psa_hash_operation_t) <= sizeof(struct sha256), "sha256 state too small");

static void crypto_init(void)
{
	static int done;
	if (done) return;
	if (psa_crypto_init() != PSA_SUCCESS) die("cannot initialize Mbed TLS crypto");
	done = 1;
}

void sha256_init(struct sha256 *h)
{
	crypto_init();
	psa_hash_operation_t op = PSA_HASH_OPERATION_INIT;
	if (psa_hash_setup(&op, PSA_ALG_SHA_256) != PSA_SUCCESS) die("sha256 setup failed");
	memcpy(h->opaque, &op, sizeof op);
}

void sha256_update(struct sha256 *h, const void *data, size_t len)
{
	if (psa_hash_update((psa_hash_operation_t *)h->opaque, data, len) != PSA_SUCCESS)
		die("sha256 update failed");
}

void sha256_final(struct sha256 *h, unsigned char out[SHA256_LEN])
{
	size_t n;
	if (psa_hash_finish((psa_hash_operation_t *)h->opaque, out, SHA256_LEN, &n) != PSA_SUCCESS || n != SHA256_LEN)
		die("sha256 finish failed");
}

int sha256_file(const char *path, unsigned char out[SHA256_LEN])
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	struct sha256 h;
	sha256_init(&h);
	static unsigned char buf[1 << 16];
	ssize_t r;
	while ((r = read(fd, buf, sizeof buf)) > 0) sha256_update(&h, buf, r);
	close(fd);
	if (r < 0) { psa_hash_abort((psa_hash_operation_t *)h.opaque); return -1; }
	sha256_final(&h, out);
	return 0;
}

void sha256_hex(const unsigned char d[SHA256_LEN], char hex[65])
{
	static const char x[] = "0123456789abcdef";
	for (int i = 0; i < SHA256_LEN; i++) { hex[2 * i] = x[d[i] >> 4]; hex[2 * i + 1] = x[d[i] & 15]; }
	hex[64] = 0;
}

static int nib(char c)
{
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

int sha256_unhex(const char *hex, unsigned char d[SHA256_LEN])
{
	if (strlen(hex) != 64) return -1;
	for (int i = 0; i < SHA256_LEN; i++) {
		int a = nib(hex[2 * i]), b = nib(hex[2 * i + 1]);
		if (a < 0 || b < 0) return -1;
		d[i] = (unsigned char)(a << 4 | b);
	}
	return 0;
}
