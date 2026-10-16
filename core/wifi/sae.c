/* See sae.h. Notation follows IEEE 802.11-2020 12.4: PWE (password
   element), PT (hash-to-element base point), rand/mask, commit scalar and
   element, K, k, KCK, PMK. Secret-dependent choices use constant-time
   selection, and hunting and pecking always runs all 40 rounds. */
#define MBEDTLS_ALLOW_PRIVATE_ACCESS
#include "sae.h"
#include "wpa_crypto.h"
#include <mbedtls/private/bignum.h>
#include <mbedtls/private/ecp.h>
#include <psa/crypto.h>
#include <stdlib.h>
#include <string.h>

#define GROUP 19
#define LEN   32                /* bytes in p and r for P-256 */
#define HNP_ROUNDS 40

struct sae {
	mbedtls_ecp_group grp;
	mbedtls_mpi a, z;               /* curve a (= p - 3) and the SSWU constant z (= -10) */
	mbedtls_ecp_point pwe, elem, peer_elem;
	mbedtls_mpi rand, mask, scalar, peer_scalar;
	int h2e, have_commit, have_keys, confirmed;
	uint8_t kck[32], pmk[32], pmkid[16];
	uint16_t send_confirm;
	uint8_t token[256]; size_t token_len;
	uint8_t fixed_rand[LEN], fixed_mask[LEN]; int fixed;
};

#define CK(x) do { if ((x) != 0) goto out; } while (0)

static int rng(void *ctx, unsigned char *buf, size_t len)
{
	(void)ctx;
	return psa_generate_random(buf, len) == PSA_SUCCESS ? 0 : -1;
}

struct sae *sae_new(void)
{
	struct sae *s = calloc(1, sizeof *s);
	if (!s) return NULL;
	mbedtls_ecp_group_init(&s->grp);
	mbedtls_mpi_init(&s->a);
	mbedtls_mpi_init(&s->z);
	mbedtls_ecp_point_init(&s->pwe);
	mbedtls_ecp_point_init(&s->elem);
	mbedtls_ecp_point_init(&s->peer_elem);
	mbedtls_mpi_init(&s->rand);
	mbedtls_mpi_init(&s->mask);
	mbedtls_mpi_init(&s->scalar);
	mbedtls_mpi_init(&s->peer_scalar);
	if (mbedtls_ecp_group_load(&s->grp, MBEDTLS_ECP_DP_SECP256R1) ||
	    mbedtls_mpi_sub_int(&s->a, &s->grp.P, 3) || mbedtls_mpi_sub_int(&s->z, &s->grp.P, 10)) {
		sae_free(s);
		return NULL;
	}
	return s;
}

void sae_free(struct sae *s)
{
	if (!s) return;
	mbedtls_ecp_group_free(&s->grp);
	mbedtls_mpi_free(&s->a);
	mbedtls_mpi_free(&s->z);
	mbedtls_ecp_point_free(&s->pwe);
	mbedtls_ecp_point_free(&s->elem);
	mbedtls_ecp_point_free(&s->peer_elem);
	mbedtls_mpi_free(&s->rand);
	mbedtls_mpi_free(&s->mask);
	mbedtls_mpi_free(&s->scalar);
	mbedtls_mpi_free(&s->peer_scalar);
	wc_wipe(s, sizeof *s);
	free(s);
}

/* ---- field arithmetic mod p ------------------------------------------ */

static int fmul(struct sae *s, mbedtls_mpi *r, const mbedtls_mpi *x, const mbedtls_mpi *y)
{
	return mbedtls_mpi_mul_mpi(r, x, y) || mbedtls_mpi_mod_mpi(r, r, &s->grp.P);
}

static int fadd(struct sae *s, mbedtls_mpi *r, const mbedtls_mpi *x, const mbedtls_mpi *y)
{
	return mbedtls_mpi_add_mpi(r, x, y) || mbedtls_mpi_mod_mpi(r, r, &s->grp.P);
}

