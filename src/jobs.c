#include "jobs.h"
#include "disc.h"
#include "json.h"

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
#include <unistd.h>

#define PROTON_REPO "GloriousEggroll/proton-ge-custom"
#define UMU_REPO    "Open-Wine-Components/umu-launcher"
#define PER_PAGE    30

Game g_game;
static State s;
static SDL_mutex *s_mx;
static SDL_atomic_t s_serial;
static char s_base[LPATH];                    /* where the launcher and game.ini are */
static char s_data[LPATH];                    /* shared between games: proton, umu, cache */
static char s_dir[LPATH], s_install[LPATH], s_prefix[LPATH], s_log[LPATH], s_settings[LPATH];
static int s_pages = 1;

static void lock(void)   { SDL_LockMutex(s_mx); }
static void unlock(void) { SDL_AtomicAdd(&s_serial, 1); SDL_UnlockMutex(s_mx); }
void state_get(State *o) { SDL_LockMutex(s_mx); *o = s; SDL_UnlockMutex(s_mx); }
unsigned state_serial(void) { return (unsigned)SDL_AtomicGet(&s_serial); }
const char *install_dir(void) { return s_install; }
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
static void read_ini(const char *path, void (*cb)(const char *k, const char *v))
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

static void game_key(const char *k, const char *v)
{
#define KEY(f) if (!strcmp(k, #f)) { snprintf(g_game.f, sizeof g_game.f, "%s", v); return; }
    KEY(name) KEY(id) KEY(exe) KEY(repo) KEY(asset) KEY(xbe) KEY(xbe_sha1) KEY(xbe_help) KEY(keep)
#undef KEY
    if (!strcmp(k, "prerelease")) g_game.prerelease = atoi(v) != 0;
    if (!strcmp(k, "env") && strchr(v, '=') && g_game.nenv < 32)
        snprintf(g_game.env[g_game.nenv++], sizeof g_game.env[0], "%s", v);
}

static void setting_key(const char *k, const char *v)
{
    if (!strcmp(k, "proton")) snprintf(s.selected, sizeof s.selected, "%s", v);
    if (!strcmp(k, "disc")) snprintf(s.disc, sizeof s.disc, "%s", v);
}

static void save_settings(void)
{
    char b[LPATH + 256];
    int n = snprintf(b, sizeof b, "# %s launcher\nproton = %s\ndisc = %s\n", g_game.name, s.selected, s.disc);
    if (!write_file(s_settings, b, (size_t)n)) logf_("Could not write %s", s_settings);
}

/* A name that is safe as one part of a path */
static bool plain_name(const char *t)
{
    if (!*t || *t == '.' || *t == '-') return false;
    for (; *t; t++) if (!isalnum((unsigned char)*t) && !strchr(".-_+", *t)) return false;
    return true;
}

/* ---- the player's copy of the game ---- */
static void check_disc(void)
{
    int r = DISC_NONE;
    if (s.disc[0]) {
        size_t n = 0;
        unsigned char *d = NULL;
        if (!is_file(s.disc)) r = DISC_MISSING;
        else {
            d = is_iso(s.disc) ? disc_read(s.disc, g_game.xbe, &n) : (unsigned char *)read_file(s.disc, &n);
            if (!d || n < 4 || memcmp(d, "XBEH", 4)) r = DISC_NO_XBE;
            else {
                char h[41];
                sha1_hex(d, n, h);
                r = !g_game.xbe_sha1[0] || strcasestr(g_game.xbe_sha1, h) ? DISC_OK : DISC_OTHER;
                logf_("Game files: %s, %s sha1 %s%s", s.disc, g_game.xbe, h, r == DISC_OK ? "" : " (another release)");
            }
            free(d);
        }
    }
    s.disc_ok = r;
}

/* The xbe in a folder, whatever case its name is in */
static char s_found[LPATH];
static const char *s_find_dir;
static bool s_find_iso;
static void find_cb(const char *name, bool isdir, void *u)
{
    (void)u;
    if (isdir || s_found[0]) return;
    if (s_find_iso ? is_iso(name) : !strcasecmp(name, g_game.xbe)) pjoin(s_found, s_find_dir, name);
}
static bool find_in(const char *dir)
{
    s_find_dir = dir;
    s_found[0] = 0;
    s_find_iso = false;
    list_dir(dir, find_cb, NULL);
    s_find_iso = true;
    if (!s_found[0]) list_dir(dir, find_cb, NULL);
    return s_found[0] != 0;
}

void set_disc(const char *path)
{
    char p[LPATH], full[LPATH];
    snprintf(p, sizeof p, "%s", path);
    if (is_dir(p) && find_in(p)) snprintf(p, sizeof p, "%s", s_found);
    lock();
    snprintf(s.disc, sizeof s.disc, "%s", realpath(p, full) ? full : p);
    check_disc();
    save_settings();
    unlock();
}

