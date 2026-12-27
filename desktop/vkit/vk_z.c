/* vk_z: see vk_z.h. */
#include "vk_z.h"
#include <stdlib.h>
#include <string.h>

/* CRC-32 (polynomial 0xEDB88320, as PNG and zip), eight bytes at a step: ALL is a table of what a byte does to the checksum
   when 0 ... 7 more bytes follow it in the step, made of what each of its bits does (the numbers). The compiler works them
   out, so they are part of the program file that every running copy shares, not of each app's own memory. */
#define BITS(i, a, b, c, d, e, f, g, h) (((i) & 1 ? a : 0) ^ ((i) & 2 ? b : 0) ^ ((i) & 4 ? c : 0) ^ ((i) & 8 ? d : 0) ^ \
	((i) & 16 ? e : 0) ^ ((i) & 32 ? f : 0) ^ ((i) & 64 ? g : 0) ^ ((i) & 128 ? h : 0))
#define FOUR(i, ...) BITS(i, __VA_ARGS__), BITS(i + 1, __VA_ARGS__), BITS(i + 2, __VA_ARGS__), BITS(i + 3, __VA_ARGS__)
#define SIXTEEN(i, ...) FOUR(i, __VA_ARGS__), FOUR(i + 4, __VA_ARGS__), FOUR(i + 8, __VA_ARGS__), FOUR(i + 12, __VA_ARGS__)
#define SIXTYFOUR(i, ...) SIXTEEN(i, __VA_ARGS__), SIXTEEN(i + 16, __VA_ARGS__), SIXTEEN(i + 32, __VA_ARGS__), SIXTEEN(i + 48, __VA_ARGS__)
#define ALL(...) SIXTYFOUR(0, __VA_ARGS__), SIXTYFOUR(64, __VA_ARGS__), SIXTYFOUR(128, __VA_ARGS__), SIXTYFOUR(192, __VA_ARGS__)
static const uint32_t crc_table[8][256] = {
	{ ALL(0x77073096u, 0xee0e612cu, 0x076dc419u, 0x0edb8832u, 0x1db71064u, 0x3b6e20c8u, 0x76dc4190u, 0xedb88320u) },
	{ ALL(0x191b3141u, 0x32366282u, 0x646cc504u, 0xc8d98a08u, 0x4ac21251u, 0x958424a2u, 0xf0794f05u, 0x3b83984bu) },
	{ ALL(0x01c26a37u, 0x0384d46eu, 0x0709a8dcu, 0x0e1351b8u, 0x1c26a370u, 0x384d46e0u, 0x709a8dc0u, 0xe1351b80u) },
	{ ALL(0xb8bc6765u, 0xaa09c88bu, 0x8f629757u, 0xc5b428efu, 0x5019579fu, 0xa032af3eu, 0x9b14583du, 0xed59b63bu) },
	{ ALL(0x3d6029b0u, 0x7ac05360u, 0xf580a6c0u, 0x30704bc1u, 0x60e09782u, 0xc1c12f04u, 0x58f35849u, 0xb1e6b092u) },
	{ ALL(0xcb5cd3a5u, 0x4dc8a10bu, 0x9b914216u, 0xec53826du, 0x03d6029bu, 0x07ac0536u, 0x0f580a6cu, 0x1eb014d8u) },
	{ ALL(0xa6770bb4u, 0x979f1129u, 0xf44f2413u, 0x33ef4e67u, 0x67de9cceu, 0xcfbd399cu, 0x440b7579u, 0x8816eaf2u) },
	{ ALL(0xccaa009eu, 0x4225077du, 0x844a0efau, 0xd3e51bb5u, 0x7cbb312bu, 0xf9766256u, 0x299dc2edu, 0x533b85dau) },
};

static inline uint64_t load64(const uint8_t *p) { uint64_t v; memcpy(&v, p, 8); return v; }     /* the first byte lowest (x86) */