/* r = x^e mod p for e = p + k (k small, signed), divided by d. */
static int fpow_p(struct sae *s, mbedtls_mpi *r, const mbedtls_mpi *x, int k, int d)
{
	mbedtls_mpi e;
	mbedtls_mpi_init(&e);
	int ret = -1;
	CK(k >= 0 ? mbedtls_mpi_add_int(&e, &s->grp.P, k) : mbedtls_mpi_sub_int(&e, &s->grp.P, -k));
	if (d > 1) CK(mbedtls_mpi_div_int(&e, NULL, &e, d));
	CK(mbedtls_mpi_exp_mod(r, x, &e, &s->grp.P, NULL));
	ret = 0;
out:
	mbedtls_mpi_free(&e);
	return ret;
}

/* y^2 = x^3 + a x + b */
static int curve_rhs(struct sae *s, mbedtls_mpi *r, const mbedtls_mpi *x)
{
	mbedtls_mpi t;
	mbedtls_mpi_init(&t);
	int ret = -1;
	CK(fmul(s, &t, x, x));
	CK(fadd(s, &t, &t, &s->a));
	CK(fmul(s, &t, &t, x));
	CK(fadd(s, r, &t, &s->grp.B));
	ret = 0;
out:
	mbedtls_mpi_free(&t);
	return ret;
}

/* 1 if v is a non-zero square mod p (Legendre symbol, constant time). */
static int is_qr(struct sae *s, const mbedtls_mpi *v, int *res)
{
	mbedtls_mpi l;
	mbedtls_mpi_init(&l);
	uint8_t b[LEN];
	int ret = fpow_p(s, &l, v, -1, 2) || mbedtls_mpi_write_binary(&l, b, LEN);
	if (!ret) {
		uint8_t d = b[LEN - 1] ^ 1;
		for (int i = 0; i < LEN - 1; i++) d |= b[i];
		*res = ((d | -d) >> 7 & 1) ^ 1;   /* d == 0 -> 1 */
	}
	mbedtls_mpi_free(&l);
	wc_wipe(b, sizeof b);
	return ret ? -1 : 0;
}

/* Constant-time helpers on byte strings. */
static unsigned ct_is_zero(const uint8_t *a, size_t n)
{
	uint8_t d = 0;
	for (size_t i = 0; i < n; i++) d |= a[i];
	return ((unsigned)d - 1) >> 31 & 1;
}

static unsigned ct_lt(const uint8_t *a, const uint8_t *b, size_t n)
{
	/* big-endian a < b */
	unsigned lt = 0, eq = 1;
	for (size_t i = 0; i < n; i++) {
		unsigned x = a[i], y = b[i];
		unsigned l = (x - y) >> 31 & 1, e = ((x ^ y) - 1) >> 31 & 1;
		lt |= eq & l;
		eq &= e;
	}
	return lt;
}

static void ct_copy(uint8_t *dst, const uint8_t *src, size_t n, unsigned take)
{
	uint8_t m = (uint8_t)-(int)take;
	for (size_t i = 0; i < n; i++) dst[i] = (dst[i] & ~m) | (src[i] & m);
}

static int set_point(mbedtls_ecp_point *P, const mbedtls_mpi *x, const mbedtls_mpi *y)
{
	return mbedtls_mpi_copy(&P->X, x) || mbedtls_mpi_copy(&P->Y, y) || mbedtls_mpi_lset(&P->Z, 1);
}

static void macs(const uint8_t a[6], const uint8_t b[6], uint8_t out[12])
{
	const uint8_t *mx = memcmp(a, b, 6) > 0 ? a : b, *mn = mx == a ? b : a;
	memcpy(out, mx, 6);
	memcpy(out + 6, mn, 6);
}

/* ---- password element: hunting and pecking (12.4.4.2.2) ------------- */

