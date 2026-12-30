/* The launcher's window: pick a GE-Proton, install, play. Drawn with Nuklear on SDL2.
 * What it says about the game comes from game.ini (jobs.c), how it looks from theme.ini (theme.c). */
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SDL_MAIN_HANDLED
#include <SDL.h>

#define NK_INCLUDE_FIXED_TYPES
#define NK_INCLUDE_STANDARD_IO
#define NK_INCLUDE_STANDARD_VARARGS
#define NK_INCLUDE_DEFAULT_ALLOCATOR
#define NK_INCLUDE_VERTEX_BUFFER_OUTPUT
#define NK_INCLUDE_FONT_BAKING
#define NK_INCLUDE_DEFAULT_FONT
#define NK_IMPLEMENTATION
#define NK_SDL_RENDERER_IMPLEMENTATION
static void focus_hook(float x, float y, float w, float h, int kind, float frac, float step);
#define NK_FOCUS_HOOK(r, kind, frac, step) focus_hook((r).x, (r).y, (r).w, (r).h, kind, frac, step)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wsign-compare"
#include "nuklear.h"
#include "nuklear_sdl_renderer.h"
#pragma GCC diagnostic pop

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wsign-compare"
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#include "stb_image.h"
#pragma GCC diagnostic pop

#include "jobs.h"
#include "theme.h"
#include "util.h"

enum { TAB_PLAY, TAB_STEAM, TAB_LOG, TAB_COUNT };
static const char *const TAB_NAMES[TAB_COUNT] = { "Install", "Steam", "Log" };
static int s_tab = TAB_PLAY;
static State s;                       /* this frame's copy */
static int s_show = 10;               /* how many GE-Proton releases the list shows */
static bool s_play_pressed;
static char s_path_edit[LPATH], s_key_edit[128];
static bool s_key_bad;
static float s_row = 34;              /* row height, from the font */
static struct nk_color nkc(Colour c) { return nk_rgba(c.r, c.g, c.b, c.a); }
#define C_OK   nkc(g_theme.good)
#define C_BAD  nkc(g_theme.bad)
#define C_DIM  nkc(g_theme.dim)
#define C_HEAD nkc(g_theme.accent)

#include "pad.h"

/* The theme's pictures. Each is optional, and without it the part is drawn plain */
typedef struct { SDL_Texture *t; int w, h; } Pic;
static Pic s_image, s_button, s_button_lit, s_bar, s_bar_lit, s_lamp, s_lamp_lit, s_needle, s_field;

static Pic load_pic(SDL_Renderer *ren, const char *path)
{
    Pic p = { 0 };
    int n;
    if (!path[0]) return p;
    unsigned char *d = stbi_load(path, &p.w, &p.h, &n, 4);
    if (!d) { logf_("theme.ini: %s could not be read: %s", path, stbi_failure_reason()); return p; }
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");
    SDL_Surface *f = SDL_CreateRGBSurfaceWithFormatFrom(d, p.w, p.h, 32, p.w * 4, SDL_PIXELFORMAT_RGBA32);
    p.t = f ? SDL_CreateTextureFromSurface(ren, f) : NULL;
    if (!p.t) logf_("theme.ini: %s could not be shown: %s", path, SDL_GetError());
    SDL_FreeSurface(f);
    stbi_image_free(d);
    return p;
}
static void load_pics(SDL_Renderer *ren)
{
    const Theme *k = &g_theme;
    s_image = load_pic(ren, k->image);
    s_button = load_pic(ren, k->button_image);
    s_button_lit = load_pic(ren, k->button_image_lit);
    s_bar = load_pic(ren, k->bar_image);
    s_bar_lit = load_pic(ren, k->bar_image_lit);
    s_lamp = load_pic(ren, k->lamp_image);
    s_lamp_lit = load_pic(ren, k->lamp_image_lit);
    s_needle = load_pic(ren, k->needle_image);
    s_field = load_pic(ren, k->field_image);
}
static void free_pics(void)
{
    Pic *all[] = { &s_image, &s_button, &s_button_lit, &s_bar, &s_bar_lit, &s_lamp, &s_lamp_lit, &s_needle, &s_field };
    for (int i = 0; i < 9; i++) if (all[i]->t) SDL_DestroyTexture(all[i]->t);
}

/* A picture as high as r. Its two ends, each as wide as it is high, keep their shape; what is between is fitted */
static void draw_long(struct nk_command_buffer *cb, struct nk_rect r, const Pic *p, struct nk_color tint)
{
    float w = (float)p->w, h = (float)p->h, end;
    if (!p->t || w <= h * 2) return;
    /* on whole pixels, or a line shows where they meet */
    r = nk_rect((float)(int)r.x, (float)(int)r.y, (float)(int)r.w, (float)(int)r.h);
    end = (float)(int)(r.h * 2 < r.w ? r.h : r.w / 2);
    struct nk_image a = nk_subimage_ptr(p->t, (nk_ushort)p->w, (nk_ushort)p->h, nk_rect(0, 0, h, h));
    struct nk_image b = nk_subimage_ptr(p->t, (nk_ushort)p->w, (nk_ushort)p->h, nk_rect(h, 0, w - h * 2, h));
    struct nk_image c = nk_subimage_ptr(p->t, (nk_ushort)p->w, (nk_ushort)p->h, nk_rect(w - h, 0, h, h));
    nk_draw_image(cb, nk_rect(r.x, r.y, end, r.h), &a, tint);
    nk_draw_image(cb, nk_rect(r.x + end, r.y, r.w - end * 2, r.h), &b, tint);
    nk_draw_image(cb, nk_rect(r.x + r.w - end, r.y, end, r.h), &c, tint);
}

/* A label as the buttons have it */
static const char *shown(const char *t)
{
    static char b[200];
    snprintf(b, sizeof b, "%s", t);
    if (g_theme.capitals) for (char *c = b; *c; c++) if (*c >= 'a' && *c <= 'z') *c = (char)(*c - 32);
    return b;
}

/* With pictures the one that A or a click would press is lit: the one pointed at, else the page's main one */
static bool s_pointed, s_was_pointed, s_focus_lit;
static bool pointed_at(struct nk_context *ctx, struct nk_rect r)
{
    if (s_pad_mode && s_have_focus) {
        float dx = r.x + r.w / 2 - cxf(&s_focus), dy = r.y + r.h / 2 - cyf(&s_focus);
        if (dx * dx + dy * dy > 9) return false;
        s_focus_lit = true;
    } else if (!nk_widget_is_hovered(ctx)) return false;
    return s_pointed = true;
}

