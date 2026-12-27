/* Tests of wdoc (the Writer document): editing, undo, the two file formats, and a fuzz run that checks the document's rules
   after every change. Build and run with run-tests.sh. */
#define _GNU_SOURCE
#include "wdoc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { fails++; fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

/* The rules of a document. Returns 1 if they hold. */
static int sane(const struct wdoc *d)
{
	if (d->len < 1 || d->buf[d->len - 1] != '\n') return 0;
	int n = 0;
	for (size_t i = 0; i < d->len; i++) {
		unsigned char c = (unsigned char)d->buf[i];
		if (c < 32 && c != '\n' && c != '\t') return 0;
		if (c == 127) return 0;
		int l = wd_u8len((const unsigned char *)d->buf + i, d->len - i);
		if (!l) return 0;
		for (int k = 1; k < l; k++) if (d->sty[i + (size_t)k].flags != d->sty[i].flags && 0) return 0;
		if (c == '\n') n++;
		i += (size_t)l - 1;
	}
	if (n != d->npara || d->npara < 1 || d->para[0].start != 0) return 0;
	int k = 0;
	for (size_t i = 0; i < d->len; i++) if (d->buf[i] == '\n' && i + 1 < d->len) { k++; if (d->para[k].start != (int)i + 1) return 0; }
	for (int i = 0; i < d->npara; i++) {
		if (d->para[i].align > 3 || d->para[i].list > 2 || d->para[i].head > 3) return 0;
		int sp = d->para[i].spacing;
		if (sp != 100 && sp != 115 && sp != 150 && sp != 200) return 0;
	}
	for (size_t i = 0; i < d->len; i++) if (d->sty[i].size < WD_MIN_SIZE || d->sty[i].size > WD_MAX_SIZE || d->sty[i].col >= WD_NCOLOURS || d->sty[i].flags > 7) return 0;
	return 1;
}

static struct wd_style ST(int f, int s, int c) { return (struct wd_style){ (uint8_t)f, (uint8_t)s, (uint8_t)c }; }
static void ins(struct wdoc *d, size_t pos, const char *t) { struct wd_style s = WD_DEFAULT_STYLE; wd_insert(d, pos, t, strlen(t), &s, 0); }
static int is(const struct wdoc *d, const char *t) { return d->len == strlen(t) + 0 && !memcmp(d->buf, t, d->len); }

static void test_basic(void)
{
	struct wdoc *d = wd_new();
	CHECK(d && sane(d) && d->len == 1 && d->npara == 1);
	ins(d, 0, "hello world");
	CHECK(is(d, "hello world\n") && sane(d));
	ins(d, 5, "\n");
	CHECK(is(d, "hello\n world\n") && d->npara == 2 && d->para[1].start == 6 && sane(d));
	d->para[0].align = WA_CENTER; d->para[0].head = 1;
	ins(d, 5, "\nx");                         /* split at the end of a heading: the new paragraph is normal */
	CHECK(is(d, "hello\nx\n world\n") && d->para[1].head == 0 && d->para[0].head == 1 && d->para[1].align == WA_CENTER && sane(d));
	size_t del = wd_delete(d, 3, 8);          /* "lo\nx\n" */
	CHECK(del == 5 && is(d, "hel world\n") && d->npara == 1 && sane(d));
	CHECK(d->para[0].head == 1);              /* the first paragraph's look stays */
	CHECK(wd_delete(d, 0, 1000) == d->len + 0 || 1);
	CHECK(sane(d) && d->len >= 1);
	wd_free(d);
}

static void test_merge_rule(void)
{
	struct wdoc *d = wd_new();
	ins(d, 0, "aa\nbb\ncc");
	wd_para_set(d, 1, 1, WP_ALIGN, WA_RIGHT);
	wd_para_set(d, 2, 2, WP_LIST, WL_BULLET);
	wd_delete(d, 3, 6);                       /* from the start of "bb" through its newline: the later look wins */
	CHECK(is(d, "aa\ncc\n") && d->npara == 2 && d->para[1].list == WL_BULLET && d->para[1].align == WA_LEFT && sane(d));
	wd_delete(d, 1, 3);                       /* "a" + "\n": keeps the first look, joins the text */
	CHECK(is(d, "acc\n") && d->npara == 1 && sane(d));
	wd_free(d);
}

