/* Version comparison: split into runs of digits and runs of letters.
 * Digits compare as numbers (1.10 > 1.9), letters as text, a number beats
 * letters in the same position (1.0.1 > 1.0a), and when one version runs
 * out the longer one is newer (1.0.1 > 1.0). Same idea as rpm/pacman.
 * Returns <0, 0, >0 like strcmp. */
#include "vx.h"

#include <ctype.h>
#include <string.h>

int vercmp(const char *a, const char *b)
{
	while (*a || *b) {
		while (*a && !isalnum((unsigned char)*a)) a++;
		while (*b && !isalnum((unsigned char)*b)) b++;
		if (!*a || !*b) break;
		int da = isdigit((unsigned char)*a), db = isdigit((unsigned char)*b);
		const char *sa = a, *sb = b;
		if (da) while (isdigit((unsigned char)*a)) a++;
		else while (isalpha((unsigned char)*a)) a++;
		if (db) while (isdigit((unsigned char)*b)) b++;
		else while (isalpha((unsigned char)*b)) b++;
		if (da != db) return da ? 1 : -1;  /* number beats letters */
		size_t la = a - sa, lb = b - sb;
		if (da) {
			while (la > 1 && *sa == '0') { sa++; la--; }
			while (lb > 1 && *sb == '0') { sb++; lb--; }
			if (la != lb) return la < lb ? -1 : 1;
		}
		size_t m = la < lb ? la : lb;
		int c = memcmp(sa, sb, m);
		if (c) return c < 0 ? -1 : 1;
		if (la != lb) return la < lb ? -1 : 1;
	}
	/* One string ran out: the longer one is newer (1.0 < 1.0.1). */
	while (*a && !isalnum((unsigned char)*a)) a++;
	while (*b && !isalnum((unsigned char)*b)) b++;
	if (!*a && !*b) return 0;
	return *a ? 1 : -1;
}