/* a green check, a red X, a small spinner while it is being made, or a dot: nothing wrong, nothing to do */
enum { M_NO, M_OK, M_WORKING, M_NOTE };
static void mark(struct nk_context *ctx, int m)
{
    struct nk_rect r;
    if (!nk_widget(&r, ctx)) return;
    struct nk_command_buffer *cb = nk_window_get_canvas(ctx);
    float sz = r.h * 0.55f, cx = r.x + sz * 0.7f, cy = r.y + r.h / 2;
    if (m == M_WORKING) {
        float a = (float)(SDL_GetTicks() % 1000) / 1000.0f * 6.2831853f;
        nk_stroke_arc(cb, cx, cy, sz * 0.45f, a, a + 4.2f, 3.0f, C_HEAD);
    } else if (m == M_NOTE) {
        nk_fill_circle(cb, nk_rect(cx - sz * 0.2f, cy - sz * 0.2f, sz * 0.4f, sz * 0.4f), C_HEAD);
    } else if (m == M_OK) {
        nk_stroke_line(cb, cx - sz * 0.45f, cy, cx - sz * 0.1f, cy + sz * 0.35f, 3.0f, C_OK);
        nk_stroke_line(cb, cx - sz * 0.1f, cy + sz * 0.35f, cx + sz * 0.5f, cy - sz * 0.4f, 3.0f, C_OK);
    } else {
        nk_stroke_line(cb, cx - sz * 0.4f, cy - sz * 0.4f, cx + sz * 0.4f, cy + sz * 0.4f, 3.0f, C_BAD);
        nk_stroke_line(cb, cx - sz * 0.4f, cy + sz * 0.4f, cx + sz * 0.4f, cy - sz * 0.4f, 3.0f, C_BAD);
    }
}

static bool button_(struct nk_context *ctx, const char *label, bool enabled, bool main)
{
    if (s_button.t) {
        struct nk_rect at = nk_widget_bounds(ctx);
        bool lit = pointed_at(ctx, at) || (main && !s_was_pointed && !s_pad_mode);
        lit = lit && enabled && s_button_lit.t;
        draw_long(nk_window_get_canvas(ctx), at, lit ? &s_button_lit : &s_button, nk_rgba(255, 255, 255, enabled ? 255 : 130));
        ctx->style.button.text_normal = ctx->style.button.text_hover = nkc(lit ? g_theme.button_text_active : g_theme.button_text);
    }
    if (!enabled) nk_widget_disable_begin(ctx);
    bool r = nk_button_label(ctx, shown(label)) && enabled;
    if (!enabled) nk_widget_disable_end(ctx);
    return r;
}

static bool button(struct nk_context *ctx, const char *label, bool enabled) { return button_(ctx, label, enabled, false); }

/* one of a list to pick from: a circle, or the theme's lamp */
static bool option(struct nk_context *ctx, const char *label, bool on)
{
    struct nk_rect at = nk_widget_bounds(ctx), clip = nk_window_get_content_region(ctx);
    bool r = nk_option_label(ctx, label, on), seen = at.y < clip.y + clip.h && at.y + at.h > clip.y;
    const Pic *p = on && s_lamp_lit.t ? &s_lamp_lit : &s_lamp;
    if (s_lamp.t && seen) {
        float h = ctx->style.font->height, side = h * 1.45f;
        struct nk_image i = nk_image_ptr(p->t);
        nk_draw_image(nk_window_get_canvas(ctx), nk_rect(at.x + (h - side) / 2 + 2, at.y + (at.h - side) / 2, side, side), &i,
                      nk_rgb(255, 255, 255));
    }
    return r;
}

/* a line to type in */
static nk_flags field(struct nk_context *ctx, char *text, int cap, nk_plugin_filter filter)
{
    draw_long(nk_window_get_canvas(ctx), nk_widget_bounds(ctx), &s_field, nk_rgb(255, 255, 255));
    return nk_edit_string_zero_terminated(ctx, NK_EDIT_FIELD | NK_EDIT_SIG_ENTER, text, cap, filter);
}

static void spacer(struct nk_context *ctx, float h)
{
    nk_layout_row_dynamic(ctx, h, 1);
    nk_spacing(ctx, 1);
}

/* a mark, what it is, how it stands */
static void line(struct nk_context *ctx, const char *what, int m, const char *text)
{
    nk_layout_row_begin(ctx, NK_DYNAMIC, s_row, 3);
    nk_layout_row_push(ctx, 0.05f);
    mark(ctx, m);
    nk_layout_row_push(ctx, 0.23f);
    nk_label(ctx, what, NK_TEXT_LEFT);
    nk_layout_row_push(ctx, 0.72f);
    nk_label_colored(ctx, text, NK_TEXT_LEFT, m == M_OK || m == M_NOTE ? C_DIM : m == M_WORKING ? C_HEAD : C_BAD);
    nk_layout_row_end(ctx);
}

static bool have_update(void)
{
    return s.installed[0] && s.available[0] && strcmp(s.available, "bundled") && strcmp(s.installed, s.available);
}

/* The panels behind the list and the log are drawn over the window's own background */
static bool panel_begin(struct nk_context *ctx, const char *name)
{
    nk_style_push_style_item(ctx, &ctx->style.window.fixed_background, nk_style_item_color(nkc(g_theme.panel)));
    return nk_group_begin(ctx, name, NK_WINDOW_BORDER);
}
static void panel_end(struct nk_context *ctx, bool open)
{
    if (open) nk_group_end(ctx);
    nk_style_pop_style_item(ctx);
}