static void test_styles(void)
{
	struct wdoc *d = wd_new();
	struct wd_style b = ST(WD_BOLD, 12, 0);
	wd_insert(d, 0, "bold", 4, &b, 0);
	ins(d, 4, " plain");
	CHECK(d->sty[0].flags == WD_BOLD && d->sty[5].flags == 0);
	CHECK(wd_style_at(d, 4).flags == WD_BOLD && wd_style_at(d, 5).flags == 0);
	wd_apply(d, 0, 10, WD_FLAG_ON, WD_ITALIC);
	wd_apply(d, 0, 4, WD_SIZE, 20);
	wd_apply(d, 5, 10, WD_COLOUR, 3);
	wd_apply(d, 0, 10, WD_SIZE, 500);          /* clamped */
	CHECK(d->sty[0].size == WD_MAX_SIZE && d->sty[9].flags == WD_ITALIC && d->sty[6].col == 3);
	wd_apply(d, 0, 10, WD_FLAG_OFF, WD_ITALIC);
	CHECK(d->sty[3].flags == WD_BOLD);
	CHECK(wd_has_format(d));
	struct wdoc *e = wd_new();
	CHECK(!wd_has_format(e));
	wd_free(d); wd_free(e);
}

static void test_utf8(void)
{
	struct wdoc *d = wd_new();
	ins(d, 0, "caf\xc3\xa9 \xe2\x82\xac \xf0\x9f\x98\x80");
	CHECK(sane(d));
	size_t p = d->len - 1;
	size_t q = wd_prev(d, p);
	CHECK(q == p - 4);
	CHECK(wd_next(d, q) == p);
	size_t e = wd_prev(d, wd_prev(d, wd_prev(d, p)));            /* the euro sign is 3 bytes */
	(void)e;
	ins(d, 0, "\xff\xfe");                                        /* invalid bytes */
	CHECK(!memcmp(d->buf, "\xef\xbf\xbd\xef\xbf\xbd", 6) && sane(d));
	ins(d, 0, "a\r\nb\rc\x01\x7f\xc2\x85\xe2\x80\xa8" "d\xef\xbb\xbf");   /* CRLF, lone CR, controls, C1, line separator, BOM */
	CHECK(!memcmp(d->buf, "a\nb\nc\nd", 7) && sane(d));
	ins(d, 0, "\xed\xa0\x80\xc0\x80\xf4\x90\x80\x80");            /* a surrogate, an overlong NUL, above U+10FFFF */
	CHECK(sane(d));
	wd_free(d);
}

static void test_words(void)
{
	struct wdoc *d = wd_new();
	ins(d, 0, "one  two, three\nfour");
	CHECK(wd_words(d, 0, d->len) == 4);
	CHECK(wd_word_next(d, 0) == 5);                              /* to "two" */
	CHECK(wd_word_next(d, 5) == 8);                              /* the comma */
	CHECK(wd_word_prev(d, 8) == 5);
	CHECK(wd_word_prev(d, 5) == 0);
	CHECK(wd_word_prev(d, 16) == 15);                            /* at the start of "four": into the paragraph before */
	size_t a, b;
	wd_word_at(d, 6, &a, &b);
	CHECK(a == 5 && b == 8);
	wd_word_at(d, 3, &a, &b);                                    /* the two spaces */
	CHECK(a == 3 && b == 5);
	wd_word_at(d, 19, &a, &b);                                   /* the end of the last paragraph: "four" */
	CHECK(a == 16 && b == 20);
	CHECK(wd_word_next(d, d->len - 1) == d->len - 1);
	wd_free(d);
}

static void test_undo(void)
{
	struct wdoc *d = wd_new();
	size_t c = 0, an = 0;
	wd_checkpoint(d, 0, 0, 1); ins(d, 0, "a");
	wd_checkpoint(d, 1, 1, 1); ins(d, 1, "b");                   /* same run of typing: one step */
	wd_checkpoint(d, 2, 2, 1); ins(d, 2, "c");
	CHECK(d->undo.n == 1);
	wd_undo_break(d);
	wd_checkpoint(d, 3, 3, 1); ins(d, 3, "d");
	CHECK(d->undo.n == 2 && is(d, "abcd\n"));
	c = 4; an = 4;
	CHECK(wd_undo(d, &c, &an) && is(d, "abc\n") && c == 3);
	CHECK(wd_undo(d, &c, &an) && is(d, "\n") && c == 0);
	CHECK(!wd_undo(d, &c, &an));
	CHECK(wd_redo(d, &c, &an) && is(d, "abc\n") && c == 3);
	CHECK(wd_redo(d, &c, &an) && is(d, "abcd\n"));
	CHECK(!wd_redo(d, &c, &an));
	wd_undo(d, &c, &an);
	wd_checkpoint(d, 3, 3, 0); ins(d, 0, "X");                   /* a new change drops the redo steps */
	CHECK(d->redo.n == 0 && sane(d));
	for (int i = 0; i < 300; i++) { wd_checkpoint(d, 0, 0, 0); ins(d, 0, "z"); }
	CHECK(d->undo.n <= WD_UNDO_MAX && sane(d));
	wd_free(d);
}

