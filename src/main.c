/* The launcher's window: pick a GE-Proton, choose the game files, install, play.
 * What it shows about the game comes from game.ini (jobs.c). Drawn with Nuklear on SDL2. */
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

#include "jobs.h"
#include "util.h"

enum { TAB_PLAY, TAB_LOG, TAB_COUNT };
static const char *const TAB_NAMES[TAB_COUNT] = { "Play", "Log" };
static int s_tab = TAB_PLAY;
static State s;                       /* this frame's copy */
static char s_disc_edit[LPATH];
static int s_show = 10;               /* how many GE-Proton releases the list shows */
static bool s_play_pressed;
static float s_row = 34;              /* row height, from the font */
static const struct nk_color C_OK   = { 120, 220, 120, 255 };
static const struct nk_color C_BAD  = { 240, 130, 110, 255 };
static const struct nk_color C_DIM  = { 165, 165, 175, 255 };
static const struct nk_color C_HEAD = { 255, 205, 60, 255 };

#include "pad.h"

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

static bool button(struct nk_context *ctx, const char *label, bool enabled)
{
    if (!enabled) nk_widget_disable_begin(ctx);
    bool r = nk_button_label(ctx, label) && enabled;
    if (!enabled) nk_widget_disable_end(ctx);
    return r;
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

static void choose_disc(void)
{
    char what[200], pat[80], p[LPATH];
    snprintf(what, sizeof what, "%s disc image or %s", g_game.name, g_game.xbe);
    snprintf(pat, sizeof pat, "*.iso *.ISO *.xbe *.XBE");
    if (!job_busy() && pick_file("Choose your copy of the game", what, pat, s.disc, p)) set_disc(p);
}

static bool have_disc(void) { return s.disc_ok == DISC_OK || s.disc_ok == DISC_OTHER; }
static bool have_update(void)
{
    return s.installed[0] && s.available[0] && strcmp(s.available, "bundled") && strcmp(s.installed, s.available);
}

/* GE-Proton: latest, then the newest releases, then a button for older ones */
static void proton_list(struct nk_context *ctx, float h)
{
    nk_layout_row_dynamic(ctx, s_row, 1);
    nk_label_colored(ctx, "GE-Proton version", NK_TEXT_LEFT, C_HEAD);
    nk_layout_row_dynamic(ctx, h - s_row - 6, 1);
    if (!nk_group_begin(ctx, "proton", NK_WINDOW_BORDER)) return;
    char t[200];
    bool busy = job_busy() && job_current() != JOB_REFRESH && job_current() != JOB_MORE;
    nk_layout_row_dynamic(ctx, s_row, 1);
    if (busy) nk_widget_disable_begin(ctx);
    if (s.latest[0]) snprintf(t, sizeof t, "Latest (%s)", s.latest); else snprintf(t, sizeof t, "Latest");
    if (nk_option_label(ctx, t, !strcmp(s.selected, "latest")) && strcmp(s.selected, "latest")) set_selected("latest");
    bool seen = !strcmp(s.selected, "latest");
    for (int i = 0; i < s.nproton; i++) {
        const Proton *p = &s.proton[i];
        bool sel = !strcmp(s.selected, p->tag);
        if (i >= s_show && !sel) continue;       /* the one picked always shows */
        seen |= sel;
        snprintf(t, sizeof t, "%s%s", p->tag, p->installed ? "   (installed)" : "");
        if (nk_option_label(ctx, t, sel) && !sel) set_selected(p->tag);
    }
    if (!seen) nk_option_label(ctx, s.selected, 1);
    if (busy) nk_widget_disable_end(ctx);
    if (s.nproton > s_show || s.more) {
        if (button(ctx, "Show older versions", !job_busy())) {
            s_show += 10;
            if (s_show > s.nproton && s.more) job_start(JOB_MORE);
        }
    }
    scroll_region_mark(ctx);
    nk_group_end(ctx);
}

static void tab_play(struct nk_context *ctx, float h)
{
    nk_layout_row_template_begin(ctx, h);
    nk_layout_row_template_push_static(ctx, 370);
    nk_layout_row_template_push_dynamic(ctx);
    nk_layout_row_template_end(ctx);
    if (nk_group_begin(ctx, "left", NK_WINDOW_NO_SCROLLBAR)) { proton_list(ctx, h - 30); nk_group_end(ctx); }
    if (!nk_group_begin(ctx, "right", 0)) return;

    char t[LPATH + 300];
    bool busy = job_busy();
    nk_layout_row_dynamic(ctx, s_row, 1);
    snprintf(t, sizeof t, "Your copy of the game (.iso or %s)", g_game.xbe);
    nk_label_colored(ctx, t, NK_TEXT_LEFT, C_HEAD);
    nk_layout_row_begin(ctx, NK_DYNAMIC, s_row, 2);
    nk_layout_row_push(ctx, 0.78f);
    nk_flags ev = nk_edit_string_zero_terminated(ctx, NK_EDIT_FIELD | NK_EDIT_SIG_ENTER, s_disc_edit,
                                                 sizeof s_disc_edit, nk_filter_default);
    nk_layout_row_push(ctx, 0.22f);
    if (button(ctx, "Choose...", !busy)) choose_disc();
    nk_layout_row_end(ctx);
    if ((ev & NK_EDIT_COMMITED) && !busy) set_disc(s_disc_edit);
    if (g_game.xbe_help[0]) {
        nk_layout_row_dynamic(ctx, s_row * 1.5f, 1);
        nk_label_colored_wrap(ctx, g_game.xbe_help, C_DIM);
    }
    spacer(ctx, 6);

    switch (s.disc_ok) {
    case DISC_NONE:    snprintf(t, sizeof t, "not chosen yet"); break;
    case DISC_MISSING: snprintf(t, sizeof t, "that file is not there"); break;
    case DISC_NO_XBE:  snprintf(t, sizeof t, "no %s in it: not an Xbox game?", g_game.xbe); break;
    case DISC_OTHER:   snprintf(t, sizeof t, "another version of the game: it will probably crash"); break;
    default:           snprintf(t, sizeof t, g_game.xbe_sha1[0] ? "the right version" : "found");
    }
    line(ctx, "Game files", s.disc_ok == DISC_OK ? M_OK : M_NO, t);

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
        if (button(ctx, "INSTALL", !busy && s.available[0])) job_start(JOB_INSTALL);
    } else if (button(ctx, job_game_running() ? "PLAYING" : "PLAY", can && have_disc()) || (s_pad_play && have_disc()))
        s_play_pressed = true;
    nk_layout_row_dynamic(ctx, s_row * 1.2f, 3);
    if (s.installed[0]) {
        snprintf(t, sizeof t, have_update() ? "Update to %s" : "Reinstall", s.available);
        if (button(ctx, t, !busy && s.available[0])) job_start(JOB_INSTALL);
        if (nk_button_label(ctx, "Open folder")) open_folder(install_dir());
    }
    if (busy && !looking && !job_game_running()) { if (nk_button_label(ctx, "Cancel")) job_cancel(); }
    else if (button(ctx, "Check again", !busy)) job_start(JOB_REFRESH);
    if (s.offline) {
        nk_layout_row_dynamic(ctx, s_row, 1);
        nk_label_colored(ctx, "GitHub could not be reached: showing what is known from before.", NK_TEXT_LEFT, C_BAD);
    }
    nk_group_end(ctx);
}

