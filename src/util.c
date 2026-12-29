/* Files, the log, running programs. From the JSRF launcher (Miggas, MIT), Linux only here. */
#include "util.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <time.h>

#include <SDL.h>

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

/* ======================================================================
 * paths
 * ==================================================================== */
void pjoin(char *out, const char *a, const char *b)
{
    char tmp[LPATH];
    size_t n = strlen(a);
    if (n && (a[n - 1] == '/' || a[n - 1] == '\\'))
        snprintf(tmp, sizeof tmp, "%s%s", a, b);
    else
        snprintf(tmp, sizeof tmp, "%s" SEP "%s", a, b);
    memcpy(out, tmp, strlen(tmp) + 1);
}

void pjoin3(char *out, const char *a, const char *b, const char *c)
{
    char t[LPATH];
    pjoin(t, a, b);
    pjoin(out, t, c);
}


void exe_dir(char *out)
{
    char *b = SDL_GetBasePath();   /* with a trailing separator */
    if (b) {
        snprintf(out, LPATH, "%s", b);
        SDL_free(b);
        size_t n = strlen(out);
        while (n > 1 && (out[n - 1] == '/' || out[n - 1] == '\\')) out[--n] = 0;
    } else {
        snprintf(out, LPATH, ".");
    }
}

bool is_file(const char *p)
{
    struct stat st;
    return stat(p, &st) == 0 && S_ISREG(st.st_mode);
}

bool is_dir(const char *p)
{
    struct stat st;
    return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

static bool mkdir1(const char *p)
{
    return mkdir(p, 0755) == 0 || errno == EEXIST;
}

bool make_dirs(const char *p)
{
    char t[LPATH];
    snprintf(t, sizeof t, "%s", p);
    for (char *c = t + 1; *c; c++) {
        if (*c == '/' || *c == '\\') {
            char k = *c;
            *c = 0;
            if (!(strlen(t) == 2 && t[1] == ':')) mkdir1(t);
            *c = k;
        }
    }
    return mkdir1(t) && is_dir(t);
}

bool copy_file(const char *src, const char *dst)
{
    size_t n;
    char *d = read_file(src, &n);
    if (!d) return false;
    struct stat st;
    bool ok = write_file(dst, d, n);
    free(d);
    if (ok && stat(src, &st) == 0) chmod(dst, st.st_mode & 0777);
    return ok;
}

bool remove_file(const char *p)
{
    return unlink(p) == 0;
}

static bool is_link(const char *p)
{
    struct stat st;
    return lstat(p, &st) == 0 && S_ISLNK(st.st_mode);
}

static void rm_cb(const char *name, bool isdir, void *u)
{
    char p[LPATH];
    pjoin(p, (const char *)u, name);
    if (isdir && !is_link(p)) remove_tree(p); else remove_file(p);
}

bool remove_tree(const char *p)
{
    if (is_link(p)) return remove_file(p);           /* never what it points to */
    if (!is_dir(p)) return !is_file(p) || remove_file(p);
    list_dir(p, rm_cb, (void *)p);
    return rmdir(p) == 0;
}

bool move_path(const char *src, const char *dst)
{
    return rename(src, dst) == 0;
}

static FILE *uopen(const char *p, const char *mode)
{
    return fopen(p, mode);
}

char *read_file(const char *p, size_t *len)
{
    FILE *f = uopen(p, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n < 0) { fclose(f); return NULL; }
    char *d = malloc((size_t)n + 1);
    size_t got = fread(d, 1, (size_t)n, f);
    fclose(f);
    d[got] = 0;
    if (len) *len = got;
    return d;
}

bool write_file(const char *p, const void *data, size_t len)
{
    FILE *f = uopen(p, "wb");
    if (!f) return false;
    bool ok = fwrite(data, 1, len, f) == len;
    return fclose(f) == 0 && ok;
}

void list_dir(const char *dir, void (*cb)(const char *, bool, void *), void *u)
{
    DIR *d = opendir(dir);
    if (!d) return;
    /* names first: the callback may delete entries */
    char **names = NULL;
    int n = 0, cap = 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if (n == cap) { cap = cap ? cap * 2 : 64; names = realloc(names, sizeof(char *) * cap); }
        names[n++] = strdup(e->d_name);
    }
    closedir(d);
    for (int i = 0; i < n; i++) {
        char p[LPATH];
        pjoin(p, dir, names[i]);
        struct stat st;
        bool isdir = lstat(p, &st) == 0 && S_ISDIR(st.st_mode);
        cb(names[i], isdir, u);
        free(names[i]);
    }
    free(names);
}