/* The port looks in its assets folder first: links there to the player's files, which stay where they are. Real files
 * a player has put in assets are left alone. */
static bool s_link_ok;
static void unlink_cb(const char *name, bool isdir, void *u)
{
    char p[LPATH];
    struct stat st;
    (void)isdir;
    pjoin(p, u, name);
    if (lstat(p, &st) == 0 && S_ISLNK(st.st_mode)) unlink(p);
}
typedef struct { const char *from, *to; } LinkDirs;
static void link_cb(const char *name, bool isdir, void *u)
{
    LinkDirs *l = u;
    char a[LPATH], b[LPATH];
    (void)isdir;
    pjoin(a, l->from, name);
    /* the port opens it by the name it knows */
    pjoin(b, l->to, strcasecmp(name, g_game.xbe) ? name : g_game.xbe);
    if (symlink(a, b) != 0 && errno != EEXIST) { logf_("Could not link %s: %s", b, strerror(errno)); s_link_ok = false; }
}
static bool link_game(const State *st)
{
    char assets[LPATH], from[LPATH];
    pjoin(assets, s_install, "assets");
    make_dirs(assets);
    list_dir(assets, unlink_cb, assets);
    snprintf(from, sizeof from, "%s", st->disc);
    char *name = strrchr(from, '/');
    if (!name) return false;
    *name++ = 0;
    LinkDirs l = { *from ? from : "/", assets };
    s_link_ok = true;
    if (is_iso(st->disc)) link_cb(name, false, &l);
    else list_dir(l.from, link_cb, &l);
    /* Steam's container shares the home folder; a game elsewhere (an SD card) has to be named */
    const char *old = getenv("PRESSURE_VESSEL_FILESYSTEMS_RO");
    char share[LPATH * 2];
    if (!old || !strstr(old, l.from)) {
        snprintf(share, sizeof share, "%s%s%s", old ? old : "", old && *old ? ":" : "", l.from);
        set_env("PRESSURE_VESSEL_FILESYSTEMS_RO", share);
    }
    return s_link_ok;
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
    if (force || !fresh) {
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
        if (!d) { pjoin(p, s_dir, "installed.txt"); d = read_file(p, NULL); }
        if (d) trim_v(d, v, sizeof v);
        if (!v[0]) strcpy(v, "installed");
        free(d);
    }
    lock();
    snprintf(s.installed, sizeof s.installed, "%s", v);
    unlock();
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
    list_dir(out, merge_cb, &m);
    if (!m.ok) FAIL("Some files of %s could not be replaced. Is it still running?", g_game.name);
    trim_v(p.tag, v, sizeof v);
    pjoin(f, s_dir, "installed.txt");
    write_file(f, v, strlen(v));
    remove_tree(work);
    read_installed();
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
    State *st = malloc(sizeof *st);
    state_get(st);
    bool have = st->disc_ok == DISC_OK || st->disc_ok == DISC_OTHER;
    bool linked = have && link_game(st);
    free(st);
    if (!have) FAIL("Choose your copy of the game first.");
    if (!linked) FAIL("Your game files could not be linked into %s.", s_install);
    if (!wanted(tag, sizeof tag) || !install_umu(umu) || !install_proton(tag)) return false;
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
    int r = run(argv, s_install, &s_cancel);
    run_keep_overlay = false;
    SDL_AtomicSet(&s_running, 0);
    read_installed();                            /* it may have updated itself */
    if (r != 0) FAIL("The game closed with an error (%d). The Log page has the details.", r);
    status("Ready");
    return true;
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
    if (e && *e) snprintf(p, sizeof p, "%s", e); else pjoin(p, s_base, "game.ini");
    strcpy(g_game.xbe, "default.xbe");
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
    pjoin(s_log, s_dir, "launcher.log");
    pjoin(s_settings, s_dir, "launcher.ini");
    pjoin(p, s_data, "cache");
    make_dirs(p);
    pjoin(p, s_data, "proton");
    make_dirs(p);
    if (!make_dirs(s_dir)) { snprintf(err, cap, "%s could not be made.", s_dir); return false; }
    log_file_open(s_log);
    strcpy(s.selected, "latest");
    read_ini(s_settings, setting_key);
    if (strcmp(s.selected, "latest") && !plain_name(s.selected)) strcpy(s.selected, "latest");
    /* a copy put beside the launcher is found by itself */
    if (!s.disc[0] && find_in(s_base)) snprintf(s.disc, sizeof s.disc, "%s", s_found);
    check_disc();
    read_installed();
    logf_("%s: %s", g_game.name, s_dir);
    return true;
}
