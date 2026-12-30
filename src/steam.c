#include "steam.h"

#include <ctype.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

/* ---- accounts ---- */
static const char *s_users;
static char s_best[LPATH];
static long long s_when;
static void user_cb(const char *name, bool isdir, void *u)
{
    char p[LPATH], c[LPATH];
    struct stat st;
    (void)u;
    if (!isdir || !strcmp(name, "0") || name[strspn(name, "0123456789")]) return;
    pjoin3(p, s_users, name, "config");
    if (!is_dir(p)) return;
    pjoin(c, p, "localconfig.vdf");              /* Steam writes it for whoever is signed in */
    long long t = stat(c, &st) == 0 ? (long long)st.st_mtime : 0;
    if (!s_best[0] || t > s_when) { snprintf(s_best, sizeof s_best, "%s", p); s_when = t; }
}

bool steam_config_dir(char *out)
{
    static const char *const roots[] = { ".local/share/Steam/userdata", ".steam/steam/userdata", ".steam/root/userdata" };
    const char *home = getenv("HOME");
    s_best[0] = 0;
    for (int i = 0; home && !s_best[0] && i < 3; i++) {
        char p[LPATH];
        pjoin(p, home, roots[i]);
        s_users = p;
        list_dir(p, user_cb, NULL);
    }
    if (s_best[0]) snprintf(out, LPATH, "%s", s_best);
    return s_best[0] != 0;
}

unsigned steam_appid(const char *id)
{
    uint32_t c = 0xffffffffu;                    /* CRC-32, the high bit set, as non-Steam games' numbers have it */
    char t[128];
    snprintf(t, sizeof t, "xbe-recomp-%s", id);
    for (const char *p = t; *p; p++) {
        c ^= (unsigned char)*p;
        for (int k = 0; k < 8; k++) c = c >> 1 ^ (c & 1 ? 0xedb88320u : 0);
    }
    return ~c | 0x80000000u;
}

/* ---- shortcuts.vdf: binary. A field is a type, a name and a value; type 0 is a group of fields, ended by an 8 ---- */
typedef struct { const unsigned char *p, *end; } Cur;
static const char *name_of(Cur *c)
{
    const char *n = (const char *)c->p;
    const unsigned char *z = memchr(c->p, 0, (size_t)(c->end - c->p));
    if (!z) return NULL;
    c->p = z + 1;
    return n;
}
static bool skip_value(Cur *c, int type, int depth)
{
    size_t n = 0;
    if (type == 0) {
        while (depth < 16 && c->p < c->end) {
            int t = *c->p++;
            if (t == 8) return true;
            if (!name_of(c) || !skip_value(c, t, depth + 1)) return false;
        }
        return false;
    }
    if (type == 1) return name_of(c) != NULL;
    if (type == 2 || type == 3 || type == 4 || type == 6) n = 4;
    else if (type == 7 || type == 10) n = 8;
    else return false;
    if ((size_t)(c->end - c->p) < n) return false;
    c->p += n;
    return true;
}

typedef struct { unsigned char *d; size_t n, cap; } Buf;
static void put(Buf *b, const void *d, size_t n)
{
    if (b->n + n > b->cap) { b->cap = (b->n + n) * 2 + 256; b->d = realloc(b->d, b->cap); }
    memcpy(b->d + b->n, d, n);
    b->n += n;
}
static void put_key(Buf *b, int type, const char *k)
{
    unsigned char t = (unsigned char)type;
    put(b, &t, 1);
    put(b, k, strlen(k) + 1);
}
static void put_str(Buf *b, const char *k, const char *v) { put_key(b, 1, k); put(b, v, strlen(v) + 1); }
static void put_int(Buf *b, const char *k, uint32_t v)
{
    unsigned char d[4] = { v & 255, v >> 8 & 255, v >> 16 & 255, v >> 24 };
    put_key(b, 2, k);
    put(b, d, 4);
}

/* The list without the game, and with it again if there is a name. found: whether it was there; with only that asked
 * (look), nothing is written. was: the program its entry had. */