static int pwe_hnp(struct sae *s, const uint8_t own[6], const uint8_t peer[6], const char *pw)
{
	uint8_t key[12], pbytes[LEN], seed[32], value[LEN], save[32] = { 0 };
	mbedtls_mpi x, v, rhs, y, py;
	mbedtls_mpi_init(&x); mbedtls_mpi_init(&v); mbedtls_mpi_init(&rhs);
	mbedtls_mpi_init(&y); mbedtls_mpi_init(&py);
	int ret = -1;
	unsigned found = 0;
	size_t pwlen = strlen(pw);
	macs(own, peer, key);
	CK(mbedtls_mpi_write_binary(&s->grp.P, pbytes, LEN));
	CK(mbedtls_mpi_lset(&x, 0));
	for (int counter = 1; counter <= HNP_ROUNDS; counter++) {
		uint8_t c = counter;
		const uint8_t *p[2] = { (const uint8_t *)pw, &c };
		const size_t l[2] = { pwlen, 1 };
		int qr = 0;
		CK(hmac_sha256_v(key, sizeof key, 2, p, l, seed));
		CK(kdf_sha256(seed, 32, "SAE Hunting and Pecking", pbytes, LEN, value, LEN));
		unsigned below_p = ct_lt(value, pbytes, LEN);
		CK(mbedtls_mpi_read_binary(&v, value, LEN));
		CK(mbedtls_mpi_mod_mpi(&v, &v, &s->grp.P));
		CK(curve_rhs(s, &rhs, &v));
		CK(is_qr(s, &rhs, &qr));
		unsigned take = below_p & (unsigned)qr & (found ^ 1);
		CK(mbedtls_mpi_safe_cond_assign(&x, &v, take));
		ct_copy(save, seed, 32, take);
		found |= take;
	}
	if (!found) goto out;                   /* 2^-40: not going to happen */
	CK(curve_rhs(s, &rhs, &x));
	CK(fpow_p(s, &y, &rhs, 1, 4));          /* p = 3 mod 4: sqrt = v^((p+1)/4) */
	CK(mbedtls_mpi_sub_mpi(&py, &s->grp.P, &y));
	CK(mbedtls_mpi_safe_cond_assign(&y, &py, (unsigned)((save[31] & 1) != mbedtls_mpi_get_bit(&y, 0))));
	CK(set_point(&s->pwe, &x, &y));
	ret = 0;
out:
	wc_wipe(seed, sizeof seed); wc_wipe(value, sizeof value); wc_wipe(save, sizeof save);
	mbedtls_mpi_free(&x); mbedtls_mpi_free(&v); mbedtls_mpi_free(&rhs);
	mbedtls_mpi_free(&y); mbedtls_mpi_free(&py);
	return ret;
}

/* ---- password element: hash to element (12.4.4.2.3) ------------------ */

