#include "jobs.h"
#include "json.h"
#include "steam.h"

#include <SDL.h>
#include <ctype.h>
#include <errno.h>
#include <fnmatch.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <signal.h>
#include <unistd.h>

#define PROTON_REPO "GloriousEggroll/proton-ge-custom"
#define UMU_REPO    "Open-Wine-Components/umu-launcher"
#define PER_PAGE    30

Game g_game;
static State s;
static SDL_mutex *s_mx;
static SDL_atomic_t s_serial;
static char s_base[LPATH];                    /* where the launcher is */
static char s_config[LPATH];                  /* where game.ini and theme.ini are */
static char s_data[LPATH];                    /* shared between games: proton, umu, cache */
static char s_dir[LPATH], s_install[LPATH], s_prefix[LPATH], s_log[LPATH], s_settings[LPATH];
static char s_desktop[LPATH];                 /* the player's desktop folder, "" if there is none */
static int s_pages = 1;
static bool s_no_net;                         /* only with what is here: the shortcut asks nobody and downloads nothing */

static void lock(void)   { SDL_LockMutex(s_mx); }
static void unlock(void) { SDL_AtomicAdd(&s_serial, 1); SDL_UnlockMutex(s_mx); }
void state_get(State *o) { SDL_LockMutex(s_mx); *o = s; SDL_UnlockMutex(s_mx); }
unsigned state_serial(void) { return (unsigned)SDL_AtomicGet(&s_serial); }
const char *config_dir(void) { return s_config; }
const char *log_path(void) { return s_log; }

/* ---- job state ---- */
static SDL_atomic_t s_busy, s_result, s_running;
static volatile int s_cancel;
static int s_job;
static char s_status[512];
static char s_dl[LPATH];
static double s_dl_size;

