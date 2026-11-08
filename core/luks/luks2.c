/* LUKS2 header reading and keyslot unlocking. Format reference: the LUKS2
   on-disk format specification (cryptsetup project) and cryptsetup 2.7
   behaviour, checked against volumes made by cryptsetup. */
#define _GNU_SOURCE
#include "luks2.h"
#include "crypto.h"
#include "json.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define BIN_HDR 4096
static const uint8_t magic1[6] = { 'L', 'U', 'K', 'S', 0xba, 0xbe };
static const uint8_t magic2[6] = { 'S', 'K', 'U', 'L', 0xba, 0xbe };

static uint64_t be64(const uint8_t *p)
{
	uint64_t v = 0;
	for (int i = 0; i < 8; i++) v = (v << 8) | p[i];
	return v;
}

static int pread_all(int fd, void *buf, size_t len, uint64_t off)
{
	size_t done = 0;
	while (done < len) {
		ssize_t r = pread(fd, (char *)buf + done, len - done, off + done);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) return -1;
		done += r;
	}
	return 0;
}

/* Binary header layout (big endian):
   0 magic[6] 6 version u16 8 hdr_size u64 16 seqid u64 24 label[48]
   72 csum_alg[32] 104 salt[64] 168 uuid[40] 208 subsystem[48]
   256 hdr_offset u64 264 padding[184] 448 csum[64] 512.. padding */
static int check_one(int fd, uint64_t off, const uint8_t *magic, uint8_t **area, uint64_t *seqid)
{
	uint8_t b[BIN_HDR];
	if (pread_all(fd, b, sizeof b, off) || memcmp(b, magic, 6) || b[6] != 0 || b[7] != 2) return -1;
	uint64_t size = be64(b + 8);
	if (size < 16384 || size > 4194304 || (size & 4095) || be64(b + 256) != off) return -1;
	if (strncmp((char *)b + 72, "sha256", 32)) return -1;
	uint8_t *all = malloc(size);
	if (!all || pread_all(fd, all, size, off)) { free(all); return -1; }
	uint8_t want[32], got[32];
	memcpy(want, all + 448, 32);
	memset(all + 448, 0, 64);
	if (sha256(all, size, NULL, 0, got) || memcmp(want, got, 32)) { free(all); return -1; }
	memcpy(all + 448, want, 32);
	all[size - 1] = 0;          /* JSON area is NUL-terminated */
	*area = all;
	*seqid = be64(b + 16);
	return 0;
}

int luks2_probe(int fd, const char *uuid)
{
	uint8_t b[512];
	if (pread_all(fd, b, sizeof b, 0) || memcmp(b, magic1, 6) || b[7] != 2) return 0;
	if (!uuid) return 1;
	char u[41];
	memcpy(u, b + 168, 40);
	u[40] = 0;
	return strcasecmp(u, uuid) == 0;
}

static int set_err(char *err, size_t n, const char *msg)
{
	if (err) snprintf(err, n, "%s", msg);
	return -1;
}

static int load_b64(const struct jnode *o, const char *key, uint8_t *out, size_t max, size_t *len)
{
	const char *s = json_str(o, key);
	long n = s ? base64_decode(s, out, max) : -1;
	if (n <= 0) return -1;
	*len = n;
	return 0;
}

static int in_list(const struct jnode *arr, int id)
{
	if (!arr || arr->type != J_ARR) return 0;
	char want[16];
	snprintf(want, sizeof want, "%d", id);
	for (struct jnode *c = arr->child; c; c = c->next)
		if (c->type == J_STR && !strcmp(c->str, want)) return 1;
	return 0;
}

