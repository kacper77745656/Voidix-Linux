/* Workshop: one manager Claude that runs a team of Claudes (asked for 2026-12-28). This is the part without a window
 * (workshop_team.c): the job, its Claude Code processes, what they say, and what is kept of it. workshop.c is the window.
 *
 * Each Claude is a process of its own:
 *     claude -p --input-format stream-json --output-format stream-json ...
 * which takes one JSON message per line and answers in lines. It is ended when it has nothing to do (a worker that is done) or
 * when the window closes, and started again with --resume when there is something to tell it: Claude Code keeps the conversation.
 *
 * What a Claude can do with the team are tools (MCP). Claude Code starts `vworkshop mcp SOCKET NAME-OF-A-SECRET` for them
 * (workshop_mcp.c), which only passes lines between Claude Code and this program. All tools answer at once. What comes of them (the
 * user pressed Start, a worker is done) is the next message, so no Claude waits and asks again and again. The exception is a
 * permission: Claude Code itself waits for that answer.
 *
 * Nothing starts without the user: a team plan is only a card in the chat until team_start.
 */
#ifndef WORKSHOP_H
#define WORKSHOP_H
#include "workshop_json.h"

/* What a chat is made of. */
enum {
	WE_USER,        /* the user wrote it */
	WE_CLAUDE,      /* this Claude said it (open: it is still being written) */
	WE_MANAGER,     /* in a worker's chat: the manager wrote it */
	WE_NOTE,        /* the app says so: a small grey line */
	WE_TOOLS,       /* what it did between two texts: did[] counts */
	WE_PLAN,        /* data: { summary, workers: [{ name, task, model, edits, repo, brief }] } */
	WE_ASK,         /* data: { options: [...] }, text: the question */
	WE_PERMIT,      /* data: { tool, input }, who: the worker, "" the manager */
	WE_TROUBLE      /* something went wrong */
};
enum { WD_READ, WD_RUN, WD_EDIT, WD_WEB, WD_OTHER, WD_KINDS };
/* A card's state: open until the user, or something else, settles it. For WE_ASK the option chosen, counted from 1 (WS_WORDS: in words). */
enum { WS_OPEN, WS_YES = 1, WS_NO = 2, WS_GONE = 100, WS_WORDS = 101 };

struct wentry {
	int kind, state, open;
	char *text;
	int did[WD_KINDS];
	char *who;
	struct wj *data;
	int pictures;                  /* that went with it */
	void *look;                    /* the window's: how it is laid out */
	int changed;                   /* counts up when the text changes */
};

/* What a Claude is doing. */
enum {
	WM_QUEUED,      /* waits for memory */
	WM_WORKING,
	WM_WAITING,     /* a worker that asked the manager something; the manager: for the user */
	WM_DONE,
	WM_PROBLEM,
	WM_STOPPED,     /* the manager stopped it */
	WM_REMOVED      /* its work is in, its copy of the code is gone */
};

struct wclaude {
	char *name;                    /* "" for the manager */
	char *task, *brief, *repo, *dir, *branch;
	int small, edits;              /* small: Sonnet */
	int state, percent;            /* percent: -1 until it said something */
	char *now;                     /* what it is doing, in its own words */
	char *doing;                   /* what it does this moment (a file, a command), while it is busy */
	char session[37];
	int begun;                     /* the conversation exists: --resume */
	struct wentry **chat;
	int nchat, chat_cap;
	int off, away;                 /* the window's: how far its chat is scrolled; not at its end */

	/* the process */
	int pid, prep, in, out, pidfd;
	int ending, was_busy;          /* it was told to end; and whether that was in the middle of something */
	int busy;                      /* it is in a turn */
	int unread;                    /* messages it has not read yet */
	int cut;                       /* its turn ended early: by the plan's limit, an error or a closed window */
	int interrupted;               /* the user stopped its turn */
	int asked, told_done, nudges, crashes;
	int tasks;                     /* commands it left running in the background */
	long long end_by;              /* when an ending process is ended harder (ms), and how hard */
	int hard;
	char *report;
	struct wentry *live;           /* the text it is writing */
	struct wbuf inq, line;         /* to be written; a line that is not whole yet */
	struct wbuf sent, held;        /* what it was sent and has not read; what it is told when its turn is over */
	int held_wake;                 /* held is a reason to start a turn */
	int logged;                    /* how many entries are in the job's log */
	char secret[33];
};

struct wjob {
	char id[32];
	char *title, *folder;
	struct wclaude **who;          /* who[0]: the manager */
	int n, cap;
};

struct wusage { int known, five, week; long long five_at, week_at; int full; long long full_until; };

struct wteam {
	struct wjob *job;              /* the open one; never NULL */
	struct wusage usage;
	int fd;                        /* readable when team_poll has something to do */
	int closing;                   /* 1: everybody is being ended, 2: nobody is left */
	long long go_on_at;            /* "Continue then" was pressed: seconds since 1970, else 0 */
	int no_claude;                 /* Claude Code is not here */
	int signed_out;                /* it is, but nobody is signed in to it */
	void (*changed)(void);         /* something to show changed */
	void (*forget)(void *look);    /* frees wentry.look */
};
extern struct wteam team;

int team_open(const char *self);                       /* opens the newest job. self: how to start this program again. 0, or -1 with a message printed */
void team_poll(void);
void team_look(void);                                  /* is Claude Code here (now)? */
void team_free(void);

/* What the user does. */
struct wpicture { unsigned char *png; size_t n; };
void team_say(struct wclaude *c, const char *text, const struct wpicture *pic, int npic);
void team_start(int entry);                            /* the plan in the manager's chat */
void team_drop_plan(int entry);
void team_answer(int entry, int option);
void team_permit(int entry, int yes);
void team_interrupt(void);                             /* the manager's turn */
void team_go_on(void);                                 /* everybody whose turn was cut short */
void team_go_on_later(void);                           /* the same when the plan has room again */
void team_new_job(void);
int team_switch(const char *id);
void team_close(void);                                 /* everybody ends; closing becomes 2 */

int team_busy(void);                                   /* how many are working */
int team_cut(void);                                    /* how many were cut short */
int team_waits(void);                                  /* cards that wait for the user */
struct wpast { char id[32]; char *title; };
int team_past(struct wpast **list);                    /* the jobs, newest first; free with team_past_free */
void team_past_free(struct wpast *list, int n);
const char *team_tool_words(const struct wentry *e, char *buf, size_t n);

int workshop_mcp(const char *path, const char *secret);
#endif
