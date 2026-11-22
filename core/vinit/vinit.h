/* vinit: the Voidix init (process 1 on the running system). */
#ifndef VOIDIX_VINIT_H
#define VOIDIX_VINIT_H
#include <stdint.h>
#include <sys/types.h>

#define MAX_SERVICES 64
#define TIMEZONE "Europe/London"
#define MAX_NEEDS 8

enum { S_WAITING, S_RUNNING, S_BACKOFF, S_STOPPED, S_DISABLED, S_SOCKET };

#define MAX_STATE_DIRS 4

/* Groups with fixed numbers (the same in vapp): apps run as their own users, all in "apps" (owns ~/Downloads); the GPU's
   drawing devices (render nodes) belong to "gpu" (every app, and Xwayland); the X server's socket belongs to "x11" (only
   apps whose .app file says x11 = yes). Service files name them in `groups` and `socket-group`. */
#define APPS_GID 20000
#define GPU_GID 19999
#define X11_GID 19998
#define MAX_GROUPS 4

struct service {
	char name[64];
	char run[512];              /* command line */
	char user[32];
	char needs[MAX_NEEDS][64];
	int nneeds;
	int restart;                /* 1 = always */
	uint64_t caps;              /* capabilities kept (bit = CAP_*) */
	int boot_ok_after;          /* seconds; 0 = no */
	char about[128];
	char only_if[128];          /* start at boot only if this file exists ("" = always) */
	char state_dir[MAX_STATE_DIRS][128];  /* made and given to the user before start */
	int nstate_dirs;
	char devices[MAX_STATE_DIRS][64];       /* device nodes handed to the user */
	int ndevices;
	char socket[128];           /* "" or a socket path under /run: vinit listens there and starts the service on the first connection */
	int sock_type;              /* SOCK_STREAM or SOCK_SEQPACKET */
	unsigned sock_mode;         /* permissions of the socket file */
	gid_t sock_gid;             /* the socket file's group (0: root) */
	char sock_link[128];        /* "" or a link to the socket that vinit makes (in a folder of root's) */
	gid_t groups[MAX_GROUPS];   /* more groups the service is in (fixed groups only) */
	int ngroups;
	int sock_fd;                /* the listening socket (-1 = none) */
	long long sock_after_ms;    /* not before this time (after a quick failure): do not start again at once */

	int state;
	pid_t pid;
	int out;                    /* read end of its stdout/stderr pipe */
	char buf[1024];             /* partial output line */
	size_t buflen;
	long long started_ms, retry_at_ms;
	long long kill_at_ms;       /* asked to end (stop / restart): SIGKILL at this time if it is still running (0 = not asked) */
	int fails;                  /* quick failures in a row (back-off) */
	int held;                   /* stopped on request (`vinit stop`): not restarted until `vinit start` */
	int restart_once;           /* asked to restart (vinit restart): start again once even with restart = no */
	unsigned restarts;
};

/* service.c */
int services_load(struct service *sv, int max);
int service_parse(struct service *s, const char *name, const char *path, char *err, size_t errlen);

/* main.c */
void logmsg(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
/* stop.c: at power off and restart. stop_wait_gone: wait until no other process is left, at most `tenths` tenths of a
   second; 1 when none is left. stop_log_left: log the processes still there. */
int stop_wait_gone(int tenths);
void stop_log_left(const char *when);
int split_args(char *cmd, char **argv, int max);

/* launch.c: the socket the desktop shell asks to start apps */
int launch_listen(const char *path, const char *apps_dir);
void launch_serve(int listen_fd);
int launch_full(void);                           /* no room for another connection right now: do not watch the listening socket */
struct pollfd;
int launch_pollfds(struct pollfd *p, int max);   /* the starts being waited on (their error pipes) */
void launch_events(void);
long long launch_deadline(void);                 /* the earliest answer due, -1 if none */
void launch_timeouts(long long now_ms);

#endif
