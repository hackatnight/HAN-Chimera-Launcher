/*
 * Look of the launcher-drawn screens (lx_ui), after the HAN-CYD-GBC menus: four themes, a gunmetal
 * header with a bronze edge and twinkling stars, rounded rows with a glowing selected row, values in the
 * accent color on the right, long names that scroll, pad-button hints and an idle screensaver (the
 * wireframe H@N). Text uses the launcher's anti-aliased Montserrat fonts (LVGL's, read straight from
 * their tables). Settings live in /sd/config/ui_menus.txt ("theme=N", "saver=M" minutes, 0 = never).
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "lx_gfx.h"

typedef enum { UF_SMALL, UF_ROW, UF_TITLE, UF_BIG, UF_COUNT } ust_font_t;   /* 16, 20, 24, 28 px */

typedef struct { uint16_t bg, panel, hilite, accent, bronze, text, dim; } ust_colors_t;
extern ust_colors_t UT;                 /* the current theme in RGB565 */

void ust_init(void);                    /* fonts + settings from the card; cheap after the first call */
int64_t ust_ms(void);                   /* animation clock */

/* Themes and the screensaver delay (minutes, 0 = never) */
int         ust_theme(void);
int         ust_theme_count(void);
const char *ust_theme_name(int i);
void        ust_theme_set(int i);
int         ust_saver_min(void);
void        ust_saver_set(int min);
void        ust_settings_save(void);    /* to the card (caller holds the FS guard) */

/* Text: y is the top of the line; drawn only between clip_x0 and clip_x1 (0, 0 = no clip).
 * Returns the x after the text. */
int  ust_text(lx_canvas_t *c, int x, int y, const char *s, uint16_t fg, ust_font_t f, int clip_x0, int clip_x1);
int  ust_text_w(const char *s, ust_font_t f);
int  ust_font_h(ust_font_t f);
/* s cut to fit w pixels, ending in "..." when cut */
void ust_fit(char *out, size_t len, const char *s, ust_font_t f, int w);

/* LVGL's built-in symbols (FontAwesome subset in the Montserrat fonts) */
typedef enum { SYM_DIR, SYM_SAVE, SYM_WIFI, SYM_SETTINGS, SYM_LEFT, SYM_OK, SYM_PLAY, SYM_VOLUME, SYM_MUTE,
               SYM_REFRESH, SYM_KEYBOARD, SYM_BACKSPACE, SYM_EYE_OPEN, SYM_EYE_CLOSE, SYM_LIST, SYM_CLOSE,
               SYM_COUNT } ust_sym_t;
int  ust_sym(lx_canvas_t *c, int x, int y, ust_sym_t s, uint16_t fg, ust_font_t f);   /* returns the x after it */
int  ust_sym_w(ust_sym_t s, ust_font_t f);
void ust_star(lx_canvas_t *c, int cx, int cy, int r, uint16_t color);                 /* five-pointed, filled */

/* Shapes (anti-aliased corners) */
void ust_round(lx_canvas_t *c, int x, int y, int w, int h, int r, uint16_t color);
void ust_round_frame(lx_canvas_t *c, int x, int y, int w, int h, int r, uint16_t color);

/* Pieces */
void ust_header(lx_canvas_t *c, int y, int h, const char *title, int stars_x1);   /* stars up to stars_x1 */
void ust_footer(lx_canvas_t *c, int y, int h);
/* A list row: rounded panel, label left, value right in the accent color. The selected row glows and
 * its label scrolls when too long (sel_ms = when it became selected). */
void ust_row(lx_canvas_t *c, int x, int y, int w, int h, const char *label, const char *value, uint16_t label_color,
             bool sel, int64_t sel_ms, ust_font_t f, int indent);    /* indent: room left for icons */
void ust_button(lx_canvas_t *c, int x, int y, int w, int h, const char *label, bool hot, ust_font_t f);
void ust_glow(lx_canvas_t *c, int x, int y, int w, int h, int r);
/* Dialog box with its own header strip; returns the y below the strip */
int  ust_box(lx_canvas_t *c, int x, int y, int w, int h, const char *title);
/* Pad button hint: a round button with its letter, then the label, right-aligned at x_right.
 * Returns the x where it starts. */
int  ust_hint(lx_canvas_t *c, int x_right, int yc, char letter, const char *label);
void ust_pad_icon(lx_canvas_t *c, int cx, int cy, char letter);
/* Dim what is on the canvas (the app's picture under a menu) */
void ust_darken(uint16_t *px, size_t n);

/* Screensaver: one frame of the wireframe H@N over stars, t in seconds */
void ust_saver_frame(lx_canvas_t *c, float t);