/* GE-Proton: latest, then the newest releases, then a button for older ones */
static void proton_list(struct nk_context *ctx, float h)
{
    nk_layout_row_dynamic(ctx, s_row, 1);
    nk_label_colored(ctx, "GE-Proton version", NK_TEXT_LEFT, C_HEAD);
    nk_layout_row_dynamic(ctx, h - s_row - 22, 1);
    bool open = panel_begin(ctx, "proton");
    if (!open) { panel_end(ctx, false); return; }
    char t[200];
    bool busy = job_busy() && job_current() != JOB_REFRESH && job_current() != JOB_MORE;
    nk_layout_row_dynamic(ctx, s_row, 1);
    if (busy) nk_widget_disable_begin(ctx);
    if (s.latest[0]) snprintf(t, sizeof t, "Latest (%s)", s.latest); else snprintf(t, sizeof t, "Latest");
    if (option(ctx, t, !strcmp(s.selected, "latest")) && strcmp(s.selected, "latest")) set_selected("latest");
    bool seen = !strcmp(s.selected, "latest");
    for (int i = 0; i < s.nproton; i++) {
        const Proton *p = &s.proton[i];
        bool sel = !strcmp(s.selected, p->tag);
        if (i >= s_show && !sel) continue;       /* the one picked always shows */
        seen |= sel;
        snprintf(t, sizeof t, "%s%s", p->tag, p->installed ? "   (installed)" : "");
        if (option(ctx, t, sel) && !sel) set_selected(p->tag);
    }
    if (!seen) option(ctx, s.selected, true);
    if (busy) nk_widget_disable_end(ctx);
    if (s.nproton > s_show || s.more) {
        if (button(ctx, "Show older versions", !job_busy())) {
            s_show += 10;
            if (s_show > s.nproton && s.more) job_start(JOB_MORE);
        }
    }
    scroll_region_mark(ctx);
    panel_end(ctx, true);
}

/* the player's SteamGridDB key */
static void key_row(struct nk_context *ctx, bool busy)
{
    nk_layout_row_dynamic(ctx, s_row, 1);
    nk_label_colored(ctx, s_key_bad ? "That is not a SteamGridDB key." : s.has_key ? "Artwork comes from SteamGridDB, with your key."
                     : makes_art() ? "Made from your game. For SteamGridDB's instead, give your free key."
                     : "For artwork, give your free SteamGridDB key. It works without one too.", NK_TEXT_LEFT, s_key_bad ? C_BAD : C_DIM);
    nk_layout_row_begin(ctx, NK_DYNAMIC, s_row, 3);
    if (s.has_key) {
        nk_layout_row_push(ctx, 0.3f);
        if (button(ctx, "Forget key", !busy)) set_key("");
    } else {
        nk_layout_row_push(ctx, 0.6f);
        nk_flags ev = field(ctx, s_key_edit, sizeof s_key_edit, nk_filter_ascii);
        nk_layout_row_push(ctx, 0.2f);
        if ((button(ctx, "Save key", s_key_edit[0] && !busy) || (ev & NK_EDIT_COMMITED)) && s_key_edit[0] && !busy) {
            s_key_bad = !set_key(s_key_edit);
            if (!s_key_bad) memset(s_key_edit, 0, sizeof s_key_edit);
        }
        nk_layout_row_push(ctx, 0.2f);
        if (button(ctx, "Get a key", true)) open_url("https://www.steamgriddb.com/profile/preferences/api");
    }
    nk_layout_row_end(ctx);
}

/* installing, playing, and where it is */
static void tab_play(struct nk_context *ctx)
{
    static bool ask;                             /* whether to uninstall */
    char t[300];
    bool busy = job_busy();
    bool looking = job_current() == JOB_REFRESH;
    if (have_update()) snprintf(t, sizeof t, "%s installed, %s is out", s.installed, s.available);
    else if (s.installed[0]) snprintf(t, sizeof t, "%s", s.installed);
    else if (s.available[0]) snprintf(t, sizeof t, "not installed (%s is ready to install)", s.available);
    else snprintf(t, sizeof t, looking ? "looking for the newest version" : "not installed, and no release was found");
    line(ctx, "Port", s.installed[0] ? M_OK : s.available[0] ? M_NOTE : looking ? M_WORKING : M_NO, t);

    const char *tag = strcmp(s.selected, "latest") ? s.selected : s.latest;
    bool have = false;
    for (int i = 0; i < s.nproton; i++) have |= !strcmp(s.proton[i].tag, tag) && s.proton[i].installed;
    if (!tag[0]) snprintf(t, sizeof t, looking ? "looking for the newest version" : "none found");
    else snprintf(t, sizeof t, "%s%s", tag, have ? "" : ", downloaded when it is needed");
    line(ctx, "GE-Proton", have ? M_OK : tag[0] ? M_NOTE : looking ? M_WORKING : M_NO, t);

    spacer(ctx, 10);
    nk_layout_row_dynamic(ctx, s_row * 1.8f, 1);
    bool can = !busy || looking;
    if (!s.installed[0]) {
        if (button_(ctx, "INSTALL", !busy && s.available[0], true)) job_start(JOB_INSTALL);
    } else if (s.open && !busy) {                /* from another launcher, or it never ended */
        snprintf(t, sizeof t, "CLOSE %s", g_game.name);
        if (button_(ctx, t, true, true)) job_start(JOB_STOP);
    } else if (button_(ctx, job_game_running() ? "PLAYING" : "PLAY", can, true) || (s_pad_play && can))
        s_play_pressed = true;
    nk_layout_row_dynamic(ctx, s_row * 1.2f, 3);
    if (s.installed[0]) {
        snprintf(t, sizeof t, have_update() ? "Update to %s" : "Reinstall", s.available);
        if (button(ctx, t, !busy && s.available[0] && !s.open)) job_start(JOB_INSTALL);
    }
    if (busy && !looking && !job_game_running()) { if (button(ctx, "Cancel", true)) job_cancel(); }
    else if (button(ctx, "Check again", !busy)) job_start(JOB_REFRESH);
    if (!s.installed[0]) ask = false;
    else if (button(ctx, "Uninstall", !busy && !s.open)) ask = !ask;
    if (ask) {
        nk_layout_row_dynamic(ctx, s_row, 1);
        snprintf(t, sizeof t, "Uninstall %s? Your saves, settings and game files stay.", g_game.name);
        nk_label_colored(ctx, t, NK_TEXT_LEFT, C_HEAD);
        nk_layout_row_dynamic(ctx, s_row * 1.2f, 3);
        if (button(ctx, "Yes, uninstall", !busy)) { ask = false; job_start(JOB_UNINSTALL); }
        if (button(ctx, "No, keep it", true)) ask = false;
    }
    if (s.open && !busy) {
        nk_layout_row_dynamic(ctx, s_row, 1);
        snprintf(t, sizeof t, "%s is still running. Close it to play again.", g_game.name);
        nk_label_colored(ctx, t, NK_TEXT_LEFT, C_HEAD);
    }
    if (s.installed[0]) {
        spacer(ctx, 6);
        nk_layout_row_dynamic(ctx, s_row, 1);
        nk_label_colored(ctx, "Desktop shortcut", NK_TEXT_LEFT, C_HEAD);
        nk_layout_row_begin(ctx, NK_DYNAMIC, s_row, 2);
        nk_layout_row_push(ctx, 0.6f);
        nk_label_colored(ctx, "Starts the game without the launcher or Steam.", NK_TEXT_LEFT, C_DIM);
        nk_layout_row_push(ctx, 0.4f);
        if (button(ctx, s.shortcut ? "Remove shortcut" : "Create shortcut", !busy)) job_start(s.shortcut ? JOB_UNSHORTCUT : JOB_SHORTCUT);
        nk_layout_row_end(ctx);
    }
    if (s.offline) {
        nk_layout_row_dynamic(ctx, s_row, 1);
        nk_label_colored(ctx, "GitHub could not be reached: showing what is known from before.", NK_TEXT_LEFT, C_BAD);
    }
    spacer(ctx, 6);
    nk_layout_row_dynamic(ctx, s_row, 1);
    nk_label_colored(ctx, "Install folder", NK_TEXT_LEFT, C_HEAD);
    nk_layout_row_begin(ctx, NK_DYNAMIC, s_row, 3);
    nk_layout_row_push(ctx, 0.6f);
    nk_flags ev = field(ctx, s_path_edit, sizeof s_path_edit, nk_filter_default);
    nk_layout_row_push(ctx, 0.2f);
    bool differs = strcmp(s_path_edit, s.install) != 0;
    if ((button(ctx, s.installed[0] ? "Move" : "Use", differs && !busy) || (ev & NK_EDIT_COMMITED)) && differs && !busy)
        set_install(s_path_edit);
    nk_layout_row_push(ctx, 0.2f);
    if (button(ctx, "Choose...", !busy)) {
        char p[LPATH];
        if (pick_folder("Choose the install folder", s.install, p)) set_install(p);
    }
    nk_layout_row_end(ctx);
    scroll_region_mark(ctx);
}

