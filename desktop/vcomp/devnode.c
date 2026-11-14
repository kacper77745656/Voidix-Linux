/* devnode.c: which device number apps are told to draw with (see gpu_device_id in gpu.c). Its own file so that the test
   (tests/vcomp/rendernode.sh) can build it without EGL. */
#define _GNU_SOURCE
#include "gpu.h"
#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <sys/sysmacros.h>

/* The render node of the GPU whose node is MA:MI, through the sysfs tree at `sys` ("/sys"): *dev, 0; -1 if it has none. */
int gpu_render_node_of(const char *sys, unsigned ma, unsigned mi, unsigned long long *dev)
{
	char p[256];
	snprintf(p, sizeof p, "%s/dev/char/%u:%u/device/drm", sys, ma, mi);
	DIR *d = opendir(p);
	if (!d) return -1;
	struct dirent *e;
	int found = -1;
	while (found && (e = readdir(d))) {
		if (strncmp(e->d_name, "renderD", 7)) continue;
		char f[600], b[32] = "";
		unsigned rma, rmi;
		snprintf(f, sizeof f, "%s/%s/dev", p, e->d_name);
		FILE *fp = fopen(f, "r");
		if (!fp) continue;
		if (fgets(b, sizeof b, fp) && sscanf(b, "%u:%u", &rma, &rmi) == 2) { *dev = (unsigned long long)makedev(rma, rmi); found = 0; }
		fclose(fp);
	}
	closedir(d);
	return found;
}
