/* Moving a highlight between the clickable widgets with a controller. Included by main.c.
 * From the JSRF launcher (Miggas, MIT). nuklear.h reports each widget box through focus_hook. */
typedef struct { float x, y, w, h, frac, step; int kind, popup; nk_uint *offy; } FocusT;
#define FOCUS_MAX 512
static FocusT s_ft[2][FOCUS_MAX];            /* this frame's, last frame's */
static int s_ftn[2], s_ftcur;
static struct nk_context *s_fctx;
static bool s_pad_mode, s_pad_play, s_pad_busy, s_pad_release;
static bool s_have_focus, s_pad_click_now, s_rep_from_stick;
static FocusT s_focus;                       /* the highlighted widget */
static int s_rep_dir = -1, s_stick_dir = -1;  /* a held direction repeats */
static int s_pad_slide;                       /* -1 / +1 for the highlighted slider */
static Uint32 s_rep_next;
static void pad_repeat_start(int dir) { s_rep_dir = dir; s_rep_next = SDL_GetTicks() + 450; }
static void pad_repeat_stop(void) { s_rep_dir = -1; }
static SDL_GameController *s_pads[4];

/* v1s: a scrolling list (the settings): up / down walk through it and it
 * scrolls along; only from its top does up leave it (for the tab buttons).
 * Its widgets out of view don't report themselves, so when none is left in
 * that direction the list scrolls and the move is tried again next frame. */
typedef struct { nk_uint *offy; struct nk_rect clip; float bottom; } ScrollR;
static ScrollR s_sr[2][4];
static int s_srn[2];
static int s_pend_dir = -1, s_pend_n;

/* called inside a group, after its last row */
static void scroll_region_mark(struct nk_context *ctx)
{
    struct nk_panel *l = ctx->current ? ctx->current->layout : NULL;
    if (!l || !l->offset_y || s_srn[s_ftcur] >= 4) return;
    ScrollR *r = &s_sr[s_ftcur][s_srn[s_ftcur]++];
    r->offy = l->offset_y;
    r->clip = l->clip;
    r->bottom = l->at_y + l->row.height;
}

static ScrollR *scroll_region_of(const FocusT *f)
{
    int prev = s_ftcur ^ 1;
    if (!f->offy || f->popup) return NULL;
    for (int i = 0; i < s_srn[prev]; i++)
        if (s_sr[prev][i].offy == f->offy) return &s_sr[prev][i];
    return NULL;
}

static void focus_hook(float x, float y, float w, float h, int kind, float frac, float step)
{
    FocusT *t;
    /* (and not the scroll bars: a list's bar reports its empty part) */
    if (s_ftn[s_ftcur] >= FOCUS_MAX || w < 14 || h < 4) return;
    /* a slider's own +/- buttons and similar come in again inside it: keep one */
    t = &s_ft[s_ftcur][s_ftn[s_ftcur]];
    t->x = x; t->y = y; t->w = w; t->h = h; t->kind = kind; t->frac = frac; t->step = step;
    t->popup = s_fctx && s_fctx->current && s_fctx->current->layout
               && (s_fctx->current->layout->type & NK_PANEL_SET_POPUP);
    t->offy = s_fctx && s_fctx->current && s_fctx->current->layout
              ? s_fctx->current->layout->offset_y : NULL;
    s_ftn[s_ftcur]++;
}

/* last frame's targets, only the open list's if one is open */
static int focus_targets(FocusT **out)
{
    int prev = s_ftcur ^ 1, n = s_ftn[prev], np = 0, i;
    static FocusT tmp[FOCUS_MAX];
    for (i = 0; i < n; i++) if (s_ft[prev][i].popup) tmp[np++] = s_ft[prev][i];
    if (np) { *out = tmp; return np; }
    *out = s_ft[prev];
    return n;
}

static float cxf(const FocusT *t) { return t->x + t->w / 2; }
static float cyf(const FocusT *t) { return t->y + t->h / 2; }

/* keep the highlight on the same widget as the frame changes */
static void focus_follow(int ww, int wh)
{
    FocusT *t;
    int n = focus_targets(&t), i, best = -1;
    float bd = 1e30f;
    float fx = s_have_focus ? cxf(&s_focus) : ww * 0.27f, fy = s_have_focus ? cyf(&s_focus) : wh * 0.7f;
    for (i = 0; i < n; i++) {
        float dx = cxf(&t[i]) - fx, dy = cyf(&t[i]) - fy, d = dx * dx + dy * dy;
        if (s_have_focus && t[i].popup != s_focus.popup) d += 1e8f;   /* into a list that opened */
        if (d < bd) { bd = d; best = i; }
    }
    if (best >= 0) {
        static FocusT before_list;               /* where a list was opened from */
        if (!s_focus.popup && t[best].popup) before_list = s_focus;
        if (s_focus.popup && !t[best].popup && s_have_focus) {
            /* the list closed: back to its header, the nearest to where it was opened */
            float bd2 = 1e30f;
            for (i = 0; i < n; i++) {
                float dx = cxf(&t[i]) - cxf(&before_list), dy = cyf(&t[i]) - cyf(&before_list);
                if (dx * dx + dy * dy < bd2) { bd2 = dx * dx + dy * dy; best = i; }
            }
        }
        s_focus = t[best];
        s_have_focus = true;
    } else s_have_focus = false;
}

