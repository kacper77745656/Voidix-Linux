/* fops: the files app's file operations, without any window (milestone 9b). Listing, searching by name, copying, moving, the
 * Trash, and permanent removal. Meant to run as root on the user's home folder (the files app does), so every function that
 * deletes or moves refuses paths outside the home folder and the home folder's own default folders, and none can be led astray by
 * a link that a sandboxed app puts in a folder's place meanwhile (open_spot in fops.c).
 *
 * The long operations (copy, move across folders, remove) take a progress function and can be cancelled from it, so the app
 * runs them in a child process and keeps its window alive.
 */
#ifndef VAPPS_FOPS_H
#define VAPPS_FOPS_H
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include <time.h>

enum { FT_FILE, FT_DIR, FT_OTHER };

struct fentry {
	char name[256];
	uint64_t size;
	time_t mtime;
	int type;            /* FT_FILE, FT_DIR (also a link to a folder), FT_OTHER */
	int link;            /* a symbolic link */
	int hidden;          /* name starts with a dot */
};

/* The folder's entries, folders first, then by name (upper/lower case ignored, numbers in order: "a2" before "a10"). Returns the
   count or -1 (errno set). Free with free(). */
int fops_list(const char *dir, int show_hidden, struct fentry **out);

/* A name that does not exist in dir yet: `name`, or "base (2).ext", "base (3).ext", ... Returns 0 or -1 if the result is too long. */
int fops_unique(const char *dir, const char *name, char *out, size_t outlen);

/* Progress: called now and then with the bytes handled so far; return non-zero to cancel (the operation stops and returns -1
   with errno ECANCELED). NULL is fine. */
typedef int (*fops_progress)(uint64_t done, void *ud);

/* How much is in a path (files, folders, bytes), links not followed. */
int fops_measure(const char *path, uint64_t *bytes, uint64_t *items);
/* Copy a file or a whole folder to dst, which must not exist. Links are copied as links; special files are skipped. */
int fops_copy(const char *src, const char *dst, fops_progress progress, void *ud);
/* Import regular files and folders with safe ownership and permissions. */
int fops_import(const char *src, const char *dst, fops_progress progress, void *ud);
/* Move: rename, or copy then remove when the folders are on different file systems. dst must not exist. */
int fops_move(const char *src, const char *dst, fops_progress progress, void *ud);
/* Make a folder; its own folder must be there. */
int fops_mkdir(const char *path);
/* Remove a file or a whole folder for good (links are removed, not followed). */
int fops_remove(const char *path, fops_progress progress, void *ud);
/* Give a copied file or folder to the apps' group so sandboxed apps can read and change it (group `gid`, g+rw, folders g+rwx). */
int fops_share(const char *path, unsigned gid);

/* The words for an errno of these functions. ELOOP: a link on the way that is not root's own, which is never followed. */
const char *fops_why(int e);

/* ---- documents ------------------------------------------------------------------------------------------------------- */
/* Read a whole file of at most `max` bytes (a 0 byte follows them); free with free(). NULL: the reason is in err. */
char *fops_read(const char *path, size_t max, size_t *n, char *err, size_t el);
/* Write a document: next to the old one, onto the disk, then in its place, so that a full disk or a power cut leaves the old one.
   Rights and owner stay as they were. In `home`/Downloads the apps' group may read and change it. 0, or -1 and the reason in err. */
int fops_write(const char *home, unsigned apps_gid, const char *path, const void *data, size_t n, char *err, size_t el);
/* What a file looked like when it was read or written, and whether something else has changed it since (one that is gone has not). */
struct fstamp { int known; off_t size; struct timespec mtime; };
void fops_stamp(const char *path, struct fstamp *s);
int fops_changed(const char *path, const struct fstamp *s);

/* ---- the home folder ----------------------------------------------------------------------------------------------- */
/* Make Documents, Gallery and Trash (and the Trash's list of where things came from) if they are missing. Downloads is made by
   vapp with its group; it is made here too (mode 02775, group `apps_gid`) if it is missing. */
int fops_prepare_home(const char *home, unsigned apps_gid);
/* Is this path one the files app must never move, trash or remove: the home folder, its default folders, or anything outside the
   home folder? */
int fops_protected(const char *home, const char *path);
int fops_inside(const char *dir, const char *path);   /* path is dir itself or lies below it (compared by name, no links resolved) */

/* The Trash is the folder `home`/Trash; what was in it came from somewhere (kept in Trash/.info/NAME.info). */
int fops_trash(const char *home, const char *path);                       /* move into the Trash (renamed if the name is taken) */
struct ftrash { char name[256]; char from[512]; time_t when; uint64_t size; int type; };
int fops_trash_list(const char *home, struct ftrash **out);              /* newest first; count or -1; free with free() */
int fops_restore(const char *home, const char *name, char *where, size_t wherelen);   /* back to where it came from (renamed if taken) */
int fops_empty_trash(const char *home, fops_progress progress, void *ud);

/* ---- searching by name, in small steps so a window can stay alive ------------------------------------------------------- */
struct fhit { int at; int type; uint64_t size; time_t mtime; };   /* at: its path (relative to the search folder), fsearch_path */
struct fsearch;
struct fsearch *fsearch_start(const char *root, const char *needle, int show_hidden);
/* Work for about max_ms. Returns 1 while there is more to look at, 0 when done. */
int fsearch_step(struct fsearch *s, int max_ms);
const struct fhit *fsearch_hits(const struct fsearch *s, int *n);
const char *fsearch_path(const struct fsearch *s, const struct fhit *h);   /* (moves when more hits come: use it at once) */
int fsearch_truncated(const struct fsearch *s);          /* stopped at the limit (1000 hits) */
void fsearch_free(struct fsearch *s);

#endif
