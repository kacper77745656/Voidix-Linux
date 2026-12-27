/* LUKS2 header reading and keyslot unlocking. Format reference: the LUKS2
   on-disk format specification (cryptsetup project) and cryptsetup 2.7
   behaviour, checked against volumes made by cryptsetup. */
#define _GNU_SOURCE
#include "luks2.h"
#include "crypto.h"
#include "json.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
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

void luks2_boot_option(const char *name, char *out, size_t n)
{
	out[0] = 0;
	FILE *f = fopen("/proc/cmdline", "r");
	if (!f) return;
	char buf[4096];
	size_t len = fread(buf, 1, sizeof buf - 1, f);
	fclose(f);
	buf[len] = 0;
	size_t nl = strlen(name);
	char *save = NULL;
	for (char *tok = strtok_r(buf, " \n", &save); tok; tok = strtok_r(NULL, " \n", &save))
		if (!strncmp(tok, name, nl) && tok[nl] == '=') { snprintf(out, n, "%s", tok + nl + 1); return; }
}

int luks2_find(const char *uuid, char *path, size_t n)
{
	DIR *d = opendir("/sys/class/block");
	if (!d) return -1;
	struct dirent *e;
	int found = -1;
	while (found && (e = readdir(d))) {
		const char *nm = e->d_name;
		if (nm[0] == '.' || !strncmp(nm, "dm-", 3) || !strncmp(nm, "loop", 4) ||
		    !strncmp(nm, "ram", 3) || !strncmp(nm, "zram", 4)) continue;
		char p[300];
		snprintf(p, sizeof p, "/dev/%s", nm);
		int fd = open(p, O_RDONLY | O_CLOEXEC);
		if (fd < 0) continue;
		if (luks2_probe(fd, uuid) == 1) { snprintf(path, n, "%s", p); found = 0; }
		close(fd);
	}
	closedir(d);
	return found;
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

/* The newest valid header copy (primary, or the secondary if the primary is
   damaged or older): hdr_size bytes, malloc'd, JSON NUL-terminated. */
static uint8_t *load_best(int fd, uint64_t *seqid_out)
{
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
	if (use && seqid_out) *seqid_out = use == a ? sa : sb;
	if (use != a) free(a);
	if (use != b) free(b);
	return use;
}

int luks2_read(int fd, struct luks2 *h, char *err, size_t errlen)
{
	memset(h, 0, sizeof *h);
	uint8_t *use = load_best(fd, NULL);
	if (!use) return set_err(err, errlen, "no valid LUKS2 header");
	h->hdr_size = be64(use + 8);
	memcpy(h->label, use + 24, 47);
	memcpy(h->uuid, use + 168, 39);
	int r = parse_json(h, (char *)use + BIN_HDR, err, errlen);
	free(use);
	return r;
}

static int pread_area(int fd, uint8_t *buf, size_t len, uint64_t off)
{
	return pread_all(fd, buf, len, off);
}

static int slot_kdf(const struct luks2_slot *s, const char *pw, size_t pwlen, uint8_t dk[64])
{
	if (s->kdf == 3)
		return pbkdf2_sha256((const uint8_t *)pw, pwlen, s->salt, s->salt_len, s->iterations, dk, s->area_key_size);
	return argon2_derive(s->kdf, (const uint8_t *)pw, pwlen, s->salt, s->salt_len,
			     s->time, s->memory, s->cpus, dk, s->area_key_size);
}

static int try_slot(int fd, const struct luks2 *h, const struct luks2_slot *s, const char *pw,
		    size_t pwlen, uint8_t *key)
{
	uint8_t dk[64];
	int r = -1;
	if (slot_kdf(s, pw, pwlen, dk)) return -1;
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

void luks2_prepare(const char *disk)
{
	struct luks2 h;
	char err[160];
	int fd = open(disk, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return;
	if (!luks2_read(fd, &h, err, sizeof err) && h.slot[0].kdf != 3) argon2_prepare(h.slot[0].memory);
	close(fd);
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
	   of handing every read and write to kernel worker threads. */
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

/* ---- changing a password ------------------------------------------------ */

static void put_be64(uint8_t *p, uint64_t v)
{
	for (int i = 7; i >= 0; i--) { p[i] = v & 0xff; v >>= 8; }
}

static int pwrite_all(int fd, const void *buf, size_t len, uint64_t off)
{
	size_t done = 0;
	while (done < len) {
		ssize_t r = pwrite(fd, (const char *)buf + done, len - done, off + done);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) return -1;
		done += r;
	}
	return 0;
}

/* Write both header copies with the given JSON. The secondary goes first, so
   at every moment at least one copy is complete: a crash leaves the old
   metadata or the new, never a mixture (the checksum tells them apart, and
   the higher sequence number wins). base = a valid header (binary part is
   kept: label, uuid...). */
static int write_headers(int fd, const uint8_t *base, uint64_t size, uint64_t seqid, const char *json)
{
	size_t jl = strlen(json);
	if (jl + 1 > size - BIN_HDR) return -1;
	uint8_t *buf = calloc(1, size);
	if (!buf) return -1;
	memcpy(buf, base, BIN_HDR);
	memcpy(buf + BIN_HDR, json, jl);
	put_be64(buf + 16, seqid);
	int r = random_bytes(buf + 104, 64);
	for (int copy = 0; copy < 2 && !r; copy++) {
		uint64_t off = copy == 0 ? size : 0;        /* secondary first */
		memcpy(buf, copy == 0 ? magic2 : magic1, 6);
		put_be64(buf + 256, off);
		memset(buf + 448, 0, 64);
		uint8_t sum[32];
		r = sha256(buf, size, NULL, 0, sum);
		if (r) break;
		memcpy(buf + 448, sum, 32);
		r = pwrite_all(fd, buf, size, off) || fsync(fd);
	}
	free(buf);
	return r ? -1 : 0;
}

static void id_text(int id, char *out, size_t n) { snprintf(out, n, "%d", id); }

/* Add or remove a keyslot id in the digests' and tokens' keyslot lists. */
static void relink(struct jnode *root, const char *from, const char *to)
{
	static const char *const groups[] = { "digests", "tokens" };
	for (int g = 0; g < 2; g++) {
		struct jnode *grp = json_get(root, groups[g]);
		for (struct jnode *d = grp ? grp->child : NULL; d; d = d->next) {
			struct jnode *ks = json_get(d, "keyslots");
			if (!ks || ks->type != J_ARR) continue;
			int has = 0;
			for (struct jnode *c = ks->child; c; c = c->next)
				if (c->type == J_STR && !strcmp(c->str, from)) has = 1;
			if (!has) continue;
			if (to) json_arr_add(ks, to);
		}
	}
}

static void unlink_id(struct jnode *root, const char *id)
{
	static const char *const groups[] = { "digests", "tokens" };
	for (int g = 0; g < 2; g++) {
		struct jnode *grp = json_get(root, groups[g]);
		for (struct jnode *d = grp ? grp->child : NULL; d; d = d->next)
			json_arr_del(json_get(d, "keyslots"), id);
	}
}

/* First 4096-aligned place in the keyslot area where size bytes fit and no
   keyslot lies. Returns the offset or 0. */
static uint64_t free_area(const struct jnode *root, uint64_t hdr_size, uint64_t size, uint64_t seg_offset)
{
	uint64_t start = 2 * hdr_size, end = seg_offset;
	long long ks = json_int(json_get(root, "config"), "keyslots_size");
	if (ks > 0 && start + (uint64_t)ks < end) end = start + ks;
	struct jnode *slots = json_get(root, "keyslots");
	for (uint64_t off = start; off + size <= end; off += 4096) {
		int clash = 0;
		for (struct jnode *k = slots ? slots->child : NULL; k && !clash; k = k->next) {
			struct jnode *a = json_get(k, "area");
			long long ao = json_int(a, "offset"), as = json_int(a, "size");
			if (ao < 0 || as < 0) { clash = 1; break; }
			if (off < (uint64_t)ao + as && (uint64_t)ao < off + size) clash = 1;
		}
		if (!clash) return off;
	}
	return 0;
}

int luks2_change_password(int fd, const char *oldpw, size_t oldlen, const char *newpw, size_t newlen,
			  char *err, size_t errlen)
{
	struct luks2 h;
	uint8_t key[LUKS2_MAX_KEY], key2[LUKS2_MAX_KEY], dk[64];
	uint8_t *hdr = NULL, *af = NULL;
	struct jnode *root = NULL;
	char *orig = NULL, *text = NULL;
	int rc = -1, slot = -1, wrote_new = 0;
	size_t rd = 0;
	memset(key, 0, sizeof key);
	memset(key2, 0, sizeof key2);
	memset(dk, 0, sizeof dk);

	if (newlen == oldlen && !memcmp(oldpw, newpw, oldlen)) return set_err(err, errlen, "The new password is the same as the old one.");
	if (luks2_read(fd, &h, err, errlen)) return -1;
	int kl = luks2_unlock(fd, &h, oldpw, oldlen, key, &slot);
	if (kl == 0) { if (err) snprintf(err, errlen, "The current disk password is wrong."); return 1; }
	if (kl < 0) return set_err(err, errlen, "Could not check the password (not enough memory?).");

	uint64_t seq = 0;
	hdr = load_best(fd, &seq);
	if (!hdr) { set_err(err, errlen, "No valid LUKS2 header."); goto out; }
	uint64_t size = be64(hdr + 8);
	orig = strdup((char *)hdr + BIN_HDR);
	root = json_parse(orig ? orig : "");
	if (!root) { set_err(err, errlen, "The header metadata could not be read."); goto out; }

	const struct luks2_slot *os = NULL;
	for (int i = 0; i < h.nslots; i++) if (h.slot[i].id == slot) os = &h.slot[i];
	char oldid[16], newid[16];
	id_text(slot, oldid, sizeof oldid);
	struct jnode *slots = json_get(root, "keyslots");
	struct jnode *oldnode = json_get(slots, oldid);
	if (!os || !oldnode) { set_err(err, errlen, "The keyslot could not be found."); goto out; }

	int nid = -1;
	for (int i = 0; i < LUKS2_MAX_SLOTS && nid < 0; i++) {
		id_text(i, newid, sizeof newid);
		if (!json_get(slots, newid)) nid = i;
	}
	if (nid < 0) { set_err(err, errlen, "All keyslots are in use."); goto out; }
	id_text(nid, newid, sizeof newid);

	uint64_t off = free_area(root, h.hdr_size, os->area_size, h.seg_offset);
	if (!off) { set_err(err, errlen, "There is no free room for a new keyslot."); goto out; }

	/* The new keyslot: the old one's settings, a new salt, a new place. */
	struct luks2_slot ns = *os;
	if (random_bytes(ns.salt, ns.salt_len)) { set_err(err, errlen, "No random numbers."); goto out; }
	ns.area_offset = off;
	char num[24];
	snprintf(num, sizeof num, "%llu", (unsigned long long)off);
	char *salt64 = base64_encode(ns.salt, ns.salt_len);
	struct jnode *nn = json_clone(oldnode);
	if (!salt64 || !nn || json_set_str(json_get(nn, "area"), "offset", num) ||
	    json_set_str(json_get(nn, "kdf"), "salt", salt64)) {
		free(salt64);
		json_free(nn);
		set_err(err, errlen, "Out of memory.");
		goto out;
	}
	free(salt64);

	size_t afsize = (size_t)ns.key_size * ns.stripes;
	rd = (afsize + 511) / 512 * 512;
	af = malloc(rd);
	struct xts x;
	if (!af || rd > ns.area_size || slot_kdf(&ns, newpw, newlen, dk)) {
		json_free(nn);
		set_err(err, errlen, "Could not prepare the new keyslot.");
		goto out;
	}
	if (af_split_sha256(key, af, ns.key_size, ns.stripes) || random_bytes(af + afsize, rd - afsize) ||
	    xts_init(&x, dk, ns.area_key_size)) {
		json_free(nn);
		set_err(err, errlen, "Could not prepare the new keyslot.");
		goto out;
	}
	int bad = xts_crypt(&x, 1, af, rd, 512, 0, 1);
	xts_free(&x);
	if (bad || pwrite_all(fd, af, rd, off) || fsync(fd)) {
		json_free(nn);
		set_err(err, errlen, "Could not write the new keyslot.");
		goto out;
	}

	/* Step 1: the header lists both keyslots. */
	json_put(slots, newid, nn);
	relink(root, oldid, newid);
	text = json_print(root);
	if (!text || write_headers(fd, hdr, size, seq + 1, text)) {
		set_err(err, errlen, "Could not write the header.");
		goto out;
	}
	wrote_new = 1;

	/* Step 2: prove the new password opens the volume before touching the old keyslot. */
	struct luks2 h2;
	int s2 = -1;
	if (luks2_read(fd, &h2, err, errlen) || luks2_unlock(fd, &h2, newpw, newlen, key2, &s2) != (int)os->key_size ||
	    s2 != nid || memcmp(key, key2, os->key_size)) {
		/* Put the old metadata back (with a higher number so it wins). */
		write_headers(fd, hdr, size, seq + 2, orig);
		set_err(err, errlen, "The new password could not be verified. Nothing was changed.");
		goto out;
	}

	/* Step 3: drop the old keyslot. */
	json_free(json_take(slots, oldid));
	unlink_id(root, oldid);
	free(text);
	text = json_print(root);
	if (!text || write_headers(fd, hdr, size, seq + 2, text)) {
		set_err(err, errlen, "The password was set, but removing the old keyslot failed. Both passwords work.");
		goto out;
	}
	struct luks2 h3;
	if (luks2_read(fd, &h3, err, errlen)) { set_err(err, errlen, "Could not read the header back."); goto out; }

	/* Step 4: wipe the old keyslot's area. */
	uint8_t *junk = malloc(os->area_size);
	if (junk && !random_bytes(junk, os->area_size)) {
		if (pwrite_all(fd, junk, os->area_size, os->area_offset) == 0) fsync(fd);
	}
	free(junk);
	rc = 0;
out:
	(void)wrote_new;
	wipe(key, sizeof key);
	wipe(key2, sizeof key2);
	wipe(dk, sizeof dk);
	if (af) { wipe(af, rd); free(af); }
	free(hdr);
	free(orig);
	free(text);
	json_free(root);
	return rc;
}

/* ---- making a new volume ------------------------------------------------ */

#define FMT_HDR 16384u                  /* one header copy: 4 KiB binary and 12 KiB JSON */
#define FMT_DATA (16u << 20)            /* the encrypted data starts here */
#define FMT_STRIPES 4000u
#define FMT_KEY 64u                     /* two 256-bit AES keys */
#define FMT_LANES 4u                    /* cryptsetup's most; part of the format, not a number of processors */

static double seconds(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

/* Argon2's memory: a quarter of the RAM, so that the start screen can always have it, and at most 1 GiB. */
static unsigned default_memory(void)
{
	long pages = sysconf(_SC_PHYS_PAGES), size = sysconf(_SC_PAGESIZE);
	uint64_t kib = pages > 0 && size > 0 ? (uint64_t)pages * (uint64_t)size / 1024 / 4 : 262144;
	if (kib > 1048576) kib = 1048576;
	if (kib < 65536) kib = 65536;
	return (unsigned)(kib & ~(uint64_t)1023);
}

int luks2_format(int fd, uint64_t dev_bytes, const char *pw, size_t pwlen, const char *label,
		 unsigned memory, unsigned passes, char uuid[40], char *err, size_t errlen)
{
	uint8_t key[LUKS2_MAX_KEY] = { 0 }, key2[LUKS2_MAX_KEY] = { 0 }, dk[64] = { 0 }, id[16];
	uint8_t dsalt[32], digest[32];
	struct luks2_slot s = { .key_size = FMT_KEY, .kdf = 2, .cpus = FMT_LANES, .salt_len = 32, .stripes = FMT_STRIPES,
				.area_offset = 2 * FMT_HDR, .area_key_size = FMT_KEY };
	size_t af_len = (size_t)FMT_KEY * FMT_STRIPES;
	uint8_t *af = NULL, *zero = NULL, *base = NULL;
	char *salt64 = NULL, *dsalt64 = NULL, *dig64 = NULL, json[2048];
	const char *why = "The disk could not be written.";
	int rc = -1;

	if (!pwlen) return set_err(err, errlen, "The password is empty.");
	if (dev_bytes < FMT_DATA + (1u << 20)) return set_err(err, errlen, "The disk is too small.");
	s.area_size = (af_len + 4095) / 4096 * 4096;
	s.memory = memory ? memory : default_memory();
	s.time = passes;
	if (random_bytes(key, sizeof key) || random_bytes(s.salt, s.salt_len) || random_bytes(dsalt, sizeof dsalt) ||
	    random_bytes(id, sizeof id)) return set_err(err, errlen, "There are no random numbers.");

	/* One pass is timed on this very PC, with the memory it will really use. Too little free memory: try half. */
	while (!s.time) {
		double t = seconds();
		if (argon2_derive(2, (const uint8_t *)"x", 1, s.salt, s.salt_len, 1, s.memory, s.cpus, dk, sizeof dk)) {
			if (s.memory <= 65536) { why = "There is not enough memory for the encryption."; goto out; }
			s.memory /= 2;
			continue;
		}
		t = seconds() - t;
		double n = t > 0 ? 1.0 / t + 0.5 : 4;
		s.time = n < 4 ? 4 : n > 64 ? 64 : (unsigned)n;
	}

	id[6] = (id[6] & 0x0f) | 0x40;                 /* a random (version 4) UUID */
	id[8] = (id[8] & 0x3f) | 0x80;
	char *u = uuid;
	for (int i = 0; i < 16; i++) u += sprintf(u, "%s%02x", i == 4 || i == 6 || i == 8 || i == 10 ? "-" : "", id[i]);

	/* The volume key, split into 4000 parts and encrypted with the key made from the password. */
	af = malloc(s.area_size);
	zero = calloc(1, 1 << 20);
	base = calloc(1, BIN_HDR);
	if (!af || !zero || !base) { why = "Out of memory."; goto out; }
	struct xts x;
	if (slot_kdf(&s, pw, pwlen, dk)) { why = "There is not enough memory for the encryption."; goto out; }
	if (af_split_sha256(key, af, FMT_KEY, FMT_STRIPES) || random_bytes(af + af_len, s.area_size - af_len) ||
	    xts_init(&x, dk, sizeof dk)) { why = "The password could not be prepared."; goto out; }
	int bad = xts_crypt(&x, 1, af, s.area_size, 512, 0, 1);
	xts_free(&x);
	unsigned diter = 100000;
	if (bad || pbkdf2_sha256(key, FMT_KEY, dsalt, sizeof dsalt, diter, digest, sizeof digest)) {
		why = "The password could not be prepared.";
		goto out;
	}

	salt64 = base64_encode(s.salt, s.salt_len);
	dsalt64 = base64_encode(dsalt, sizeof dsalt);
	dig64 = base64_encode(digest, sizeof digest);
	if (!salt64 || !dsalt64 || !dig64) { why = "Out of memory."; goto out; }
	int n = snprintf(json, sizeof json,
		"{\"keyslots\":{\"0\":{\"type\":\"luks2\",\"key_size\":%u,"
		"\"af\":{\"type\":\"luks1\",\"stripes\":%u,\"hash\":\"sha256\"},"
		"\"area\":{\"type\":\"raw\",\"offset\":\"%llu\",\"size\":\"%llu\",\"encryption\":\"aes-xts-plain64\",\"key_size\":%u},"
		"\"kdf\":{\"type\":\"argon2id\",\"time\":%u,\"memory\":%u,\"cpus\":%u,\"salt\":\"%s\"}}},"
		"\"tokens\":{},"
		"\"segments\":{\"0\":{\"type\":\"crypt\",\"offset\":\"%u\",\"size\":\"dynamic\",\"iv_tweak\":\"0\","
		"\"encryption\":\"aes-xts-plain64\",\"sector_size\":4096}},"
		"\"digests\":{\"0\":{\"type\":\"pbkdf2\",\"keyslots\":[\"0\"],\"segments\":[\"0\"],\"hash\":\"sha256\","
		"\"iterations\":%u,\"salt\":\"%s\",\"digest\":\"%s\"}},"
		"\"config\":{\"json_size\":\"%u\",\"keyslots_size\":\"%u\"}}",
		s.key_size, s.stripes, (unsigned long long)s.area_offset, (unsigned long long)s.area_size, s.area_key_size,
		s.time, s.memory, s.cpus, salt64, FMT_DATA, diter, dsalt64, dig64, FMT_HDR - BIN_HDR, FMT_DATA - 2 * FMT_HDR);
	if (n < 0 || (size_t)n >= sizeof json) { why = "The header does not fit."; goto out; }

	/* Clear the whole header area first, so that nothing of an older volume (whose second header may lie at another
	   place) is ever taken for this one's. Then the keyslot, then the headers. */
	for (uint64_t off = 0; off < FMT_DATA; off += 1 << 20)
		if (pwrite_all(fd, zero, 1 << 20, off)) goto out;
	if (pwrite_all(fd, af, s.area_size, s.area_offset) || fsync(fd)) goto out;
	base[7] = 2;                                   /* version */
	put_be64(base + 8, FMT_HDR);
	snprintf((char *)base + 24, 48, "%s", label ? label : "");
	snprintf((char *)base + 72, 32, "sha256");
	snprintf((char *)base + 168, 40, "%s", uuid);
	if (write_headers(fd, base, FMT_HDR, 1, json)) goto out;

	struct luks2 h;
	int slot = -1;
	if (luks2_read(fd, &h, err, errlen) || luks2_unlock(fd, &h, pw, pwlen, key2, &slot) != (int)FMT_KEY ||
	    memcmp(key, key2, FMT_KEY) || strcmp(h.uuid, uuid)) {
		why = "The encrypted disk did not open again after it was made. The disk may be damaged.";
		goto out;
	}
	rc = 0;
out:
	wipe(key, sizeof key);
	wipe(key2, sizeof key2);
	wipe(dk, sizeof dk);
	if (af) { wipe(af, s.area_size); free(af); }
	free(zero);
	free(base);
	free(salt64);
	free(dsalt64);
	free(dig64);
	return rc ? set_err(err, errlen, why) : 0;
}
