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
    char steamgriddb[16];          /* its number on SteamGridDB; empty: looked up by name */
    char steam_art[64];            /* a folder beside game.ini whose make.py makes the Steam artwork here */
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
    char install[LPATH];           /* the folder the port is or will be in */
    bool steam, in_steam;          /* Steam is here; the game is in its library */
    bool steam_window;             /* what Steam starts, or will: the launcher's window, else the game at once */
    bool shortcut;                 /* on the desktop or in the menu */
    bool open;                     /* the game is running, though this launcher isn't waiting for it */
    bool has_key;                  /* the player gave a SteamGridDB key */
    char installed[64], available[64];   /* the port's versions, "" if none */
} State;

bool launcher_init(char *err, size_t cap);        /* reads game.ini, makes the folders */
void state_get(State *out);
unsigned state_serial(void);
void set_selected(const char *tag);
bool makes_art(void);               /* the port makes its own Steam artwork: a key is only for SteamGridDB's instead */
bool set_key(const char *key);      /* SteamGridDB's, kept for every port; "" forgets it. False if it can't be one */
/* Where the port is to be. A folder with other things in it gets one of its own inside. An installed port moves there. */
bool set_install(const char *path);
void set_steam_start(bool window);  /* State.steam_window; changed in Steam at once if the game is there */
void look_for_game(void);           /* brings State.open up to date */
const char *config_dir(void);       /* the folder game.ini is in */
const char *log_path(void);

enum { JOB_NONE, JOB_REFRESH, JOB_MORE, JOB_INSTALL, JOB_PLAY, JOB_MOVE, JOB_STEAM, JOB_STEAM_START, JOB_UNSTEAM, JOB_UNINSTALL,
       JOB_STOP, JOB_SHORTCUT, JOB_UNSHORTCUT, JOB_START };   /* JOB_START: plays with what is here, for Steam and the shortcut */
bool job_start(int job);
bool job_busy(void);
int  job_current(void);
int  job_result(void);              /* 1 done, 0 failed, 2 cancelled, -1 none yet */
void job_cancel(void);
bool job_game_running(void);
void job_status(char *out, size_t cap);   /* what it is doing, or how it ended */
float job_progress(void);           /* 0..1, below 0 if not known */