/* the nearest widget in a direction (0 left, 1 right, 2 up, 3 down) */
static int focus_best(int dir, FocusT *t, int n, const ScrollR *only);

/* scroll a list by d (clamped); the highlight moves with its widget */
static void scroll_region_by(ScrollR *r, float d)
{
    float maxd = r->bottom - (r->clip.y + r->clip.h);
    if (d > 0 && d > maxd) d = maxd;
    if (d < 0 && -d > (float)*r->offy) d = -(float)*r->offy;
    if (d > -1 && d < 1) return;
    *r->offy = (nk_uint)((float)*r->offy + d);
    s_focus.y -= d;
}

static bool focus_move(int dir)
{
    FocusT *t;
    int n = focus_targets(&t), best;
    ScrollR *r = dir >= 2 ? scroll_region_of(&s_focus) : NULL;
    if (r) {
        best = focus_best(dir, t, n, r);
        if (best >= 0) {
            s_focus = t[best];
            /* all of it in view */
            float top = r->clip.y, bot = r->clip.y + r->clip.h;
            if (s_focus.y + s_focus.h > bot) scroll_region_by(r, s_focus.y + s_focus.h - bot + 6);
            else if (s_focus.y < top) scroll_region_by(r, s_focus.y - top - 6);
            return true;
        }
        if (dir == 3 && r->bottom > r->clip.y + r->clip.h + 1) {
            scroll_region_by(r, s_row * 1.5f);
            s_pend_dir = dir;
            return true;
        }
        if (dir == 2 && *r->offy > 0) {
            scroll_region_by(r, -s_row * 1.5f);
            s_pend_dir = dir;
            return true;
        }
    }
    best = focus_best(dir, t, n, NULL);
    if (best < 0) return false;
    s_focus = t[best];
    return true;
}

/* the nearest widget in a direction; only: just that list's, in view */
static int focus_best(int dir, FocusT *t, int n, const ScrollR *only)
{
    int i, best = -1;
    float bd = 1e30f, fx = cxf(&s_focus), fy = cyf(&s_focus);
    for (i = 0; i < n; i++) {
        if (only && (t[i].offy != only->offy || t[i].y + t[i].h <= only->clip.y + 2
                     || t[i].y >= only->clip.y + only->clip.h - 2)) continue;
        float dx = cxf(&t[i]) - fx, dy = cyf(&t[i]) - fy, along, across;
        switch (dir) {
        case 0: along = -dx; across = dy; break;
        case 1: along = dx;  across = dy; break;
        case 2: along = -dy; across = dx; break;
        default: along = dy; across = dx; break;
        }
        if (along < 4) continue;
        /* overlapping in the other axis counts as straight ahead */
        if (dir >= 2) {
            float ox = NK_MIN(t[i].x + t[i].w, s_focus.x + s_focus.w) - NK_MAX(t[i].x, s_focus.x);
            if (ox > 0) across = 0;
        } else {
            /* left / right stay in the row */
            float oy = NK_MIN(t[i].y + t[i].h, s_focus.y + s_focus.h) - NK_MAX(t[i].y, s_focus.y);
            if (oy <= 0) continue;
            across = 0;
        }
        {
            float d = along + 2.5f * (across < 0 ? -across : across);
            if (d < bd) { bd = d; best = i; }
        }
    }
    return best;
}

/* a click at (x, y): pressed now, released next frame */
static void pad_click(struct nk_context *ctx, float x, float y)
{
    nk_input_motion(ctx, (int)x, (int)y);
    nk_input_button(ctx, NK_BUTTON_LEFT, (int)x, (int)y, 1);
    s_pad_release = true;
    s_pad_click_now = true;
}

static void pad_dir(struct nk_context *ctx, int dir)
{
    s_pad_mode = true;
    if (!s_have_focus) return;
    if (s_focus.kind == 1 && dir < 2) {      /* a slider: a step down or up */
        s_pad_slide = dir ? 1 : -1;          /* taken by pad_slider_* as it is drawn */
        return;
    }
    if (!focus_move(dir) && dir >= 2)        /* nothing further: scroll the page */
        nk_input_scroll(ctx, nk_vec2(0, dir == 2 ? 1.0f : -1.0f));
    nk_input_motion(ctx, (int)cxf(&s_focus), (int)cyf(&s_focus));   /* hover it, as a mouse would */
}