static void tab_steam(struct nk_context *ctx)
{
    bool busy = job_busy();
    line(ctx, "Steam", !s.steam ? M_NO : s.in_steam ? M_OK : M_NOTE,
         !s.steam ? "not found, or nobody has signed in to it here" : s.in_steam ? "the game is in your library" : "the game is not in your library");
    spacer(ctx, 10);
    nk_layout_row_dynamic(ctx, s_row * 1.8f, 1);
    if (button_(ctx, s.in_steam ? "UPDATE IN STEAM" : "ADD TO STEAM", !busy && s.steam && s.installed[0], true)) job_start(JOB_STEAM);
    nk_layout_row_dynamic(ctx, s_row * 1.2f, 2);
    if (button(ctx, "Remove from Steam", !busy && s.in_steam)) job_start(JOB_UNSTEAM);
    if (busy && job_current() == JOB_STEAM && button(ctx, "Cancel", true)) job_cancel();
    if (!s.installed[0]) {
        nk_layout_row_dynamic(ctx, s_row, 1);
        nk_label_colored(ctx, "Install the game first.", NK_TEXT_LEFT, C_DIM);
    }
    spacer(ctx, 6);
    nk_layout_row_dynamic(ctx, s_row, 1);
    nk_label_colored(ctx, "Steam starts", NK_TEXT_LEFT, C_HEAD);
    nk_layout_row_dynamic(ctx, s_row, 2);
    if (busy) nk_widget_disable_begin(ctx);
    if (option(ctx, "The game", !s.steam_window) && s.steam_window) set_steam_start(false);
    if (option(ctx, "This launcher", s.steam_window) && !s.steam_window) set_steam_start(true);
    if (busy) nk_widget_disable_end(ctx);
    nk_layout_row_dynamic(ctx, s_row, 1);
    nk_label_colored(ctx, s.steam_window ? "Opens this window first, to update or change GE-Proton before you play."
                     : "Goes straight into the game. To change GE-Proton, open this launcher yourself.", NK_TEXT_LEFT, C_DIM);
    spacer(ctx, 6);
    nk_layout_row_dynamic(ctx, s_row, 1);
    nk_label_colored(ctx, "Artwork", NK_TEXT_LEFT, C_HEAD);
    key_row(ctx, busy);
    scroll_region_mark(ctx);
}

static void tab_log(struct nk_context *ctx, float h)
{
    nk_layout_row_dynamic(ctx, h - 16, 1);
    const char **lines;
    int n = log_lock(&lines), rh = (int)s_row - 10;
    struct nk_list_view v;
    nk_style_push_style_item(ctx, &ctx->style.window.fixed_background, nk_style_item_color(nkc(g_theme.panel)));
    if (nk_list_view_begin(ctx, &v, "log", NK_WINDOW_BORDER, rh, n)) {
        nk_layout_row_dynamic(ctx, (float)rh, 1);
        for (int i = v.begin; i < v.end && i < n; i++) {
            bool head = !strncmp(lines[i], "== ", 3);
            nk_label_colored(ctx, lines[i], NK_TEXT_LEFT, head ? C_HEAD : C_DIM);
        }
        nk_list_view_end(&v);
    }
    nk_style_pop_style_item(ctx);
    log_unlock();
    static unsigned seen;
    if (log_serial() != seen) {                  /* new output: follow it */
        seen = log_serial();
        nk_group_set_scroll(ctx, "log", 0, (nk_uint)(n * (rh + (int)ctx->style.window.spacing.y)));
    }
}

static void load_font(struct nk_context *ctx, float size)
{
    static const char *const fonts[] = {
        "/usr/share/fonts/google-noto/NotoSans-Regular.ttf",
        "/usr/share/fonts/google-noto-vf/NotoSans[wght].ttf",
        "/usr/share/fonts/noto/NotoSans-Regular.ttf",
        "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
        NULL
    };
    struct nk_font_atlas *atlas;
    if (sdl.ogl.font_tex) {                      /* the window changed size: the letters again, to fit it */
        nk_font_atlas_clear(&sdl.atlas);
        SDL_DestroyTexture(sdl.ogl.font_tex);
        sdl.ogl.font_tex = NULL;
    }
    nk_sdl_font_stash_begin(&atlas);
    struct nk_font *font = NULL;
    if (g_theme.font[0]) font = nk_font_atlas_add_from_file(atlas, g_theme.font, size, NULL);
    for (int i = 0; fonts[i] && !font; i++)
        if (is_file(fonts[i])) font = nk_font_atlas_add_from_file(atlas, fonts[i], size, NULL);
    if (!font) font = nk_font_atlas_add_default(atlas, size, NULL);
    nk_sdl_font_stash_end();
    nk_style_set_font(ctx, &font->handle);
    s_row = size * g_theme.row_height;
}

