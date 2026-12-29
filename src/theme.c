#include "theme.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

Theme g_theme = {
    .text = { 225, 225, 230, 255 }, .dim = { 165, 165, 175, 255 }, .accent = { 255, 205, 60, 255 },
    .good = { 120, 220, 120, 255 }, .bad = { 240, 130, 110, 255 },
    .background = { 28, 28, 34, 255 }, .panel = { 20, 20, 26, 255 }, .border = { 60, 60, 70, 255 },
    .button = { 52, 52, 62, 255 }, .button_hover = { 70, 70, 84, 255 }, .button_active = { 200, 140, 20, 255 },
    .button_text = { 225, 225, 230, 255 }, .button_text_active = { 255, 255, 255, 255 },
    .font_size = 20, .rounding = 6,
};
static const char *s_dir;

static void file(char *out, const char *v)
{
    if (*v == '/') snprintf(out, LPATH, "%s", v); else pjoin(out, s_dir, v);
    if (!is_file(out)) { logf_("theme.ini: %s is not there", out); out[0] = 0; }
}

/* #rrggbb or #rrggbbaa */
static void colour(Colour *c, const char *k, const char *v)
{
    char *end;
    size_t n = strlen(v);
    unsigned long x = *v == '#' ? strtoul(v + 1, &end, 16) : 0;
    if (*v != '#' || *end || (n != 7 && n != 9)) { logf_("theme.ini: %s = %s is not a colour like #20304f", k, v); return; }
    if (n == 7) x = x << 8 | 255;
    *c = (Colour){ x >> 24 & 255, x >> 16 & 255, x >> 8 & 255, x & 255 };
}

static void box(Box *b, const char *k, const char *v)
{
    Box t;
    if (sscanf(v, "%f %f %f %f", &t.x, &t.y, &t.w, &t.h) != 4 || t.w <= 0 || t.h <= 0)
        logf_("theme.ini: %s = %s is not a place: left top width height", k, v);
    else *b = t;
}

static void key(const char *k, const char *v)
{
    Theme *t = &g_theme;
#define C(f) if (!strcmp(k, #f)) { colour(&t->f, k, v); return; }
#define B(f) if (!strcmp(k, #f)) { box(&t->f, k, v); return; }
    C(text) C(dim) C(accent) C(good) C(bad) C(background) C(panel) C(border)
    C(button) C(button_hover) C(button_active) C(button_text) C(button_text_active)
    B(title) B(tabs) B(list) B(main) B(status)
    if (!strcmp(k, "font")) file(t->font, v);
    else if (!strcmp(k, "image")) file(t->image, v);
    else if (!strcmp(k, "font_size")) { float f = (float)atof(v); if (f >= 10 && f <= 60) t->font_size = f; }
    else if (!strcmp(k, "rounding")) { float f = (float)atof(v); if (f >= 0 && f <= 30) t->rounding = f; }
    else logf_("theme.ini: nothing is called %s", k);
}

void theme_load(const char *dir)
{
    char p[LPATH];
    s_dir = dir;
    pjoin(p, dir, "theme.ini");
    read_ini(p, key);
}