void set_env(const char *k, const char *v)
{
    if (v) setenv(k, v, 1); else unsetenv(k);
}

/* ======================================================================
 * the log
 * ==================================================================== */
#define LOG_MAX 4000
static SDL_mutex *s_log_mx;
static char *s_lines[LOG_MAX];
static int s_nlines;
static bool s_open;          /* last line still being written */
static bool s_cr;            /* a \r came: the next text replaces the line */
static unsigned s_serial;

static FILE *s_log_file;

void log_init(void) { s_log_mx = SDL_CreateMutex(); }

void log_file_open(const char *path, const char *old)
{
    remove_file(old);
    move_path(path, old);
    s_log_file = uopen(path, "w");
    if (s_log_file) {
        char t[64];
        time_t now = time(NULL);
        strftime(t, sizeof t, "%Y-%m-%d %H:%M:%S", localtime(&now));
        fprintf(s_log_file, "launcher log, %s\n", t);
        fflush(s_log_file);
    }
}

static void push_line(void)
{
    if (s_nlines == LOG_MAX) {
        free(s_lines[0]);
        memmove(s_lines, s_lines + 1, sizeof(char *) * (LOG_MAX - 1));
        s_nlines--;
    }
    s_lines[s_nlines++] = strdup("");
    s_open = true;
}

static void append(const char *s, size_t n)
{
    if (!s_open) push_line();
    char **l = &s_lines[s_nlines - 1];
    if (s_cr) { (*l)[0] = 0; s_cr = false; }
    size_t m = strlen(*l);
    if (m > 2000) return;
    *l = realloc(*l, m + n + 1);
    memcpy(*l + m, s, n);
    (*l)[m + n] = 0;
}

void log_text(const char *s, size_t n)
{
    SDL_LockMutex(s_log_mx);
    size_t a = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '\n' || s[i] == '\r') {
            if (i > a) append(s + a, i - a);
            if (s[i] == '\n') {
                if (!s_open) push_line();
                if (s_log_file) {
                    fprintf(s_log_file, "%s\n", s_lines[s_nlines - 1]);
                    fflush(s_log_file);
                }
                s_open = false;
                s_cr = false;
            } else if (s_open) {
                s_cr = true;
            }
            a = i + 1;
        }
    }
    if (n > a) append(s + a, n - a);
    s_serial++;
    SDL_UnlockMutex(s_log_mx);
}

void logf_(const char *fmt, ...)
{
    char b[2048];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(b, sizeof b - 2, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n > (int)sizeof b - 3) n = sizeof b - 3;
    SDL_LockMutex(s_log_mx);
    if (s_open) { s_open = false; s_cr = false; }
    SDL_UnlockMutex(s_log_mx);
    b[n++] = '\n';
    log_text(b, (size_t)n);
}

void log_clear(void)
{
    SDL_LockMutex(s_log_mx);
    for (int i = 0; i < s_nlines; i++) free(s_lines[i]);
    s_nlines = 0;
    s_open = s_cr = false;
    s_serial++;
    SDL_UnlockMutex(s_log_mx);
}

int log_lock(const char ***lines)
{
    SDL_LockMutex(s_log_mx);
    *lines = (const char **)s_lines;
    return s_nlines;
}

void log_unlock(void) { SDL_UnlockMutex(s_log_mx); }

unsigned log_serial(void) { return s_serial; }

/* ======================================================================
 * programs
 * ==================================================================== */
/* run_capture: the output goes to a buffer instead of the log */
static char *s_cap;
static size_t s_cap_n, s_cap_len;