static void style(struct nk_context *ctx, bool image)
{
    const Theme *k = &g_theme;
    struct nk_color t[NK_COLOR_COUNT], none = nk_rgba(0, 0, 0, 0);
    for (int i = 0; i < NK_COLOR_COUNT; i++) t[i] = nkc(k->button);
    t[NK_COLOR_TEXT] = nkc(k->text);
    t[NK_COLOR_WINDOW] = image ? none : nkc(k->background);
    t[NK_COLOR_BORDER] = nkc(k->border);
    t[NK_COLOR_TOGGLE] = nkc(k->button_hover);
    t[NK_COLOR_BUTTON_HOVER] = t[NK_COLOR_TOGGLE_HOVER] = nkc(k->button_hover);
    t[NK_COLOR_BUTTON_ACTIVE] = t[NK_COLOR_SELECT_ACTIVE] = nkc(k->button_active);
    t[NK_COLOR_TOGGLE_CURSOR] = t[NK_COLOR_SLIDER_CURSOR] = t[NK_COLOR_SLIDER_CURSOR_HOVER] =
        t[NK_COLOR_SLIDER_CURSOR_ACTIVE] = nkc(k->accent);
    t[NK_COLOR_SLIDER] = t[NK_COLOR_SCROLLBAR] = nkc(k->panel);
    t[NK_COLOR_SCROLLBAR_CURSOR] = nkc(k->border);
    t[NK_COLOR_SCROLLBAR_CURSOR_HOVER] = t[NK_COLOR_SCROLLBAR_CURSOR_ACTIVE] = nkc(k->button_hover);
    nk_style_from_table(ctx, t);
    ctx->style.window.padding = nk_vec2(0, 0);
    ctx->style.window.group_padding = nk_vec2(8, 6);
    ctx->style.window.spacing = nk_vec2(8, 6);
    ctx->style.button.rounding = k->rounding;
    ctx->style.button.border_color = nkc(k->border);
    ctx->style.button.text_normal = ctx->style.button.text_hover = nkc(k->button_text);
    ctx->style.button.text_active = nkc(k->button_text_active);
    ctx->style.selectable.rounding = k->rounding;
    ctx->style.selectable.text_normal = ctx->style.selectable.text_hover = ctx->style.selectable.text_pressed = nkc(k->button_text);
    ctx->style.selectable.text_normal_active = ctx->style.selectable.text_hover_active =
        ctx->style.selectable.text_pressed_active = nkc(k->button_text_active);
    if (s_button.t) {                            /* the pictures are drawn first, under the words */
        struct nk_style_item clear = nk_style_item_color(none);
        ctx->style.button.normal = ctx->style.button.hover = ctx->style.button.active = clear;
        ctx->style.button.border = 0;
        ctx->style.button.text_active = nkc(k->button_text_active);
        ctx->style.selectable.normal = ctx->style.selectable.hover = ctx->style.selectable.pressed = clear;
        ctx->style.selectable.normal_active = ctx->style.selectable.hover_active = ctx->style.selectable.pressed_active = clear;
    }
    if (s_field.t) {
        ctx->style.edit.normal = ctx->style.edit.hover = ctx->style.edit.active = nk_style_item_color(none);
        ctx->style.edit.border = 0;
        ctx->style.edit.padding = nk_vec2(8, 2);
    }
    if (image) ctx->style.window.spacing.y = 4;  /* the artwork's screen is smaller than the window */
    if (s_lamp.t)
        ctx->style.option.normal = ctx->style.option.hover = ctx->style.option.active =
            ctx->style.option.cursor_normal = ctx->style.option.cursor_hover = nk_style_item_color(none);
}

/* Where things go: over the artwork as theme.ini says, whatever size the window is; else to the window's edges */
typedef struct { struct nk_rect image, title, tabs, list, main, status, gauge; } Places;
static struct nk_rect on_image(const Places *p, Box b, struct nk_rect plain)
{
    float k = p->image.w / (float)s_image.w;
    if (!s_image.t || b.w <= 0) return plain;
    return nk_rect(p->image.x + b.x * k, p->image.y + b.y * k, b.w * k, b.h * k);
}
static Places places(float w, float h)
{
    Places p;
    float top = s_row * 1.3f + 16, foot = s_row + 12, left = 0.29f * w < 370 ? 0.29f * w : 370;
    p.image = nk_rect(0, 0, w, h);
    if (s_image.t) {
        float k = w / (float)s_image.w < h / (float)s_image.h ? w / (float)s_image.w : h / (float)s_image.h;
        p.image = nk_rect((w - (float)s_image.w * k) / 2, (h - (float)s_image.h * k) / 2, (float)s_image.w * k, (float)s_image.h * k);
    }
    p.title  = on_image(&p, g_theme.title,  nk_rect(16, 8, w * 0.65f, s_row * 1.3f));
    p.tabs   = on_image(&p, g_theme.tabs,   nk_rect(w * 0.7f, 8, w * 0.3f - 16, s_row * 1.3f));
    p.list   = on_image(&p, g_theme.list,   nk_rect(8, top, left, h - top - foot));
    p.main   = on_image(&p, g_theme.main,   nk_rect(left + 16, top, w - left - 24, h - top - foot));
    p.status = on_image(&p, g_theme.status, nk_rect(16, h - foot, w - 32, s_row));
    p.gauge  = on_image(&p, g_theme.gauge,  nk_rect(0, 0, 0, 0));
    return p;
}
static void place(struct nk_context *ctx, struct nk_rect r) { nk_layout_space_push(ctx, nk_layout_space_rect_to_local(ctx, r)); }

