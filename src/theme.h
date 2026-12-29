/* The look: colours, font, artwork and where things go, from theme.ini beside game.ini. Every line of it is optional.
 * This and main.c are all there is to the look; jobs.c knows nothing of it. */
#pragma once
#include <stdbool.h>
#include "util.h"

typedef struct { unsigned char r, g, b, a; } Colour;
typedef struct { float x, y, w, h; } Box;
typedef struct {
    Colour text, dim, accent, good, bad;            /* accent: headings, what is picked, progress */
    Colour background, panel, border;               /* panel: the list, the log */
    Colour button, button_hover, button_active, button_text, button_text_active;
    char  font[LPATH];                              /* "": the system's */
    float font_size;
    char  icon[LPATH];                              /* the window's */
    char  image[LPATH];                             /* a PNG or JPEG the window is drawn over, "" for none */
    Box   title, tabs, list, main, status;          /* on the image, in its pixels; w 0: not given */
    bool  no_title, capitals;                       /* the image has the name already; buttons in capitals */
    char  button_image[LPATH], button_image_lit[LPATH], bar_image[LPATH], bar_image_lit[LPATH];
    char  lamp_image[LPATH], lamp_image_lit[LPATH], needle_image[LPATH], field_image[LPATH];
    Box   gauge;                                    /* where the needle turns */
    float rounding, row_height;                     /* row_height: in sizes of the font */
} Theme;
extern Theme g_theme;
void theme_load(const char *dir);