static void out_text(const char *s, size_t n)
{
    if (!s_cap) { log_text(s, n); return; }
    if (s_cap_len + n >= s_cap_n) n = s_cap_n - 1 - s_cap_len;
    memcpy(s_cap + s_cap_len, s, n);
    s_cap_len += n;
    s_cap[s_cap_len] = 0;
}

bool run_keep_overlay;
bool (*run_wait_on)(void);

int run(const char *const *argv, const char *cwd, volatile int *cancel)
{
    int fd[2];
    if (pipe(fd) != 0) return -1;
    pid_t pid = fork();
    if (pid < 0) { close(fd[0]); close(fd[1]); return -1; }
    if (pid == 0) {
        /* the job runs on an SDL thread, which has every signal blocked: a
         * program started with SIGCHLD blocked never sees its own children
         * end (CMake hangs) */
        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, NULL);
        setpgid(0, 0);   /* its own group: cancel stops the compilers too */
        /* Steam's game mode preloads its overlay into everything started
         * from it; the 32-bit copy makes every 64-bit tool print an ld.so
         * error, which ended up in the versions read back from git and curl.
         * The tools don't need the overlay (the game keeps it). */
        if (!run_keep_overlay) {
            unsetenv("LD_PRELOAD");
            unsetenv("LD_LIBRARY_PATH");
        }
        dup2(fd[1], 1);
        dup2(fd[1], 2);
        close(fd[0]);
        close(fd[1]);
        int nul = open("/dev/null", O_RDONLY);
        if (nul >= 0) { dup2(nul, 0); close(nul); }
        if (cwd && chdir(cwd) != 0) _exit(126);
        execvp(argv[0], (char *const *)argv);
        dprintf(2, "Could not start %s: %s\n", argv[0], strerror(errno));
        _exit(127);
    }
    close(fd[1]);
    char b[4096];
    bool cancelled = false, ended = false;
    int st = 0;
    for (;;) {
        struct pollfd p = { fd[0], POLLIN, 0 };
        int r = poll(&p, 1, 50);
        if (r > 0) {
            ssize_t n = read(fd[0], b, sizeof b);
            if (n <= 0) break;
            out_text(b, (size_t)n);
        } else if (r < 0 && errno != EINTR) {
            break;
        }
        if (cancel && *cancel && !cancelled) {
            cancelled = true;
            kill(-pid, SIGTERM);
        }
        if (run_wait_on) {
            if (!ended && waitpid(pid, &st, WNOHANG) == pid) ended = true;
            if (ended && r <= 0 && !run_wait_on()) break;
        }
    }
    close(fd[0]);
    while (!ended && waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    if (cancelled) return -2;
    if (WIFEXITED(st)) return WEXITSTATUS(st);
    return 128 + (WIFSIGNALED(st) ? WTERMSIG(st) : 0);
}

/* Whether an environment has WINEPREFIX in this folder: umu has it with a slash or the pfx in it after */
static bool in_prefix(const char *env, size_t n, const char *prefix)
{
    size_t m = strlen(prefix);
    for (const char *p = env; p < env + n; p += strlen(p) + 1)
        if (!strncmp(p, "WINEPREFIX=", 11) && !strncmp(p + 11, prefix, m) && (!p[11 + m] || p[11 + m] == '/')) return true;
    return false;
}

static size_t read_proc(const char *pid, const char *what, char *out, size_t cap)
{
    char p[64];
    snprintf(p, sizeof p, "/proc/%.20s/%s", pid, what);
    int fd = open(p, O_RDONLY);
    size_t n = 0;
    if (fd < 0) return 0;
    for (ssize_t r; n < cap - 1 && (r = read(fd, out + n, cap - 1 - n)) > 0; ) n += (size_t)r;
    close(fd);
    out[n] = 0;
    return n;
}