static void status(const char *fmt, ...)
{
    char b[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    SDL_LockMutex(s_mx);
    snprintf(s_status, sizeof s_status, "%s", b);
    SDL_UnlockMutex(s_mx);
    logf_("== %s", b);
}
#define FAIL(...) do { if (!s_cancel) status(__VA_ARGS__); return false; } while (0)

void job_status(char *o, size_t cap) { SDL_LockMutex(s_mx); snprintf(o, cap, "%s", s_status); SDL_UnlockMutex(s_mx); }
bool job_busy(void) { return SDL_AtomicGet(&s_busy) != 0; }
int  job_current(void) { return job_busy() ? s_job : JOB_NONE; }
int  job_result(void) { return SDL_AtomicGet(&s_result); }
bool job_game_running(void) { return SDL_AtomicGet(&s_running) != 0; }
void job_cancel(void) { s_cancel = 1; }
float job_progress(void)
{
    struct stat st;
    float r = -1;
    SDL_LockMutex(s_mx);
    if (s_dl[0] && s_dl_size > 0) {
        r = stat(s_dl, &st) == 0 ? (float)((double)st.st_size / s_dl_size) : 0;
        if (r > 1) r = 1;
    }
    SDL_UnlockMutex(s_mx);
    return r;
}

/* ---- game.ini and the player's settings ---- */
static void game_key(const char *k, const char *v)
{
#define KEY(f) if (!strcmp(k, #f)) { snprintf(g_game.f, sizeof g_game.f, "%s", v); return; }
    KEY(name) KEY(id) KEY(exe) KEY(repo) KEY(asset) KEY(keep) KEY(steamgriddb) KEY(steam_art)
#undef KEY
    if (!strcmp(k, "prerelease")) g_game.prerelease = atoi(v) != 0;
    if (!strcmp(k, "env") && strchr(v, '=') && g_game.nenv < 32)
        snprintf(g_game.env[g_game.nenv++], sizeof g_game.env[0], "%s", v);
}

static void setting_key(const char *k, const char *v)
{
    if (!strcmp(k, "proton")) snprintf(s.selected, sizeof s.selected, "%s", v);
    if (!strcmp(k, "install") && *v == '/') snprintf(s_install, sizeof s_install, "%s", v);
}

static void save_settings(void)
{
    char b[LPATH + 300];
    int n = snprintf(b, sizeof b, "# %s launcher\nproton = %s\ninstall = %s\n", g_game.name, s.selected, s_install);
    if (!write_file(s_settings, b, (size_t)n)) logf_("Could not write %s", s_settings);
}

/* A name that is safe as one part of a path */
static bool plain_name(const char *t)
{
    if (!*t || *t == '.' || *t == '-') return false;
    for (; *t; t++) if (!isalnum((unsigned char)*t) && !strchr(".-_+", *t)) return false;
    return true;
}

/* ---- downloads ---- */
static const char *api(void)
{
    const char *e = getenv("XBE_LAUNCHER_API");   /* for tests */
    return e && *e ? e : "https://api.github.com";
}

static bool fetch(const char *url, const char *dest, double size)
{
    char part[LPATH + 8];
    snprintf(part, sizeof part, "%s.part", dest);
    if (!getenv("XBE_LAUNCHER_API") && strncmp(url, "https://", 8)) { logf_("Not a https address: %s", url); return false; }
    SDL_LockMutex(s_mx);
    snprintf(s_dl, sizeof s_dl, "%s", part);
    s_dl_size = size;
    SDL_UnlockMutex(s_mx);
    const char *argv[] = { "curl", "-fsSL", "--retry", "3", "--connect-timeout", "15", "--speed-limit", "1000",
                           "--speed-time", "60", "-A", "xbe-recomp-linux-launcher", "-o", part, "--", url, NULL };
    int r = run(argv, NULL, &s_cancel);
    SDL_LockMutex(s_mx);
    s_dl[0] = 0;
    SDL_UnlockMutex(s_mx);
    if (r == 0 && move_path(part, dest)) return true;
    remove_file(part);
    if (r != -2) logf_("Download failed (curl %d): %s", r, url);
    return false;
}

/* Checks a file against GitHub's "sha256:..." digest, or else a .sha512sum file published beside it */
static bool verify(const char *file, const char *digest, const char *sum_url)
{
    char want[256] = "", got[512];
    const char *tool = NULL;
    if (!strncmp(digest, "sha256:", 7)) { tool = "sha256sum"; snprintf(want, sizeof want, "%s", digest + 7); }
    else if (*sum_url) {
        char p[LPATH + 8];
        snprintf(p, sizeof p, "%s.sum", file);
        if (!fetch(sum_url, p, 0)) return false;
        char *d = read_file(p, NULL);
        if (d) { tool = "sha512sum"; sscanf(d, "%200s", want); free(d); }
        remove_file(p);
    }
    if (!tool) { logf_("No checksum was published for %s: not installing it.", file); return false; }
    const char *argv[] = { tool, "--", file, NULL };
    if (run_capture(argv, NULL, got, sizeof got) != 0) return false;
    /* sha256sum starts the line with a backslash when the name needs escaping */
    const char *g = got[0] == '\\' ? got + 1 : got;
    size_t n = strlen(want);
    if (n >= 64 && !strncasecmp(g, want, n) && g[n] == ' ') return true;
    logf_("The checksum of %s is wrong: %.*s, not %s", file, (int)n, g, want);
    return false;
}

/* A release list, kept in the cache for an hour and used when GitHub can't be reached (it allows an address 60
 * requests an hour). malloc'd, NULL if there is none. */
static char *releases(const char *repo, int per_page, int page, bool force, bool *offline)
{
    char url[512], name[200], p[LPATH];
    struct stat st;
    snprintf(url, sizeof url, "%s/repos/%s/releases?per_page=%d&page=%d", api(), repo, per_page, page);
    snprintf(name, sizeof name, "cache/%s-%d-%d.json", repo, per_page, page);
    for (char *c = name + 6; *c; c++) if (*c == '/') *c = '_';
    pjoin(p, s_data, name);
    bool fresh = stat(p, &st) == 0 && time(NULL) - st.st_mtime < 3600 && time(NULL) >= st.st_mtime;
    if (s_no_net) { if (offline) *offline = true; }
    else if (force || !fresh) {
        char got[LPATH + 8];
        snprintf(got, sizeof got, "%s.new", p);
        if (fetch(url, got, 0)) {
            char *d = read_file(got, NULL);
            bool ok = d && strchr(d, '[') == d + strspn(d, " \r\n\t");
            free(d);
            if (ok) move_path(got, p); else remove_file(got);
        } else if (offline) *offline = true;
    }
    return read_file(p, NULL);
}

/* ---- GE-Proton ---- */
static bool proton_dir(const char *tag, char *out)
{
    const char *home = getenv("HOME");
    char p[LPATH], f[LPATH];
    if (!plain_name(tag)) return false;
    for (int i = 0; i < 3; i++) {
        if (i == 0) pjoin3(p, s_data, "proton", tag);
        else if (!home) return false;
        else {
            pjoin3(p, home, i == 1 ? ".local/share/Steam/compatibilitytools.d" : ".steam/root/compatibilitytools.d", tag);
        }
        pjoin(f, p, "proton");
        if (is_file(f)) { if (out) snprintf(out, LPATH, "%s", p); return true; }
    }
    return false;
}

/* GE-Proton9-27 against GE-Proton10-3: by number */
static int tag_cmp(const char *a, const char *b)
{
    while (*a && *b) {
        if (isdigit((unsigned char)*a) && isdigit((unsigned char)*b)) {
            char *x, *y;
            unsigned long n = strtoul(a, &x, 10), m = strtoul(b, &y, 10);
            if (n != m) return n < m ? -1 : 1;
            a = x; b = y;
        } else {
            if (*a != *b) return (unsigned char)*a < (unsigned char)*b ? -1 : 1;
            a++; b++;
        }
    }
    return *a ? 1 : *b ? -1 : 0;
}

static Proton s_list[MAX_PROTON];
static int s_nlist;
static Proton *list_find(const char *tag)
{
    for (int i = 0; i < s_nlist; i++) if (!strcmp(s_list[i].tag, tag)) return &s_list[i];
    return NULL;
}
static void local_cb(const char *name, bool isdir, void *u)
{
    (void)isdir; (void)u;
    if (strncmp(name, "GE-Proton", 9) || list_find(name) || s_nlist == MAX_PROTON || !proton_dir(name, NULL)) return;
    memset(&s_list[s_nlist], 0, sizeof *s_list);
    snprintf(s_list[s_nlist++].tag, sizeof s_list->tag, "%s", name);
}

static bool ends(const char *t, const char *e)
{
    size_t n = strlen(t), m = strlen(e);
    return n >= m && !strcmp(t + n - m, e);
}

/* This PC's build of a release. Releases for other processors carry theirs in the name. */
static void proton_assets(const char *rel, Proton *p)
{
    for (const char *a = js_first(js_get(rel, "assets")); a; a = js_next(a)) {
        char n[200], stem[80];
        js_str(js_get(a, "name"), n, sizeof n);
        snprintf(stem, sizeof stem, "%s.", p->tag);
        if (strncmp(n, stem, strlen(stem))) continue;
        const char *ext = n + strlen(stem) - 1;
        if (!strcmp(ext, ".sha512sum")) js_str(js_get(a, "browser_download_url"), p->sum_url, sizeof p->sum_url);
        else if (!strcmp(ext, ".tar.gz") || !strcmp(ext, ".tar.xz") || !strcmp(ext, ".tar.zst")) {
            js_str(js_get(a, "browser_download_url"), p->url, sizeof p->url);
            js_str(js_get(a, "digest"), p->digest, sizeof p->digest);
            p->size = js_num(js_get(a, "size"));
        }
    }
}

static int proton_order(const void *a, const void *b) { return -tag_cmp(((const Proton *)a)->tag, ((const Proton *)b)->tag); }

static bool refresh_proton(bool force)
{
    bool offline = false, more = false;
    char latest[64] = "", d[LPATH];
    const char *home = getenv("HOME");
    s_nlist = 0;
    for (int page = 1; page <= s_pages && !s_cancel; page++) {
        char *j = releases(PROTON_REPO, PER_PAGE, page, force, &offline);
        int n = 0;
        for (const char *r = js_first(j); r; r = js_next(r)) {
            Proton p;
            n++;
            memset(&p, 0, sizeof p);
            if (js_true(js_get(r, "draft")) || js_true(js_get(r, "prerelease"))) continue;
            if (!js_str(js_get(r, "tag_name"), p.tag, sizeof p.tag) || !plain_name(p.tag)) continue;
            proton_assets(r, &p);
            if (!p.url[0] || list_find(p.tag) || s_nlist == MAX_PROTON) continue;
            s_list[s_nlist++] = p;
        }
        more = n == PER_PAGE;
        free(j);
    }
    bool online_list = s_nlist > 0;
    /* the newest GitHub lists, not merely the newest here */
    for (int i = 0; i < s_nlist; i++)
        if (!latest[0] || tag_cmp(s_list[i].tag, latest) > 0) snprintf(latest, sizeof latest, "%s", s_list[i].tag);
    pjoin(d, s_data, "proton");
    list_dir(d, local_cb, NULL);
    if (home) {
        pjoin(d, home, ".local/share/Steam/compatibilitytools.d");
        list_dir(d, local_cb, NULL);
        pjoin(d, home, ".steam/root/compatibilitytools.d");
        list_dir(d, local_cb, NULL);
    }
    qsort(s_list, (size_t)s_nlist, sizeof *s_list, proton_order);
    for (int i = 0; i < s_nlist; i++) s_list[i].installed = proton_dir(s_list[i].tag, NULL);
    /* offline: the newest that is here will do */
    if (!online_list || offline)
        for (int i = 0; i < s_nlist; i++)
            if (s_list[i].installed) { snprintf(latest, sizeof latest, "%s", s_list[i].tag); break; }
    if (s_cancel) return false;                  /* cut short: keep the list there was */
    lock();
    memcpy(s.proton, s_list, sizeof s.proton);
    s.nproton = s_nlist;
    s.more = more;
    s.offline = offline;
    snprintf(s.latest, sizeof s.latest, "%s", latest);
    unlock();
    return online_list;
}

static void clean_dir(const char *p) { remove_tree(p); make_dirs(p); }

static bool install_proton(const char *tag)
{
    State *st = malloc(sizeof *st);
    Proton p;
    char work[LPATH], arc[LPATH], out[LPATH], top[LPATH], f[LPATH], dest[LPATH];
    if (proton_dir(tag, NULL)) { free(st); return true; }
    memset(&p, 0, sizeof p);
    state_get(st);
    for (int i = 0; i < st->nproton; i++) if (!strcmp(st->proton[i].tag, tag)) p = st->proton[i];
    free(st);
    if (s_no_net) FAIL("%s has to be downloaded first. Open the launcher and press Play there.", tag);
    if (!p.url[0]) FAIL("%s is not installed and could not be found on GitHub.", tag);
    status("Downloading %s (%.0f MB)", tag, p.size / 1e6);
    pjoin(work, s_data, "work-proton");
    clean_dir(work);
    pjoin(arc, work, "proton.tar");
    pjoin(out, work, "out");
    make_dirs(out);
    if (!fetch(p.url, arc, p.size)) FAIL("%s could not be downloaded. Check the connection and try again.", tag);
    status("Checking %s", tag);
    if (!verify(arc, p.digest, p.sum_url)) FAIL("%s did not download correctly. Try again.", tag);
    status("Unpacking %s", tag);
    const char *argv[] = { "tar", "-xf", arc, "-C", out, NULL };
    if (run(argv, NULL, &s_cancel) != 0) FAIL("%s could not be unpacked. Is the disk full?", tag);
    pjoin(top, out, tag);
    pjoin(f, top, "proton");
    if (!is_file(f)) FAIL("The %s download has no Proton in it.", tag);
    pjoin3(dest, s_data, "proton", tag);
    remove_tree(dest);
    if (!move_path(top, dest)) FAIL("%s could not be moved into place.", tag);
    remove_tree(work);
    return true;
}

/* ---- umu ---- */
static bool find_umu(char *out)
{
    const char *path = getenv("PATH");
    char b[8192], *save = NULL;
    snprintf(b, sizeof b, "%s", path ? path : "");
    for (char *d = strtok_r(b, ":", &save); d; d = strtok_r(NULL, ":", &save)) {
        pjoin(out, d, "umu-run");
        if (access(out, X_OK) == 0) return true;
    }
    pjoin(out, s_data, "umu/umu-run");
    return access(out, X_OK) == 0;
}

static bool install_umu(char *out)
{
    if (find_umu(out)) return true;
    if (s_no_net) FAIL("umu has to be downloaded first. Open the launcher and press Play there.");
    char url[512] = "", digest[80] = "", work[LPATH], arc[LPATH], top[LPATH], dest[LPATH];
    double size = 0;
    status("Looking for umu, which runs Proton without Steam");
    char *j = releases(UMU_REPO, 10, 1, false, NULL);
    for (const char *r = js_first(j); r && !url[0]; r = js_next(r)) {
        if (js_true(js_get(r, "draft")) || js_true(js_get(r, "prerelease"))) continue;
        for (const char *a = js_first(js_get(r, "assets")); a; a = js_next(a)) {
            char n[200];
            js_str(js_get(a, "name"), n, sizeof n);
            if (!ends(n, "-zipapp.tar")) continue;
            js_str(js_get(a, "browser_download_url"), url, sizeof url);
            js_str(js_get(a, "digest"), digest, sizeof digest);
            size = js_num(js_get(a, "size"));
        }
    }
    free(j);
    if (!url[0]) FAIL("umu could not be found on GitHub. Check the connection and try again.");
    status("Downloading umu");
    pjoin(work, s_data, "work-umu");
    clean_dir(work);
    pjoin(arc, work, "umu.tar");
    if (!fetch(url, arc, size) || !verify(arc, digest, "")) FAIL("umu could not be downloaded. Try again.");
    const char *argv[] = { "tar", "-xf", arc, "-C", work, NULL };
    pjoin(top, work, "umu");
    pjoin(dest, s_data, "umu");
    if (run(argv, NULL, &s_cancel) != 0 || !is_dir(top)) FAIL("umu could not be unpacked.");
    remove_tree(dest);
    if (!move_path(top, dest)) FAIL("umu could not be moved into place.");
    remove_tree(work);
    if (!find_umu(out)) FAIL("The umu download has no umu-run in it.");
    return true;
}

/* ---- the port ---- */
static void trim_v(const char *t, char *out, size_t cap)   /* v1.0.0 and 1.0.0 are the same */
{
    while (isspace((unsigned char)*t)) t++;
    if ((*t == 'v' || *t == 'V') && isdigit((unsigned char)t[1])) t++;
    size_t n = strcspn(t, "\r\n");
    snprintf(out, cap, "%.*s", (int)(n < cap ? n : cap - 1), t);
}

/* version.txt when the port has one (its own updater changes it), else what was installed here */
static void read_installed(void)
{
    char p[LPATH], v[64] = "";
    pjoin(p, s_install, g_game.exe);
    if (is_file(p)) {
        pjoin(p, s_install, "version.txt");
        char *d = read_file(p, NULL);
        if (!d) { pjoin(p, s_install, "launcher-installed.txt"); d = read_file(p, NULL); }
        if (d) trim_v(d, v, sizeof v);
        if (!v[0]) strcpy(v, "installed");
        free(d);
    }
    lock();
    snprintf(s.installed, sizeof s.installed, "%s", v);
    unlock();
}

/* ---- the game's programs ---- */
static bool game_open(void) { return prefix_programs(s_prefix, g_game.exe, 0) > 0; }
void look_for_game(void)
{
    bool open = game_open();
    SDL_LockMutex(s_mx);
    bool same = s.open == open;
    SDL_UnlockMutex(s_mx);
    if (same) return;
    lock();
    s.open = open;
    unlock();
}
/* All of the prefix's: asked to end, then made to */
static void end_programs(void)
{
    if (!prefix_programs(s_prefix, NULL, SIGTERM)) return;
    for (int i = 0; i < 30 && prefix_programs(s_prefix, NULL, 0); i++) SDL_Delay(100);
    int left = prefix_programs(s_prefix, NULL, SIGKILL);
    if (left) SDL_Delay(200);
    logf_("Ended what Proton had left running%s", left ? ", some of it by force" : "");
}
/* The game starts itself again now and then (after an update, say): it has ended once it is gone for 3 seconds */
static Uint32 s_seen, s_looked;
static bool game_goes_on(void)
{
    Uint32 now = SDL_GetTicks();
    if (s_cancel) return false;                  /* end_programs closes it */
    if (!s_seen) s_seen = now;
    if (now - s_looked > 400) {
        s_looked = now;
        if (game_open()) s_seen = now;
    }
    return now - s_seen < 3000;
}

typedef struct { char tag[64], url[512], digest[80]; double size; } Port;
static bool find_port(Port *p, bool force)
{
    memset(p, 0, sizeof *p);
    if (!g_game.repo[0]) return false;
    char *j = releases(g_game.repo, 10, 1, force, NULL);
    for (const char *r = js_first(j); r && !p->url[0]; r = js_next(r)) {
        if (js_true(js_get(r, "draft")) || (js_true(js_get(r, "prerelease")) && !g_game.prerelease)) continue;
        for (const char *a = js_first(js_get(r, "assets")); a; a = js_next(a)) {
            char n[200];
            js_str(js_get(a, "name"), n, sizeof n);
            if (fnmatch(g_game.asset, n, 0)) continue;
            js_str(js_get(r, "tag_name"), p->tag, sizeof p->tag);
            js_str(js_get(a, "browser_download_url"), p->url, sizeof p->url);
            js_str(js_get(a, "digest"), p->digest, sizeof p->digest);
            p->size = js_num(js_get(a, "size"));
        }
    }
    free(j);
    return p->url[0] != 0;
}

/* The port's zip packed with the launcher, for a download that needs no second one */
static char s_bundled[LPATH];
static void bundled_cb(const char *name, bool isdir, void *u)
{
    (void)u;
    if (!isdir && !fnmatch(g_game.asset, name, 0)) pjoin(s_bundled, s_base, name);
}
static bool bundled(char *out)
{
    s_bundled[0] = 0;
    list_dir(s_base, bundled_cb, NULL);
    snprintf(out, LPATH, "%s", s_bundled);
    return s_bundled[0] != 0;
}

static void refresh_port(bool force)
{
    Port p;
    char b[LPATH], v[64] = "";
    if (find_port(&p, force)) trim_v(p.tag, v, sizeof v);
    else if (bundled(b)) strcpy(v, "bundled");
    lock();
    snprintf(s.available, sizeof s.available, "%s", v);
    unlock();
    read_installed();
}

static bool unzip(const char *zip, const char *out)
{
    const char *a[] = { "bsdtar", "-xf", zip, "-C", out, NULL };
    const char *b[] = { "unzip", "-q", "-o", zip, "-d", out, NULL };
    const char *c[] = { "python3", "-I", "-m", "zipfile", "-e", zip, out, NULL };
    const char *const *t[] = { a, b, c };
    for (int i = 0; i < 3; i++) {
        int r = run(t[i], NULL, &s_cancel);
        if (r == 0) return true;
        if (r != 127) return false;      /* it ran and failed; 127: not on this system */
    }
    return false;
}

static bool listed(const char *list, const char *name)
{
    size_t n = strlen(name);
    for (const char *p = list; (p = strstr(p, name)); p += n)
        if ((p == list || strchr(", ", p[-1])) && (!p[n] || strchr(", ", p[n]))) return true;
    return false;
}

/* Moves a new version's files over the old one's. Whatever isn't in the zip (saves, settings, textures) stays. */
typedef struct { const char *from, *to, *rel; bool ok; } Merge;
static void merge_cb(const char *name, bool isdir, void *u)
{
    Merge *m = u;
    char a[LPATH], b[LPATH], rel[LPATH];
    pjoin(a, m->from, name);
    pjoin(b, m->to, name);
    if (*m->rel) pjoin(rel, m->rel, name); else snprintf(rel, sizeof rel, "%s", name);
    if (isdir) {
        Merge k = { a, b, rel, true };
        if (!make_dirs(b)) { m->ok = false; return; }
        list_dir(a, merge_cb, &k);
        m->ok &= k.ok;
    } else if (!(is_file(b) && listed(g_game.keep, rel)) && !move_path(a, b)) {
        logf_("Could not replace %s: %s", b, strerror(errno));
        m->ok = false;
    }
}

/* What the launcher put in the folder, by name: all that uninstalling may take away again besides what the port makes */
#define FILES_LIST "launcher-files.txt"
static void names_cb(const char *name, bool isdir, void *u) { (void)isdir; fprintf(u, "%s\n", name); }
static void list_files(const char *from)
{
    char p[LPATH];
    pjoin(p, s_install, FILES_LIST);
    FILE *f = fopen(p, "a");                     /* with those of the versions before */
    if (!f) { logf_("Could not write %s", p); return; }
    list_dir(from, names_cb, f);
    fclose(f);
}

static bool install_port(void)
{
    Port p;
    char work[LPATH], arc[LPATH], out[LPATH], f[LPATH], v[64];
    pjoin(work, s_dir, "work");
    clean_dir(work);
    pjoin(out, work, "out");
    make_dirs(out);
    pjoin(arc, work, "port.zip");
    if (find_port(&p, false)) {
        status("Downloading %s %s (%.0f MB)", g_game.name, p.tag, p.size / 1e6);
        if (!fetch(p.url, arc, p.size)) FAIL("%s could not be downloaded. Check the connection and try again.", g_game.name);
        status("Checking %s", g_game.name);
        if (!verify(arc, p.digest, "")) FAIL("%s did not download correctly. Try again.", g_game.name);
    } else if (bundled(arc)) {
        strcpy(p.tag, "bundled");
    } else FAIL("No release of %s was found on GitHub. Check the connection and try again.", g_game.name);
    status("Installing %s", g_game.name);
    if (!unzip(arc, out)) FAIL("%s could not be unpacked. Is the disk full?", g_game.name);
    pjoin(f, out, g_game.exe);
    if (!is_file(f)) FAIL("The download has no %s in it.", g_game.exe);
    Merge m = { out, s_install, "", true };
    if (!make_dirs(s_install)) FAIL("%s could not be made.", s_install);
    list_files(out);
    list_dir(out, merge_cb, &m);
    if (!m.ok) FAIL("Some files of %s could not be replaced. Is it still running?", g_game.name);
    trim_v(p.tag, v, sizeof v);
    pjoin(f, s_install, "launcher-installed.txt");
    write_file(f, v, strlen(v));
    remove_tree(work);
    read_installed();
    return true;
}

/* ---- where the port is ---- */
static char s_move[LPATH];                    /* where it is to go */
static bool s_any;
static void any_cb(const char *name, bool isdir, void *u) { (void)name; (void)isdir; (void)u; s_any = true; }
static bool has_port(const char *dir) { char p[LPATH]; pjoin(p, dir, g_game.exe); return is_file(p); }

bool set_install(const char *path)
{
    char p[LPATH] = "", own[128];
    const char *home = getenv("HOME");
    if (job_busy()) return false;
    while (isspace((unsigned char)*path)) path++;
    if (path[0] == '~' && home && (path[1] == '/' || !path[1])) snprintf(p, sizeof p, "%s%s", home, path + 1);
    else if (*path == '/') snprintf(p, sizeof p, "%s", path);
    for (size_t n = strlen(p); n > 1 && (p[n - 1] == '/' || isspace((unsigned char)p[n - 1])); ) p[--n] = 0;
    if (!p[0] || strpbrk(p, "\r\n\"")) { status("The install folder has to be a full path, such as /home/deck/Games."); return false; }
    s_any = false;
    list_dir(p, any_cb, NULL);
    if (strcmp(p, s_install) && s_any && !has_port(p)) {
        snprintf(own, sizeof own, "%.*s", (int)strcspn(g_game.exe, "."), g_game.exe);
        pjoin(p, p, own);
    }
    if (!strcmp(p, s_install)) return true;
    size_t n = strlen(s_install);
    if (has_port(s_install) && !strncmp(p, s_install, n) && p[n] == '/') {
        status("The install folder can't be inside the one the game is in now.");
        return false;
    }
    snprintf(s_move, sizeof s_move, "%s", p);
    return job_start(JOB_MOVE);
}

static bool do_move(void)
{
    char old[LPATH], parent[LPATH], test[LPATH];
    snprintf(old, sizeof old, "%s", s_install);
    if (has_port(old) && !has_port(s_move)) {
        s_any = false;
        list_dir(s_move, any_cb, NULL);
        if (s_any) FAIL("%s has other files in it.", s_move);
        snprintf(parent, sizeof parent, "%s", s_move);
        *strrchr(parent, '/') = 0;
        if (*parent && !make_dirs(parent)) FAIL("%s could not be made.", parent);
        rmdir(s_move);
        status("Moving %s to %s", g_game.name, s_move);
        if (!move_path(old, s_move)) {           /* another disk: copied, and only then deleted */
            const char *cp[] = { "cp", "-a", "--", old, s_move, NULL };
            if (run(cp, NULL, &s_cancel) != 0) {
                remove_tree(s_move);
                FAIL("%s could not be moved. Is there room, and may you write there?", g_game.name);
            }
            if (!remove_tree(old)) logf_("Some files are left in %s", old);
        }
    } else {
        if (!make_dirs(s_move)) FAIL("%s could not be made.", s_move);
        pjoin(test, s_move, ".launcher-test");
        if (!write_file(test, "", 0)) FAIL("%s can't be written to.", s_move);
        remove_file(test);
    }
    lock();
    snprintf(s_install, sizeof s_install, "%s", s_move);
    snprintf(s.install, sizeof s.install, "%s", s_install);
    save_settings();
    unlock();
    read_installed();
    status("The install folder is %s", s_install);
    return true;
}

/* ---- Steam ---- */
static char s_theme_files[16][LPATH];             /* the font, and every picture: image, ..._image, ..._image_lit */
static int s_ntheme;
static void theme_key(const char *k, const char *v)
{
    if (s_ntheme < 16 && (!strcmp(k, "font") || !strcmp(k, "icon") || !strcmp(k, "image") || ends(k, "_image") || ends(k, "_image_lit")))
        snprintf(s_theme_files[s_ntheme++], LPATH, "%s", v);
}
bool makes_art(void)
{
    char p[LPATH];
    if (!plain_name(g_game.steam_art)) return false;
    pjoin3(p, s_config, g_game.steam_art, "make.py");
    return is_file(p);
}
static char s_icon[LPATH];
static void icon_key(const char *k, const char *v) { if (!strcmp(k, "icon")) snprintf(s_icon, LPATH, "%s", v); }
static bool put_copy(const char *src, const char *dir, const char *name)
{
    char to[LPATH], part[LPATH + 8];
    if (!is_file(src)) return true;
    pjoin(to, dir, name);
    snprintf(part, sizeof part, "%s.new", to);
    return copy_file(src, part) && move_path(part, to);
}

static bool s_copied;
static void art_cb(const char *name, bool isdir, void *u)
{
    char from[LPATH], to[LPATH];
    if (isdir) return;
    pjoin3(from, s_config, g_game.steam_art, name);
    pjoin(to, u, g_game.steam_art);
    s_copied &= make_dirs(to) && put_copy(from, to, name);
}

/* Beside the launcher's copy, and does what the shortcut does. A program of its own for Steam, so that the player's
 * launch options there stay theirs */
#define STARTER "start"
static bool make_starter(const char *dir)
{
    static const char text[] = "#!/bin/sh\n# Starts the game without the launcher's window\nexec \"${0%/*}/launcher\" --start\n";
    char p[LPATH];
    pjoin(p, dir, STARTER);
    return write_file(p, text, sizeof text - 1) && chmod(p, 0755) == 0;
}

static void look_at_steam(void)
{
    char config[LPATH], exe[LPATH];
    bool here = steam_config_dir(config), in = here && steam_has(config, steam_appid(g_game.id), exe);
    lock();
    s.steam = here;
    s.in_steam = in;
    if (in) s.steam_window = !ends(exe, "/" STARTER);
    unlock();
}

/* What an older launcher left beside the copy, from when its files weren't in a folder of their own */
static void tidy_cb(const char *name, bool isdir, void *u)
{
    char p[LPATH];
    (void)isdir;
    if (!strcmp(name, "launcher") || !strcmp(name, "data") || !strcmp(name, STARTER)) return;
    pjoin(p, u, name);
    remove_tree(p);
}

/* Steam and the shortcut start a copy of the launcher kept beside its data: the download it came in may well be deleted */
static bool copy_launcher(char *exe, char *dir)
{
    char me[LPATH], p[LPATH], data[LPATH];
    ssize_t n = readlink("/proc/self/exe", me, sizeof me - 1);
    if (n <= 0) return false;
    me[n] = 0;
    pjoin(dir, s_dir, "launcher");
    pjoin(exe, dir, "launcher");
    if (!strcmp(me, exe)) return make_starter(dir);
    pjoin(data, dir, "data");
    if (!make_dirs(data)) return false;
    pjoin(p, s_config, "game.ini");
    if (!put_copy(p, data, "game.ini")) return false;
    pjoin(p, s_config, "theme.ini");
    s_ntheme = 0;
    read_ini(p, theme_key);
    if (!put_copy(p, data, "theme.ini")) return false;
    for (int i = 0; i < s_ntheme; i++) {
        const char *f = s_theme_files[i];
        char to[LPATH], *slash;
        if (!*f || *f == '/' || strstr(f, "..")) continue;     /* packed ones are in theme.ini's folder */
        pjoin(p, s_config, f);
        pjoin(to, data, f);
        slash = strrchr(to, '/');
        *slash = 0;
        if (!make_dirs(to) || !put_copy(p, to, slash + 1)) return false;
    }
    s_copied = true;
    if (makes_art()) {
        pjoin(p, s_config, g_game.steam_art);
        list_dir(p, art_cb, data);
    }
    if (!s_copied || !put_copy(me, dir, "launcher")) return false;
    list_dir(dir, tidy_cb, dir);
    return make_starter(dir);
}
static bool shortcut_there(void);
/* No longer needed by either; not from under itself */
static void drop_copy(void)
{
    char config[LPATH], p[LPATH], me[LPATH] = "";
    if (shortcut_there() || (steam_config_dir(config) && steam_has(config, steam_appid(g_game.id), NULL))) return;
    pjoin(p, s_dir, "launcher");
    ssize_t n = readlink("/proc/self/exe", me, sizeof me - 1);
    if (n > 0 && strncmp(me, p, strlen(p))) remove_tree(p);
}

static void key_path(char *out) { pjoin(out, s_data, "steamgriddb.conf"); }
bool set_key(const char *key)
{
    char p[LPATH], b[200], k[100];
    while (isspace((unsigned char)*key)) key++;
    size_t n = strcspn(key, " \t\r\n");
    key_path(p);
    if (!n) remove_file(p);
    else {
        if (n < 16 || n >= sizeof k) return false;
        snprintf(k, sizeof k, "%.*s", (int)n, key);
        if (!plain_name(k)) return false;
        /* a curl config file, which keeps the key out of the list of running programs */
        int m = snprintf(b, sizeof b, "header = \"Authorization: Bearer %s\"\n", k);
        mode_t old = umask(077);
        remove_file(p);
        bool ok = write_file(p, b, (size_t)m);
        umask(old);
        if (!ok) return false;
    }
    lock();
    s.has_key = n > 0;
    unlock();
    return true;
}

static const char *sgdb(void)
{
    const char *e = getenv("XBE_LAUNCHER_SGDB");  /* for tests */
    return e && *e ? e : "https://www.steamgriddb.com/api/v2";
}
/* An answer of the API, malloc'd; NULL if it failed */
static char *sgdb_get(const char *what)
{
    char url[600], conf[LPATH], out[LPATH];
    snprintf(url, sizeof url, "%s%s", sgdb(), what);
    key_path(conf);
    pjoin(out, s_data, "cache/steamgriddb.json");
    remove_file(out);
    const char *argv[] = { "curl", "-fsS", "--connect-timeout", "15", "--max-time", "60", "-A", "xbe-recomp-linux-launcher",
                           "-K", conf, "-o", out, "--", url, NULL };
    if (run(argv, NULL, &s_cancel) != 0) return NULL;
    char *j = read_file(out, NULL);
    if (j && !js_true(js_get(j, "success"))) { free(j); j = NULL; }
    return j;
}

/* ---- the five pictures. A copy of each the launcher put there is kept: one still like its copy may be replaced, any
 * other is the player's own ---- */
#define ARTS 5
static const char *const ART_KIND[ARTS] = { "p", "", "_hero", "_logo", "_icon" };

static bool same_file(const char *a, const char *b)
{
    size_t n = 0, m = 0;
    char *x = read_file(a, &n), *y = read_file(b, &m);
    bool r = x && y && n == m && !memcmp(x, y, n);
    free(x); free(y);
    return r;
}
static void kept_copy(const char *pic, char *out)
{
    const char *slash = strrchr(pic, '/');
    pjoin3(out, s_dir, "art", slash ? slash + 1 : pic);
}
enum { ART_NONE, ART_OURS, ART_PLAYERS };
static int art_there(const char *config, unsigned appid, int i, char *to)
{
    char kept[LPATH];
    if (!steam_art(config, appid, ART_KIND[i], to)) return ART_NONE;
    kept_copy(to, kept);
    return same_file(to, kept) ? ART_OURS : ART_PLAYERS;
}
static bool put_art(const char *config, unsigned appid, int i, const char *file, const char *ext)
{
    char to[LPATH], kept[LPATH];
    int there;
    while ((there = art_there(config, appid, i, to)) == ART_OURS) {   /* it may have been a .jpg, and now be a .png */
        kept_copy(to, kept);
        if (!remove_file(to)) return false;
        remove_file(kept);
    }
    if (there == ART_PLAYERS) return true;
    strncat(to, ext, sizeof to - strlen(to) - 1);
    kept_copy(to, kept);
    char *slash = strrchr(kept, '/');
    *slash = 0; make_dirs(kept); *slash = '/';
    if (copy_file(file, to) && copy_file(file, kept)) return true;
    logf_("Could not write %s", to);
    return false;
}

static bool art_from_sgdb(const char *config, unsigned appid)
{
    static const struct { const char *what, *query; } art[ARTS] = {     /* as ART_KIND */
        { "grids",  "dimensions=600x900&" },
        { "grids",  "dimensions=920x430,460x215&" },
        { "heroes", "" },
        { "logos",  "" },
        { "icons",  "" },
    };
    char path[400], game[16] = "", to[LPATH], url[512];
    int got = 0;
    snprintf(game, sizeof game, "%.*s", (int)strspn(g_game.steamgriddb, "0123456789"), g_game.steamgriddb);
    if (!game[0]) {
        char esc[200] = "", *e = esc;
        for (const char *c = g_game.name; *c && e < esc + sizeof esc - 4; c++)
            e += isalnum((unsigned char)*c) ? sprintf(e, "%c", *c) : sprintf(e, "%%%02X", (unsigned char)*c);
        snprintf(path, sizeof path, "/search/autocomplete/%s", esc);
        char *j = sgdb_get(path);
        if (!j) return false;
        /* the game of that very name, not one merely like it */
        for (const char *g = js_first(js_get(j, "data")); g && !game[0]; g = js_next(g)) {
            char n[200];
            if (js_str(js_get(g, "name"), n, sizeof n) && !strcasecmp(n, g_game.name))
                snprintf(game, sizeof game, "%.0f", js_num(js_get(g, "id")));
        }
        free(j);
        if (!game[0]) { logf_("SteamGridDB has no game called %s", g_game.name); return true; }
    }
    for (int i = 0; i < ARTS && !s_cancel; i++) {
        if (art_there(config, appid, i, to) == ART_PLAYERS) continue;
        snprintf(path, sizeof path, "/%s/game/%s?%stypes=static&mimes=image/png%s&nsfw=false&humor=false", art[i].what, game,
                 art[i].query, i < 3 ? ",image/jpeg" : "");
        char *j = sgdb_get(path);
        if (!j) return false;
        const char *a = js_first(js_get(j, "data"));   /* the best liked first */
        if (a && js_str(js_get(a, "url"), url, sizeof url)) {
            const char *ext = strrchr(url, '.');
            char pic[LPATH];
            pjoin(pic, s_data, "cache/steamgriddb.pic");
            if (fetch(url, pic, 0) && put_art(config, appid, i, pic, ext && !strcasecmp(ext, ".png") ? ".png" : ".jpg")) got++;
            remove_file(pic);
        }
        free(j);
    }
    logf_("%d pictures from SteamGridDB", got);
    return true;
}

/* The port's own, made on this PC from the player's copy of the game: make.py OUT PORT PREFIX leaves portrait, wide,
 * hero, logo and icon.png in OUT, or ends with 3 if it finds no game. Returns what it ended with. fill: only where there
 * is no picture yet. */
static int art_from_port(const char *config, unsigned appid, bool fill)
{
    static const char *const name[ARTS] = { "portrait.png", "wide.png", "hero.png", "logo.png", "icon.png" };   /* as ART_KIND */
    char script[LPATH], out[LPATH], from[LPATH], to[LPATH];
    bool wanted = false;
    for (int i = 0; i < ARTS; i++) {
        int there = art_there(config, appid, i, to);
        wanted |= there == ART_NONE || (!fill && there == ART_OURS);
    }
    if (!wanted) return 0;
    pjoin3(script, s_config, g_game.steam_art, "make.py");
    pjoin(out, s_dir, "art-new");
    clean_dir(out);
    const char *argv[] = { "python3", "-I", script, out, s_install, s_prefix, NULL };
    int r = run(argv, NULL, &s_cancel);
    for (int i = 0; r == 0 && i < ARTS; i++) {
        pjoin(from, out, name[i]);
        if (!is_file(from) || (fill && art_there(config, appid, i, to) != ART_NONE)) continue;
        if (!put_art(config, appid, i, from, ".png")) r = 1;
    }
    remove_tree(out);
    return r;
}

/* Its entry in Steam's list, starting what the player chose */
static bool list_in_steam(const char *config, unsigned appid, const char *exe, const char *dir)
{
    char icon[LPATH], start[LPATH];
    lock();
    bool window = s.steam_window;
    unlock();
    pjoin(start, dir, STARTER);
    if (!steam_art(config, appid, "_icon", icon)) icon[0] = 0;
    return steam_add(config, appid, g_game.name, window ? exe : start, dir, icon);
}

static bool do_steam(void)
{
    char config[LPATH], exe[LPATH], dir[LPATH];
    unsigned appid = steam_appid(g_game.id);
    bool art = true, key;
    int own = 0;
    if (!steam_config_dir(config)) FAIL("Steam was not found, or nobody has signed in to it here yet.");
    status("Adding %s to Steam", g_game.name);
    if (!copy_launcher(exe, dir)) FAIL("The launcher could not be copied to %s.", dir);
    SDL_LockMutex(s_mx);
    key = s.has_key;
    SDL_UnlockMutex(s_mx);
    if (key) {
        status("Getting artwork from SteamGridDB");
        art = art_from_sgdb(config, appid);
    }
    if (makes_art() && !s_cancel) {              /* what SteamGridDB has not; with no key, all of it */
        if (!key) status("Making artwork from your game");
        own = art_from_port(config, appid, key);
    }
    if (s_cancel) return false;
    if (!list_in_steam(config, appid, exe, dir)) FAIL("Steam's list of games could not be changed. The Log page has the details.");
    status(!art ? "Added to Steam, but SteamGridDB gave no artwork: is the key right? Restart Steam to see the game."
           : key ? "Added to Steam. Restart Steam to see it."
           : own == 3 ? "Added to Steam. For artwork, press Play and choose your game, then add it again."
           : own ? "Added to Steam, but the artwork could not be made. The Log page has the details."
           : "Added to Steam. Restart Steam to see it.");
    return true;
}

/* Another choice of what Steam starts, for a game that is there: its artwork stays as it is */
static bool do_steam_start(void)
{
    char config[LPATH], exe[LPATH], dir[LPATH];
    unsigned appid = steam_appid(g_game.id);
    if (!steam_config_dir(config) || !steam_has(config, appid, NULL)) FAIL("%s is not in Steam.", g_game.name);
    if (!copy_launcher(exe, dir)) FAIL("The launcher could not be copied to %s.", dir);
    if (!list_in_steam(config, appid, exe, dir)) FAIL("Steam's list of games could not be changed. The Log page has the details.");
    status("Steam starts %s now. Restart Steam for the change.", s.steam_window ? "this launcher" : "the game");
    return true;
}
void set_steam_start(bool window)
{
    if (job_busy()) return;
    lock();
    bool in = s.in_steam;
    s.steam_window = window;
    unlock();
    if (in) job_start(JOB_STEAM_START);
}

/* Out of Steam's library, with the pictures the launcher put there and its copy that Steam starts */
static bool do_unsteam(void)
{
    char config[LPATH], p[LPATH];
    unsigned appid = steam_appid(g_game.id);
    if (!steam_config_dir(config)) FAIL("Steam was not found.");
    status("Removing %s from Steam", g_game.name);
    if (!steam_remove(config, appid)) FAIL("Steam's list of games could not be changed. The Log page has the details.");
    for (int i = 0; i < ARTS; i++) if (art_there(config, appid, i, p) == ART_OURS) remove_file(p);
    pjoin(p, s_dir, "art");
    remove_tree(p);
    drop_copy();
    look_at_steam();
    status("Removed from Steam. Restart Steam to see it go.");
    return true;
}

/* ---- the shortcut: on the desktop and in the menu, for those without Steam. It starts the launcher's copy without
 * its window ---- */
static void shortcut_path(int i, char *out)      /* 0 the menu's, 1 the desktop's; "" if there is no such folder */
{
    char name[100], dir[LPATH];
    const char *home = getenv("HOME"), *xdg = getenv("XDG_DATA_HOME");
    snprintf(name, sizeof name, "xbe-recomp-%s.desktop", g_game.id);
    out[0] = 0;
    if (i) snprintf(dir, sizeof dir, "%s", s_desktop);
    else if (xdg && *xdg == '/') pjoin(dir, xdg, "applications");
    else pjoin(dir, home ? home : "", ".local/share/applications");
    if (dir[0]) pjoin(out, dir, name);
}
static bool shortcut_there(void)
{
    char p[LPATH];
    for (int i = 0; i < 2; i++) { shortcut_path(i, p); if (p[0] && is_file(p)) return true; }
    return false;
}
static void look_at_shortcut(void)
{
    bool there = shortcut_there();
    lock();
    s.shortcut = there;
    unlock();
}
static void find_desktop(void)
{
    const char *argv[] = { "xdg-user-dir", "DESKTOP", NULL }, *home = getenv("HOME");
    char got[LPATH];
    s_desktop[0] = 0;
    if (run_capture(argv, NULL, got, sizeof got) == 0 && got[0] == '/' && (!home || strcmp(got, home)) && is_dir(got))
        snprintf(s_desktop, sizeof s_desktop, "%s", got);
    else if (home) {
        pjoin(got, home, "Desktop");
        if (is_dir(got)) snprintf(s_desktop, sizeof s_desktop, "%s", got);
    }
}
/* A path as the Exec line has it: in quotes, what is special there escaped, and each \ doubled once more for the file */
static void exec_quoted(const char *path, char *out, size_t cap)
{
    size_t n = 0;
    out[n++] = '"';
    for (const char *c = path; *c && n + 8 < cap; c++) {
        if (*c == '\\') { memcpy(out + n, "\\\\\\\\", 4); n += 4; continue; }
        if (strchr("\"`$", *c)) { out[n++] = '\\'; out[n++] = '\\'; }
        if (*c == '%') out[n++] = '%';
        out[n++] = *c;
    }
    out[n++] = '"';
    out[n] = 0;
}

static bool do_shortcut(void)
{
    char exe[LPATH], dir[LPATH], icon[LPATH], from[LPATH], quoted[LPATH * 4], b[LPATH * 6], p[LPATH];
    bool made = false;
    status("Making the shortcut");
    if (!copy_launcher(exe, dir)) FAIL("The launcher could not be copied to %s.", dir);
    pjoin(icon, s_dir, "icon.png");
    if (makes_art()) {                           /* the game's own, if the player has shown it */
        char script[LPATH], out[LPATH];
        pjoin3(script, s_config, g_game.steam_art, "make.py");
        pjoin(out, s_dir, "art-new");
        clean_dir(out);
        const char *argv[] = { "python3", "-I", script, out, s_install, s_prefix, "icon", NULL };
        pjoin(from, out, "icon.png");
        made = run(argv, NULL, &s_cancel) == 0 && copy_file(from, icon);
        remove_tree(out);
    }
    if (!made && !is_file(icon)) {               /* else the launcher's */
        char data[LPATH];
        pjoin(data, dir, "data");
        s_ntheme = 0;
        pjoin(p, data, "theme.ini");
        s_icon[0] = 0;
        read_ini(p, icon_key);
        pjoin(from, data, s_icon);
        if (!s_icon[0] || !copy_file(from, icon)) icon[0] = 0;
    }
    if (s_cancel) return false;
    exec_quoted(exe, quoted, sizeof quoted);
    int n = snprintf(b, sizeof b, "[Desktop Entry]\nType=Application\nName=%s\nExec=%s --start\n%s%s%sTerminal=false\nCategories=Game;\n",
                     g_game.name, quoted, icon[0] ? "Icon=" : "", icon, icon[0] ? "\n" : "");
    int count = 0;
    for (int i = 0; i < 2; i++) {
        shortcut_path(i, p);
        if (!p[0]) continue;
        char *slash = strrchr(p, '/');
        *slash = 0; make_dirs(p); *slash = '/';
        if (!write_file(p, b, (size_t)n) || chmod(p, 0755) != 0) { logf_("Could not write %s", p); continue; }
        count++;
        if (i) {                                 /* GNOME asks for this before it starts one from the desktop */
            const char *argv[] = { "gio", "set", p, "metadata::trusted", "true", NULL };
            char got[200];
            run_capture(argv, NULL, got, sizeof got);
        }
    }
    look_at_shortcut();
    if (!count) FAIL("The shortcut could not be made. The Log page has the details.");
    status(s_desktop[0] ? "The shortcut is on your desktop and in your menu." : "The shortcut is in your menu.");
    return true;
}

static void remove_shortcut(void)
{
    char p[LPATH];
    for (int i = 0; i < 2; i++) { shortcut_path(i, p); if (p[0]) remove_file(p); }
    pjoin(p, s_dir, "icon.png");
    remove_file(p);
    drop_copy();
    look_at_shortcut();
}
static bool do_unshortcut(void)
{
    remove_shortcut();
    status("The shortcut is gone.");
    return true;
}

/* ---- uninstalling ---- */
/* The player's own in a port's folder, as the XBE Recomp runtime names them: the game's files, saves, settings, music */
static bool players_own(const char *name)
{
    static const char *const own[] = { "assets", "saves", "hdd", "settings.toml", "soundtracks", "textures" };
    for (size_t i = 0; i < sizeof own / sizeof *own; i++) if (!strcasecmp(name, own[i])) return true;
    return false;
}
static bool s_un_ok, s_un_all, s_un_own;
/* and what it makes there itself */
static bool ports_own(const char *name)
{
    static const char *const made[] = { "shader_cache", "shadercache", "shader_lists", "pipeline_lists", "shaders.list",
        "pipelines.list", "programs.dat", "CrashDumps", "launcher-installed.txt", FILES_LIST };
    /* names others have too: only in a folder made for the game */
    static const char *const common[] = { "logs", "capture", "update", "tools" };
    for (size_t i = 0; i < sizeof made / sizeof *made; i++) if (!strcasecmp(name, made[i])) return true;
    for (size_t i = 0; s_un_own && i < sizeof common / sizeof *common; i++) if (!strcasecmp(name, common[i])) return true;
    return false;
}
static char *s_un_list;
static bool in_list(const char *name)
{
    size_t n = strlen(name);
    for (const char *p = s_un_list; p && (p = strstr(p, name)); p += n)
        if ((p == s_un_list || p[-1] == '\n') && p[n] == '\n') return true;
    return false;
}
static void uninstall_cb(const char *name, bool isdir, void *u)
{
    char p[LPATH];
    (void)isdir; (void)u;
    pjoin(p, s_install, name);
    if (players_own(name)) {
        if (!strcasecmp(name, "textures")) { char g[LPATH]; pjoin(g, p, "generated"); remove_tree(g); }
        rmdir(p);                                /* only goes if there is nothing in it */
    } else if ((s_un_all || in_list(name) || ports_own(name) || !strcmp(name, g_game.exe)) && !remove_tree(p)) {
        logf_("Could not remove %s", p);
        s_un_ok = false;
    }
}

static bool do_uninstall(void)
{
    if (!has_port(s_install)) FAIL("%s is not installed.", g_game.name);
    if (game_open()) FAIL("%s is still running. Close it first.", g_game.name);
    status("Uninstalling %s", g_game.name);
    end_programs();
    char p[LPATH], usual[LPATH];
    pjoin(p, s_install, FILES_LIST);
    s_un_list = read_file(p, NULL);
    /* installed before there was a list: all of it, if the folder is the launcher's own */
    pjoin(usual, s_dir, "game");
    snprintf(p, sizeof p, "/%.*s", (int)strcspn(g_game.exe, "."), g_game.exe);
    s_un_own = !strcmp(s_install, usual) || ends(s_install, p);
    s_un_all = !s_un_list && !strcmp(s_install, usual);
    s_un_ok = true;
    list_dir(s_install, uninstall_cb, NULL);
    free(s_un_list);
    s_un_list = NULL;
    remove_tree(s_prefix);
    rmdir(s_install);
    remove_shortcut();                           /* it would start nothing */
    read_installed();
    if (!s_un_ok) FAIL("Some files could not be removed. The Log page has the details.");
    if (is_dir(s_install)) status("Uninstalled. Your own files are still in the install folder.");
    else status("Uninstalled");
    return true;
}

static bool do_stop(void)
{
    status("Closing %s", g_game.name);
    end_programs();
    look_for_game();
    status("Ready");
    return true;
}

/* ---- the jobs ---- */
/* The GE-Proton to use: the one picked, or what latest is now */
static bool wanted(char *tag, size_t cap)
{
    SDL_LockMutex(s_mx);
    snprintf(tag, cap, "%s", strcmp(s.selected, "latest") ? s.selected : s.latest);
    SDL_UnlockMutex(s_mx);
    if (!tag[0]) FAIL("No GE-Proton is installed, and GitHub could not be reached to get one.");
    return true;
}

static bool do_refresh(bool force)
{
    status("Looking for new versions");
    refresh_port(force);
    refresh_proton(force);
    SDL_LockMutex(s_mx);
    bool off = s.offline;
    SDL_UnlockMutex(s_mx);
    if (off) FAIL("GitHub could not be reached. What is already installed can still be played.");
    status("Ready");
    return true;
}

static bool do_install(void)
{
    char tag[64], umu[LPATH];
    if (!install_port() || !install_umu(umu) || !wanted(tag, sizeof tag) || !install_proton(tag)) return false;
    refresh_proton(false);
    status("Installed");
    return true;
}

static bool do_play(void)
{
    char tag[64], umu[LPATH], proton[LPATH], exe[LPATH], id[80];
    look_for_game();
    if (game_open()) FAIL("%s is still running. Close it to play again.", g_game.name);
    if (!wanted(tag, sizeof tag) || !install_umu(umu) || !install_proton(tag)) return false;
    end_programs();                              /* umu would wait for what is left of the last time, for ever perhaps */
    refresh_proton(false);
    if (!proton_dir(tag, proton)) FAIL("%s is missing.", tag);
    pjoin(exe, s_install, g_game.exe);
    if (!is_file(exe)) FAIL("%s is not installed.", g_game.name);
    make_dirs(s_prefix);
    snprintf(id, sizeof id, "umu-%s", g_game.id);
    set_env("WINEPREFIX", s_prefix);
    set_env("PROTONPATH", proton);
    set_env("GAMEID", id);
    for (int i = 0; i < g_game.nenv; i++) {
        char k[256], *e;
        strcpy(k, g_game.env[i]);
        e = strchr(k, '=');
        *e = 0;
        if (!getenv(k)) set_env(k, e + 1);       /* Steam's launch options win */
    }
    if (s_cancel) return false;
    status("Playing with %s", tag);
    SDL_AtomicSet(&s_running, 1);
    run_keep_overlay = true;
    const char *argv[] = { umu, exe, NULL };
    s_seen = s_looked = 0;
    run_wait_on = game_goes_on;
    int r = run(argv, s_install, &s_cancel);
    run_wait_on = NULL;
    run_keep_overlay = false;
    end_programs();
    SDL_AtomicSet(&s_running, 0);
    read_installed();                            /* it may have updated itself */
    if (r != 0 && s_no_net) FAIL("The game closed with an error (%d). The details are in %s", r, s_log);
    if (r != 0) FAIL("The game closed with an error (%d). The Log page has the details.", r);
    status("Ready");
    return true;
}

/* Straight into the game, for Steam and the shortcut */
static bool do_start(void)
{
    if (!has_port(s_install)) FAIL("%s is not installed. Open the launcher to install it.", g_game.name);
    s_no_net = true;
    refresh_proton(false);
    return do_play();
}

static int job_thread(void *u)
{
    bool ok = false;
    (void)u;
    switch (s_job) {
    case JOB_REFRESH: ok = do_refresh(false); break;
    case JOB_MORE:    s_pages++; status("Looking for older versions"); ok = refresh_proton(false);
                      status(ok ? "Ready" : "GitHub could not be reached."); break;
    case JOB_INSTALL: ok = do_install(); break;
    case JOB_PLAY:    ok = do_play(); break;
    case JOB_MOVE:    ok = do_move(); break;
    case JOB_STEAM:   ok = do_steam(); look_at_steam(); break;
    case JOB_STEAM_START: ok = do_steam_start(); look_at_steam(); break;
    case JOB_UNSTEAM: ok = do_unsteam(); break;
    case JOB_UNINSTALL: ok = do_uninstall(); break;
    case JOB_STOP:    ok = do_stop(); break;
    case JOB_SHORTCUT: ok = do_shortcut(); break;
    case JOB_UNSHORTCUT: ok = do_unshortcut(); break;
    case JOB_START:   ok = do_start(); break;
    }
    if (s_cancel) status("Stopped");
    SDL_AtomicSet(&s_result, s_cancel ? 2 : ok);
    SDL_AtomicSet(&s_busy, 0);
    return 0;
}

bool job_start(int job)
{
    if (job_busy()) return false;
    s_job = job;
    s_cancel = 0;
    SDL_AtomicSet(&s_result, -1);
    SDL_AtomicSet(&s_busy, 1);
    SDL_Thread *t = SDL_CreateThread(job_thread, "job", NULL);
    if (!t) { SDL_AtomicSet(&s_busy, 0); return false; }
    SDL_DetachThread(t);
    return true;
}

void set_selected(const char *tag)
{
    lock();
    snprintf(s.selected, sizeof s.selected, "%s", tag);
    save_settings();
    unlock();
}

bool launcher_init(char *err, size_t cap)
{
    char p[LPATH];
    const char *e = getenv("XBE_LAUNCHER_GAME"), *home = getenv("HOME"), *xdg = getenv("XDG_DATA_HOME");
    s_mx = SDL_CreateMutex();
    log_init();
    SDL_AtomicSet(&s_result, -1);
    exe_dir(s_base);
    if (e && *e) snprintf(p, sizeof p, "%s", e); else {
        pjoin(p, s_base, "data/game.ini");
        if (!is_file(p)) pjoin(p, s_base, "game.ini");
    }
    snprintf(s_config, sizeof s_config, "%s", p);
    char *slash = strrchr(s_config, '/');
    if (slash) *slash = 0; else strcpy(s_config, ".");
    if (!is_file(p)) { snprintf(err, cap, "%s was not found. Unpack the whole download, not just the launcher.", p); return false; }
    read_ini(p, game_key);
    if (!g_game.name[0] || !plain_name(g_game.id) || !g_game.exe[0] || strchr(g_game.exe, '/') || !g_game.asset[0]) {
        snprintf(err, cap, "%s needs name, id, exe and asset.", p);
        return false;
    }
    if (xdg && *xdg == '/') pjoin(s_data, xdg, "xbe-recomp");
    else if (home) pjoin(s_data, home, ".local/share/xbe-recomp");
    else { snprintf(err, cap, "HOME is not set."); return false; }
    pjoin3(s_dir, s_data, "games", g_game.id);
    pjoin(s_install, s_dir, "game");
    pjoin(s_prefix, s_dir, "prefix");
    pjoin(s_settings, s_dir, "launcher.ini");
    pjoin(p, s_data, "cache");
    make_dirs(p);
    pjoin(p, s_data, "proton");
    make_dirs(p);
    if (!make_dirs(s_dir)) { snprintf(err, cap, "%s could not be made.", s_dir); return false; }
    /* the log is beside the launcher the player unpacked, the one before in its data; without a place there, or for the
     * copy Steam and the shortcut start, with the launcher's own files */
    char old[LPATH], was[LPATH];
    pjoin(p, s_base, "data");
    pjoin(was, s_dir, "launcher.log.old");
    if (!strncmp(s_base, s_dir, strlen(s_dir)) || strcmp(p, s_config) || access(s_base, W_OK) || access(p, W_OK)) {
        pjoin(s_log, s_dir, "launcher.log");
        snprintf(old, sizeof old, "%s", was);
    } else {
        pjoin(s_log, s_base, "launcher.log");
        pjoin(old, p, "launcher.log.old");
    }
    log_file_open(s_log, old);
    strcpy(s.selected, "latest");
    read_ini(s_settings, setting_key);
    if (strcmp(s.selected, "latest") && !plain_name(s.selected)) strcpy(s.selected, "latest");
    snprintf(s.install, sizeof s.install, "%s", s_install);
    read_installed();
    logf_("%s: %s", g_game.name, s_install);
    logf_("Launcher of %s", __DATE__);
    look_at_steam();
    find_desktop();
    look_at_shortcut();
    look_for_game();
    key_path(p);
    s.has_key = is_file(p);
    /* a newer download of the launcher takes the place of the copy Steam and the shortcut start */
    pjoin(p, s_dir, "launcher/launcher");
    if (is_file(p)) { char exe[LPATH], dir[LPATH]; if (!copy_launcher(exe, dir)) logf_("The copy Steam and the shortcut start could not be updated"); }
    return true;
}
