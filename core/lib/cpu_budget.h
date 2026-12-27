/* How much of the processor an app may use (cpu.max of its control group): half of the threads there are, at least four; in Power
   Saver a quarter, at least two. On a processor with 8 threads: 4 and 2. Shared by vapp (an app starts) and vpower (Power Saver is
   switched while apps run), so that both write the same. */
#ifndef VOIDIX_CPU_BUDGET_H
#define VOIDIX_CPU_BUDGET_H
#include <stdio.h>
#include <unistd.h>

static inline long cpu_threads(void)
{
	long n = sysconf(_SC_NPROCESSORS_ONLN);
	return n > 0 ? n : 8;
}

static inline const char *cpu_budget_text(long threads, int saver)
{
	static char text[2][32];
	long cores = threads / (saver ? 4 : 2), least = saver ? 2 : 4;
	saver = saver != 0;
	snprintf(text[saver], sizeof text[0], "%ld 100000", (cores > least ? cores : least) * 100000);
	return text[saver];
}
#endif
