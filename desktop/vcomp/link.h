/* The connection to vpower, which decides who has the screen: the desktop (this program) or the terminal (the
   rescue screen, the lock screen, the crash countdown). One line per message.
     vcomp -> vpower   hello starting|active|released     when it connects (starting: it has no screen yet and waits)
                       taken                              it has the screen (after "take")
                       released                           it has let go of the screen (after "release")
                       failed                             it could not take the screen
                       bye                                it ends on purpose (not a crash)
                       idle MS                            answer to "idle?": nothing was typed, moved or clicked for MS ms
                       input                              the first input after "watch-input" (a key, the mouse, the touchpad)
     vpower -> vcomp   take                               open and show the desktop
                       release                            stop drawing and give the screen up
                       idle?                              how long has the user done nothing? (vpower asks when its lock or
                                                          sleep timer is due: it only watches the keyboards itself, the
                                                          mouse and touchpad are seen here)
                       saver 1|0                          Power Saver on or off: at most 60 frames a second while on
                                                          (sent after hello and on every change; 2026-11-15)
                       watch-input                        say "input" once at the next input (vpower has dimmed the screen
                                                          and puts it back then; 2026-12-07)
   Without vpower (the tests, or a system where it is not running) the desktop simply takes the screen at once. */
#ifndef VCOMP_LINK_H
#define VCOMP_LINK_H

enum { LINK_NONE, LINK_TAKE, LINK_RELEASE, LINK_GONE, LINK_IDLE, LINK_SAVER_ON, LINK_SAVER_OFF, LINK_WATCH_INPUT };

struct link {
	int fd;                    /* -1: not connected */
	char path[200];
	char in[128];
	int inlen;
	long retry_at_ms;
};

/* path NULL or "none": no link at all. */
void link_init(struct link *l, const char *path);
/* Try to connect once and say hello with the given state. 0 on success. */
int link_connect(struct link *l, const char *state);
void link_close(struct link *l);
/* Read what has arrived and return the next message (LINK_NONE when there is none; LINK_GONE once when the
   connection ended). Call again until LINK_NONE. */
int link_next(struct link *l);
void link_send(struct link *l, const char *line);
/* 1 if vpower looks present (its folder exists), so waiting for it makes sense. */
int link_expected(const struct link *l);

#endif
