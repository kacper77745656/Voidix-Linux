/* The lock screen fetches the memory for the password check when the first key is typed, and gives it back when nobody presses Enter
   (core/vterm/lock.c). The disk, the check and the time are stand-ins.
   cc -O1 -w -Icore/lib -Icore/luks -Icore/vterm -o /tmp/lm tests/vterm/lock-memory.c && /tmp/lm */
#include "../../core/vterm/lock.c"
#include "crypto.h"

static int got, given, have, header_bad, right, inits, no_disk, fails;
int crypto_init(void) { inits++; return 0; }
void wipe(void *p, size_t n) { memset(p, 0, n); }
void argon2_forget(void) { if (have) given++; have = 0; }
void luks2_prepare(const char *disk) { if (!inits) { puts("FAIL  the header is read before the crypto library is started"); fails++; } got++; have = 1; }
void luks2_boot_option(const char *name, char *out, size_t n) { snprintf(out, n, "id"); }
int luks2_find(const char *uuid, char *path, size_t n) { snprintf(path, n, "/dev/null"); return no_disk ? -1 : 0; }
int luks2_read(int fd, struct luks2 *h, char *err, size_t n) { memset(h, 0, sizeof *h); return header_bad ? -1 : 0; }
int luks2_unlock(int fd, const struct luks2 *h, const char *pw, size_t n, uint8_t key[LUKS2_MAX_KEY], int *slot) { have = 0; return right ? 64 : 0; }
void draw_unlock(struct screen *s, const char *pw, unsigned n, int busy, int caps, const char *msg, int xoff, int full) { }

static struct lockscreen l;
static void type(int key, uint32_t cp) { struct kbd_event e = { .key = key, .cp = cp }; lock_key(&l, &e); }
static void ok(const char *what, int good) { printf("%s  %s\n", good ? "PASS" : "FAIL", what); fails += !good; }

int main(void)
{
	long long t = 1000;
	lock_show(&l);
	lock_prepare(&l, t);
	ok("nothing typed: no memory", !got && !l.memory_until);
	type(KEY_ENTER, 0); lock_prepare(&l, t);
	ok("Enter without a password: no memory", !got && !l.memory_until);
	type(KEY_A, 'a'); lock_prepare(&l, t);
	ok("the first letter: memory", got == 1 && have && l.memory_until == t + 10000);
	for (int i = 0; i < 5; i++) { t += 6000; type(KEY_B, 'b'); lock_prepare(&l, t); }
	ok("more letters, slowly: the same memory, kept", got == 1 && have && l.memory_until == t + 10000);
	lock_prepare(&l, t + 9999);
	ok("9.999 s after the last one: still there", have);
	lock_prepare(&l, t + 10000);
	ok("10 s: given back", !have && given == 1 && !l.memory_until);
	lock_prepare(&l, t + 60000);
	ok("and not fetched again by itself", got == 1);
	t += 70000; type(KEY_C, 'c'); lock_prepare(&l, t);
	ok("the next letter fetches it again", got == 2 && have);
	type(KEY_ENTER, 0); lock_prepare(&l, t);
	int r = lock_check(&l);
	lock_prepare(&l, t + 20000);
	ok("a wrong password: used up, nothing to give back", !r && !l.memory_until && given == 1 && l.active);
	lock_clear(&l); l.submit = 0;
	type(KEY_D, 'd'); lock_prepare(&l, t);
	header_bad = 1; type(KEY_ENTER, 0); r = lock_check(&l); header_bad = 0;
	int left = have;
	lock_clear(&l); l.submit = 0;                 /* (as main.c does it) */
	lock_prepare(&l, t); lock_prepare(&l, t + 10000);
	ok("the check cannot even begin: given back later", !r && left && !have && given == 2);
	l.typed = 0; lock_clear(&l); type(KEY_E, 'e'); lock_prepare(&l, t);
	type(KEY_ENTER, 0); right = 1; r = lock_check(&l);
	ok("the right password: open, used up", r == 1 && !l.active && !l.memory_until);
	l.submit = 0; got = 0; l.typed = 1; l.pwlen = 1; lock_prepare(&l, t);
	ok("not locked: no memory", !got);
	struct lockscreen n = { .active = 1, .pwlen = 1, .typed = 1 };
	no_disk = 1; lock_prepare(&n, t); lock_prepare(&n, t + 10000);
	ok("no disk to be found: no memory, no harm", !got && !n.memory_until);
	puts(fails ? "SOME FAILED" : "all passed");
	return fails != 0;
}
