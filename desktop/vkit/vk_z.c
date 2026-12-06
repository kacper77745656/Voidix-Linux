/* vk_z: see vk_z.h. */
#include "vk_z.h"
#include <stdlib.h>
#include <string.h>

uint32_t vk_crc32(uint32_t crc, const void *data, size_t n)
{
	static uint32_t table[256];
	static int ready;
	if (!ready) {
		for (uint32_t i = 0; i < 256; i++) {
			uint32_t c = i;
			for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
			table[i] = c;
		}
		ready = 1;
	}
	const uint8_t *p = data;
	crc = ~crc;
	while (n--) crc = table[(crc ^ *p++) & 255] ^ (crc >> 8);
	return ~crc;
}

uint32_t vk_adler32(uint32_t adler, const void *data, size_t n)
{
	const uint8_t *p = data;
	uint32_t a = adler & 0xFFFF, b = adler >> 16;
	while (n) {
		size_t k = n < 5552 ? n : 5552;                  /* the most bytes before b can overflow */
		n -= k;
		while (k--) { a += *p++; b += a; }
		a %= 65521;
		b %= 65521;
	}
	return b << 16 | a;
}

static const uint16_t lbase[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115,
                                    131, 163, 195, 227, 258 };
static const uint8_t lext[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
static const uint16_t dbase[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537,
                                    2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
static const uint8_t dext[30] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };
static const uint8_t cl_order[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };

static uint8_t fixed_len(int i) { return i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8; }

/* ---- inflating ------------------------------------------------------------------------------------------------------------ */

#define FAST 10                      /* codes up to this long are found with one look in a table, longer ones bit by bit */

struct huff { uint16_t fast[1 << FAST]; uint16_t count[16], sym[288]; };   /* fast: symbol << 4 | length, 0: look further */

struct in { const uint8_t *p, *e; uint64_t buf; int cnt, over; };          /* over: bytes read past the end (as zeros) */

static void need(struct in *b, int n)
{
	while (b->cnt < n) {
		if (b->p < b->e) b->buf |= (uint64_t)*b->p++ << b->cnt;
		else b->over++;
		b->cnt += 8;
	}
}

static unsigned take(struct in *b, int n)
{
	need(b, n);
	unsigned v = (unsigned)(b->buf & ((1u << n) - 1));
	b->buf >>= n;
	b->cnt -= n;
	return v;
}

static int build(struct huff *h, const uint8_t *len, int n)
{
	uint16_t offs[16];
	memset(h->count, 0, sizeof h->count);
	for (int i = 0; i < n; i++) h->count[len[i]]++;
	h->count[0] = 0;
	int left = 1;
	for (int l = 1; l < 16; l++) {
		left = (left << 1) - h->count[l];
		if (left < 0) return -1;                         /* more codes than there is room for */
	}
	offs[1] = 0;
	for (int l = 1; l < 15; l++) offs[l + 1] = (uint16_t)(offs[l] + h->count[l]);
	for (int i = 0; i < n; i++) if (len[i]) h->sym[offs[len[i]]++] = (uint16_t)i;
	memset(h->fast, 0, sizeof h->fast);
	unsigned code = 0, k = 0;
	for (int l = 1; l <= FAST; l++, code <<= 1)
		for (unsigned j = 0; j < h->count[l]; j++, k++, code++) {
			unsigned r = 0;
			for (int i = 0; i < l; i++) r |= ((code >> i) & 1) << (l - 1 - i);
			for (unsigned x = r; x < (1u << FAST); x += 1u << l) h->fast[x] = (uint16_t)(h->sym[k] << 4 | (unsigned)l);
		}
	return 0;
}

static int decode(struct in *b, const struct huff *h)
{
	need(b, 15);
	unsigned e = h->fast[b->buf & ((1u << FAST) - 1)];
	if (e) { b->buf >>= e & 15; b->cnt -= (int)(e & 15); return (int)(e >> 4); }
	int code = 0, first = 0, index = 0;
	for (int l = 1; l < 16; l++) {
		code |= (int)(b->buf & 1);
		b->buf >>= 1;
		b->cnt--;
		int count = h->count[l];
		if (code - first < count) return h->sym[index + code - first];
		index += count;
		first = (first + count) << 1;
		code <<= 1;
	}
	return -1;
}

long vk_inflate(const void *in, size_t n, void *out, size_t outmax, int zlib)
{
	struct in b = { in, (const uint8_t *)in + n, 0, 0, 0 };
	struct huff lit, dist;
	uint8_t *o = out, lens[320];
	size_t op = 0;
	if (zlib) {
		unsigned cmf = take(&b, 8), flg = take(&b, 8);
		if ((cmf & 15) != 8 || cmf >> 4 > 7 || (cmf * 256 + flg) % 31 || (flg & 32)) return -1;
	}
	int last;
	do {
		last = (int)take(&b, 1);
		unsigned type = take(&b, 2);
		if (type == 0) {                                 /* stored */
			take(&b, b.cnt & 7);
			unsigned len = take(&b, 16), nlen = take(&b, 16);
			if (len != (~nlen & 0xFFFF) || b.over * 8 > b.cnt) return -1;
			while (len && b.cnt - 8 * b.over >= 8) {     /* the bytes already in the bit buffer first */
				if (op >= outmax) return -1;
				o[op++] = (uint8_t)take(&b, 8);
				len--;
			}
			if (len > (size_t)(b.e - b.p) || len > outmax - op) return -1;
			memcpy(o + op, b.p, len);
			op += len;
			b.p += len;
			continue;
		}
		if (type == 1) {
			for (int i = 0; i < 288; i++) lens[i] = fixed_len(i);
			for (int i = 0; i < 30; i++) lens[288 + i] = 5;
			build(&lit, lens, 288);
			build(&dist, lens + 288, 30);
		} else if (type == 2) {
			unsigned nl = take(&b, 5) + 257, nd = take(&b, 5) + 1, nc = take(&b, 4) + 4;
			uint8_t cl[19] = { 0 };
			if (nl > 286 || nd > 30) return -1;
			for (unsigned i = 0; i < nc; i++) cl[cl_order[i]] = (uint8_t)take(&b, 3);
			if (build(&dist, cl, 19)) return -1;         /* `dist` holds the code-length code for a moment */
			for (unsigned i = 0; i < nl + nd;) {
				int s = decode(&b, &dist);
				if (s < 0 || b.over > 8) return -1;
				if (s < 16) { lens[i++] = (uint8_t)s; continue; }
				unsigned rep, v = 0;
				if (s == 16) { if (!i) return -1; v = lens[i - 1]; rep = 3 + take(&b, 2); }
				else if (s == 17) rep = 3 + take(&b, 3);
				else rep = 11 + take(&b, 7);
				if (i + rep > nl + nd) return -1;
				while (rep--) lens[i++] = (uint8_t)v;
			}
			if (!lens[256] || build(&lit, lens, (int)nl) || build(&dist, lens + nl, (int)nd)) return -1;
		} else return -1;
		for (;;) {
			int s = decode(&b, &lit);
			if (s < 0 || b.over > 8) return -1;
			if (s < 256) {
				if (op >= outmax) return -1;
				o[op++] = (uint8_t)s;
				continue;
			}
			if (s == 256) break;
			if ((s -= 257) >= 29) return -1;
			size_t len = lbase[s] + take(&b, lext[s]);
			int d = decode(&b, &dist);
			if (d < 0 || d >= 30) return -1;
			size_t back = dbase[d] + take(&b, dext[d]);
			if (back > op || len > outmax - op) return -1;
			for (size_t k = 0; k < len; k++, op++) o[op] = o[op - back];
		}
	} while (!last);
	if (zlib) {
		take(&b, b.cnt & 7);
		uint32_t a = take(&b, 8) << 24;
		a |= take(&b, 8) << 16;
		a |= take(&b, 8) << 8;
		a |= take(&b, 8);
		if (a != vk_adler32(1, out, op)) return -1;
	}
	return b.over * 8 > b.cnt ? -1 : (long)op;           /* nothing may have come from past the end */
}

/* ---- deflating ------------------------------------------------------------------------------------------------------------ */

#define BLOCK 16384                  /* symbols per block (as zlib), each block with its own Huffman tables */

struct out { uint8_t *p; size_t n, cap; uint64_t buf; int cnt, failed; };
struct sym { uint16_t a, d; };       /* d = 0: the byte a; else a match of length a, d back */

static void put(struct out *o, uint32_t bits, int n)
{
	o->buf |= (uint64_t)bits << o->cnt;
	o->cnt += n;
	while (o->cnt >= 8) {
		if (o->n == o->cap) {
			uint8_t *p = o->failed ? NULL : realloc(o->p, o->cap * 2);
			if (!p) { o->failed = 1; o->n = 0; }
			else { o->p = p; o->cap *= 2; }
		}
		o->p[o->n++] = (uint8_t)o->buf;
		o->buf >>= 8;
		o->cnt -= 8;
	}
}

static void align(struct out *o) { if (o->cnt) put(o, 0, 8 - o->cnt); }

static int lcode(unsigned len)                       /* 3 ... 258 to its length code (0 ... 28) */
{
	unsigned v = len - 3;
	if (v < 8) return (int)v;
	if (v == 255) return 28;
	int k = 31 - __builtin_clz(v);
	return 4 * (k - 1) + (int)((v >> (k - 2)) & 3);
}

static int dcode(unsigned dist)                      /* 1 ... 32768 to its distance code (0 ... 29) */
{
	unsigned v = dist - 1;
	if (v < 4) return (int)v;
	int k = 31 - __builtin_clz(v);
	return 2 * k + (int)((v >> (k - 1)) & 1);
}

/* Code lengths of at most `limit` bits for `n` symbols with these counts (two symbols at least get one): a Huffman tree,
   then the longest codes shortened by moving codes down a level until the lengths fit (as miniz does). */
static void lengths(const uint32_t *freq, int n, int limit, uint8_t *len)
{
	int sym[288], parent[576], depth[576], count[33] = { 0 }, ns = 0;
	uint32_t wt[576];
	memset(len, 0, (size_t)n);
	for (int i = 0; i < n; i++) if (freq[i]) sym[ns++] = i;
	for (int i = 0; i < n && ns < 2; i++) if (!freq[i]) sym[ns++] = i;
	for (int i = 1; i < ns; i++)                         /* by count, the rarest first */
		for (int j = i; j > 0 && freq[sym[j - 1]] > freq[sym[j]]; j--) { int x = sym[j]; sym[j] = sym[j - 1]; sym[j - 1] = x; }
	for (int i = 0; i < ns; i++) wt[i] = freq[sym[i]] ? freq[sym[i]] : 1;
	int a = 0, b = ns, next = ns;                        /* leaves a.., joined nodes b.. (both in order of weight) */
	while (next < 2 * ns - 1) {
		int x[2];
		for (int j = 0; j < 2; j++) x[j] = a < ns && (b >= next || wt[a] <= wt[b]) ? a++ : b++;
		wt[next] = wt[x[0]] + wt[x[1]];
		parent[x[0]] = parent[x[1]] = next++;
	}
	depth[next - 1] = 0;
	for (int k = next - 2; k >= 0; k--) depth[k] = depth[parent[k]] + 1;
	for (int k = 0; k < ns; k++) count[depth[k] > limit ? limit : depth[k]]++;
	uint32_t total = 0;
	for (int l = 1; l <= limit; l++) total += (uint32_t)count[l] << (limit - l);
	for (; total > (1u << limit); total--) {
		count[limit]--;
		for (int l = limit - 1; l > 0; l--) if (count[l]) { count[l]--; count[l + 1] += 2; break; }
	}
	for (int l = limit, k = 0; l >= 1; l--)
		for (int c = 0; c < count[l]; c++) len[sym[k++]] = (uint8_t)l;
}

/* The canonical codes for these lengths, bit-reversed as deflate sends them. */
static void codes(const uint8_t *len, int n, uint16_t *code)
{
	unsigned count[16] = { 0 }, next[16], c = 0;
	for (int i = 0; i < n; i++) count[len[i]]++;
	count[0] = 0;
	for (int l = 1; l < 16; l++) next[l] = c = (c + count[l - 1]) << 1;
	for (int i = 0; i < n; i++) {
		if (!len[i]) continue;
		unsigned v = next[len[i]]++, r = 0;
		for (int k = 0; k < len[i]; k++) r |= ((v >> k) & 1) << (len[i] - 1 - k);
		code[i] = (uint16_t)r;
	}
}

static void block(struct out *o, const struct sym *s, size_t ns, const uint8_t *raw, size_t rawn, int last)
{
	uint32_t lf[286] = { 0 }, df[30] = { 0 }, cf[19] = { 0 };
	for (size_t i = 0; i < ns; i++) {
		if (!s[i].d) lf[s[i].a]++;
		else { lf[257 + lcode(s[i].a)]++; df[dcode(s[i].d)]++; }
	}
	lf[256] = 1;
	uint8_t ll[286], dl[30], cl[19], all[316], rle[316], rex[316];
	lengths(lf, 286, 15, ll);
	lengths(df, 30, 15, dl);
	int nl = 286, nd = 30, nr = 0, nc = 19;
	while (nl > 257 && !ll[nl - 1]) nl--;
	while (nd > 1 && !dl[nd - 1]) nd--;
	memcpy(all, ll, (size_t)nl);
	memcpy(all + nl, dl, (size_t)nd);
	for (int i = 0; i < nl + nd;) {                      /* the lengths, runs written as 16 (repeat), 17 and 18 (zeros) */
		int v = all[i], run = 1;
		while (i + run < nl + nd && all[i + run] == v) run++;
		if (!v && run >= 3) {
			int r = run > 138 ? 138 : run;
			rle[nr] = r >= 11 ? 18 : 17;
			rex[nr++] = (uint8_t)(r >= 11 ? r - 11 : r - 3);
			i += r;
		} else if (v && run >= 4) {
			int r = run - 1 > 6 ? 6 : run - 1;
			rle[nr] = (uint8_t)v; rex[nr++] = 0;
			rle[nr] = 16; rex[nr++] = (uint8_t)(r - 3);
			i += 1 + r;
		} else { rle[nr] = (uint8_t)v; rex[nr++] = 0; i++; }
	}
	for (int k = 0; k < nr; k++) cf[rle[k]]++;
	lengths(cf, 19, 7, cl);
	while (nc > 4 && !cl[cl_order[nc - 1]]) nc--;
	uint64_t dyn = 17 + 3 * (uint64_t)nc + cf[16] * 2 + cf[17] * 3 + cf[18] * 7, fix = 3;
	for (int k = 0; k < 19; k++) dyn += (uint64_t)cf[k] * cl[k];
	for (int i = 0; i < 286; i++) {
		uint64_t extra = i > 256 ? (uint64_t)lf[i] * lext[i - 257] : 0;
		dyn += (uint64_t)lf[i] * ll[i] + extra;
		fix += (uint64_t)lf[i] * fixed_len(i) + extra;
	}
	for (int i = 0; i < 30; i++) {
		dyn += (uint64_t)df[i] * (dl[i] + dext[i]);
		fix += (uint64_t)df[i] * (5 + dext[i]);
	}
	uint64_t stored = rawn <= 65535 ? (uint64_t)((o->cnt + 3 + 7) / 8 * 8 - o->cnt) + 32 + 8 * (uint64_t)rawn : UINT64_MAX;
	put(o, (uint32_t)last, 1);
	if (stored <= dyn && stored <= fix) {
		put(o, 0, 2);
		align(o);
		put(o, (uint32_t)rawn, 16);
		put(o, (uint32_t)~rawn & 0xFFFF, 16);
		for (size_t i = 0; i < rawn; i++) put(o, raw[i], 8);
		return;
	}
	uint16_t lc[286], dc[30], cc[19];
	if (fix <= dyn) {
		put(o, 1, 2);
		for (int i = 0; i < 286; i++) ll[i] = fixed_len(i);
		for (int i = 0; i < 30; i++) dl[i] = 5;
	} else {
		put(o, 2, 2);
		put(o, (uint32_t)(nl - 257), 5);
		put(o, (uint32_t)(nd - 1), 5);
		put(o, (uint32_t)(nc - 4), 4);
		for (int k = 0; k < nc; k++) put(o, cl[cl_order[k]], 3);
		codes(cl, 19, cc);
		for (int k = 0; k < nr; k++) {
			put(o, cc[rle[k]], cl[rle[k]]);
			if (rle[k] >= 16) put(o, rex[k], rle[k] == 16 ? 2 : rle[k] == 17 ? 3 : 7);
		}
	}
	codes(ll, 286, lc);
	codes(dl, 30, dc);
	for (size_t i = 0; i < ns; i++) {
		if (!s[i].d) { put(o, lc[s[i].a], ll[s[i].a]); continue; }
		int c = lcode(s[i].a), d = dcode(s[i].d);
		put(o, lc[257 + c], ll[257 + c]);
		put(o, s[i].a - lbase[c], lext[c]);
		put(o, dc[d], dl[d]);
		put(o, s[i].d - dbase[d], dext[d]);
	}
	put(o, lc[256], ll[256]);
}

#define HASH(p) ((((unsigned)(p)[0] << 10) ^ ((unsigned)(p)[1] << 5) ^ (p)[2]) & 0x7FFF)

uint8_t *vk_deflate(const void *in, size_t n, size_t *outn, int zlib)
{
	const uint8_t *src = in;
	struct out o = { 0 };
	int32_t *head = NULL, *prev = NULL;
	struct sym *syms = NULL;
	if (n > (1u << 30)) return NULL;
	o.cap = n + n / 8 + 64;
	o.p = malloc(o.cap);
	head = malloc((1 << 15) * sizeof *head);
	prev = malloc(32768 * sizeof *prev);
	syms = malloc(BLOCK * sizeof *syms);
	if (!o.p || !head || !prev || !syms) goto fail;
	memset(head, 0xff, (1 << 15) * sizeof *head);        /* -1: no position yet */
	if (zlib) { put(&o, 0x78, 8); put(&o, 0x5E, 8); }    /* deflate with a 32 KB window, "fast" */
	size_t pos = 0, start = 0, ns = 0;
	int ended = 0;
	while (pos < n) {
		unsigned best = 0, back = 0;
		if (pos + 3 <= n) {                              /* the longest match among the last 32 with the same 3 bytes */
			size_t maxl = n - pos < 258 ? n - pos : 258;
			int32_t cand = head[HASH(src + pos)];
			for (int chain = 32; cand >= 0 && pos - (size_t)cand <= 32768 && chain--; cand = prev[cand & 32767]) {
				const uint8_t *a = src + cand, *b = src + pos;
				if (a[best] != b[best] || a[0] != b[0]) continue;
				unsigned l = 0;
				while (l < maxl && a[l] == b[l]) l++;
				if (l > best) { best = l; back = (unsigned)(pos - (size_t)cand); if (l == maxl) break; }
			}
		}
		unsigned take_n = best >= 3 && !(best == 3 && back > 4096) ? best : 1;
		syms[ns++] = take_n > 1 ? (struct sym){ (uint16_t)best, (uint16_t)back } : (struct sym){ src[pos], 0 };
		for (unsigned k = 0; k < take_n; k++, pos++)
			if (pos + 3 <= n) {
				unsigned h = HASH(src + pos);
				prev[pos & 32767] = head[h];
				head[h] = (int32_t)pos;
			}
		if (ns == BLOCK) {
			block(&o, syms, ns, src + start, pos - start, pos == n);
			ended = pos == n;
			ns = 0;
			start = pos;
		}
	}
	if (!ended) block(&o, syms, ns, src + start, pos - start, 1);
	align(&o);
	if (zlib) {
		uint32_t a = vk_adler32(1, src, n);
		for (int k = 24; k >= 0; k -= 8) put(&o, (a >> k) & 255, 8);
	}
	if (o.failed) goto fail;
	free(head); free(prev); free(syms);
	*outn = o.n;
	return o.p;
fail:
	free(o.p); free(head); free(prev); free(syms);
	return NULL;
}
