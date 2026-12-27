/* See crypto.h. */
#define _GNU_SOURCE
#include "crypto.h"
#include <argon2.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <sys/mman.h>
#include <sys/random.h>
#include <sys/resource.h>
#include <string.h>

void wipe(void *p, size_t n)
{
	volatile uint8_t *v = p;
	while (n--) *v++ = 0;
}

int crypto_init(void)
{
	return psa_crypto_init() == PSA_SUCCESS ? 0 : -1;
}

int sha256(const void *a, size_t alen, const void *b, size_t blen, uint8_t out[32])
{
	psa_hash_operation_t op = PSA_HASH_OPERATION_INIT;
	size_t len;
	if (psa_hash_setup(&op, PSA_ALG_SHA_256) ||
	    (alen && psa_hash_update(&op, a, alen)) ||
	    (blen && psa_hash_update(&op, b, blen)) ||
	    psa_hash_finish(&op, out, 32, &len)) {
		psa_hash_abort(&op);
		return -1;
	}
	return 0;
}

int pbkdf2_sha256(const uint8_t *pw, size_t pwlen, const uint8_t *salt, size_t saltlen,
		  unsigned iterations, uint8_t *out, size_t outlen)
{
	psa_key_derivation_operation_t op = PSA_KEY_DERIVATION_OPERATION_INIT;
	int r = -1;
	if (psa_key_derivation_setup(&op, PSA_ALG_PBKDF2_HMAC(PSA_ALG_SHA_256))) goto out;
	if (psa_key_derivation_input_integer(&op, PSA_KEY_DERIVATION_INPUT_COST, iterations)) goto out;
	if (psa_key_derivation_input_bytes(&op, PSA_KEY_DERIVATION_INPUT_SALT, salt, saltlen)) goto out;
	if (psa_key_derivation_input_bytes(&op, PSA_KEY_DERIVATION_INPUT_PASSWORD, pw, pwlen)) goto out;
	if (psa_key_derivation_output_bytes(&op, out, outlen)) goto out;
	r = 0;
out:
	psa_key_derivation_abort(&op);
	return r;
}

/* Argon2's memory, usually a gibibyte. The kernel hands it out page by page, and afterwards it must be wiped: together a third of the
   time that a person waited after Enter (2026-12-27). So helper threads fetch the pages while Argon2 is at work already, and wipe
   them when the key is known. There is never more than one such memory: the next one waits until the last is gone. */
#define HELPERS 4
struct part { pthread_t t; uint8_t *p; size_t n; int running; };
static struct part fetching[HELPERS], wiping[HELPERS];
static uint8_t *memory;
static size_t memory_size;

static void *fetch_part(void *arg)
{
	struct part *h = arg;
	madvise(h->p, h->n, MADV_POPULATE_WRITE);     /* (changes nothing in it. No memory left: Argon2 finds out itself) */
	return NULL;
}

static void *drop_part(void *arg)
{
	struct part *h = arg;
	munmap(h->p, h->n);
	return NULL;
}

static void *wipe_part(void *arg)
{
	struct part *h = arg;
	explicit_bzero(h->p, h->n);
	munmap(h->p, h->n);
	return NULL;
}

static void join_parts(struct part *h)
{
	for (int i = 0; i < HELPERS; i++) {
		if (h[i].running) pthread_join(h[i].t, NULL);
		h[i].running = 0;
	}
}

static void start_parts(struct part *h, void *(*work)(void *))
{
	size_t each = (memory_size / HELPERS + 4095) & ~(size_t)4095, at = 0;
	for (int i = 0; i < HELPERS; i++) {
		size_t n = memory_size - at < each ? memory_size - at : each;
		h[i] = (struct part){ .p = memory + at, .n = n };
		at += n;
		if (n) h[i].running = !pthread_create(&h[i].t, NULL, work, &h[i]);
		if (n && !h[i].running && work != fetch_part) work(&h[i]);    /* no thread to be had: here, then */
	}
}

void argon2_wait(void) { join_parts(wiping); }

static int get_memory(size_t n)
{
	static int once;
	if (!once++) atexit(argon2_wait);
	argon2_wait();
	memory = mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (memory == MAP_FAILED) { memory = NULL; return -1; }
	memory_size = n;
	start_parts(fetching, fetch_part);
	return 0;
}

/* Wiped even if Argon2 never got to it. */
static void put_memory(void *(*work)(void *))
{
	if (!memory) return;
	join_parts(fetching);
	start_parts(wiping, work);
	memory = NULL;
}

static unsigned long long available_kib(void)
{
	unsigned long long kib = 0;
	char line[128];
	FILE *f = fopen("/proc/meminfo", "re");
	while (f && !kib && fgets(line, sizeof line, f)) sscanf(line, "MemAvailable: %llu kB", &kib);
	if (f) fclose(f);
	return kib;
}