static void draw_status(struct nk_context *ctx, float h)
{
    char t[600];
    float pr = job_progress();
    job_status(t, sizeof t);
    if (pr >= 0) {
        nk_layout_row_dynamic(ctx, h, 2);
        nk_size cur = (nk_size)(pr * 1000);
        struct nk_rect r;
        if (!s_bar.t) nk_progress(ctx, &cur, 1000, nk_false);
        else if (nk_widget(&r, ctx)) {
            struct nk_command_buffer *cb = nk_window_get_canvas(ctx);
            struct nk_rect clip = cb->clip;
            draw_long(cb, r, &s_bar, nk_rgb(255, 255, 255));
            nk_push_scissor(cb, nk_rect(r.x, clip.y, r.h * 0.55f + (r.w - r.h * 1.1f) * pr, clip.h));
            draw_long(cb, r, &s_bar_lit, nk_rgb(255, 255, 255));
            nk_push_scissor(cb, clip);
        }
        size_t n = strlen(t);
        snprintf(t + n, sizeof t - n, "  %d%%", (int)(pr * 100));
    } else nk_layout_row_dynamic(ctx, h, 1);
    nk_label_colored(ctx, t, NK_TEXT_LEFT, job_busy() ? C_HEAD : job_result() == 0 ? C_BAD : C_DIM);
}

/* The gauge's needle, on a spring: how much of a download is done, else full once there is something to play.
 * The scale runs from the lower left over the top to the lower right. True while it moves. */
static bool draw_needle(SDL_Renderer *ren, struct nk_rect g)
{
    static float at, speed;
    static Uint32 last;
    float pr = job_progress(), to = pr >= 0 ? pr : s.installed[0] ? 1.0f : 0.0f;
    Uint32 now = SDL_GetTicks();
    float left = last ? (float)(now - last) / 1000.0f : 0;
    last = now;
    if (!s_needle.t || g.w <= 0) return false;
    for (left = left < 0.1f ? left : 0.1f; left > 0; left -= 0.004f) {
        speed += ((to - at) * 240 - speed * 14) * 0.004f;
        at += speed * 0.004f;
    }
    if (at < -0.02f || at > 1.02f) { at = at < 0 ? -0.02f : 1.02f; speed = 0; }     /* against its stop */
    float h = g.w * (float)s_needle.h / (float)s_needle.w;
    SDL_FRect r = { g.x, g.y + (g.h - h) / 2, g.w, h };
    SDL_RenderCopyExF(ren, s_needle.t, NULL, &r, 144.0 + 252.0 * (double)at, NULL, SDL_FLIP_NONE);
    return speed > 0.01f || speed < -0.01f || to - at > 0.002f || at - to > 0.002f;
}

static void draw(struct nk_context *ctx, const Places *p)
{
    const nk_flags bare = NK_WINDOW_NO_SCROLLBAR;
    nk_layout_space_begin(ctx, NK_STATIC, 1, 6);
    if (!g_theme.no_title) {
        place(ctx, p->title);
        nk_label_colored(ctx, g_game.name, NK_TEXT_LEFT, C_HEAD);
    }
    for (int i = 0; i < TAB_COUNT; i++) {
        float w = p->tabs.w / TAB_COUNT;
        nk_bool sel = s_tab == i;
        place(ctx, nk_rect(p->tabs.x + w * (float)i, p->tabs.y, w - 4, p->tabs.h));
        if (s_button.t) {
            struct nk_rect at = nk_widget_bounds(ctx);
            pointed_at(ctx, at);
            draw_long(nk_window_get_canvas(ctx), at, sel ? &s_button_lit : &s_button, nk_rgb(255, 255, 255));
        }
        if (nk_selectable_label(ctx, shown(TAB_NAMES[i]), NK_TEXT_CENTERED, &sel)) s_tab = i;
    }
    place(ctx, p->list);
    if (nk_group_begin(ctx, "left", bare)) { proton_list(ctx, p->list.h); nk_group_end(ctx); }
    place(ctx, p->main);
    if (nk_group_begin(ctx, "main", s_tab == TAB_LOG ? bare : 0)) {
        if (s_tab == TAB_PLAY) tab_play(ctx); else if (s_tab == TAB_STEAM) tab_steam(ctx); else tab_log(ctx, p->main.h);
        nk_group_end(ctx);
    }
    place(ctx, p->status);
    ctx->style.window.group_padding.y = 0;
    if (nk_group_begin(ctx, "status", bare)) { draw_status(ctx, p->status.h); nk_group_end(ctx); }
    ctx->style.window.group_padding.y = 6;
    nk_layout_space_end(ctx);
}

/* launcher --refresh | --install | --play ...: without the window, the log printed. For scripts and tests.
 * JOB_NONE: follows one already started. */
static volatile sig_atomic_t s_asked_to_end;
static void on_end(int sig) { (void)sig; s_asked_to_end = 1; }

static int headless(int job)
{
    static int shown;
    if (job != JOB_NONE && !job_start(job)) return 1;
    for (;;) {
        bool busy = job_busy();
        const char **lines;
        if (busy && s_asked_to_end) job_cancel();
        int n = log_lock(&lines);
        if (n < shown) shown = 0;
        for (; shown < (busy ? n - 1 : n); shown++) printf("%s\n", lines[shown]);
        log_unlock();
        fflush(stdout);
        if (!busy) break;
        SDL_Delay(100);
    }
    return job_result() == 0 || job_result() == 2;
}

