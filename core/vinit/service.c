/* Service files: "key = value" lines, read as data (never run as a script).
   Packages put them in /usr/lib/voidix/services/NAME; a file with the same
   name in /etc/voidix/services/ replaces it ("disabled = yes" turns a
   service off), and new names there add services.

     run           = /usr/bin/program --option     (required)
     user          = name                          (default root)
     needs         = other-service ...             (started first)
     restart       = always | no                   (default always)
     caps          = syslog ...                    (capabilities kept when not root)
     boot-ok-after = 10                            (seconds running = successful boot)
     state-dir     = /var/... or /run/...          (made and owned by the user first;
                                                    up to 4 lines)
     device        = /dev/...                      (given to the user, mode 600; up to 4)
     only-if       = /path                         (started at boot only if the file exists; a
                                                    `vinit restart NAME` starts it anyway)
     socket        = /run/...                      (vinit listens there and starts the service on the
                                                    first connection; the service gets the listening
                                                    socket as descriptor 3, LISTEN_FDS=1, and may end
                                                    when it has nothing to do)
     socket-type   = stream | seqpacket            (default stream)
     socket-mode   = 0660                          (permissions of the socket file, octal)
     socket-group  = x11                           (the socket file's group: apps, gpu or x11; default root)
     socket-link   = /tmp/.X11-unix/X0             (vinit also makes this link to the socket, in a folder of
                                                    root's that only root can add to; under /tmp or /run)
     groups        = gpu ...                       (more groups the service is in: apps, gpu or x11)
     about         = one line description
*/
#define _GNU_SOURCE
#include "vinit.h"
#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <linux/capability.h>

#define PKG_DIR "/usr/lib/voidix/services"
#define ETC_DIR "/etc/voidix/services"

static char *trim(char *s)
{
	while (isspace((unsigned char)*s)) s++;
	char *e = s + strlen(s);
	while (e > s && isspace((unsigned char)e[-1])) *--e = 0;
	return s;
}

/* The fixed groups (vinit.h); -1 for any other name. */
static long fixed_group(const char *name)
{
	if (!strcmp(name, "apps")) return APPS_GID;
	if (!strcmp(name, "gpu")) return GPU_GID;
	if (!strcmp(name, "x11")) return X11_GID;
	return -1;
}

static int cap_bit(const char *name)
{
	static const struct { const char *n; int bit; } caps[] = {
		{ "syslog", CAP_SYSLOG }, { "net_admin", CAP_NET_ADMIN }, { "net_raw", CAP_NET_RAW },
		{ "net_bind_service", CAP_NET_BIND_SERVICE }, { "sys_time", CAP_SYS_TIME },
	};
	for (size_t i = 0; i < sizeof caps / sizeof caps[0]; i++)
		if (!strcmp(caps[i].n, name)) return caps[i].bit;
	return -1;
}