static int parse_json(struct luks2 *h, const char *text, char *err, size_t errlen)
{
	struct jnode *root = json_parse(text);
	if (!root) return set_err(err, errlen, "header metadata is not valid JSON");
	int r = -1;
	struct jnode *cfg = json_get(root, "config");
	struct jnode *req = json_get(cfg, "requirements");
	if (req && json_get(req, "mandatory") && json_get(req, "mandatory")->child) {
		set_err(err, errlen, "volume needs a feature this unlocker lacks (e.g. reencryption in progress)");
		goto out;
	}
	/* Segment 0: the encrypted data. */
	struct jnode *seg = json_get(json_get(root, "segments"), "0");
	if (!seg || strcmp(json_str(seg, "type") ? json_str(seg, "type") : "", "crypt")) {
		set_err(err, errlen, "no encrypted data segment");
		goto out;
	}
	const char *enc = json_str(seg, "encryption");
	if (!enc || strcmp(enc, "aes-xts-plain64")) { set_err(err, errlen, "unsupported data cipher"); goto out; }
	snprintf(h->cipher, sizeof h->cipher, "%s", enc);
	long long off = json_int(seg, "offset"), tweak = json_int(seg, "iv_tweak"), ss = json_int(seg, "sector_size");
	const char *size = json_str(seg, "size");
	if (off <= 0 || tweak < 0 || (ss != 512 && ss != 1024 && ss != 2048 && ss != 4096) || !size) {
		set_err(err, errlen, "bad data segment");
		goto out;
	}
	if (json_get(seg, "integrity")) { set_err(err, errlen, "integrity protection not supported"); goto out; }
	h->seg_offset = off;
	h->iv_tweak = tweak;
	h->sector_size = ss;
	h->seg_size = strcmp(size, "dynamic") ? (uint64_t)json_int(seg, "size") : 0;

	/* Digests that cover segment 0. */
	struct jnode *digs = json_get(root, "digests");
	struct jnode *dlist[8];
	for (struct jnode *d = digs ? digs->child : NULL; d && h->ndig < 8; d = d->next) {
		struct luks2_digest *g = &h->dig[h->ndig];
		if (!d->key || !in_list(json_get(d, "segments"), 0)) continue;
		const char *ty = json_str(d, "type"), *hash = json_str(d, "hash");
		if (!ty || strcmp(ty, "pbkdf2") || !hash || strcmp(hash, "sha256")) continue;
		long long it = json_int(d, "iterations");
		if (it <= 0 || load_b64(d, "salt", g->salt, sizeof g->salt, &g->salt_len) ||
		    load_b64(d, "digest", g->digest, sizeof g->digest, &g->digest_len)) continue;
		g->iterations = it;
		g->segment0 = 1;
		dlist[h->ndig++] = d;
	}
	if (!h->ndig) { set_err(err, errlen, "no usable key digest"); goto out; }

	/* Keyslots. */
	struct jnode *slots = json_get(root, "keyslots");
	for (struct jnode *k = slots ? slots->child : NULL; k && h->nslots < LUKS2_MAX_SLOTS; k = k->next) {
		struct luks2_slot *s = &h->slot[h->nslots];
		memset(s, 0, sizeof *s);
		s->id = k->key ? atoi(k->key) : -1;
		s->digest = -1;
		for (int i = 0; i < h->ndig; i++)
			if (in_list(json_get(dlist[i], "keyslots"), s->id)) s->digest = i;
		const char *ty = json_str(k, "type");
		if (s->digest < 0 || !ty || strcmp(ty, "luks2")) continue;
		long long ks = json_int(k, "key_size");
		if (ks <= 0 || ks > LUKS2_MAX_KEY) continue;
		s->key_size = ks;
		struct jnode *af = json_get(k, "af"), *area = json_get(k, "area"), *kdf = json_get(k, "kdf");
		if (!af || !area || !kdf) continue;
		const char *aft = json_str(af, "type"), *afh = json_str(af, "hash");
		if (!aft || strcmp(aft, "luks1") || !afh || strcmp(afh, "sha256")) continue;
		s->stripes = json_int(af, "stripes");
		const char *at = json_str(area, "type"), *ae = json_str(area, "encryption");
		if (!at || strcmp(at, "raw") || !ae || strcmp(ae, "aes-xts-plain64")) continue;
		long long ao = json_int(area, "offset"), as = json_int(area, "size"), ak = json_int(area, "key_size");
		if (ao <= 0 || as <= 0 || (ak != 32 && ak != 64) || s->stripes < 1 || s->stripes > 4000) continue;
		s->area_offset = ao;
		s->area_size = as;
		s->area_key_size = ak;
		const char *kt = json_str(kdf, "type");
		if (!kt || load_b64(kdf, "salt", s->salt, sizeof s->salt, &s->salt_len)) continue;
		if (!strcmp(kt, "argon2id") || !strcmp(kt, "argon2i")) {
			s->kdf = kt[6] == 'i' && kt[7] == 'd' ? 2 : 1;
			s->time = json_int(kdf, "time");
			s->memory = json_int(kdf, "memory");
			s->cpus = json_int(kdf, "cpus");
			if (!s->time || !s->memory || !s->cpus || s->memory > 4 * 1024 * 1024) continue;
		} else if (!strcmp(kt, "pbkdf2")) {
			const char *kh = json_str(kdf, "hash");
			if (!kh || strcmp(kh, "sha256")) continue;
			s->kdf = 3;
			s->iterations = json_int(kdf, "iterations");
			if (!s->iterations) continue;
		} else continue;
		h->nslots++;
	}
	if (!h->nslots) { set_err(err, errlen, "no keyslot this unlocker can use"); goto out; }
	r = 0;
out:
	json_free(root);
	return r;
}

int luks2_read(int fd, struct luks2 *h, char *err, size_t errlen)
{
	memset(h, 0, sizeof *h);
	uint8_t *a = NULL, *b = NULL;
	uint64_t sa = 0, sb = 0;
	int ra = check_one(fd, 0, magic1, &a, &sa);
	/* The secondary copy sits right after the primary; its size is not
	   known if the primary is damaged, so try the standard sizes. */
	static const uint64_t offs[] = { 16384, 32768, 65536, 131072, 262144, 524288, 1048576, 2097152, 4194304 };
	int rb = -1;
	for (size_t i = 0; i < sizeof offs / sizeof offs[0] && rb; i++)
		rb = check_one(fd, offs[i], magic2, &b, &sb);
	uint8_t *use = (!ra && (rb || sa >= sb)) ? a : (!rb ? b : NULL);
	if (!use) { free(a); free(b); return set_err(err, errlen, "no valid LUKS2 header"); }
	h->hdr_size = be64(use + 8);
	memcpy(h->label, use + 24, 47);
	memcpy(h->uuid, use + 168, 39);
	int r = parse_json(h, (char *)use + BIN_HDR, err, errlen);
	free(a);
	free(b);
	return r;
}