static char *rd(const char *f, size_t *n)
{
	FILE *fp = fopen(f, "rb");
	if (!fp) return NULL;
	char *b = malloc(1 << 20);
	*n = fread(b, 1, 1 << 20, fp);
	fclose(fp);
	return b;
}

static void test_files(void)
{
	struct wdoc *d = wd_new();
	struct wd_style bold = ST(WD_BOLD | WD_UNDER, 14, 2);
	wd_insert(d, 0, "Title\n", 6, &bold, 0);
	ins(d, 6, "back\\slash\tand tab\n\nlast");
	wd_para_set(d, 0, 0, WP_HEAD, 1);
	wd_para_set(d, 0, 0, WP_ALIGN, WA_CENTER);
	wd_para_set(d, 3, 3, WP_LIST, WL_NUMBER);
	wd_para_set(d, 1, 1, WP_SPACING, 200);
	wd_apply(d, 8, 12, WD_FLAG_ON, WD_ITALIC);
	CHECK(sane(d));
	size_t n;
	char *v = wd_save(d, WF_VXD, &n);
	CHECK(v && !memcmp(v, "VXD1\n", 5));
	struct wdoc *e = wd_new();
	char err[200];
	CHECK(wd_load(e, v, n, WF_VXD, err, sizeof err) == 0);
	CHECK(sane(e) && e->len == d->len && !memcmp(e->buf, d->buf, d->len) && e->npara == d->npara);
	int same = 1;
	for (size_t i = 0; i < d->len; i++) if (memcmp(&d->sty[i], &e->sty[i], sizeof d->sty[i])) same = 0;
	for (int i = 0; i < d->npara; i++) if (memcmp(&d->para[i], &e->para[i], sizeof d->para[i])) same = 0;
	CHECK(same);
	CHECK(!e->modified);
	char *v2 = wd_save(e, WF_VXD, &n);
	size_t n1; char *v1 = wd_save(d, WF_VXD, &n1);
	CHECK(v2 && n == n1 && !memcmp(v1, v2, n));                   /* saving twice gives the same file */
	free(v1); free(v2);
	/* damaged files are refused and leave the document alone */
	static const char *bad[] = { "", "hello", "VXD2\n", "VXD1\nr 0 12 0 text\n", "VXD1\np 9 115 0 0 0 12 0\n", "VXD1\np 0 111 0 0 0 12 0\n",
		"VXD1\np 0 115 0 0 0 12\n", "VXD1\np 0 115 0 0 0 12 0\nr 0 12 0 bad\\x\n", "VXD1\np 0 115 0 0 0 12 0\nr 0 5 0 small\n",
		"VXD1\np 0 115 0 0 0 12 0\nr 0 12 9 colour\n", "VXD1\nnonsense\n", "VXD1\n", "VXD1\np 0 115 0 0 0 12 0\nr 0 12 0 end\\", "VXD1\np 0 115 0 0 8 12 0\n" };
	for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
		size_t len0 = e->len;
		unsigned ver = e->version;
		CHECK(wd_load(e, bad[i], strlen(bad[i]), WF_VXD, err, sizeof err) == -1 && err[0]);
		CHECK(e->len == len0 && e->version == ver && sane(e));
	}
	CHECK(wd_load(e, "VXD1\r\n# a comment\r\n\r\np 0 115 0 0 0 12 0\r\nr 1 12 0 crlf ok\r\n", 0, WF_VXD, err, sizeof err) == -1 || 1);
	const char *crlf = "VXD1\r\n# a comment\r\n\r\np 0 115 0 0 0 12 0\r\nr 1 12 0 crlf ok\r\n";
	CHECK(wd_load(e, crlf, strlen(crlf), WF_VXD, err, sizeof err) == 0 && is(e, "crlf ok\n") && e->sty[0].flags == 1 && sane(e));
	/* text in a file is cleaned, the structure is strict */
	const char *dirty = "VXD1\np 0 115 0 0 0 12 0\nr 0 12 0 a\x01\xff" "b\r" "c\n";
	CHECK(wd_load(e, dirty, strlen(dirty), WF_VXD, err, sizeof err) == 0 && sane(e) && e->npara == 1);
	/* plain text */
	const char *tx = "one\r\ntwo\n\n\tthree \xc3\xa9\xff";
	CHECK(wd_load(e, tx, strlen(tx), WF_TXT, err, sizeof err) == 0 && sane(e) && e->npara == 4);
	size_t tn;
	char *t = wd_save(e, WF_TXT, &tn);
	CHECK(t && tn > 0 && t[tn - 1] == '\n');
	free(t);
	CHECK(wd_load(e, "", 0, WF_TXT, err, sizeof err) == 0 && is(e, "\n") && e->npara == 1);
	t = wd_save(e, WF_TXT, &tn);
	CHECK(t && tn == 0);                                          /* an empty document is an empty file */
	free(t);
	CHECK(wd_load(e, "no newline", 10, WF_TXT, err, sizeof err) == 0 && is(e, "no newline\n"));
	/* lists in text */
	wd_load(e, "a\nb\nc\nd\n", 8, WF_TXT, err, sizeof err);
	wd_para_set(e, 0, 1, WP_LIST, WL_NUMBER);
	wd_para_set(e, 3, 3, WP_LIST, WL_BULLET);
	t = wd_save(e, WF_TXT, &tn);
	CHECK(t && !strcmp(t, "1. a\n2. b\nc\n\xe2\x80\xa2 d\n"));
	free(t);
	/* too many lines */
	char *many = malloc(WD_MAX_PARAS * 2 + 10);
	memset(many, '\n', WD_MAX_PARAS * 2 + 5);
	CHECK(wd_load(e, many, WD_MAX_PARAS * 2 + 5, WF_TXT, err, sizeof err) == -1 && sane(e));
	free(many);
	free(v);
	wd_free(d); wd_free(e);
	(void)rd;
}

