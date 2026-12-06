/* vk_grow: tables that grow as they fill, instead of fixed-size arrays (desktop review, 2026-12-06). Header only, so the
   compositor can use it too (#include "../vkit/vk_grow.h"). */
#ifndef VKIT_VK_GROW_H
#define VKIT_VK_GROW_H
#include <stddef.h>
#include <stdlib.h>

/* Room for `need` items of `size` bytes in `p`, which has room for *cap: returns p (made bigger if needed, *cap raised),
   or NULL if memory ran out (p is kept as it was). The room doubles, from 8. */
static inline void *vk_grow(void *p, int *cap, int need, size_t size)
{
	if (need <= *cap) return p;
	int c = *cap > 0 ? *cap : 8;
	while (c < need && c <= (1 << 29)) c *= 2;
	if (c < need) return NULL;
	void *n = realloc(p, (size_t)c * size);
	if (n) *cap = c;
	return n;
}

#endif
