/* The time zone for the programs that get a TZ of their own: the name /etc/localtime points at (/usr/share/zoneinfo/NAME; the
   installer sets it). "TZ=Europe/London" when there is no such link. */
#ifndef VOIDIX_TIMEZONE_H
#define VOIDIX_TIMEZONE_H
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static inline const char *timezone_env(void)
{
	static char env[80];
	char to[160];
	ssize_t n = readlink("/etc/localtime", to, sizeof to - 1);
	const char *name = NULL;
	if (n > 0) {
		to[n] = 0;
		name = strstr(to, "/zoneinfo/");
		if (name) name += 10;
	}
	int ok = name && *name && strlen(name) < 64 && !strstr(name, "..");
	for (const char *p = name; ok && *p; p++)
		if (!((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || strchr("/_+-", *p))) ok = 0;
	snprintf(env, sizeof env, "TZ=%s", ok ? name : "Europe/London");
	return env;
}
#endif