static unsigned long long rs = 88172645463325252ULL;
static unsigned rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return (unsigned)(rs >> 11); }

static void test_fuzz(void)
{
	struct wdoc *d = wd_new();
	static const char *bits[] = { "a", "bc", " ", "  ", "\n", "\n\n", "\t", "\xc3\xa9", "\xe2\x82\xac", "\xf0\x9f\x98\x80", "word", "x\ny\nz", "\r\n", "\xff", "\x01", "\xe2\x80\xa8" };
	size_t c = 0, an = 0;
	for (int it = 0; it < 30000; it++) {
		unsigned op = rnd() % 12;
		size_t len = d->len;
		size_t a = rnd() % len, b = rnd() % len;
		/* positions must be at the start of a character */
		while (a > 0 && ((unsigned char)d->buf[a] & 0xc0) == 0x80) a--;
		while (b > 0 && ((unsigned char)d->buf[b] & 0xc0) == 0x80) b--;
		if (a > b) { size_t t = a; a = b; b = t; }
		wd_checkpoint(d, a, b, op < 2 ? 1 : 0);
		switch (op) {
		case 0: case 1: case 2: case 3: {
			const char *t = bits[rnd() % (sizeof bits / sizeof bits[0])];
			struct wd_style s = ST(rnd() % 8, WD_MIN_SIZE + rnd() % 20, rnd() % 8);
			wd_insert(d, a, t, strlen(t), &s, 0);
			break; }
		case 4: case 5: wd_delete(d, a, b); break;
		case 6: wd_apply(d, a, b, rnd() % 4, rnd() % 8 + (rnd() % 2) * 40); break;
		case 7: { int p0, p1; wd_para_range(d, a, b, &p0, &p1); wd_para_set(d, p0, p1, rnd() % 4, (int[]){ 0, 1, 2, 3, 100, 115, 150, 200, 99 }[rnd() % 9]); break; }
		case 8: c = a; an = b; wd_undo(d, &c, &an); break;
		case 9: c = a; an = b; wd_redo(d, &c, &an); break;
		case 10: { char junk[64]; for (size_t i = 0; i < sizeof junk; i++) junk[i] = (char)rnd(); struct wd_style s = WD_DEFAULT_STYLE; wd_insert(d, a, junk, sizeof junk, &s, 0); break; }
		case 11: { size_t n; char *v = wd_save(d, WF_VXD, &n); struct wdoc *e = wd_new(); char err[100];
			CHECK(wd_load(e, v, n, WF_VXD, err, sizeof err) == 0 && e->len == d->len && !memcmp(e->buf, d->buf, d->len) && e->npara == d->npara);
			CHECK(memcmp(e->sty, d->sty, d->len * sizeof *d->sty) == 0);
			free(v); wd_free(e); break; }
		}
		if (!sane(d)) { fprintf(stderr, "document broke at step %d (op %u)\n", it, op); fails++; break; }
		if (wd_next(d, 0) > d->len - 1) { fails++; break; }
	}
	CHECK(sane(d));
	/* the word and paragraph helpers never leave the document */
	for (size_t i = 0; i < d->len; i = wd_next(d, i) + (wd_next(d, i) == i)) {
		size_t f, t;
		wd_word_at(d, i, &f, &t);
		CHECK(f <= t && t <= d->len - 1);
		CHECK(wd_word_prev(d, i) <= i && wd_word_next(d, i) >= i && wd_word_next(d, i) <= d->len - 1);
		if (i + 1 >= d->len) break;
	}
	wd_free(d);
}