int prefix_programs(const char *prefix, const char *exe, int sig)
{
    static const size_t cap = 256 << 10;
    char real[PATH_MAX], self[24], *b = malloc(cap);
    int n = 0;
    DIR *d = opendir("/proc");
    if (!realpath(prefix, real)) snprintf(real, sizeof real, "%s", prefix);   /* /home may be a link, and umu follows it */
    snprintf(self, sizeof self, "%d", (int)getpid());
    for (struct dirent *e; d && b && (e = readdir(d)); ) {
        if (!isdigit((unsigned char)e->d_name[0]) || !strcmp(e->d_name, self)) continue;
        if (exe) {                               /* by the program's own name: umu and Proton have the game's as an argument */
            if (!read_proc(e->d_name, "cmdline", b, cap)) continue;
            const char *name = b;
            for (const char *c = b; *c; c++) if (*c == '/' || *c == '\\') name = c + 1;
            bool same = !strcasecmp(name, exe);
            if (!same && read_proc(e->d_name, "comm", b, cap)) {     /* its first 15 letters */
                b[strcspn(b, "\n")] = 0;
                same = !strncasecmp(b, exe, 15) && strlen(b) == (strlen(exe) < 15 ? strlen(exe) : 15);
            }
            if (!same) continue;
        }
        size_t len = read_proc(e->d_name, "environ", b, cap);
        if (!in_prefix(b, len, prefix) && !in_prefix(b, len, real)) continue;
        n++;
        if (sig) kill((pid_t)atoi(e->d_name), sig);
    }
    if (d) closedir(d);
    free(b);
    return n;
}

int run_capture(const char *const *argv, const char *cwd, char *out, size_t cap)
{
    out[0] = 0;
    s_cap = out;
    s_cap_n = cap;
    s_cap_len = 0;
    int r = run(argv, cwd, NULL);
    s_cap = NULL;
    /* no line ending at the end */
    while (s_cap_len && (out[s_cap_len - 1] == '\n' || out[s_cap_len - 1] == '\r' || out[s_cap_len - 1] == ' '))
        out[--s_cap_len] = 0;
    return r;
}

void read_ini(const char *path, void (*cb)(const char *k, const char *v))
{
    char *d = read_file(path, NULL), *save = NULL;
    if (!d) return;
    for (char *l = strtok_r(d, "\r\n", &save); l; l = strtok_r(NULL, "\r\n", &save)) {
        while (isspace((unsigned char)*l)) l++;
        char *e = strchr(l, '=');
        if (*l == '#' || *l == ';' || !e) continue;
        char *k = e, *v = e + 1, *z = v + strlen(v);
        while (k > l && isspace((unsigned char)k[-1])) k--;
        *k = 0;
        while (isspace((unsigned char)*v)) v++;
        while (z > v && isspace((unsigned char)z[-1])) *--z = 0;
        cb(l, v);
    }
    free(d);
}

bool pick_folder(const char *title, const char *start, char *out)
{
    const char *home = getenv("HOME");
    char dir[LPATH + 2], got[LPATH * 2];
    snprintf(dir, LPATH, "%s", start && *start ? start : home ? home : "/");
    while (!is_dir(dir) && strrchr(dir, '/') > dir) *strrchr(dir, '/') = 0;   /* not made yet: the nearest that is */
    const char *kd[] = { "kdialog", "--title", title, "--getexistingdirectory", dir, NULL };
    char slash[LPATH + 4];
    snprintf(slash, sizeof slash, "%s/", dir);
    const char *ze[] = { "zenity", "--file-selection", "--directory", "--title", title, "--filename", slash, NULL };
    const char *const *tries[] = { kd, ze };
    for (int i = 0; i < 2; i++) {
        int r = run_capture(tries[i], NULL, got, sizeof got);
        /* the toolkit may print warnings of its own around the path */
        for (char *l = strtok(got, "\n"); l; l = strtok(NULL, "\n"))
            if (r == 0 && l[0] == '/' && is_dir(l)) { snprintf(out, LPATH, "%s", l); return true; }
        if (r == 0 || r == 1) return false;      /* cancelled */
    }
    logf_("Neither kdialog nor zenity is here to choose a folder with: type it instead.");
    return false;
}

void open_url(const char *url) { SDL_OpenURL(url); }