uint32_t vk_crc32(uint32_t crc, const void *data, size_t n)
{
	const uint32_t (*t)[256] = crc_table;
	const uint8_t *p = data;
	crc = ~crc;
	for (; n >= 8; n -= 8, p += 8) {
		uint64_t v = load64(p) ^ crc;
		crc = t[7][v & 255] ^ t[6][v >> 8 & 255] ^ t[5][v >> 16 & 255] ^ t[4][v >> 24 & 255] ^
		      t[3][v >> 32 & 255] ^ t[2][v >> 40 & 255] ^ t[1][v >> 48 & 255] ^ t[0][v >> 56];
	}
	while (n--) crc = t[0][(crc ^ *p++) & 255] ^ (crc >> 8);
	return ~crc;
}

uint32_t vk_adler32(uint32_t adler, const void *data, size_t n)
{
	typedef uint32_t v8 __attribute__((vector_size(32)));
	const uint8_t *p = data;
	uint32_t a = adler & 0xFFFF, b = adler >> 16;
	while (n) {
		size_t k = n < 5552 ? n : 5552;                  /* the most bytes before b can overflow */
		n -= k;
		v8 sum = { 0 }, before = { 0 };           /* eight sums side by side: of the bytes, and of what they were before each step */
		size_t m = k / 8;
		for (size_t i = 0; i < m; i++, p += 8) {
			before += sum;
			sum += (v8){ p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7] };
		}
		b += (uint32_t)(m * 8) * a;
		for (int i = 0; i < 8; i++) { a += sum[i]; b += 8 * before[i] + (uint32_t)(8 - i) * sum[i]; }
		for (k &= 7; k--;) { a += *p++; b += a; }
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

#define LBITS 11                     /* codes up to this long are found with one look in a table, longer ones bit by bit */
#define DBITS 9                      /* the same for distances */

/* What a table says of a code: bits 0 to 3 its length, 4 to 7 how many bits follow it, 16 to 31 the byte, or the length or
   distance those bits are added to, and one of these. 0: the code is longer than the table looks. */
enum { BYTE = 1 << 8, COPY = 1 << 9, STOP = 1 << 10, WRONG = 1 << 11 };
enum { LITERALS, DISTANCES, LENGTHS };

struct huff { uint32_t *t; int bits, kind; uint16_t count[16], sym[288]; };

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

static uint32_t meaning(int kind, unsigned s)
{
	if (kind == LENGTHS || (kind == LITERALS && s < 256)) return BYTE | s << 16;
	if (kind == LITERALS) return s == 256 ? STOP : s < 286 ? COPY | (uint32_t)lext[s - 257] << 4 | (uint32_t)lbase[s - 257] << 16 : WRONG;
	return s < 30 ? COPY | (uint32_t)dext[s] << 4 | (uint32_t)dbase[s] << 16 : WRONG;
}

static int build(struct huff *h, int kind, const uint8_t *len, int n)
{
	uint16_t offs[16];
	h->kind = kind;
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
	memset(h->t, 0, sizeof *h->t << h->bits);
	unsigned r = 0, k = 0;                               /* r: the code, its first bit lowest */
	for (int l = 1; l <= h->bits; l++)
		for (unsigned j = 0; j < h->count[l]; j++, k++) {
			uint32_t e = meaning(kind, h->sym[k]) | (uint32_t)l;
			for (unsigned x = r; x < 1u << h->bits; x += 1u << l) h->t[x] = e;
			unsigned b = 1u << (l - 1);                  /* the next code is one more */
			while (r & b) b >>= 1;
			r = b ? (r & (b - 1)) | b : 0;
		}
	return 0;
}

/* The code that begins BUF, bit by bit: what it means, with its length in *n (up to 15). */
static uint32_t longer(uint64_t buf, const struct huff *h, int *n)
{
	int code = 0, first = 0, index = 0;
	for (int l = 1; l < 16; l++, buf >>= 1) {
		code |= (int)(buf & 1);
		int count = h->count[l];
		if (code - first < count) { *n = l; return meaning(h->kind, h->sym[index + code - first]); }
		index += count;
		first = (first + count) << 1;
		code <<= 1;
	}
	*n = 15;
	return WRONG;
}

static uint32_t decode(struct in *b, const struct huff *h)
{
	need(b, 15);
	uint32_t e = h->t[b->buf & ((1u << h->bits) - 1)];
	int n = (int)(e & 15);
	if (!e) e = longer(b->buf, h, &n);
	b->buf >>= n;
	b->cnt -= n;
	return e;
}

/* The LEN bytes from BACK bytes before o again at o, sixteen at a time: up to 15 bytes after them are written too. Bytes less
   than sixteen back repeat themselves: `turn` makes a full sixteen of them, of which the first `step` are whole repeats. */
typedef uint8_t v16 __attribute__((vector_size(16)));
#define TURN(n) { 0, 1 % n, 2 % n, 3 % n, 4 % n, 5 % n, 6 % n, 7 % n, 8 % n, 9 % n, 10 % n, 11 % n, 12 % n, 13 % n, 14 % n, 15 % n }
static const v16 turn[16] = { TURN(1), TURN(1), TURN(2), TURN(3), TURN(4), TURN(5), TURN(6), TURN(7),
                              TURN(8), TURN(9), TURN(10), TURN(11), TURN(12), TURN(13), TURN(14), TURN(15) };
static const uint8_t step[16] = { 16, 16, 16, 15, 16, 15, 12, 14, 16, 9, 10, 11, 12, 13, 14, 15 };

static inline uint8_t *again(uint8_t *o, size_t back, size_t len)
{
	const uint8_t *s = o - back;
	uint8_t *e = o + len;
	v16 v;
	if (back >= 16) {
		do { memcpy(&v, s, 16); memcpy(o, &v, 16); s += 16; o += 16; } while (o < e);
	} else {
		memcpy(&v, s, 16);
		v = __builtin_shuffle(v, turn[back]);
		do { memcpy(o, &v, 16); o += step[back]; } while (o < e);
	}
	return e;
}

#define ROOM (3 + 258 + 16)          /* what one round of the loop below can write */

/* The symbols of a block while there is plenty left to read and room to write, so that nothing has to be checked in between.
   0: there is not (any more), 1: the block has ended, -1: it is damaged. */
static int hurry(struct in *b, const struct huff *lit, const struct huff *dist, uint8_t *out, size_t *op, size_t outmax)
{
	const uint8_t *p = b->p;
	const uint32_t *lt = lit->t, *dt = dist->t;
	uint8_t *o = out + *op;
	uint64_t buf = b->buf;
	int cnt = b->cnt, n, r = 0;
	/* fill it up to at least 56 bits: whole bytes, and the bits of the next one too, which will be the same again */
#define FILL (buf |= load64(p) << cnt, p += (63 - cnt) >> 3, cnt |= 56)
#define DROP(k) (buf >>= (k), cnt -= (int)(k))
	while (b->e - p >= 16 && outmax - (size_t)(o - out) >= ROOM) {
		FILL;
		uint32_t e = lt[buf & ((1 << LBITS) - 1)];
		for (int k = 0; k < 3 && e & BYTE; k++) {        /* (three of at most 11 bits leave enough for a long code) */
			*o++ = (uint8_t)(e >> 16);
			DROP(e & 15);
			e = lt[buf & ((1 << LBITS) - 1)];
		}
		if (e & BYTE) continue;
		n = (int)(e & 15);
		if (!e) e = longer(buf, lit, &n);
		DROP(n);
		if (e & BYTE) { *o++ = (uint8_t)(e >> 16); continue; }
		if (!(e & COPY)) { r = e & STOP ? 1 : -1; break; }
		FILL;
		size_t len = (e >> 16) + (buf & ((1u << (e >> 4 & 15)) - 1));
		DROP(e >> 4 & 15);
		e = dt[buf & ((1 << DBITS) - 1)];
		n = (int)(e & 15);
		if (!e) e = longer(buf, dist, &n);
		DROP(n);
		size_t back = (e >> 16) + (buf & ((1u << (e >> 4 & 15)) - 1));
		DROP(e >> 4 & 15);
		if (!(e & COPY) || back > (size_t)(o - out)) { r = -1; break; }
		o = again(o, back, len);
	}
#undef FILL
#undef DROP
	b->p = p;
	b->buf = buf & (((uint64_t)1 << cnt) - 1);
	b->cnt = cnt;
	*op = (size_t)(o - out);
	return r;
}

long vk_inflate(const void *in, size_t n, void *out, size_t outmax, int zlib)
{
	struct in b = { in, (const uint8_t *)in + n, 0, 0, 0 };
	uint32_t lt[1 << LBITS], dt[1 << DBITS];
	struct huff lit = { .t = lt, .bits = LBITS }, dist = { .t = dt, .bits = DBITS };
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
			build(&lit, LITERALS, lens, 288);
			build(&dist, DISTANCES, lens + 288, 30);
		} else if (type == 2) {
			unsigned nl = take(&b, 5) + 257, nd = take(&b, 5) + 1, nc = take(&b, 4) + 4;
			uint8_t cl[19] = { 0 };
			if (nl > 286 || nd > 30) return -1;
			for (unsigned i = 0; i < nc; i++) cl[cl_order[i]] = (uint8_t)take(&b, 3);
			if (build(&dist, LENGTHS, cl, 19)) return -1;     /* `dist` holds the code-length code for a moment */
			for (unsigned i = 0; i < nl + nd;) {
				uint32_t e = decode(&b, &dist);
				unsigned s = e >> 16;
				if (e & WRONG || b.over > 8) return -1;
				if (s < 16) { lens[i++] = (uint8_t)s; continue; }
				unsigned rep, v = 0;
				if (s == 16) { if (!i) return -1; v = lens[i - 1]; rep = 3 + take(&b, 2); }
				else if (s == 17) rep = 3 + take(&b, 3);
				else rep = 11 + take(&b, 7);
				if (i + rep > nl + nd) return -1;
				while (rep--) lens[i++] = (uint8_t)v;
			}
			if (!lens[256] || build(&lit, LITERALS, lens, (int)nl) || build(&dist, DISTANCES, lens + nl, (int)nd)) return -1;
		} else return -1;
		for (;;) {
			int r = hurry(&b, &lit, &dist, o, &op, outmax);
			if (r) { if (r < 0) return -1; break; }
			uint32_t e = decode(&b, &lit);               /* near the end of either side: one symbol, with every check */
			if (e & WRONG || b.over > 8) return -1;
			if (e & BYTE) {
				if (op >= outmax) return -1;
				o[op++] = (uint8_t)(e >> 16);
				continue;
			}
			if (e & STOP) break;
			size_t len = (e >> 16) + take(&b, (int)(e >> 4 & 15));
			e = decode(&b, &dist);
			if (e & WRONG) return -1;
			size_t back = (e >> 16) + take(&b, (int)(e >> 4 & 15));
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

static int room(struct out *o, size_t more)          /* for MORE bytes, and the eight that put() writes at a time */
{
	if (o->cap - o->n >= more + 8) return 1;
	size_t cap = o->cap * 2 > o->n + more + 8 ? o->cap * 2 : o->n + more + 8;
	uint8_t *p = o->failed ? NULL : realloc(o->p, cap);
	if (!p) { o->failed = 1; return 0; }
	o->p = p;
	o->cap = cap;
	return 1;
}

static inline void put(struct out *o, uint64_t bits, int n)     /* up to 56 bits; there is room for them */
{
	o->buf |= bits << o->cnt;
	o->cnt += n;
	memcpy(o->p + o->n, &o->buf, 8);                 /* (the lowest byte first: x86) */
	o->n += (size_t)(o->cnt >> 3);
	o->buf >>= o->cnt & 56;
	o->cnt &= 7;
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
	size_t most = 6 * ns > rawn || rawn > 65535 ? 6 * ns : rawn;      /* (a match takes 48 bits at most, the tables under 700 bytes) */
	if (!room(o, most + 700)) return;
	uint64_t stored = rawn <= 65535 ? (uint64_t)((o->cnt + 3 + 7) / 8 * 8 - o->cnt) + 32 + 8 * (uint64_t)rawn : UINT64_MAX;
	put(o, (uint32_t)last, 1);
	if (stored <= dyn && stored <= fix) {
		put(o, 0, 2);
		align(o);
		put(o, (uint32_t)rawn, 16);
		put(o, (uint32_t)~rawn & 0xFFFF, 16);
		memcpy(o->p + o->n, raw, rawn);
		o->n += rawn;
		return;
	}
	uint16_t lc[288], dc[30], cc[19];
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
	if (fix <= dyn) {                                /* the fixed code also counts the two unused symbols 286 and 287 */
		uint8_t fl[288];
		for (int i = 0; i < 288; i++) fl[i] = fixed_len(i);
		codes(fl, 288, lc);
	} else codes(ll, 286, lc);
	codes(dl, 30, dc);
	for (size_t i = 0; i < ns; i++) {
		if (!s[i].d) { put(o, lc[s[i].a], ll[s[i].a]); continue; }
		int c = lcode(s[i].a), d = dcode(s[i].d), n = ll[257 + c];
		uint64_t v = lc[257 + c] | (uint64_t)(s[i].a - lbase[c]) << n;
		n += lext[c];
		v |= (uint64_t)dc[d] << n;
		n += dl[d];
		put(o, v | (uint64_t)(s[i].d - dbase[d]) << n, n + dext[d]);
	}
	put(o, lc[256], ll[256]);
}

#define HASH(p) ((((unsigned)(p)[0] << 10) ^ ((unsigned)(p)[1] << 5) ^ (p)[2]) & 0x7FFF)

static inline uint32_t load32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }

static inline unsigned alike(const uint8_t *a, const uint8_t *b, unsigned max)      /* how many bytes are the same */
{
	unsigned l = 0;
	for (; l + 8 <= max; l += 8) {
		uint64_t x = load64(a + l) ^ load64(b + l);
		if (x) return l + ((unsigned)__builtin_ctzll(x) >> 3);
	}
	while (l < max && a[l] == b[l]) l++;
	return l;
}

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
		const uint8_t *b = src + pos;
		unsigned best = 2, back = 0;                     /* a match has three bytes at least */
		if (n - pos >= 3) {                              /* the longest match among the last 32 with the same 3 bytes */
			uint32_t three = b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16;
			unsigned maxl = n - pos < 258 ? (unsigned)(n - pos) : 258;
			int32_t cand = head[HASH(b)];
			for (int chain = 32; cand >= 0 && pos - (size_t)cand <= 32768 && chain--; cand = prev[cand & 32767]) {
				const uint8_t *a = src + cand;           /* it has to be right where the best one so far ended */
				if (best == 2 ? (load32(a) & 0xFFFFFF) != three : load32(a + best - 3) != load32(b + best - 3)) continue;
				unsigned l = alike(a, b, maxl);
				if (l > best) { best = l; back = (unsigned)(pos - (size_t)cand); if (l == maxl) break; }
			}
		}
		unsigned take_n = best >= 3 && !(best == 3 && back > 4096) ? best : 1;
		syms[ns++] = take_n > 1 ? (struct sym){ (uint16_t)best, (uint16_t)back } : (struct sym){ src[pos], 0 };
		for (size_t e = pos + take_n; pos < e; pos++)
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
	if (!room(&o, 8)) goto fail;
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