static void tab_log(struct nk_context *ctx, float h)
{
    nk_layout_row_dynamic(ctx, h - 10, 1);
    const char **lines;
    int n = log_lock(&lines), rh = (int)s_row - 10;
    struct nk_list_view v;
    if (nk_list_view_begin(ctx, &v, "log", NK_WINDOW_BORDER, rh, n)) {
        nk_layout_row_dynamic(ctx, (float)rh, 1);
        for (int i = v.begin; i < v.end && i < n; i++) {
            bool head = !strncmp(lines[i], "== ", 3);
            nk_label_colored(ctx, lines[i], NK_TEXT_LEFT, head ? C_HEAD : C_DIM);
        }
        nk_list_view_end(&v);
    }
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
    nk_sdl_font_stash_begin(&atlas);
    struct nk_font *font = NULL;
    for (int i = 0; fonts[i] && !font; i++)
        if (is_file(fonts[i])) font = nk_font_atlas_add_from_file(atlas, fonts[i], size, NULL);
    if (!font) font = nk_font_atlas_add_default(atlas, size, NULL);
    nk_sdl_font_stash_end();
    nk_style_set_font(ctx, &font->handle);
    s_row = size + 14;
}

static void style(struct nk_context *ctx)
{
    struct nk_color t[NK_COLOR_COUNT];
    t[NK_COLOR_TEXT] = nk_rgba(225, 225, 230, 255);
    t[NK_COLOR_WINDOW] = nk_rgba(28, 28, 34, 255);
    t[NK_COLOR_HEADER] = nk_rgba(40, 40, 48, 255);
    t[NK_COLOR_BORDER] = nk_rgba(60, 60, 70, 255);
    t[NK_COLOR_BUTTON] = nk_rgba(52, 52, 62, 255);
    t[NK_COLOR_BUTTON_HOVER] = nk_rgba(70, 70, 84, 255);
    t[NK_COLOR_BUTTON_ACTIVE] = nk_rgba(240, 175, 30, 255);
    t[NK_COLOR_TOGGLE] = nk_rgba(60, 60, 72, 255);
    t[NK_COLOR_TOGGLE_HOVER] = nk_rgba(80, 80, 94, 255);
    t[NK_COLOR_TOGGLE_CURSOR] = nk_rgba(240, 175, 30, 255);
    t[NK_COLOR_SELECT] = nk_rgba(44, 44, 54, 255);
    t[NK_COLOR_SELECT_ACTIVE] = nk_rgba(200, 140, 20, 255);
    t[NK_COLOR_SLIDER] = nk_rgba(44, 44, 54, 255);
    t[NK_COLOR_SLIDER_CURSOR] = nk_rgba(240, 175, 30, 255);
    t[NK_COLOR_SLIDER_CURSOR_HOVER] = nk_rgba(250, 190, 50, 255);
    t[NK_COLOR_SLIDER_CURSOR_ACTIVE] = nk_rgba(255, 205, 60, 255);
    t[NK_COLOR_PROPERTY] = nk_rgba(44, 44, 54, 255);
    t[NK_COLOR_EDIT] = nk_rgba(20, 20, 26, 255);
    t[NK_COLOR_EDIT_CURSOR] = nk_rgba(230, 230, 230, 255);
    t[NK_COLOR_COMBO] = nk_rgba(44, 44, 54, 255);
    t[NK_COLOR_CHART] = nk_rgba(44, 44, 54, 255);
    t[NK_COLOR_CHART_COLOR] = nk_rgba(240, 175, 30, 255);
    t[NK_COLOR_CHART_COLOR_HIGHLIGHT] = nk_rgba(255, 0, 0, 255);
    t[NK_COLOR_SCROLLBAR] = nk_rgba(36, 36, 44, 255);
    t[NK_COLOR_SCROLLBAR_CURSOR] = nk_rgba(80, 80, 94, 255);
    t[NK_COLOR_SCROLLBAR_CURSOR_HOVER] = nk_rgba(100, 100, 116, 255);
    t[NK_COLOR_SCROLLBAR_CURSOR_ACTIVE] = nk_rgba(120, 120, 136, 255);
    t[NK_COLOR_TAB_HEADER] = nk_rgba(40, 40, 48, 255);
    t[NK_COLOR_KNOB] = t[NK_COLOR_SLIDER];
    t[NK_COLOR_KNOB_CURSOR] = t[NK_COLOR_SLIDER_CURSOR];
    t[NK_COLOR_KNOB_CURSOR_HOVER] = t[NK_COLOR_SLIDER_CURSOR_HOVER];
    t[NK_COLOR_KNOB_CURSOR_ACTIVE] = t[NK_COLOR_SLIDER_CURSOR_ACTIVE];
    nk_style_from_table(ctx, t);
    ctx->style.window.padding = nk_vec2(16, 12);
    ctx->style.window.spacing = nk_vec2(8, 6);
    ctx->style.button.rounding = 6;
}