static int pread_area(int fd, uint8_t *buf, size_t len, uint64_t off)
{
	return pread_all(fd, buf, len, off);
}

static int try_slot(int fd, const struct luks2 *h, const struct luks2_slot *s, const char *pw,
		    size_t pwlen, uint8_t *key)
{
	uint8_t dk[64];
	int r = -1;
	if (s->kdf == 3) {
		if (pbkdf2_sha256((const uint8_t *)pw, pwlen, s->salt, s->salt_len, s->iterations, dk, s->area_key_size))
			return -1;
	} else if (argon2_derive(s->kdf, (const uint8_t *)pw, pwlen, s->salt, s->salt_len,
				 s->time, s->memory, s->cpus, dk, s->area_key_size)) {
		return -1;
	}
	size_t afsize = (size_t)s->key_size * s->stripes;
	size_t rd = (afsize + 511) / 512 * 512;
	if (rd > s->area_size) { wipe(dk, sizeof dk); return -1; }
	uint8_t *af = malloc(rd);
	struct xts x;
	if (!af) goto out;
	if (pread_area(fd, af, rd, s->area_offset)) goto out;
	if (xts_init(&x, dk, s->area_key_size)) goto out;
	int bad = xts_crypt(&x, 0, af, rd, 512, 0, 1);
	xts_free(&x);
	if (bad) goto out;
	if (af_merge_sha256(af, key, s->key_size, s->stripes)) goto out;
	/* Check the candidate against the digest. */
	const struct luks2_digest *g = &h->dig[s->digest];
	uint8_t got[64];
	if (pbkdf2_sha256(key, s->key_size, g->salt, g->salt_len, g->iterations, got, g->digest_len)) goto out;
	r = memcmp(got, g->digest, g->digest_len) == 0 ? 1 : 0;
	wipe(got, sizeof got);
out:
	wipe(dk, sizeof dk);
	if (af) { wipe(af, rd); free(af); }
	if (r != 1) wipe(key, LUKS2_MAX_KEY);
	return r;
}

int luks2_unlock(int fd, const struct luks2 *h, const char *pw, size_t pwlen,
		 uint8_t key[LUKS2_MAX_KEY], int *slot_used)
{
	int errors = 0;
	for (int i = 0; i < h->nslots; i++) {
		int r = try_slot(fd, h, &h->slot[i], pw, pwlen, key);
		if (r == 1) {
			if (slot_used) *slot_used = h->slot[i].id;
			return h->slot[i].key_size;
		}
		if (r < 0) errors++;
	}
	return errors == h->nslots ? -1 : 0;
}

int luks2_dm_table(const struct luks2 *h, const uint8_t *key, unsigned keylen, const char *device,
		   uint64_t dev_bytes, int allow_discards, char *out, size_t outlen, uint64_t *sectors)
{
	if (h->seg_offset >= dev_bytes) return -1;
	uint64_t len = h->seg_size ? h->seg_size : dev_bytes - h->seg_offset;
	len -= len % h->sector_size;
	*sectors = len / 512;
	char hex[2 * LUKS2_MAX_KEY + 1];
	for (unsigned i = 0; i < keylen; i++) snprintf(hex + 2 * i, 3, "%02x", key[i]);
	/* flags: LUKS2_DM_DISCARDS passes TRIM through; LUKS2_DM_NO_QUEUES does the encryption in the caller's context instead
	   of handing every read and write to kernel worker threads (lower latency on flash; maintainer, 2026-11-08). */
	int discards = (allow_discards & LUKS2_DM_DISCARDS) != 0, noq = (allow_discards & LUKS2_DM_NO_QUEUES) != 0;
	int nopt = discards + (noq ? 2 : 0) + (h->sector_size != 512 ? 1 : 0);
	char opts[96] = "";
	if (nopt)
		snprintf(opts, sizeof opts, " %d%s%s%s", nopt, discards ? " allow_discards" : "",
			 noq ? " no_read_workqueue no_write_workqueue" : "",
			 h->sector_size != 512 ? (h->sector_size == 4096 ? " sector_size:4096" :
			 h->sector_size == 2048 ? " sector_size:2048" : " sector_size:1024") : "");
	/* LUKS2 counts IVs in 512-byte units even with bigger sectors
	   (cryptsetup uses iv_large_sectors only for plain mode). */
	int n = snprintf(out, outlen, "%s %s %llu %s %llu%s", h->cipher, hex,
			 (unsigned long long)h->iv_tweak, device,
			 (unsigned long long)(h->seg_offset / 512), opts);
	wipe(hex, sizeof hex);
	return n > 0 && (size_t)n < outlen ? 0 : -1;
}