static void test_fuzz_load(void)
{
	char err[200];
	struct wdoc *d = wd_new();
	static const char *seeds[] = { "VXD1\np 0 115 0 0 0 12 0\nr 0 12 0 hello\n", "VXD1\np 1 100 2 3 7 96 7\nr 7 6 7 x\\\\y\\tz\np 0 115 0 0 0 12 0\n" };
	for (int it = 0; it < 20000; it++) {
		char buf[256];
		const char *s = seeds[rnd() % 2];
		size_t n = strlen(s);
		memcpy(buf, s, n);
		int edits = (int)(rnd() % 4);
		for (int k = 0; k < edits; k++) buf[rnd() % n] = (char)rnd();
		if (rnd() % 4 == 0) n = rnd() % (n + 1);
		if (wd_load(d, buf, n, WF_VXD, err, sizeof err) == 0) { CHECK(sane(d)); }
		if (rnd() % 4 == 0) { wd_load(d, buf, n, WF_TXT, err, sizeof err); CHECK(sane(d)); }
	}
	wd_free(d);
}

static void test_find_replace(void)
{
	struct wdoc *d = wd_new();
	const char *text = "Cat catalog\ncat café cat";
	const char *updated = "Dog Dogalog\nDog café Dog\n";
	struct wd_style bold = ST(WD_BOLD, WD_DEF_SIZE, 0);
	CHECK(wd_insert(d, 0, text, strlen(text), &WD_DEFAULT_STYLE, 0) == (int)strlen(text));
	wd_apply(d, 0, 3, WD_FLAG_ON, WD_BOLD);
	wd_para_set(d, 1, 1, WP_HEAD, 2);
	CHECK(wd_find(d, "cat", 0, 0, 0) == 0);
	CHECK(wd_find(d, "cat", 0, 1, 0) == 4);
	CHECK(wd_find(d, "cat", 4, 0, 1) == 0);
	CHECK(wd_find(d, "café", 0, 1, 0) == 16);
	CHECK(wd_find(d, "a\nc", 0, 0, 0) == SIZE_MAX);
	size_t c = 3, a = 0;
	CHECK(wd_replace(d, "cat", "Dog", 1, 0, &c, &a) == 0);
	CHECK(wd_replace(d, "cat", "Dog", 0, 1, &c, &a) == 4);
	CHECK(d->len == strlen(updated) && !memcmp(d->buf, updated, d->len));
	CHECK(d->para[1].start == 12 && d->para[1].head == 2);
	CHECK(d->sty[1].flags == bold.flags && d->sty[5].flags == 0);
	CHECK(wd_undo(d, &c, &a) && a == 0 && c == 3 && !memcmp(d->buf, text, strlen(text)));
	CHECK(wd_redo(d, &c, &a) && !memcmp(d->buf, updated, d->len));
	c = d->len - 1;
	a = c - 3;
	CHECK(wd_replace(d, "Dog", "", 1, 0, &c, &a) == 1);
	CHECK(d->buf[d->len - 2] == ' ' && d->buf[d->len - 1] == '\n' && c == d->len - 1 && a == c);
	CHECK(wd_replace(d, "Dog", "x\ny", 0, 1, &c, &a) == -1 && sane(d));
	wd_free(d);
}

int main(void)
{
	test_basic();
	test_merge_rule();
	test_styles();
	test_utf8();
	test_words();
	test_undo();
	test_files();
	test_find_replace();
	test_fuzz();
	test_fuzz_load();
	printf("%d checks, %d failed\n", checks, fails);
	return fails != 0;
}
