/* What the launcher does: finds releases, installs the port, GE-Proton and umu, and runs the game.
 * One job at a time, on its own thread. */
#pragma once
#include <stdbool.h>
#include "util.h"

typedef struct {
    char name[128], id[64];        /* shown; folder name */
    char exe[128];                 /* the port's Windows executable, in its zip */
    char repo[128], asset[128];    /* GitHub owner/name, and the zip in its releases (* for its version) */
    bool prerelease;               /* releases marked as pre-releases count too */
    char xbe[64];                  /* the game program on the disc: default.xbe */
    char xbe_sha1[512];            /* the releases that work, separated by commas; empty: not checked */
    char xbe_help[256];            /* which copy is needed, in words */
    char keep[512];                /* files in the zip that an update leaves alone once they exist */
    char env[32][256];             /* KEY=VALUE for the game */
    int  nenv;
} Game;
extern Game g_game;

typedef struct { char tag[64], url[512], sum_url[512], digest[80]; double size; bool installed; } Proton;

/* A copy for the window to draw from (state_get) */
#define MAX_PROTON 512
typedef struct {
    Proton proton[MAX_PROTON];     /* newest first */
    int  nproton;
    bool more;                     /* GitHub has older ones */
    bool offline;                  /* the last look at GitHub failed */
    char selected[64];             /* "latest" or a tag */
    char latest[64];               /* what latest means now */
    char installed[64], available[64];   /* the port's versions, "" if none */
    char disc[LPATH];              /* the .iso or xbe chosen */
    int  disc_ok;                  /* DISC_* */
} State;
enum { DISC_NONE, DISC_MISSING, DISC_NO_XBE, DISC_OTHER, DISC_OK };

bool launcher_init(char *err, size_t cap);        /* reads game.ini, makes the folders */
void state_get(State *out);
unsigned state_serial(void);
void set_disc(const char *path);
void set_selected(const char *tag);
const char *install_dir(void);
const char *log_path(void);

enum { JOB_NONE, JOB_REFRESH, JOB_MORE, JOB_INSTALL, JOB_PLAY };
bool job_start(int job);
bool job_busy(void);
int  job_current(void);
int  job_result(void);              /* 1 done, 0 failed, 2 cancelled, -1 none yet */
void job_cancel(void);
bool job_game_running(void);
void job_status(char *out, size_t cap);   /* what it is doing, or how it ended */
float job_progress(void);           /* 0..1, below 0 if not known */
