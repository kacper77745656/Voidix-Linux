/* vk_str: texts that take the memory they need. */
#define _GNU_SOURCE
#include "vk.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

char vk_nothing[1];

int vk_set(char **s, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	char *n = NULL;
	int r = vasprintf(&n, fmt, ap);                 /* made before the old one goes: fmt's arguments may be the old text */
	va_end(ap);
	if (r < 0) return -1;
	vk_unset(s);
	*s = n;
	return 0;
}

void vk_unset(char **s)
{
	if (*s && *s != vk_nothing) free(*s);
	*s = vk_nothing;
}
