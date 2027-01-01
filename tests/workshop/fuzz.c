/* Broken input for what Workshop reads: the lines of Claude Code (workshop_json.c) and the texts it lays out (workshop_text.c).
 *   fuzz SECONDS [SEED]      built and run by fuzz.sh with the memory checker */
#include "workshop_json.h"
#include "workshop_text.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static unsigned long long seed;
static unsigned rnd(unsigned n) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return (unsigned)(seed % n); }

static const char *const json[] = {
	"{\"type\":\"assistant\",\"message\":{\"role\":\"assistant\",\"content\":[{\"type\":\"text\",\"text\":\"a\\u00e9\\ud83d\\ude00\\n\"},{\"type\":\"tool_use\",\"input\":{\"command\":\"ls -l\"}}]},\"n\":[1,-2.5e3,true,false,null]}",
	"{\"type\":\"rate_limit_event\",\"rate_limit_info\":{\"status\":\"allowed\",\"resetsAt\":1798788000,\"unifiedWindows\":{\"five_hour\":{\"utilization\":0.16}}}}",
	"[[[[[[]]]]],{},{\"a\":{\"b\":{\"c\":[]}}},\"\\\\\\\"\\/\\b\\f\\r\\t\"]" };
static const char *const text[] = {
	"# Head\n\nSome **bold *both* text** and `code`, [a link](https://example.org/x) \\* star.\n\n1. one\n2. two\n   - in\n     - deeper\n\n```c\nint a;\tb\n```\n\n| A | B |\n|---|:-:|\n| 1 | `a|b` |\n| long words in here to make it wide | x |\n\n> quote\n\n---\nend \xc3\xa9\xf0\x9f\x98\x80\n",
	"a_b_c __x__ _y_ ***z*** `` a ` b `` [x](y) [](z) [no](\n* * *\n- \n1) x\n######## y\n~~~\nopen",
	"||||\n|-|\n|a|b|c|d|e|f|g|h|i|j|k|l|m|n|o|\n    four\n\t\ttabs\n>\n> \n```\n\n\n" };

static char *mutate(const char *s, size_t *n)
{
	size_t l = strlen(s), room = l * 2 + 4200;
	char *b = malloc(room + 1);
	memcpy(b, s, l + 1);
	for (int k = (int)rnd(9); k > 0; k--) {
		size_t at = l ? rnd((unsigned)l) : 0, c = rnd(40);
		switch (rnd(6)) {
		case 0: if (l) b[at] = (char)rnd(256); break;
		case 1: if (l) b[at] = "\"\\{}[]`*_|#->\n: "[rnd(16)]; break;
		case 2: if (at + c < l) { memmove(b + at, b + at + c, l - at - c); l -= c; } break;
		case 3: if (at + c < l && l + c < room) { memmove(b + at + c, b + at, l - at); l += c; } break;
		case 4: l = at; break;
		case 5: { int m = (int)rnd(2000); char ch = "[{`*|>\" #"[rnd(9)]; if (l + (size_t)m < room) { memset(b + l, ch, (size_t)m); l += (size_t)m; } } break;
		}
	}
	b[l] = 0;
	*n = l;
	char *t = malloc(l + 1);                                     /* (exactly as long as it is, so that one step too far is seen) */
	memcpy(t, b, l + 1);
	free(b);
	return t;
}

int main(int argc, char **argv)
{
	time_t end = time(NULL) + (argc > 1 ? atoi(argv[1]) : 10);
	seed = argc > 2 ? strtoull(argv[2], NULL, 10) : 88172645463325252ull;
	struct vk_font *f = vk_font_open("/usr/share/fonts/inter");
	if (!f) { printf("no font\n"); return 2; }
	long nj = 0, nt = 0, good = 0;
	uint32_t *pix = calloc(700 * 500, 4);
	struct vk_canvas c = { 700, 500, pix };
	struct wedit e = { 0 };
	while (time(NULL) < end) {
		for (int k = 0; k < 300; k++) {
			size_t n;
			char *s = mutate(json[rnd(3)], &n);
			struct wj *j = wj_parse(s, n);
			if (j) {
				struct wbuf b = { 0 };
				good++;
				wb_f(&b, "%j", j);
				struct wj *again = b.bad ? NULL : wj_parse(b.p, b.n);       /* what it writes it can read */
				if (!b.bad && !again) { printf("cannot read back: %.300s\n", b.p); return 1; }
				wj_free(again); wj_free(j); wb_free(&b);
			}
			free(s);
			nj++;
		}
		for (int k = 0; k < 4; k++) {
			size_t n;
			char *s = mutate(text[rnd(3)], &n);
			struct wtext t = { 0 };
			int w = 40 + (int)rnd(640), sc = 1 + (int)rnd(3), marks = (int)rnd(3);
			wt_lay(&t, f, s, marks, 15 * sc, w, sc);
			if (!marks && strcmp(t.s, s)) { printf("a plain text was changed\n"); return 1; }
			int a = wt_at(&t, f, (int)rnd(700) - 20, (int)rnd(600) - 20), b = wt_at(&t, f, (int)rnd(700), (int)rnd(600)), x, y, h;
			if (a < 0 || a > t.n || b < 0 || b > t.n) { printf("a place outside the text\n"); return 1; }
			wt_where(&t, f, a, &x, &y, &h);
			wt_word(&t, b, &x, &y);
			wt_draw(&t, &c, f, (int)rnd(40) - 20, (int)rnd(200) - 150, 0xffffffff, a < b ? a : b, a < b ? b : a);
			wt_free(&t);
			free(s);
			nt++;
		}
		static const unsigned keys[] = { 105, 106, 103, 108, 102, 107, 14, 111, 30, 46, 45, 44, 21, 28, 0, 0, 0 };
		for (int k = 0; k < 30; k++) {                               /* the box: any keys in any order */
			char *copied, *s = NULL;
			size_t n;
			if (!rnd(3)) we_lay(&e, f, 0, 15, 300, 1);           /* (a picture; several keys may come before the next) */
			if (rnd(20)) we_key(&e, f, keys[rnd(17)], rnd(3) ? "abc \xe9"[rnd(5)] & 255 : 0x1f600, (int)rnd(8), &copied);
			else { copied = NULL; we_put(&e, s = mutate(text[rnd(3)], &n)); }
			free(copied); free(s);
			if (e.at < 0 || e.at > e.n || e.from < 0 || e.from > e.n || (e.s && (int)strlen(e.s) != e.n)) { printf("the box is broken: %d %d of %d\n", e.at, e.from, e.n); return 1; }
			if (e.n > 20000) we_set(&e, "");
		}
	}
	we_free(&e);
	free(pix);
	vk_font_close(f);
	printf("%ld messages (%ld readable), %ld texts: nothing wrong\n", nj, good, nt);
	return 0;
}