/* launcher --refresh | --install | --play: without the window, the log printed. For scripts and tests. */
static int headless(int job)
{
    int shown = 0;
    if (!job_start(job)) return 1;
    for (;;) {
        bool busy = job_busy();
        const char **lines;
        int n = log_lock(&lines);
        if (n < shown) shown = 0;
        for (; shown < (busy ? n - 1 : n); shown++) printf("%s\n", lines[shown]);
        log_unlock();
        fflush(stdout);
        if (!busy) break;
        SDL_Delay(100);
    }
    return job_result() == 1 ? 0 : 1;
}

int main(int argc, char **argv)
{
    int job = JOB_NONE;
    char err[LPATH + 200];
    const char *proton = NULL, *disc = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--refresh")) job = JOB_REFRESH;
        else if (!strcmp(argv[i], "--install")) job = JOB_INSTALL;
        else if (!strcmp(argv[i], "--play")) job = JOB_PLAY;
        else if (!strcmp(argv[i], "--proton") && i + 1 < argc) proton = argv[++i];
        else if (!strcmp(argv[i], "--game") && i + 1 < argc) disc = argv[++i];
        else {
            printf("Usage: %s [--proton latest|GE-ProtonX-Y] [--game FILE] [--refresh | --install | --play]\n", argv[0]);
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
        if (!job) SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Launcher", err, NULL);
        return 1;
    }
    if (proton) set_selected(proton);
    if (disc) set_disc(disc);
    if (job) {
        if (job != JOB_REFRESH) headless(JOB_REFRESH);   /* offline: what is here may do */
        int r = headless(job);
        SDL_Quit();
        return r;
    }

    char title[200];
    snprintf(title, sizeof title, "%s - Launcher", g_game.name);
    SDL_Window *win = SDL_CreateWindow(title, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                       1280, 720, SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE);
    if (!win) { fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError()); return 1; }
    SDL_SetWindowMinimumSize(win, 960, 600);
    SDL_Renderer *ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!ren) ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
    if (!ren) { fprintf(stderr, "SDL_CreateRenderer: %s\n", SDL_GetError()); return 1; }
    SDL_EventState(SDL_DROPFILE, SDL_ENABLE);
    struct nk_context *ctx = nk_sdl_init(win, ren);
    s_fctx = ctx;
    load_font(ctx, 20);
    style(ctx);

    unsigned serial = 0;
    bool running = true, hidden = false, first = true, play_next = false;
    char last_disc[LPATH] = "";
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
        else got = SDL_WaitEventTimeout(&e, s_pad_busy ? 16 : job_busy() ? 33 : 250);   /* idle, but follow a job's log */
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
                else if (e.type == SDL_DROPFILE) { if (!job_busy()) set_disc(e.drop.file); SDL_free(e.drop.file); }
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
            if (first || strcmp(last_disc, s.disc)) {
                snprintf(s_disc_edit, sizeof s_disc_edit, "%s", s.disc);
                snprintf(last_disc, sizeof last_disc, "%s", s.disc);
            }
            first = false;
        }

        /* out of the way while the game runs; back only if something went wrong */
        if (job_game_running() && !hidden) { SDL_HideWindow(win); hidden = true; }
        if (hidden && !job_busy()) {
            if (job_result() == 1) running = false;
            else { SDL_ShowWindow(win); SDL_RaiseWindow(win); s_tab = TAB_LOG; }
            hidden = false;
        }

        int w, h;
        SDL_GetWindowSize(win, &w, &h);
        if (nk_begin(ctx, "main", nk_rect(0, 0, (float)w, (float)h), NK_WINDOW_NO_SCROLLBAR)) {
            nk_layout_row_begin(ctx, NK_DYNAMIC, s_row * 1.3f, TAB_COUNT + 1);
            nk_layout_row_push(ctx, 0.7f);
            nk_label_colored(ctx, g_game.name, NK_TEXT_LEFT, C_HEAD);
            for (int i = 0; i < TAB_COUNT; i++) {
                nk_layout_row_push(ctx, 0.3f / TAB_COUNT);
                nk_bool sel = s_tab == i;
                if (nk_selectable_label(ctx, TAB_NAMES[i], NK_TEXT_CENTERED, &sel)) s_tab = i;
            }
            nk_layout_row_end(ctx);
            float body = (float)h - s_row * 1.3f - s_row - 60;
            nk_layout_row_dynamic(ctx, body, 1);
            if (nk_group_begin(ctx, "body", NK_WINDOW_NO_SCROLLBAR)) {
                if (s_tab == TAB_PLAY) tab_play(ctx, body - 20); else tab_log(ctx, body - 20);
                nk_group_end(ctx);
            }
            char t[600];
            job_status(t, sizeof t);
            float pr = job_progress();
            if (pr >= 0) {
                nk_layout_row_dynamic(ctx, s_row, 2);
                nk_size cur = (nk_size)(pr * 1000);
                nk_progress(ctx, &cur, 1000, nk_false);
                snprintf(t + strlen(t), sizeof t - strlen(t), "  %d%%", (int)(pr * 100));
            } else nk_layout_row_dynamic(ctx, s_row, 1);
            nk_label_colored(ctx, t, NK_TEXT_LEFT, job_busy() ? C_HEAD : job_result() == 0 ? C_BAD : C_DIM);
        }
        nk_end(ctx);

        SDL_SetRenderDrawColor(ren, 28, 28, 34, 255);
        SDL_RenderClear(ren);
        nk_sdl_render(NK_ANTI_ALIASING_ON);
        if (s_pad_mode && s_have_focus) {
            SDL_Rect r = { (int)s_focus.x - 3, (int)s_focus.y - 3, (int)s_focus.w + 6, (int)s_focus.h + 6 };
            SDL_SetRenderDrawColor(ren, 245, 200, 40, 255);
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
    nk_sdl_shutdown();
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