/* Simplified SWU map of u to a curve point, constant time. */
static int sswu(struct sae *s, const mbedtls_mpi *u, mbedtls_ecp_point *P)
{
	mbedtls_mpi t1, t2, m, t, x1a, x1b, x1, gx1, x2, gx2, v, x, y, py, one, tmp;
	mbedtls_mpi *all[] = { &t1, &t2, &m, &t, &x1a, &x1b, &x1, &gx1, &x2, &gx2, &v, &x, &y, &py, &one, &tmp };
	for (size_t i = 0; i < sizeof all / sizeof all[0]; i++) mbedtls_mpi_init(all[i]);
	int ret = -1, qr = 0;
	uint8_t mb[LEN];
	CK(mbedtls_mpi_lset(&one, 1));
	CK(fmul(s, &t1, u, u));                         /* u^2 */
	CK(fmul(s, &t2, &s->z, &t1));                   /* z u^2 */
	CK(fmul(s, &m, &t2, &t2));
	CK(fadd(s, &m, &m, &t2));                       /* m = z^2 u^4 + z u^2 */
	CK(mbedtls_mpi_write_binary(&m, mb, LEN));
	unsigned l = ct_is_zero(mb, LEN);
	CK(fpow_p(s, &t, &m, -2, 1));                   /* t = 1/m (0 if m = 0) */
	/* x1a = b / (z a) */
	CK(fmul(s, &tmp, &s->z, &s->a));
	CK(fpow_p(s, &tmp, &tmp, -2, 1));
	CK(fmul(s, &x1a, &s->grp.B, &tmp));
	/* x1b = (-b / a) (1 + t) */
	CK(fpow_p(s, &tmp, &s->a, -2, 1));
	CK(fmul(s, &tmp, &s->grp.B, &tmp));
	CK(mbedtls_mpi_sub_mpi(&tmp, &s->grp.P, &tmp));
	CK(fadd(s, &x1b, &one, &t));
	CK(fmul(s, &x1b, &tmp, &x1b));
	CK(mbedtls_mpi_copy(&x1, &x1b));
	CK(mbedtls_mpi_safe_cond_assign(&x1, &x1a, l));
	CK(curve_rhs(s, &gx1, &x1));
	CK(fmul(s, &x2, &t2, &x1));                     /* x2 = z u^2 x1 */
	CK(curve_rhs(s, &gx2, &x2));
	CK(is_qr(s, &gx1, &qr));
	CK(mbedtls_mpi_copy(&v, &gx2));
	CK(mbedtls_mpi_safe_cond_assign(&v, &gx1, (unsigned)qr));
	CK(mbedtls_mpi_copy(&x, &x2));
	CK(mbedtls_mpi_safe_cond_assign(&x, &x1, (unsigned)qr));
	CK(fpow_p(s, &y, &v, 1, 4));
	CK(mbedtls_mpi_sub_mpi(&py, &s->grp.P, &y));
	CK(mbedtls_mpi_mod_mpi(&py, &py, &s->grp.P));
	CK(mbedtls_mpi_safe_cond_assign(&y, &py, (unsigned)(mbedtls_mpi_get_bit(u, 0) != mbedtls_mpi_get_bit(&y, 0))));
	CK(set_point(P, &x, &y));
	ret = 0;
out:
	for (size_t i = 0; i < sizeof all / sizeof all[0]; i++) mbedtls_mpi_free(all[i]);
	return ret;
}

static int hkdf_expand(const uint8_t prk[32], const char *info, uint8_t *out, size_t len)
{
	uint8_t t[32];
	size_t tlen = 0;
	for (uint8_t i = 1; len; i++) {
		const uint8_t *p[3] = { t, (const uint8_t *)info, &i };
		const size_t l[3] = { tlen, strlen(info), 1 };
		if (hmac_sha256_v(prk, 32, 3, p, l, t)) return -1;
		tlen = 32;
		size_t n = len < 32 ? len : 32;
		memcpy(out, t, n);
		out += n;
		len -= n;
	}
	wc_wipe(t, sizeof t);
	return 0;
}

