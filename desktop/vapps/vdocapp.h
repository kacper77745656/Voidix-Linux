/* vdocapp: what the document apps share (2026-11-24, for the Spreadsheet and the Database; Writer keeps its own copy, which
 * this was taken from): the file name and "changed", Save / Save as / Export with the folder choice and "Replace the file?",
 * "Save your changes?" on closing, messages, Open (the Files app picks the document and sends it back over a socket, as
 * Writer's Open does: see writer.c), starting other apps through process 1, and a line of status text.
 *
 * The app keeps its document and gives callbacks; this file draws the dialogs (da_draw_modal, last in the app's draw) and
 * takes the keys while one is open (da_key returns 1 then). All of it runs as root, one of Voidix's own apps. */
#ifndef VAPPS_VDOCAPP_H
#define VAPPS_VDOCAPP_H
#include "vui.h"
#include <limits.h>
#include <stddef.h>

struct da_spec {
	const char *app_id;                 /* "spreadsheet": its .app id, also the window's app id */
	const char *name;                   /* "Spreadsheet": in titles and messages */
	const char *sock_dir;               /* "vsheet": Open's socket is ROOT/run/<sock_dir>/open-PID (Files knows it by this) */
	const char *ext;                    /* ".vxs": its own format */
	const char *export_ext;             /* ".xlsx" */
	const char *export_label;           /* "Export to Excel (.xlsx)" */
	const char *env_prefix;             /* "VSHEET": VSHEET_ROOT, VSHEET_HOME, VSHEET_DEBUG for tests */
	/* the document */
	char *(*save)(size_t *n);                           /* its own format, malloc'd; NULL: out of memory */
	char *(*export_)(size_t *n, char *err, size_t el);  /* the export, malloc'd; NULL: err says why */
	int (*load)(const char *data, size_t n, char *err, size_t el);   /* replace the document; 0 or -1 with err */
	int (*blank)(void);                                 /* nothing in it yet (Open replaces it instead of a new window) */
};

struct da {
	const struct da_spec *sp;
	struct vwin *win;
	struct vui *ui;
	char *root, *home;                  /* (vk_set texts of the size they need, 2026-12-06; never NULL after da_setup) */
	char *file_path;                    /* "" for a document that was never saved */
	int modified;                       /* the app sets it when the document changes; saving clears it */
	int dbg;
	char status[300];
	long long status_until;
};
extern struct da da;

/* Before vwin_create: the paths (home, root for tests) from the environment. */
void da_setup(const struct da_spec *sp);
/* After vwin_create and vui_init. */
void da_start(struct vwin *w, struct vui *ui);
/* Open a document (a path from the command line or from Files). 0 or -1 (a message is shown). */
int da_open_path(const char *path);
int da_drop_file(struct vwin *w, const char *path);
void da_cmd_open(void);                 /* Open: Files, showing only this app's documents */
void da_cmd_save(int as);               /* Save (Save as when it has no file yet, or as = 1) */
void da_cmd_export(void);
void da_launch(const char *id, const char *file);    /* start an app (file: NULL for none) */
void da_message(const char *title, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void da_say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));   /* status text for 4 s */
int da_modal(void);                     /* a dialog is open (the app ignores clicks on its own parts then) */
void da_draw_modal(struct vk_canvas *c);
int da_key(unsigned code, uint32_t ch, int mods);   /* 1: a dialog took the key */
int da_close(void);                     /* the window's close: 1 = quit now, 0 = asked "Save your changes?" */
void da_update_title(void);
void da_finish(void);                   /* before leaving: Open's socket goes */
const char *da_base(const char *path);
int da_write_file(const char *path, const char *data, size_t n, char *err, size_t el);   /* atomically */

/* Undo: the document in its file form before each change (kept as differences, steps.h). */
void da_undo_add(char *data, size_t n);         /* before a change; data (malloc'd) is taken */
int da_undo_count(int redo);                    /* steps there are */
/* One step back or forward: save gives the document as it is, load takes the other. 1: done. */
int da_undo_step(int redo, char *(*save)(size_t *n), int (*load)(const char *data, size_t n, char *err, size_t el));
void da_undo_clear(void);

#endif