int main(int argc, char **argv)
{
    int job = JOB_NONE;
    char err[LPATH + 200];
    const char *proton = NULL, *folder = NULL, *steam_starts = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--refresh")) job = JOB_REFRESH;
        else if (!strcmp(argv[i], "--install")) job = JOB_INSTALL;
        else if (!strcmp(argv[i], "--play")) job = JOB_PLAY;
        else if (!strcmp(argv[i], "--add-to-steam")) job = JOB_STEAM;
        else if (!strcmp(argv[i], "--remove-from-steam")) job = JOB_UNSTEAM;
        else if (!strcmp(argv[i], "--uninstall")) job = JOB_UNINSTALL;
        else if (!strcmp(argv[i], "--create-shortcut")) job = JOB_SHORTCUT;
        else if (!strcmp(argv[i], "--remove-shortcut")) job = JOB_UNSHORTCUT;
        else if (!strcmp(argv[i], "--start")) job = JOB_START;       /* what Steam and the shortcut do */
        else if (!strcmp(argv[i], "--steam-starts") && i + 1 < argc && (!strcmp(argv[i + 1], "game") || !strcmp(argv[i + 1], "launcher")))
            { steam_starts = argv[++i]; job = JOB_STEAM; }
        else if (!strcmp(argv[i], "--folder") && i + 1 < argc) { folder = argv[++i]; if (!job) job = JOB_MOVE; }
        else if (!strcmp(argv[i], "--proton") && i + 1 < argc) proton = argv[++i];
        else {
            printf("Usage: %s [--proton latest|GE-ProtonX-Y] [--folder PATH] "
                   "[--refresh | --install | --play | --uninstall | --add-to-steam | --remove-from-steam | "
                   "--steam-starts game|launcher | --create-shortcut | --remove-shortcut | --start]\n", argv[0]);
            return strcmp(argv[i], "--help") != 0;
        }
    }
    SDL_SetMainReady();
    SDL_SetHint(SDL_HINT_VIDEO_HIGHDPI_DISABLED, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "0");
    if (SDL_Init(job ? 0 : SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_GAMECONTROLLER) != 0) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    if (!launcher_init(err, sizeof err)) {
        fprintf(stderr, "%s\n", err);
        if (!job || job == JOB_START) SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Launcher", err, NULL);
        return 1;
    }
    if (proton) set_selected(proton);
    if (job) {
        int r = 0;
        if (steam_starts) {
            set_steam_start(!strcmp(steam_starts, "launcher"));
            if (job_busy()) { r = headless(JOB_NONE); SDL_Quit(); return r; }   /* it is in Steam: that was all */
        }
        if (folder) r = set_install(folder) ? headless(JOB_NONE) : headless(JOB_NONE) | 1;
        if (!r && job != JOB_MOVE) {
            if (job == JOB_START || job == JOB_PLAY) {   /* Steam's Exit game, say: the game is closed with it */
                signal(SIGTERM, on_end);
                signal(SIGINT, on_end);
                signal(SIGHUP, on_end);
            }
            if (job == JOB_INSTALL || job == JOB_PLAY) headless(JOB_REFRESH);   /* offline: what is here may do */
            r = headless(job);
            if (r && job == JOB_START && !s_asked_to_end) {   /* nobody sees what it prints */
                char t[600];
                job_status(t, sizeof t);
                SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, g_game.name, t, NULL);
            }
        }
        SDL_Quit();
        return r;
    }

    theme_load(config_dir());
    char title[200];
    snprintf(title, sizeof title, "%s - Launcher", g_game.name);
    SDL_Window *win = SDL_CreateWindow(title, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                       1280, 720, SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE);
    if (!win) { fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError()); return 1; }
    SDL_SetWindowMinimumSize(win, 960, 600);
    SDL_Renderer *ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!ren) ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
    if (!ren) { fprintf(stderr, "SDL_CreateRenderer: %s\n", SDL_GetError()); return 1; }
    int iw, ih, ic;
    unsigned char *id = g_theme.icon[0] ? stbi_load(g_theme.icon, &iw, &ih, &ic, 4) : NULL;
    if (id) {
        SDL_Surface *f = SDL_CreateRGBSurfaceWithFormatFrom(id, iw, ih, 32, iw * 4, SDL_PIXELFORMAT_RGBA32);
        if (f) SDL_SetWindowIcon(win, f);
        SDL_FreeSurface(f);
        stbi_image_free(id);
    }
    struct nk_context *ctx = nk_sdl_init(win, ren);
    s_fctx = ctx;
    load_pics(ren);
    float letters = 0;
    bool moving = false;

    unsigned serial = 0;
    char shown_path[LPATH] = "";
    bool running = true, hidden = false, first = true, play_next = false;
    job_start(JOB_REFRESH);
    while (running) {
        SDL_Event e;
        nk_input_begin(ctx);
        /* A tap (touchscreen, or a quick click) is the pointer arriving,
         * the press and the release all at once, and the UI only sees a
         * button pressed if each comes in its own frame: the pointer moves
         * in this frame, the press is kept for the next, and a press ends
         * its frame so the release comes in the one after. */
        static SDL_Event pending;
        static bool have_pending;
        bool got;
        if (have_pending) { e = pending; have_pending = false; got = true; }
        else got = SDL_WaitEventTimeout(&e, s_pad_busy || moving ? 16 : job_busy() ? 33 : 250);   /* idle, but follow a job's log */
        if (got) {
            do {
                if (e.type == SDL_MOUSEBUTTONDOWN && !have_pending &&
                    (e.button.x != ctx->input.mouse.pos.x || e.button.y != ctx->input.mouse.pos.y)) {
                    nk_input_motion(ctx, e.button.x, e.button.y);
                    pending = e;
                    have_pending = true;
                    break;
                }
                if (e.type == SDL_QUIT) running = false;
                else if (e.type == SDL_CONTROLLERDEVICEADDED) {
                    for (int k = 0; k < 4; k++)
                        if (!s_pads[k]) { s_pads[k] = SDL_GameControllerOpen(e.cdevice.which); break; }
                } else if (e.type == SDL_CONTROLLERDEVICEREMOVED) {
                    for (int k = 0; k < 4; k++)
                        if (s_pads[k] && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(s_pads[k]))
                                         == e.cdevice.which) {
                            SDL_GameControllerClose(s_pads[k]);
                            s_pads[k] = NULL;
                        }
                } else if (e.type == SDL_CONTROLLERBUTTONDOWN) {
                    s_pad_mode = true;
                    switch (e.cbutton.button) {
                    case SDL_CONTROLLER_BUTTON_DPAD_LEFT:  pad_dir(ctx, 0); pad_repeat_start(0); break;
                    case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: pad_dir(ctx, 1); pad_repeat_start(1); break;
                    case SDL_CONTROLLER_BUTTON_DPAD_UP:    pad_dir(ctx, 2); pad_repeat_start(2); break;
                    case SDL_CONTROLLER_BUTTON_DPAD_DOWN:  pad_dir(ctx, 3); pad_repeat_start(3); break;
                    case SDL_CONTROLLER_BUTTON_A:
                        if (s_have_focus && s_focus.kind != 1) pad_click(ctx, cxf(&s_focus), cyf(&s_focus));
                        break;
                    case SDL_CONTROLLER_BUTTON_B: {
                        FocusT *t;
                        int n = focus_targets(&t);
                        if (n && t[0].popup) pad_click(ctx, 2, 2);   /* outside: the list closes */
                        break;
                    }
                    case SDL_CONTROLLER_BUTTON_LEFTSHOULDER:  s_tab = (s_tab + TAB_COUNT - 1) % TAB_COUNT; break;
                    case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: s_tab = (s_tab + 1) % TAB_COUNT; break;
                    case SDL_CONTROLLER_BUTTON_START: s_tab = TAB_PLAY; s_pad_play = true; break;
                    default: break;
                    }
                    break;                   /* a press is its own frame */
                } else if (e.type == SDL_CONTROLLERBUTTONUP) {
                    pad_repeat_stop();
                } else {
                    if (e.type == SDL_MOUSEMOTION) s_pad_mode = false;   /* the mouse again */
                    nk_sdl_handle_event(&e);
                }
                if (e.type == SDL_MOUSEBUTTONDOWN) break;
            } while (SDL_PollEvent(&e));
        }
        /* the release of a controller click; the left stick as a
         * d-pad; held directions repeat; the right stick scrolls */
        if (s_pad_release && !s_pad_click_now) {
            nk_input_button(ctx, NK_BUTTON_LEFT, ctx->input.mouse.pos.x, ctx->input.mouse.pos.y, 0);
            s_pad_release = false;
        }
        s_pad_click_now = false;
        {
            Uint32 now = SDL_GetTicks();
            int stick = -1;
            float sy = 0;
            for (int k = 0; k < 4; k++) {
                SDL_GameController *g = s_pads[k];
                if (!g) continue;
                int lx = SDL_GameControllerGetAxis(g, SDL_CONTROLLER_AXIS_LEFTX);
                int ly = SDL_GameControllerGetAxis(g, SDL_CONTROLLER_AXIS_LEFTY);
                int ry = SDL_GameControllerGetAxis(g, SDL_CONTROLLER_AXIS_RIGHTY);
                if (abs(lx) > 20000 || abs(ly) > 20000)
                    stick = abs(lx) > abs(ly) ? (lx < 0 ? 0 : 1) : (ly < 0 ? 2 : 3);
                if (abs(ry) > 7000) sy = (ry > 0 ? ry - 7000 : ry + 7000) / 25767.0f;
            }
            if (stick != s_stick_dir) {
                s_stick_dir = stick;
                if (stick >= 0) { pad_dir(ctx, stick); pad_repeat_start(stick); }
                else if (s_rep_from_stick) pad_repeat_stop();
                s_rep_from_stick = stick >= 0;
            } else if (s_rep_dir >= 0 && SDL_TICKS_PASSED(now, s_rep_next)) {
                pad_dir(ctx, s_rep_dir);
                s_rep_next = now + 110;
            }
            if (sy) { nk_input_scroll(ctx, nk_vec2(0, -sy * 0.5f)); s_pad_mode = true; }
            /* a list scrolled to show more: the move again */
            if (s_pend_dir >= 0 && s_pend_n++ < 12) { int d = s_pend_dir; s_pend_dir = -1; pad_dir(ctx, d); }
            else { s_pend_dir = -1; s_pend_n = 0; }
            s_pad_busy = s_rep_dir >= 0 || sy != 0 || s_pad_release || s_pend_dir >= 0;
        }
        nk_sdl_handle_grab();
        nk_input_end(ctx);

        if (first || state_serial() != serial) {
            serial = state_serial();
            state_get(&s);
            if (strcmp(shown_path, s.install)) {
                snprintf(shown_path, sizeof shown_path, "%s", s.install);
                snprintf(s_path_edit, sizeof s_path_edit, "%s", s.install);
            }
            first = false;
        }

        static Uint32 looked;
        if (!job_busy() && SDL_GetTicks() - looked > 2000) { look_for_game(); looked = SDL_GetTicks(); }

        /* out of the way while the game runs; back only if something went wrong */
        if (job_game_running() && !hidden) { SDL_HideWindow(win); hidden = true; }
        if (hidden && !job_busy()) {
            if (job_result() == 1) running = false;
            else { SDL_ShowWindow(win); SDL_RaiseWindow(win); s_tab = TAB_LOG; }
            hidden = false;
        }

        int w, h;
        SDL_GetWindowSize(win, &w, &h);
        /* over artwork the letters are in its pixels, and grow with it */
        float size = g_theme.font_size;
        if (s_image.t) size *= SDL_min((float)w / (float)s_image.w, (float)h / (float)s_image.h);
        size = SDL_max(12.0f, (float)(int)(size + 0.5f));
        if (size != letters) { load_font(ctx, letters = size); style(ctx, s_image.t != NULL); }
        s_was_pointed = s_pointed;
        s_pointed = s_focus_lit = false;
        Places at = places((float)w, (float)h);
        if (nk_begin(ctx, "window", nk_rect(0, 0, (float)w, (float)h), NK_WINDOW_NO_SCROLLBAR)) draw(ctx, &at);
        nk_end(ctx);

        SDL_SetRenderDrawColor(ren, g_theme.background.r, g_theme.background.g, g_theme.background.b, 255);
        SDL_RenderClear(ren);
        if (s_image.t) {
            SDL_FRect r = { at.image.x, at.image.y, at.image.w, at.image.h };
            SDL_RenderCopyF(ren, s_image.t, NULL, &r);
        }
        moving = draw_needle(ren, at.gauge);
        nk_sdl_render(NK_ANTI_ALIASING_ON);
        if (s_pad_mode && s_have_focus && !s_focus_lit) {
            SDL_Rect r = { (int)s_focus.x - 3, (int)s_focus.y - 3, (int)s_focus.w + 6, (int)s_focus.h + 6 };
            SDL_SetRenderDrawColor(ren, g_theme.accent.r, g_theme.accent.g, g_theme.accent.b, 255);
            for (int k = 0; k < 3; k++) {
                SDL_RenderDrawRect(ren, &r);
                r.x++; r.y++; r.w -= 2; r.h -= 2;
            }
        }
        SDL_RenderPresent(ren);
        s_pad_play = false;
        if (s_play_pressed) {
            /* once the look for new versions is over, so that latest is the latest */
            s_play_pressed = false;
            if (!job_busy() || job_current() == JOB_REFRESH) play_next = true;
        }
        if (play_next && !job_busy()) { play_next = false; job_start(JOB_PLAY); }
        /* this frame's widgets become the ones the next input picks from */
        s_ftcur ^= 1;
        s_ftn[s_ftcur] = 0;
        s_srn[s_ftcur] = 0;
        focus_follow(w, h);
    }
    if (job_busy()) {
        job_cancel();
        while (job_busy()) SDL_Delay(20);
    }
    free_pics();
    nk_sdl_shutdown();
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
