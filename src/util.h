/* Files, the log, running programs. Paths are UTF-8. */
#pragma once
#include <stdbool.h>
#include <stddef.h>

#define LPATH 4096

#define SEP "/"

/* ---- paths and files ---- */
void  pjoin(char *out, const char *a, const char *b);          /* out = a/b (LPATH) */
void  pjoin3(char *out, const char *a, const char *b, const char *c);
void  exe_dir(char *out);                                       /* folder of this program */
bool  is_file(const char *p);
bool  is_dir(const char *p);
bool  make_dirs(const char *p);
bool  copy_file(const char *src, const char *dst);
bool  remove_file(const char *p);
bool  remove_tree(const char *p);
bool  move_path(const char *src, const char *dst);
char *read_file(const char *p, size_t *len);
bool  write_file(const char *p, const void *data, size_t len);
/* calls cb for each entry of dir (not . or ..) */
void  list_dir(const char *dir, void (*cb)(const char *name, bool isdir, void *u), void *u);
void  set_env(const char *k, const char *v);   /* v NULL: removed */

/* ---- the log (thread safe) ---- */
void  log_init(void);
/* everything the log shows also goes to this file, a line at a time (a
 * progress line once, as it ends); the last run's file is kept as .old */
void  log_file_open(const char *path, const char *old);   /* old: where the last one goes */
void  log_text(const char *s, size_t n);     /* raw program output; \r rewrites the line */
void  logf_(const char *fmt, ...);           /* one line */
void  log_clear(void);
/* the UI copies the lines out under the lock */
int   log_lock(const char ***lines);         /* returns the line count */
void  log_unlock(void);
unsigned log_serial(void);                   /* changes whenever the log does */

/* ---- programs ---- */
/* Runs argv (argv[0] a path or a name on PATH) in cwd, its output going to
 * the log. Returns the exit code, -1 if it could not start, -2 if cancelled
 * (*cancel set). */
int   run(const char *const *argv, const char *cwd, volatile int *cancel);
/* run, with the output in out instead of the log (trailing newline cut) */
int   run_capture(const char *const *argv, const char *cwd, char *out, size_t cap);
/* run leaves Steam's overlay and library path in place (for the game, not for tools) */
extern bool run_keep_overlay;
/* For the game: once the program run has ended, whether to go on waiting (for one it started in its place). Without it
 * run waits until all it started have closed its output, which what Proton leaves in the background may never do. */
extern bool (*run_wait_on)(void);
/* The running programs of a Wine prefix. exe: only that Windows program; NULL: all. Returns how many, after sending
 * each sig unless that is 0 */
int   prefix_programs(const char *prefix, const char *exe, int sig);

/* "key = value" lines; # and ; start a comment */
void  read_ini(const char *path, void (*cb)(const char *k, const char *v));
/* A folder chooser, kdialog or zenity. False if cancelled or neither is there. */
bool  pick_folder(const char *title, const char *start, char *out);
void  open_url(const char *url);