void argon2_prepare(unsigned m)
{
	if (memory || !m || m > 4 * 1024 * 1024 || available_kib() < 2ULL * m) return;
	get_memory((size_t)m * 1024);
}

void argon2_forget(void) { put_memory(drop_part); }      /* (nothing was written into it yet) */

/* What Argon2 calls for its memory: it is there already. (It wipes nothing itself when there is a free function: recipes/argon2.) */
static int memory_for_argon2(uint8_t **p, size_t n) { *p = n <= memory_size ? memory : NULL; return 0; }
static void memory_from_argon2(uint8_t *p, size_t n) { (void)p; (void)n; }

/* One processor of each fast core, where a processor has fast and slow ones (Intel's hybrid ones), and only those that this program may
   use. Returns how many. */
static int fast_cores(cpu_set_t *set, const cpu_set_t *allowed)
{
	char list[256] = "";
	CPU_ZERO(set);
	FILE *f = fopen("/sys/devices/cpu_core/cpus", "re");
	if (!f) return 0;
	if (!fgets(list, sizeof list, f)) list[0] = 0;
	fclose(f);
	for (char *s = list; *s >= '0' && *s <= '9';) {
		long from = strtol(s, &s, 10), to = from;
		if (*s == '-') to = strtol(s + 1, &s, 10);
		if (*s == ',') s++;
		for (long c = from; c <= to && c < CPU_SETSIZE; c++) {
			char path[96];
			int first = -1;
			snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%ld/topology/thread_siblings_list", c);
			if ((f = fopen(path, "re"))) { if (fscanf(f, "%d", &first) != 1) first = -1; fclose(f); }
			if (first == c && CPU_ISSET(c, allowed)) CPU_SET(c, set);
		}
	}
	return CPU_COUNT(set);
}

int argon2_derive(int type, const uint8_t *pw, size_t pwlen, const uint8_t *salt, size_t saltlen,
		  unsigned t, unsigned m, unsigned p, uint8_t *out, size_t outlen)
{
	argon2_context c = {
		.out = out, .outlen = outlen,
		.pwd = (uint8_t *)pw, .pwdlen = pwlen,
		.salt = (uint8_t *)salt, .saltlen = saltlen,
		.t_cost = t, .m_cost = m, .lanes = p, .threads = p > 8 ? 8 : p,   /* (lanes decide the result; threads only the speed) */
		.version = ARGON2_VERSION_13,
		.allocate_cbk = memory_for_argon2, .free_cbk = memory_from_argon2,
		.flags = ARGON2_DEFAULT_FLAGS,
	};
	size_t need = (size_t)m * 1024;
	if (memory_size < need) argon2_forget();
	if (m > 4 * 1024 * 1024 || (!memory && get_memory(need))) return -1;
	/* Its threads wait for each other again and again, so one on a slow core holds up all: only fast cores, if there is one for each.
	   And before everything else that may be running there: a person is waiting. (The helper threads were started before: they may use
	   all processors, and take their turn.) */
	cpu_set_t all, fast;
	int moved = !sched_getaffinity(0, sizeof all, &all) && fast_cores(&fast, &all) >= (int)c.threads && !sched_setaffinity(0, sizeof fast, &fast);
	int was = getpriority(PRIO_PROCESS, 0);
	setpriority(PRIO_PROCESS, 0, -20);
	int r = argon2_ctx(&c, type == 1 ? Argon2_i : Argon2_id) == ARGON2_OK ? 0 : -1;
	setpriority(PRIO_PROCESS, 0, was);
	if (moved) sched_setaffinity(0, sizeof all, &all);
	put_memory(wipe_part);
	return r;
}

static int import_aes(const uint8_t *k, size_t len, psa_key_id_t *id)
{
	psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
	psa_set_key_type(&a, PSA_KEY_TYPE_AES);
	psa_set_key_bits(&a, len * 8);
	psa_set_key_usage_flags(&a, PSA_KEY_USAGE_ENCRYPT | PSA_KEY_USAGE_DECRYPT);
	psa_set_key_algorithm(&a, PSA_ALG_ECB_NO_PADDING);
	return psa_import_key(&a, k, len, id) == PSA_SUCCESS ? 0 : -1;
}

int xts_init(struct xts *x, const uint8_t *key, size_t keylen)
{
	memset(x, 0, sizeof *x);
	if (keylen != 32 && keylen != 64) return -1;
	if (import_aes(key, keylen / 2, &x->k1)) return -1;
	if (import_aes(key + keylen / 2, keylen / 2, &x->k2)) { psa_destroy_key(x->k1); return -1; }
	return 0;
}

void xts_free(struct xts *x)
{
	psa_destroy_key(x->k1);
	psa_destroy_key(x->k2);
	if (x->tmp) { wipe(x->tmp, x->tmpsize); free(x->tmp); }
	memset(x, 0, sizeof *x);
}

static void put_le64(uint8_t *p, uint64_t v)
{
	for (int i = 0; i < 8; i++) p[i] = v >> (8 * i);
}

