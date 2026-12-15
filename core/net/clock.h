/* The clock at start-up, shared by vinit, vtime and vdns.

   The hardware clock can come back wrong: on 2026-12-15 it read 26 November
   2025 after the laptop slept (a reset clock). That date passed the old
   fixed check (before 2025-10-14 = wrong), so vdns and vtime judged every
   certificate by it and refused them all as "not valid yet": no DNS, so no
   time, so no DNS.

   Now:
   - vtime saves the time after each good sync (CLOCK_SAVED).
   - At start-up vinit never sets the clock earlier than the last saved time
     or this program's build time. If the hardware clock was earlier, vinit
     uses that time instead and leaves CLOCK_GUESSED.
   - Until vtime has synced in this start-up (CLOCK_SYNCED), such a clock is
     only "no earlier than": vdns and vtime then don't hold "not valid yet"
     against a certificate. "Expired" still counts, since the real time is
     at least the clock's. The chain and the name are always checked. */
#ifndef VOIDIX_CLOCK_H
#define VOIDIX_CLOCK_H
#include <stdio.h>
#include <time.h>
#include <unistd.h>

#define CLOCK_FLOOR    1760400000LL                 /* 2025-10-14 */
#ifndef BUILD_TIME
#define BUILD_TIME     0LL
#endif
#define CLOCK_SAVED    "/var/lib/vtime/last-sync"   /* vtime's: seconds since 1970, one line */
#define CLOCK_GUESSED  "/run/vinit/clock-guessed"   /* vinit's: the clock was set forward at start-up */
#define CLOCK_SYNCED   "/run/vtime/synced"          /* vtime's: synced since start-up */

static inline long long clock_floor(void)
{
	return BUILD_TIME > CLOCK_FLOOR ? BUILD_TIME : CLOCK_FLOOR;
}

/* The clock is only a lower bound of the real time. */
static inline int clock_unsure(void)
{
	if ((long long)time(NULL) < clock_floor()) return 1;
	return access(CLOCK_GUESSED, F_OK) == 0 && access(CLOCK_SYNCED, F_OK) != 0;
}

/* The last time vtime saved, or 0. */
static inline long long clock_saved(void)
{
	FILE *f = fopen(CLOCK_SAVED, "re");
	long long t = 0;
	if (f) {
		if (fscanf(f, "%lld", &t) != 1 || t < 0) t = 0;
		fclose(f);
	}
	return t;
}

#endif
