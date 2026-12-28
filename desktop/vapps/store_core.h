/* What the Apps app (vstore) knows about apps, and the work it does on them. The window is store.c, the work store_job.c.
 *
 * An app that Apps installed is a folder /var/apps/ID with its description file /var/apps/ID.app beside it (the same keys as the
 * packages' /usr/share/apps/ID.app). It is there at once, without a restart: /usr is only for the system. What the user makes in an
 * app stays where it always was (~/.apps/ID, or the user's own files) and is only deleted when the user asks for it.
 *
 * The catalogue is a folder with one folder per app: STORE/catalog/ID/info (keys below) and what the installing needs:
 *   info    name, about (one line), text (paragraphs), note (things to know), group, icon, version, from, download, size (bytes),
 *           internet = yes, background = yes (may work while its window is hidden), uses = ID, place = FOLDER (in the home folder), keep = PATH... (in it: the first
 *           is what the user made and is never deleted without asking, the others stay when it is updated), own = UID PATH..., user = UID (of its windows), data = WORDS,
 *           package = NAME (the same app as a system package), system = yes (a part of Voidix), updates = itself,
 *           source = URL SHA256|md5:MD5|- [FILE [BYTES]]    (URL "voidix:PATH": from Voidix's own downloads)
 *           gpu = MAKER...                                  (it has drivers of its own for the graphics cards of these makers)
 *           source-amd = ..., source-intel, source-nvidia   (as source, only for a computer with such a card)
 *           check = URL                                     (a page that names the newest version; the script `newest` reads it)
 *   app     the description file
 *   list    a script that prints more source lines after the first ones are there
 *   fit     when only the drivers of the source-MAKER lines are missing: a script that adds them to a copy of the installed app (/uses)
 *   build   a script that makes the app's folder ($DEST) out of the downloads ($SRC); without it the one archive is unpacked
 * The scripts run in a sandbox of their own: no root, no internet, only the download, the recipe and the new folder in sight.
 */
#ifndef VAPPS_STORE_CORE_H
#define VAPPS_STORE_CORE_H
#include <stddef.h>

#define STORE_BASE "https://raw.githubusercontent.com/kacper77745656/Voidix-Linux/artifacts/"

enum { SC_NONE, SC_ADDON, SC_SYSTEM };      /* not there; installed by Apps; in a package of the system */

struct sc_app {
	char id[64];
	char *text[32];                     /* the keys' values, by SCK_*; never NULL */
	long long download, size;
	int internet, background, itself, system, local;    /* local: not in the catalogue (an app made for this computer) */
	int where;                          /* SC_* */
	int gone;                           /* a system package that is removed and stays until the restart */
	int update;                         /* a newer version is there */
	int fit;                            /* it lacks the drivers for a graphics card of this computer: `update` is set, too */
	char have[64], newest[64];
	int running;
	/* the work on it, from its state file */
	char doing[40], error[240];
	long long done, total;
};
enum { SCK_NAME, SCK_ABOUT, SCK_TEXT, SCK_NOTE, SCK_GROUP, SCK_ICON, SCK_VERSION, SCK_FROM, SCK_USES, SCK_PLACE, SCK_KEEP, SCK_OWN,
       SCK_DATA, SCK_PACKAGE, SCK_SOURCE, SCK_CHECK, SCK_USER,
       SCK_GPU, SCK_INTEL, SCK_AMD, SCK_NVIDIA, SCK_N };
#define SC(a, k) ((a)->text[SCK_##k])

/* Where everything is; tests change it with VSTORE_ROOT (before all of these) and VSTORE_BASE. */
const char *sc_path(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
const char *sc_home(void);
#define SC_APPS   "/var/apps"
#define SC_STORE  "/var/lib/voidix/store"
#define SC_RUN    "/run/vstore"

int sc_valid_id(const char *s);
int sc_vercmp(const char *a, const char *b);        /* < 0: a is older */
char *sc_read(const char *path, size_t max);        /* malloc'd, NULL: not there */
int sc_write(const char *path, const char *text, unsigned mode);     /* a new file under that name, then renamed over the old one */
int sc_read_info(const char *path, struct sc_app *a);
void sc_free(struct sc_app *a);
/* All apps: the catalogue's and the others that are installed. Returns how many (*list is grown as needed). */
int sc_load(struct sc_app **list, int *cap, int n);
void sc_state(struct sc_app *a);                    /* reads its state file again */
int sc_look_running(struct sc_app *list, int n);    /* which of them are open now; 1: something is different */
/* The makers of this computer's graphics cards that the app has drivers for, with spaces: "amd", "intel nvidia", "". */
const char *sc_gpus(const struct sc_app *a, char *out, size_t cap);
struct sc_app *sc_find(struct sc_app *list, int n, const char *id);

int store_command(int argc, char **argv);           /* store_job.c: `vstore COMMAND ...` */
#endif