static bool edit(const char *config, unsigned appid, const char *name, const char *exe, const char *dir, const char *icon,
                 bool look, bool *found, char *was)
{
    *found = false;
    if (was) was[0] = 0;
    char path[LPATH], bak[LPATH + 8], tmp[LPATH + 8], qexe[LPATH + 4], qdir[LPATH + 4], num[16];
    static const char head[] = "\0shortcuts";
    size_t len = 0;
    Buf o = { NULL, 0, 0 };
    int count = 0;
    const char *options = "", *tags = NULL;
    size_t tags_n = 0;
    uint32_t played = 0;
    pjoin(path, config, "shortcuts.vdf");
    unsigned char *d = (unsigned char *)read_file(path, &len);
    if (!d && is_file(path)) { logf_("%s could not be read", path); return false; }
    put(&o, head, sizeof head);
    if (d && len) {
        Cur c = { d, d + len };
        bool ok = len > sizeof head && !d[0] && !strcasecmp((char *)d + 1, "shortcuts");
        c.p += ok ? sizeof head : 0;
        /* each entry is copied as it is, but for ours */
        while (ok) {
            if (c.p >= c.end) { ok = false; break; }
            int t = *c.p++;
            if (t == 8) break;
            const unsigned char *body;
            bool ours = false;
            const char *opt = "", *tg = NULL, *ex = "";
            size_t tn = 0;
            uint32_t pl = 0;
            if (t != 0 || !name_of(&c)) { ok = false; break; }
            body = c.p;
            while (ok) {                         /* the entry's fields */
                if (c.p >= c.end) { ok = false; break; }
                int ft = *c.p++;
                if (ft == 8) break;
                const char *k = name_of(&c);
                const unsigned char *v = c.p;
                if (!k || !skip_value(&c, ft, 1)) { ok = false; break; }
                uint32_t x = ft == 2 ? v[0] | v[1] << 8 | v[2] << 16 | (uint32_t)v[3] << 24 : 0;
                if (ft == 2 && !strcasecmp(k, "appid") && x == appid) ours = true;
                if (ft == 2 && !strcasecmp(k, "LastPlayTime")) pl = x;
                if (ft == 1 && !strcasecmp(k, "LaunchOptions")) opt = (const char *)v;
                if (ft == 1 && !strcasecmp(k, "Exe")) ex = (const char *)v;
                if (ft == 0 && !strcasecmp(k, "tags")) { tg = (const char *)v; tn = (size_t)(c.p - v); }
            }
            if (!ok) break;
            if (ours) {
                *found = true; options = opt; tags = tg; tags_n = tn; played = pl;
                if (was) snprintf(was, LPATH, "%.*s", (int)strcspn(ex + (*ex == '"'), "\""), ex + (*ex == '"'));
                continue;
            }
            snprintf(num, sizeof num, "%d", count++);
            put_key(&o, 0, num);
            put(&o, body, (size_t)(c.p - body));
        }
        if (!ok) {
            logf_("%s is not as expected: leaving it alone", path);
            free(d); free(o.d);
            return false;
        }
    }
    if (look || (!name && !*found)) { free(d); free(o.d); return true; }
    if (!name) {
        put(&o, "\b\b", 2);                      /* the list, the file */
        goto write;
    }
    snprintf(num, sizeof num, "%d", count);
    snprintf(qexe, sizeof qexe, "\"%s\"", exe);
    snprintf(qdir, sizeof qdir, "\"%s\"", dir);
    put_key(&o, 0, num);
    put_int(&o, "appid", appid);
    put_str(&o, "AppName", name);
    put_str(&o, "Exe", qexe);
    put_str(&o, "StartDir", qdir);
    put_str(&o, "icon", icon);
    put_str(&o, "ShortcutPath", "");
    put_str(&o, "LaunchOptions", options);
    put_int(&o, "IsHidden", 0);
    put_int(&o, "AllowDesktopConfig", 1);
    put_int(&o, "AllowOverlay", 1);
    put_int(&o, "OpenVR", 0);
    put_int(&o, "Devkit", 0);
    put_str(&o, "DevkitGameID", "");
    put_int(&o, "DevkitOverrideAppID", 0);
    put_int(&o, "LastPlayTime", played);
    put_str(&o, "FlatpakAppID", "");
    put_key(&o, 0, "tags");
    if (tags) put(&o, tags, tags_n); else put(&o, "\b", 1);
    put(&o, "\b\b\b", 3);                        /* the entry, the list, the file */
write:
    snprintf(bak, sizeof bak, "%s.bak", path);
    snprintf(tmp, sizeof tmp, "%s.new", path);
    bool ok = (!d || write_file(bak, d, len)) && write_file(tmp, o.d, o.n) && move_path(tmp, path);
    if (!ok) logf_("%s could not be written: %s", path, strerror(errno));
    free(d);
    free(o.d);
    return ok;
}

bool steam_add(const char *config, unsigned appid, const char *name, const char *exe, const char *dir, const char *icon)
{
    bool found;
    return edit(config, appid, name, exe, dir, icon, false, &found, NULL);
}
bool steam_remove(const char *config, unsigned appid)
{
    bool found;
    return edit(config, appid, NULL, NULL, NULL, NULL, false, &found, NULL);
}
bool steam_has(const char *config, unsigned appid, char *exe)
{
    bool found;
    return edit(config, appid, NULL, NULL, NULL, NULL, true, &found, exe) && found;
}

bool steam_art(const char *config, unsigned appid, const char *kind, char *out)
{
    static const char *const ext[] = { ".png", ".jpg", ".jpeg", ".webp", ".ico" };
    char d[LPATH], n[64], p[LPATH + 8];
    pjoin(d, config, "grid");
    make_dirs(d);
    snprintf(n, sizeof n, "%u%s", appid, kind);
    pjoin(out, d, n);
    for (int i = 0; i < 5; i++) {
        snprintf(p, sizeof p, "%s%s", out, ext[i]);
        if (is_file(p)) { snprintf(out, LPATH, "%s", p); return true; }
    }
    return false;
}