static uint64_t get_le64(const uint8_t *p)
{
	uint64_t v = 0;
	for (int i = 7; i >= 0; i--) v = (v << 8) | p[i];
	return v;
}

/* Process one sector: tweak T = AES(k2, IV); each 16-byte block j uses
   T * alpha^j in GF(2^128). The tweaks are XORed in before and after one
   bulk AES-ECB call, so AES-NI does all the block work. */
static int xts_sector(struct xts *x, int encrypt, uint8_t *buf, unsigned sector, uint64_t iv)
{
	uint8_t ivb[16] = { 0 }, t[16];
	size_t olen;
	put_le64(ivb, iv);
	if (psa_cipher_encrypt(x->k2, PSA_ALG_ECB_NO_PADDING, ivb, 16, t, 16, &olen)) return -1;
	uint64_t lo = get_le64(t), hi = get_le64(t + 8);
	uint8_t *tw = x->tmp + sector;           /* tweak buffer after the data copy */
	for (unsigned j = 0; j < sector; j += 16) {
		put_le64(tw + j, lo);
		put_le64(tw + j + 8, hi);
		uint64_t carry = hi >> 63;
		hi = (hi << 1) | (lo >> 63);
		lo = (lo << 1) ^ (carry * 0x87);
	}
	for (unsigned j = 0; j < sector; j++) x->tmp[j] = buf[j] ^ tw[j];
	psa_status_t s = encrypt
		? psa_cipher_encrypt(x->k1, PSA_ALG_ECB_NO_PADDING, x->tmp, sector, buf, sector, &olen)
		: psa_cipher_decrypt(x->k1, PSA_ALG_ECB_NO_PADDING, x->tmp, sector, buf, sector, &olen);
	if (s != PSA_SUCCESS) return -1;
	for (unsigned j = 0; j < sector; j++) buf[j] ^= tw[j];
	return 0;
}

int xts_crypt(struct xts *x, int encrypt, uint8_t *buf, size_t len, unsigned sector,
	      uint64_t first_iv, uint64_t iv_step)
{
	if (!sector || sector % 16 || len % sector) return -1;
	if (x->tmpsize < 2 * (size_t)sector) {
		if (x->tmp) { wipe(x->tmp, x->tmpsize); free(x->tmp); }
		x->tmpsize = 2 * (size_t)sector;
		x->tmp = malloc(x->tmpsize);
		if (!x->tmp) { x->tmpsize = 0; return -1; }
	}
	for (size_t off = 0, i = 0; off < len; off += sector, i++)
		if (xts_sector(x, encrypt, buf + off, sector, first_iv + i * iv_step)) return -1;
	return 0;
}

/* hash(be32(i) || block) for each 32-byte piece; see cryptsetup lib/luks1/af.c */
static int diffuse(uint8_t *buf, size_t size)
{
	size_t blocks = size / 32, pad = size % 32, i;
	uint8_t h[32], iv[4];
	for (i = 0; i <= blocks; i++) {
		size_t n = i < blocks ? 32 : pad;
		if (!n) break;
		iv[0] = i >> 24; iv[1] = i >> 16; iv[2] = i >> 8; iv[3] = i;
		if (sha256(iv, 4, buf + 32 * i, n, h)) return -1;
		memcpy(buf + 32 * i, h, n);
	}
	wipe(h, sizeof h);
	return 0;
}

int af_merge_sha256(const uint8_t *src, uint8_t *dst, size_t bs, unsigned stripes)
{
	uint8_t *b = calloc(1, bs);
	if (!b || !stripes) { free(b); return -1; }
	unsigned i;
	int r = 0;
	for (i = 0; i < stripes - 1 && !r; i++) {
		for (size_t j = 0; j < bs; j++) b[j] ^= src[bs * i + j];
		r = diffuse(b, bs);
	}
	for (size_t j = 0; j < bs; j++) dst[j] = b[j] ^ src[bs * i + j];
	wipe(b, bs);
	free(b);
	return r;
}

int random_bytes(void *p, size_t n)
{
	uint8_t *b = p;
	while (n) {
		ssize_t r = getrandom(b, n, 0);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) return -1;
		b += r;
		n -= r;
	}
	return 0;
}

int af_split_sha256(const uint8_t *src, uint8_t *dst, size_t bs, unsigned stripes)
{
	uint8_t *b = calloc(1, bs);
	if (!b || !stripes) { free(b); return -1; }
	int r = 0;
	unsigned i;
	for (i = 0; i < stripes - 1 && !r; i++) {
		r = random_bytes(dst + bs * i, bs);
		for (size_t j = 0; !r && j < bs; j++) b[j] ^= dst[bs * i + j];
		if (!r) r = diffuse(b, bs);
	}
	for (size_t j = 0; !r && j < bs; j++) dst[bs * i + j] = b[j] ^ src[j];
	wipe(b, bs);
	free(b);
	return r;
}
