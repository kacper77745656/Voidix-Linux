/* (2026-11-14) term_resize, for the Terminal app: text kept at the top left, the cursor's line kept in view when the screen gets
   lower (the lines above go to the scroll-back), the scroll-back kept across a width change, sizes up and down, the other
   screen (nano, top) kept, typing still works after. Build: cc -fsanitize=address,undefined -I core/vterm -o t resize-test.c core/vterm/term.c */
#include "term.h"
#include <stdio.h>
#include <string.h>

static int fails;
static void line(struct term *t, int y, char *out, size_t n)
{
	const struct cell *r = term_row(t, y);
	size_t k = 0;
	for (int x = 0; x < t->cols && k + 1 < n; x++) out[k++] = r[x].ch ? (char)r[x].ch : ' ';
	while (k && out[k - 1] == ' ') k--;
	out[k] = 0;
}
static void expect(struct term *t, int y, const char *want, const char *what)
{
	char b[512];
	line(t, y, b, sizeof b);
	if (strcmp(b, want)) { printf("FAIL %s: row %d is [%s], wanted [%s]\n", what, y, b, want); fails++; }
	else printf("ok   %s\n", what);
}
static void put(struct term *t, const char *s) { term_write(t, s, strlen(s)); }

int main(void)
{
	struct term t;
	term_init(&t, 20, 5, 50);
	put(&t, "one\r\ntwo\r\nthree\r\nfour\r\nfive");           /* cursor on the last row */
	if (term_resize(&t, 30, 3)) { printf("FAIL resize\n"); return 1; }
	expect(&t, 0, "three", "lower: the top lines move up so the cursor's line stays in view");
	expect(&t, 2, "five", "lower: the cursor's line is the last one");
	if (t.y != 2 || t.x != 4) { printf("FAIL cursor at %d,%d (wanted 4,2)\n", t.x, t.y); fails++; } else printf("ok   cursor follows its line\n");
	term_scroll_view(&t, 2);
	expect(&t, 0, "one", "the lines that moved up are in the scroll-back");
	expect(&t, 1, "two", "in order");
	term_scroll_view(&t, -10);
	put(&t, "!");
	expect(&t, 2, "five!", "typing goes on where the cursor was");
	term_resize(&t, 3, 6);
	expect(&t, 0, "thr", "narrower: lines are cut, not wrapped");
	if (t.x != 2) { printf("FAIL cursor x %d (wanted 2)\n", t.x); fails++; } else printf("ok   cursor kept inside a narrower screen\n");
	term_resize(&t, 40, 10);
	expect(&t, 0, "thr", "wider again: what was cut stays cut (as in xterm without reflow)");
	term_scroll_view(&t, 2);
	expect(&t, 0, "one", "the scroll-back survives width changes");
	term_scroll_view(&t, -10);
	put(&t, "\033[?1049h\033[2J\033[Halt");                       /* the other screen, as nano uses it */
	term_resize(&t, 12, 4);
	expect(&t, 0, "alt", "the other screen keeps its text");
	put(&t, "\033[?1049l");
	expect(&t, 0, "thr", "back on the main screen");
	for (int i = 0; i < 200; i++) put(&t, "\r\nline");
	term_resize(&t, 8, 2);
	term_resize(&t, 50, 20);
	term_scroll_view(&t, 1000);
	if (t.view != t.sb_count || t.sb_count > 50) { printf("FAIL scroll-back count %d view %d\n", t.sb_count, t.view); fails++; }
	else printf("ok   a full scroll-back stays within its size through resizes (%d lines)\n", t.sb_count);
	term_free(&t);
	printf("%d failed\n", fails);
	return fails != 0;
}