static int pwe_h2e(struct sae *s, const uint8_t own[6], const uint8_t peer[6], const char *pw,
		   const uint8_t *ssid, size_t ssid_len)
{
	static const char *const info[2] = { "SAE Hash to Element u1 P1", "SAE Hash to Element u2 P2" };
	uint8_t prk[32], okm[LEN + LEN / 2], key[12], zero[32] = { 0 }, h[32];
	mbedtls_ecp_point P[2], pt;
	mbedtls_mpi u, val, rm1, one;
	mbedtls_ecp_point_init(&P[0]); mbedtls_ecp_point_init(&P[1]); mbedtls_ecp_point_init(&pt);
	mbedtls_mpi_init(&u); mbedtls_mpi_init(&val); mbedtls_mpi_init(&rm1); mbedtls_mpi_init(&one);
	int ret = -1;
	CK(hmac_sha256(ssid, ssid_len, (const uint8_t *)pw, strlen(pw), prk));    /* HKDF-Extract(ssid, password) */
	for (int i = 0; i < 2; i++) {
		CK(hkdf_expand(prk, info[i], okm, sizeof okm));
		CK(mbedtls_mpi_read_binary(&u, okm, sizeof okm));
		CK(mbedtls_mpi_mod_mpi(&u, &u, &s->grp.P));
		CK(sswu(s, &u, &P[i]));
	}
	CK(mbedtls_mpi_lset(&one, 1));
	CK(mbedtls_ecp_muladd(&s->grp, &pt, &one, &P[0], &one, &P[1]));      /* PT = P1 + P2 */
	/* val = H(0^32, MAX(mac) || MIN(mac)) mod (r - 1) + 1; PWE = val * PT */
	macs(own, peer, key);
	CK(hmac_sha256(zero, sizeof zero, key, sizeof key, h));
	CK(mbedtls_mpi_read_binary(&val, h, sizeof h));
	CK(mbedtls_mpi_sub_int(&rm1, &s->grp.N, 1));
	CK(mbedtls_mpi_mod_mpi(&val, &val, &rm1));
	CK(mbedtls_mpi_add_int(&val, &val, 1));
	CK(mbedtls_ecp_mul(&s->grp, &s->pwe, &val, &pt, rng, NULL));
	ret = 0;
out:
	wc_wipe(prk, sizeof prk); wc_wipe(okm, sizeof okm);
	mbedtls_ecp_point_free(&P[0]); mbedtls_ecp_point_free(&P[1]); mbedtls_ecp_point_free(&pt);
	mbedtls_mpi_free(&u); mbedtls_mpi_free(&val); mbedtls_mpi_free(&rm1); mbedtls_mpi_free(&one);
	return ret;
}

/* ---- commit and confirm (12.4.5) ------------------------------------- */

static int random_scalar(struct sae *s, mbedtls_mpi *x, const uint8_t *fixed)
{
	uint8_t b[LEN];
	for (int tries = 0; tries < 100; tries++) {
		if (fixed) memcpy(b, fixed, LEN);
		else if (wc_random(b, LEN)) return -1;
		if (mbedtls_mpi_read_binary(x, b, LEN)) return -1;
		wc_wipe(b, sizeof b);
		if (mbedtls_mpi_cmp_int(x, 2) >= 0 && mbedtls_mpi_cmp_mpi(x, &s->grp.N) < 0) return 0;
		if (fixed) return -1;
	}
	return -1;
}

int sae_prepare(struct sae *s, const uint8_t own[6], const uint8_t peer[6], const char *password,
		const uint8_t *ssid, size_t ssid_len, int h2e)
{
	s->h2e = h2e;
	s->have_commit = s->have_keys = s->confirmed = 0;
	s->send_confirm = 0;
	if (h2e ? pwe_h2e(s, own, peer, password, ssid, ssid_len) : pwe_hnp(s, own, peer, password)) return -1;
	mbedtls_ecp_point m;
	mbedtls_ecp_point_init(&m);
	int ret = -1;
	for (int tries = 0; tries < 10; tries++) {
		CK(random_scalar(s, &s->rand, s->fixed ? s->fixed_rand : NULL));
		CK(random_scalar(s, &s->mask, s->fixed ? s->fixed_mask : NULL));
		CK(mbedtls_mpi_add_mpi(&s->scalar, &s->rand, &s->mask));
		CK(mbedtls_mpi_mod_mpi(&s->scalar, &s->scalar, &s->grp.N));
		if (mbedtls_mpi_cmp_int(&s->scalar, 1) > 0) break;
		if (s->fixed) goto out;
	}
	/* element = inverse(mask * PWE) */
	CK(mbedtls_ecp_mul(&s->grp, &m, &s->mask, &s->pwe, rng, NULL));
	CK(mbedtls_ecp_copy(&s->elem, &m));
	CK(mbedtls_mpi_sub_mpi(&s->elem.Y, &s->grp.P, &m.Y));
	ret = 0;
out:
	mbedtls_ecp_point_free(&m);
	return ret;
}

