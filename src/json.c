#include "json.h"
#include <stdlib.h>
#include <string.h>

static const char *ws(const char *p) { while (*p && strchr(" \t\r\n", *p)) p++; return p; }

static const char *skip_str(const char *p)   /* at the opening quote; NULL if cut short */
{
    for (p++; *p; p++) {
        if (*p == '\\') { if (!*++p) return NULL; }
        else if (*p == '"') return p + 1;
    }
    return NULL;
}

static const char *skip(const char *p)
{
    p = ws(p);
    if (*p == '"') return skip_str(p);
    if (*p == '{' || *p == '[') {
        int depth = 0;
        while (*p) {
            if (*p == '"') { if (!(p = skip_str(p))) return NULL; continue; }
            if (*p == '{' || *p == '[') depth++;
            if ((*p == '}' || *p == ']') && !--depth) return p + 1;
            p++;
        }
        return NULL;
    }
    const char *s = p;
    while (*p && !strchr(",]} \t\r\n", *p)) p++;
    return p > s ? p : NULL;
}

const char *js_get(const char *o, const char *key)
{
    if (!o || *(o = ws(o)) != '{') return NULL;
    o = ws(o + 1);
    size_t n = strlen(key);
    while (*o == '"') {
        const char *k = o + 1, *e = skip_str(o);
        if (!e || *(e = ws(e)) != ':') return NULL;
        const char *v = ws(e + 1);
        if (!strncmp(k, key, n) && k[n] == '"') return v;
        if (!(o = skip(v)) || *(o = ws(o)) != ',') return NULL;
        o = ws(o + 1);
    }
    return NULL;
}

const char *js_first(const char *a)
{
    if (!a || *(a = ws(a)) != '[') return NULL;
    a = ws(a + 1);
    return *a && *a != ']' ? a : NULL;
}

const char *js_next(const char *e)
{
    if (!e || !(e = skip(e)) || *(e = ws(e)) != ',') return NULL;
    return ws(e + 1);
}

bool js_str(const char *v, char *out, size_t cap)
{
    size_t n = 0;
    out[0] = 0;
    if (!v || *v != '"') return false;
    for (v++; *v && *v != '"'; v++) {
        char c = *v;
        if (c == '\\') {
            c = *++v;
            if (!c) break;
            if (c == 'n') c = '\n';
            else if (c == 't') c = '\t';
            else if (c == 'u') c = '?';
        }
        if (n + 1 >= cap) { out[0] = 0; return false; }
        out[n++] = c;
    }
    out[n] = 0;
    return *v == '"';
}

bool js_true(const char *v) { return v && !strncmp(v, "true", 4); }
double js_num(const char *v) { return v ? strtod(v, NULL) : 0; }