int service_parse(struct service *s, const char *name, const char *path, char *err, size_t errlen)
{
	FILE *f = fopen(path, "r");
	if (!f) { snprintf(err, errlen, "cannot read %s", path); return -1; }
	memset(s, 0, sizeof *s);
	snprintf(s->name, sizeof s->name, "%s", name);
	snprintf(s->user, sizeof s->user, "root");
	s->restart = 1;
	s->out = -1;
	s->sock_fd = -1;
	s->sock_type = SOCK_STREAM;
	s->sock_mode = 0660;
	char line[1024];
	int ln = 0, disabled = 0;
	while (fgets(line, sizeof line, f)) {
		ln++;
		char *hash = strchr(line, '#');
		if (hash) *hash = 0;
		char *l = trim(line);
		if (!*l) continue;
		char *eq = strchr(l, '=');
		if (!eq) { snprintf(err, errlen, "%s line %d: expected key = value", path, ln); fclose(f); return -1; }
		*eq = 0;
		char *k = trim(l), *v = trim(eq + 1);
		if (!strcmp(k, "run")) snprintf(s->run, sizeof s->run, "%s", v);
		else if (!strcmp(k, "user")) snprintf(s->user, sizeof s->user, "%s", v);
		else if (!strcmp(k, "about")) snprintf(s->about, sizeof s->about, "%s", v);
		else if (!strcmp(k, "only-if")) {
			if (v[0] != '/' || strstr(v, "..")) { snprintf(err, errlen, "%s line %d: only-if must be an absolute path", path, ln); fclose(f); return -1; }
			snprintf(s->only_if, sizeof s->only_if, "%s", v);
		}
		else if (!strcmp(k, "device")) {
			if (s->ndevices == MAX_STATE_DIRS || strncmp(v, "/dev/", 5) || strstr(v, "..")) {
				snprintf(err, errlen, "%s line %d: device must be a /dev path (up to 4)", path, ln);
				fclose(f);
				return -1;
			}
			snprintf(s->devices[s->ndevices++], sizeof s->devices[0], "%s", v);
		}
		else if (!strcmp(k, "state-dir")) {
			if (s->nstate_dirs == MAX_STATE_DIRS) { snprintf(err, errlen, "%s line %d: too many state-dir lines", path, ln); fclose(f); return -1; }
			snprintf(s->state_dir[s->nstate_dirs++], sizeof s->state_dir[0], "%s", v);
		}
		else if (!strcmp(k, "socket")) {
			if (strncmp(v, "/run/", 5) || strstr(v, "..") || strlen(v) >= sizeof s->socket) {
				snprintf(err, errlen, "%s line %d: socket must be a path under /run", path, ln);
				fclose(f);
				return -1;
			}
			snprintf(s->socket, sizeof s->socket, "%s", v);
		}
		else if (!strcmp(k, "socket-type")) {
			if (!strcmp(v, "stream")) s->sock_type = SOCK_STREAM;
			else if (!strcmp(v, "seqpacket")) s->sock_type = SOCK_SEQPACKET;
			else { snprintf(err, errlen, "%s line %d: socket-type is stream or seqpacket", path, ln); fclose(f); return -1; }
		}
		else if (!strcmp(k, "socket-mode")) s->sock_mode = (unsigned)strtoul(v, NULL, 8) & 0777;
		else if (!strcmp(k, "socket-group")) {
			long g = fixed_group(v);
			if (g < 0) { snprintf(err, errlen, "%s line %d: socket-group is apps, gpu or x11", path, ln); fclose(f); return -1; }
			s->sock_gid = (gid_t)g;
		}
		else if (!strcmp(k, "socket-link")) {
			if ((strncmp(v, "/tmp/", 5) && strncmp(v, "/run/", 5)) || strstr(v, "..") || strlen(v) >= sizeof s->sock_link ||
			    strchr(v + 5, '/') == NULL) {
				snprintf(err, errlen, "%s line %d: socket-link must be a path in a folder under /tmp or /run", path, ln);
				fclose(f);
				return -1;
			}
			snprintf(s->sock_link, sizeof s->sock_link, "%s", v);
		}
		else if (!strcmp(k, "restart")) s->restart = strcmp(v, "no") != 0;
		else if (!strcmp(k, "disabled")) disabled = !strcmp(v, "yes");
		else if (!strcmp(k, "boot-ok-after")) s->boot_ok_after = atoi(v);
		else if (!strcmp(k, "groups")) {
			for (char *t = strtok(v, " \t"); t; t = strtok(NULL, " \t")) {
				long g = fixed_group(t);
				if (g < 0 || s->ngroups == MAX_GROUPS) { snprintf(err, errlen, "%s line %d: groups are apps, gpu or x11", path, ln); fclose(f); return -1; }
				s->groups[s->ngroups++] = (gid_t)g;
			}
		}
		else if (!strcmp(k, "needs") || !strcmp(k, "caps")) {
			for (char *t = strtok(v, " \t"); t; t = strtok(NULL, " \t")) {
				if (k[0] == 'n') {
					if (s->nneeds < MAX_NEEDS) snprintf(s->needs[s->nneeds++], 64, "%s", t);
				} else {
					int b = cap_bit(t);
					if (b < 0) { snprintf(err, errlen, "%s line %d: unknown capability %s", path, ln, t); fclose(f); return -1; }
					s->caps |= 1ULL << b;
				}
			}
		} else {
			snprintf(err, errlen, "%s line %d: unknown key %s", path, ln, k);
			fclose(f);
			return -1;
		}
	}
	fclose(f);
	if (disabled) { s->state = S_DISABLED; return 0; }
	for (int i = 0; i < s->nstate_dirs; i++) {
		const char *d = s->state_dir[i];
		if ((strncmp(d, "/var/", 5) && strncmp(d, "/run/", 5)) || strstr(d, "..")) {
			snprintf(err, errlen, "%s: state-dir must be under /var or /run", path);
			return -1;
		}
	}
	if (s->run[0] != '/') { snprintf(err, errlen, "%s: run must be an absolute path", path); return -1; }
	if (s->sock_link[0] && !s->socket[0]) { snprintf(err, errlen, "%s: socket-link needs a socket", path); return -1; }
	return 0;
}

static int valid_name(const char *n)
{
	if (!*n || *n == '.') return 0;
	for (; *n; n++) if (!isalnum((unsigned char)*n) && *n != '-' && *n != '_') return 0;
	return 1;
}

static int find(struct service *sv, int n, const char *name)
{
	for (int i = 0; i < n; i++) if (!strcmp(sv[i].name, name)) return i;
	return -1;
}

int services_load(struct service *sv, int max)
{
	int n = 0;
	const char *dirs[] = { PKG_DIR, ETC_DIR };
	for (int d = 0; d < 2; d++) {
		DIR *dir = opendir(dirs[d]);
		if (!dir) continue;
		struct dirent *e;
		while ((e = readdir(dir))) {
			if (!valid_name(e->d_name)) continue;
			char path[512], err[256];
			snprintf(path, sizeof path, "%s/%s", dirs[d], e->d_name);
			struct service tmp;
			if (service_parse(&tmp, e->d_name, path, err, sizeof err)) { logmsg("%s\n", err); continue; }
			int i = find(sv, n, e->d_name);
			if (i >= 0) sv[i] = tmp;                /* /etc replaces the package's file */
			else if (n < max) sv[n++] = tmp;
		}
		closedir(dir);
	}
	return n;
}

/* Split a command line into words (double quotes keep spaces in a word). Changes cmd; argv ends with NULL. */
int split_args(char *cmd, char **argv, int max)
{
	int n = 0;
	char *p = cmd;
	while (*p && n < max - 1) {
		while (*p == ' ' || *p == '\t') p++;
		if (!*p) break;
		char *out = p, *start = p;
		int q = 0;
		while (*p && (q || (*p != ' ' && *p != '\t'))) {
			if (*p == '"') { q = !q; p++; continue; }
			*out++ = *p++;
		}
		if (*p) p++;
		*out = 0;
		argv[n++] = start;
	}
	argv[n] = NULL;
	return n;
}