int sae_set_token(struct sae *s, const uint8_t *body, size_t len)
{
	if (len < 2 || (body[0] | body[1] << 8) != GROUP) return -1;
	body += 2;
	len -= 2;
	if (s->h2e) {           /* in an Anti-Clogging Token Container element */
		if (len < 3 || body[0] != 255 || body[2] != 93 || (size_t)body[1] + 2 > len || body[1] < 1) return -1;
		len = body[1] - 1;
		body += 3;
	}
	if (len > sizeof s->token) return -1;
	memcpy(s->token, body, len);
	s->token_len = len;
	return 0;
}

static int put_element(const mbedtls_ecp_point *e, uint8_t *out)
{
	return mbedtls_mpi_write_binary(&e->X, out, LEN) || mbedtls_mpi_write_binary(&e->Y, out + LEN, LEN);
}

size_t sae_write_commit(struct sae *s, uint8_t *out, size_t max)
{
	if (max < 2 + 3 * LEN + s->token_len + 3) return 0;
	uint8_t *p = out;
	*p++ = GROUP & 0xff;
	*p++ = GROUP >> 8;
	if (s->token_len && !s->h2e) { memcpy(p, s->token, s->token_len); p += s->token_len; }
	if (mbedtls_mpi_write_binary(&s->scalar, p, LEN) || put_element(&s->elem, p + LEN)) return 0;
	p += 3 * LEN;
	if (s->token_len && s->h2e) {
		*p++ = 255;
		*p++ = s->token_len + 1;
		*p++ = 93;
		memcpy(p, s->token, s->token_len);
		p += s->token_len;
	}
	return p - out;
}

int sae_process_commit(struct sae *s, const uint8_t *body, size_t len)
{
	if (len < 2 + 3 * LEN || (body[0] | body[1] << 8) != GROUP) return -1;
	const uint8_t *p = body + 2;
	mbedtls_ecp_point t, k;
	mbedtls_mpi one, ctx;
	mbedtls_ecp_point_init(&t); mbedtls_ecp_point_init(&k);
	mbedtls_mpi_init(&one); mbedtls_mpi_init(&ctx);
	uint8_t kx[LEN], keyseed[32], zero[32] = { 0 }, cb[LEN], keys[64], own[3 * LEN], theirs[3 * LEN];
	int ret = -1;
	/* 1 < peer scalar < r, and the element on the curve (not infinity). */
	CK(mbedtls_mpi_read_binary(&s->peer_scalar, p, LEN));
	if (mbedtls_mpi_cmp_int(&s->peer_scalar, 1) <= 0 || mbedtls_mpi_cmp_mpi(&s->peer_scalar, &s->grp.N) >= 0) goto out;
	CK(mbedtls_mpi_read_binary(&s->peer_elem.X, p + LEN, LEN));
	CK(mbedtls_mpi_read_binary(&s->peer_elem.Y, p + 2 * LEN, LEN));
	CK(mbedtls_mpi_lset(&s->peer_elem.Z, 1));
	CK(mbedtls_ecp_check_pubkey(&s->grp, &s->peer_elem));
	/* A reflection of our own commit is an attack. */
	CK(mbedtls_mpi_write_binary(&s->scalar, own, LEN));
	CK(put_element(&s->elem, own + LEN));
	memcpy(theirs, p, 3 * LEN);
	if (!memcmp(own, theirs, 3 * LEN)) goto out;
	/* K = rand * (peer-scalar * PWE + PEER-ELEMENT) */
	CK(mbedtls_ecp_mul(&s->grp, &t, &s->peer_scalar, &s->pwe, rng, NULL));
	CK(mbedtls_mpi_lset(&one, 1));
	CK(mbedtls_ecp_muladd(&s->grp, &t, &one, &t, &one, &s->peer_elem));
	if (mbedtls_ecp_is_zero(&t)) goto out;
	CK(mbedtls_ecp_mul(&s->grp, &k, &s->rand, &t, rng, NULL));
	if (mbedtls_ecp_is_zero(&k)) goto out;
	CK(mbedtls_mpi_write_binary(&k.X, kx, LEN));
	CK(hmac_sha256(zero, sizeof zero, kx, LEN, keyseed));
	/* context = (scalar + peer-scalar) mod r */
	CK(mbedtls_mpi_add_mpi(&ctx, &s->scalar, &s->peer_scalar));
	CK(mbedtls_mpi_mod_mpi(&ctx, &ctx, &s->grp.N));
	CK(mbedtls_mpi_write_binary(&ctx, cb, LEN));
	CK(kdf_sha256(keyseed, 32, "SAE KCK and PMK", cb, LEN, keys, 64));
	memcpy(s->kck, keys, 32);
	memcpy(s->pmk, keys + 32, 32);
	memcpy(s->pmkid, cb, 16);
	s->have_keys = 1;
	ret = 0;
out:
	wc_wipe(kx, sizeof kx); wc_wipe(keyseed, sizeof keyseed); wc_wipe(keys, sizeof keys);
	mbedtls_ecp_point_free(&t); mbedtls_ecp_point_free(&k);
	mbedtls_mpi_free(&one); mbedtls_mpi_free(&ctx);
	return ret;
}

/* CN(KCK, send-confirm, scalar1, element1, scalar2, element2) */
static int cn(struct sae *s, uint16_t sc, const mbedtls_mpi *s1, const mbedtls_ecp_point *e1,
	      const mbedtls_mpi *s2, const mbedtls_ecp_point *e2, uint8_t out[32])
{
	uint8_t b[2 + 6 * LEN];
	b[0] = sc & 0xff;
	b[1] = sc >> 8;
	if (mbedtls_mpi_write_binary(s1, b + 2, LEN) || put_element(e1, b + 2 + LEN) ||
	    mbedtls_mpi_write_binary(s2, b + 2 + 3 * LEN, LEN) || put_element(e2, b + 2 + 4 * LEN))
		return -1;
	return hmac_sha256(s->kck, 32, b, sizeof b, out);
}

size_t sae_write_confirm(struct sae *s, uint8_t *out, size_t max)
{
	if (!s->have_keys || max < 34) return 0;
	if (s->send_confirm < 0xffff) s->send_confirm++;
	out[0] = s->send_confirm & 0xff;
	out[1] = s->send_confirm >> 8;
	if (cn(s, s->send_confirm, &s->scalar, &s->elem, &s->peer_scalar, &s->peer_elem, out + 2)) return 0;
	return 34;
}

int sae_check_confirm(struct sae *s, const uint8_t *body, size_t len)
{
	uint8_t want[32];
	if (!s->have_keys || len < 34) return -1;
	if (cn(s, body[0] | body[1] << 8, &s->peer_scalar, &s->peer_elem, &s->scalar, &s->elem, want)) return -1;
	int bad = wc_memcmp(want, body + 2, 32);
	wc_wipe(want, sizeof want);
	if (bad) return -1;
	s->confirmed = 1;
	return 0;
}

const uint8_t *sae_pmk(const struct sae *s) { return s->confirmed ? s->pmk : NULL; }
const uint8_t *sae_pmkid(const struct sae *s) { return s->confirmed ? s->pmkid : NULL; }

int sae_debug_pwe(const struct sae *s, uint8_t out[64]) { return put_element(&s->pwe, out); }
const uint8_t *sae_debug_kck(const struct sae *s) { return s->have_keys ? s->kck : NULL; }

int sae_debug_set_rand(struct sae *s, const uint8_t rand[32], const uint8_t mask[32])
{
	memcpy(s->fixed_rand, rand, LEN);
	memcpy(s->fixed_mask, mask, LEN);
	s->fixed = 1;
	return 0;
}
