/* Look of the launcher-drawn screens: see lx_ui_style.h. */
#include "lx_ui_style.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_timer.h"
#include "esp_random.h"
#include "lvgl.h"
#include "wire_logo.h"

LV_FONT_DECLARE(lv_font_montserrat_16)
LV_FONT_DECLARE(lv_font_montserrat_20)
LV_FONT_DECLARE(lv_font_montserrat_24)
LV_FONT_DECLARE(lv_font_montserrat_28)

#define CFG_FILE "/sd/config/ui_menus.txt"

/* ── Themes (the CYD GBC's four, 0xRRGGBB) ───────────────────────────────── */

typedef struct {
    const char *name;
    uint32_t bg, panel, hilite, accent, bronze, text, dim;
    uint32_t hdr_top, hdr_a, hdr_b;     /* header: top edge, gradient top, gradient bottom */
} theme_t;

static const theme_t THEMES[] = {
    { "H@N Night", 0x0E1622, 0x1D2A38, 0x34495E, 0x86A8C4, 0x9A8462, 0xE4ECF2, 0x8494A5, 0xC8D6E2, 0x6A7E92, 0x263444 },
    { "Neon",      0x0A0618, 0x1A1030, 0x3A185A, 0xFF3CC8, 0x2CE6FF, 0xF4ECFF, 0x9A88B8, 0xFFB0EE, 0x5A2A7A, 0x1E0E34 },
    { "DMG Green", 0x0F380F, 0x204A20, 0x306230, 0x9BBC0F, 0xB8C858, 0xC8E08C, 0x7A9A40, 0xD0F0A0, 0x4A7A2A, 0x1A3A14 },
    { "Amber CRT", 0x140A02, 0x261606, 0x4A2A08, 0xFFA830, 0xC07010, 0xFFD898, 0xA88050, 0xFFE0B0, 0x7A4A14, 0x2A1606 },
};
#define N_THEMES ((int)(sizeof THEMES / sizeof THEMES[0]))

ust_colors_t UT;
static int s_theme, s_saver = 5;
static bool s_inited;

static inline uint16_t h565(uint32_t c) { return LX_RGB(c >> 16, (c >> 8) & 0xFF, c & 0xFF); }
static uint32_t mix888(uint32_t a, uint32_t b, int t)
{
    int r = ((a >> 16) * (255 - t) + (b >> 16) * t) / 255;
    int g = (((a >> 8) & 0xFF) * (255 - t) + ((b >> 8) & 0xFF) * t) / 255;
    int bl = ((a & 0xFF) * (255 - t) + (b & 0xFF) * t) / 255;
    return (uint32_t)(r << 16 | g << 8 | bl);
}
static uint16_t mixh(uint32_t a, uint32_t b, int t) { return h565(mix888(a, b, t)); }

static void apply_theme(void)
{
    const theme_t *t = &THEMES[s_theme];
    UT = (ust_colors_t){ h565(t->bg), h565(t->panel), h565(t->hilite), h565(t->accent), h565(t->bronze),
                         h565(t->text), h565(t->dim) };
}

int ust_theme(void) { return s_theme; }
int ust_theme_count(void) { return N_THEMES; }
const char *ust_theme_name(int i) { return THEMES[(i % N_THEMES + N_THEMES) % N_THEMES].name; }
void ust_theme_set(int i) { s_theme = (i % N_THEMES + N_THEMES) % N_THEMES; apply_theme(); }
int ust_saver_min(void) { return s_saver; }
void ust_saver_set(int m) { s_saver = m < 0 ? 0 : m; }

void ust_settings_save(void)
{
    FILE *f = fopen(CFG_FILE ".tmp", "w");
    if (!f) return;
    fprintf(f, "theme=%d\nsaver=%d\n", s_theme, s_saver);
    fclose(f);
    remove(CFG_FILE);
    rename(CFG_FILE ".tmp", CFG_FILE);
}

static void settings_load(void)
{
    FILE *f = fopen(CFG_FILE, "r");
    if (!f) return;
    char line[64];
    while (fgets(line, sizeof line, f)) {
        int v;
        if (sscanf(line, "theme=%d", &v) == 1) s_theme = (v % N_THEMES + N_THEMES) % N_THEMES;
        else if (sscanf(line, "saver=%d", &v) == 1) s_saver = v < 0 ? 0 : v;
    }
    fclose(f);
}

int64_t ust_ms(void) { return esp_timer_get_time() / 1000; }

/* ── Fonts: glyph tables copied out of LVGL's Montserrat (4 bpp, plain) once ─ */

typedef struct { const uint8_t *bmp; uint8_t w, h, adv; int8_t ox, oy; } glyph_t;
typedef struct { glyph_t g[95]; glyph_t sym[SYM_COUNT]; int line_h, base; } font_t;
static font_t s_font[UF_COUNT];

static const uint32_t SYM_CODE[SYM_COUNT] = {
    0xF07B, 0xF0C7, 0xF1EB, 0xF013, 0xF053, 0xF00C, 0xF04B, 0xF028, 0xF026,
    0xF021, 0xF11C, 0xF55A, 0xF06E, 0xF070, 0xF00B, 0xF00D,
};

static void glyph_get(const lv_font_t *font, uint32_t code, glyph_t *o)
{
    lv_font_glyph_dsc_t g;
    memset(o, 0, sizeof *o);
    if (!lv_font_get_glyph_dsc(font, &g, code, 0)) return;
    const lv_font_fmt_txt_dsc_t *fd = (const lv_font_fmt_txt_dsc_t *)g.resolved_font->dsc;
    const lv_font_fmt_txt_glyph_dsc_t *gd = &fd->glyph_dsc[g.gid.index];
    o->bmp = fd->bpp == 4 && fd->bitmap_format == LV_FONT_FMT_TXT_PLAIN ? &fd->glyph_bitmap[gd->bitmap_index] : NULL;
    o->w = gd->box_w; o->h = gd->box_h; o->ox = gd->ofs_x; o->oy = gd->ofs_y; o->adv = g.adv_w;
}

static void font_build(font_t *ft, const lv_font_t *font)
{
    ft->line_h = font->line_height;
    ft->base = font->base_line;
    for (int ch = 32; ch < 127; ch++) glyph_get(font, ch, &ft->g[ch - 32]);
    for (int s = 0; s < SYM_COUNT; s++) glyph_get(font, SYM_CODE[s], &ft->sym[s]);
}

static int glyph_draw(lx_canvas_t *c, int x, int baseline, const glyph_t *g, uint16_t fg, int cx0, int cx1)
{
    if (g->bmp && x + g->ox + g->w > cx0 && x + g->ox < cx1) {
        int gx0 = x + g->ox, gy0 = baseline - g->oy - g->h;
        unsigned i = 0;
        for (int r = 0; r < g->h; r++)
            for (int k = 0; k < g->w; k++, i++) {
                int a = (g->bmp[i >> 1] >> ((i & 1) ? 0 : 4)) & 15;
                int px = gx0 + k;
                if (a && px >= cx0 && px < cx1) lx_blend(c, px, gy0 + r, fg, a * 17);
            }
    }
    return x + g->adv;
}

int ust_sym(lx_canvas_t *c, int x, int y, ust_sym_t s, uint16_t fg, ust_font_t f)
{
    const font_t *ft = &s_font[f];
    return glyph_draw(c, x, y + ft->line_h - ft->base, &ft->sym[s], fg, 0, c->w);
}

int ust_sym_w(ust_sym_t s, ust_font_t f) { return s_font[f].sym[s].adv; }

void ust_star(lx_canvas_t *c, int cx, int cy, int r, uint16_t color)
{
    float px[10], py[10];
    for (int i = 0; i < 10; i++) {
        float a = -1.5707963f + i * 0.62831853f, rr = (i & 1) ? r * 0.45f : (float)r;
        px[i] = cx + rr * cosf(a); py[i] = cy + rr * sinf(a);
    }
    for (int y = cy - r; y <= cy + r; y++)
        for (int x = cx - r; x <= cx + r; x++) {
            int in = 0;                                     /* 4x4 samples per pixel */
            for (int sy = 0; sy < 4; sy++)
                for (int sx = 0; sx < 4; sx++) {
                    float tx = x + (sx + 0.5f) / 4, ty = y + (sy + 0.5f) / 4;
                    bool odd = false;
                    for (int i = 0, j = 9; i < 10; j = i++)
                        if ((py[i] > ty) != (py[j] > ty) && tx < (px[j] - px[i]) * (ty - py[i]) / (py[j] - py[i]) + px[i])
                            odd = !odd;
                    in += odd;
                }
            if (in) lx_blend(c, x, y, color, in * 255 / 16);
        }
}

void ust_init(void)
{
    if (s_inited) return;
    font_build(&s_font[UF_SMALL], &lv_font_montserrat_16);
    font_build(&s_font[UF_ROW], &lv_font_montserrat_20);
    font_build(&s_font[UF_TITLE], &lv_font_montserrat_24);
    font_build(&s_font[UF_BIG], &lv_font_montserrat_28);
    settings_load();
    apply_theme();
    s_inited = true;
}

int ust_font_h(ust_font_t f) { return s_font[f].line_h; }

int ust_text_w(const char *s, ust_font_t f)
{
    int w = 0;
    for (; *s; s++) {
        unsigned ch = (unsigned char)*s;
        w += s_font[f].g[(ch < 32 || ch > 126 ? '?' : ch) - 32].adv;
    }
    return w;
}

int ust_text(lx_canvas_t *c, int x, int y, const char *s, uint16_t fg, ust_font_t f, int cx0, int cx1)
{
    const font_t *ft = &s_font[f];
    if (cx1 <= cx0) { cx0 = 0; cx1 = c->w; }
    const int baseline = y + ft->line_h - ft->base;
    for (; *s; s++) {
        unsigned ch = (unsigned char)*s;
        if (x >= cx1) break;
        x = glyph_draw(c, x, baseline, &ft->g[(ch < 32 || ch > 126 ? '?' : ch) - 32], fg, cx0, cx1);
    }
    return x;
}

void ust_fit(char *out, size_t len, const char *s, ust_font_t f, int w)
{
    snprintf(out, len, "%s", s);
    if (ust_text_w(out, f) <= w) return;
    int dots = ust_text_w("...", f);
    size_t n = strlen(out);
    while (n > 0 && ust_text_w(out, f) + dots > w) out[--n] = 0;
    while (n > 0 && out[n - 1] == ' ') out[--n] = 0;
    if (n + 4 <= len) strcat(out, "...");
}

/* ── Shapes ─────────────────────────────────────────────────────────────── */

/* how much of a corner pixel lies inside the circle of radius r (0..255) */
static int cover(float dx, float dy, float r)
{
    float d = sqrtf(dx * dx + dy * dy);
    float v = r - d + 0.5f;
    return v <= 0 ? 0 : v >= 1 ? 255 : (int)(v * 255);
}

void ust_round(lx_canvas_t *c, int x, int y, int w, int h, int r, uint16_t color)
{
    if (r * 2 > h) r = h / 2;
    if (r * 2 > w) r = w / 2;
    lx_fill(c, x, y + r, w, h - 2 * r, color);
    for (int j = 0; j < r; j++) {
        float dy = r - j - 0.5f;
        int inner = 0;
        while (inner < r && cover(r - inner - 0.5f, dy, r) < 255) inner++;
        lx_fill(c, x + inner, y + j, w - 2 * inner, 1, color);
        lx_fill(c, x + inner, y + h - 1 - j, w - 2 * inner, 1, color);
        for (int i = 0; i < inner; i++) {
            int a = cover(r - i - 0.5f, dy, r);
            lx_blend(c, x + i, y + j, color, a);
            lx_blend(c, x + w - 1 - i, y + j, color, a);
            lx_blend(c, x + i, y + h - 1 - j, color, a);
            lx_blend(c, x + w - 1 - i, y + h - 1 - j, color, a);
        }
    }
}

void ust_round_frame(lx_canvas_t *c, int x, int y, int w, int h, int r, uint16_t color)
{
    if (r * 2 > h) r = h / 2;
    if (r * 2 > w) r = w / 2;
    lx_fill(c, x + r, y, w - 2 * r, 1, color);
    lx_fill(c, x + r, y + h - 1, w - 2 * r, 1, color);
    lx_fill(c, x, y + r, 1, h - 2 * r, color);
    lx_fill(c, x + w - 1, y + r, 1, h - 2 * r, color);
    for (int j = 0; j < r; j++)
        for (int i = 0; i < r; i++) {
            float dx = r - i - 0.5f, dy = r - j - 0.5f, d = sqrtf(dx * dx + dy * dy);
            float e = fabsf(d - (r - 0.5f));
            if (e >= 1) continue;
            int a = (int)((1 - e) * 255);
            lx_blend(c, x + i, y + j, color, a);
            lx_blend(c, x + w - 1 - i, y + j, color, a);
            lx_blend(c, x + i, y + h - 1 - j, color, a);
            lx_blend(c, x + w - 1 - i, y + h - 1 - j, color, a);
        }
}

void ust_darken(uint16_t *p, size_t n)
{
    /* 3/8 of the brightness, tinted toward the theme's background */
    const uint16_t bg = UT.bg;
    for (size_t i = 0; i < n; i++) {
        uint16_t v = p[i];
        int r = (v >> 11) * 3 / 8 + (bg >> 11) / 2, g = ((v >> 5) & 63) * 3 / 8 + ((bg >> 5) & 63) / 2,
            b = (v & 31) * 3 / 8 + (bg & 31) / 2;
        p[i] = (uint16_t)((r > 31 ? 31 : r) << 11 | (g > 63 ? 63 : g) << 5 | (b > 31 ? 31 : b));
    }
}

/* ── Header: gunmetal gradient, bronze edge, stars, a shine along the edge ── */

#define EDGE 3
#define N_STARS 48
static struct { int16_t x, y; uint8_t ph; } s_star[N_STARS];
static bool s_stars_seeded;

static uint16_t hdr_color(int y, int h)
{
    const theme_t *t = &THEMES[s_theme];
    return y == 0 ? h565(t->hdr_top) : y >= h - EDGE ? h565(t->bronze) : mixh(t->hdr_a, t->hdr_b, y * 255 / (h - EDGE));
}

static void stars(lx_canvas_t *c, int y0, int h, int x0, int x1)
{
    const theme_t *t = &THEMES[s_theme];
    if (!s_stars_seeded) {
        uint32_t r = esp_random();
        for (int i = 0; i < N_STARS; i++) {
            r = r * 1103515245u + 12345u;
            s_star[i].x = (int16_t)((r >> 8) % 1280);
            s_star[i].y = (int16_t)((r >> 20) % 1000);
            s_star[i].ph = (uint8_t)(r >> 24);
        }
        s_stars_seeded = true;
    }
    int64_t now = ust_ms();
    for (int i = 0; i < N_STARS; i++) {
        int x = s_star[i].x * c->w / 1280, y = y0 + 5 + s_star[i].y * (h - EDGE - 10) / 1000;
        if (x < x0 || x >= x1) continue;
        int b = (int)(128 + 127 * sinf(now * 0.003f + s_star[i].ph * 0.0245f));
        b = b < 45 ? 0 : (b - 45) * 255 / 210;
        if (!b) continue;
        uint32_t tint = t->text;
        if (b > 217) tint = mix888(t->text, 0xFFFFFF, (b - 217) * 255 / 38);
        uint16_t col = h565(tint);
        int wide = b > 190 ? (b - 190) * 255 / 65 : 0, fa = b > 217 ? (b - 217) * 255 / 38 : 0;
        lx_blend(c, x, y, col, b);
        lx_blend(c, x + 1, y, col, wide); lx_blend(c, x, y + 1, col, wide); lx_blend(c, x + 1, y + 1, col, wide);
        for (int k = 2; k <= 4; k++) {
            int a = fa * (5 - k) / 3;
            lx_blend(c, x - k, y, col, a); lx_blend(c, x + 1 + k, y, col, a);
            lx_blend(c, x, y - k, col, a); lx_blend(c, x, y + 1 + k, col, a);
        }
    }
}

static void shine(lx_canvas_t *c, int ey)
{
    const theme_t *t = &THEMES[s_theme];
    int64_t now = ust_ms();
    int sx = (int)((now / 3) % (c->w + 1500)) - 100;
    if (sx >= c->w + 100) return;
    for (int x = sx - 100; x < sx + 100; x++) {
        if (x < 0 || x >= c->w) continue;
        int k = 255 - abs(x - sx) * 255 / 100;
        uint16_t col = mixh(t->bronze, 0xFFFFFF, k * 3 / 4);
        for (int j = 0; j < EDGE; j++) lx_pixel(c, x, ey + j, col);
    }
}

void ust_header(lx_canvas_t *c, int y, int h, const char *title, int stars_x1)
{
    for (int j = 0; j < h; j++) lx_fill(c, 0, y + j, c->w, 1, hdr_color(j, h));
    int tx = 0;
    if (title && *title) {
        char t[160];
        ust_fit(t, sizeof t, title, UF_BIG, (stars_x1 > 0 ? stars_x1 : c->w) - 40);
        tx = ust_text(c, 20, y + (h - EDGE - ust_font_h(UF_BIG)) / 2, t, UT.text, UF_BIG, 0, 0);
    }
    stars(c, y, h, tx + 16, stars_x1 > 0 ? stars_x1 : c->w - 8);
    shine(c, y + h - EDGE);
}

void ust_footer(lx_canvas_t *c, int y, int h)
{
    /* the header's gradient upside down: bronze edge on top */
    for (int j = 0; j < h; j++) lx_fill(c, 0, y + j, c->w, 1, hdr_color(h - 1 - j, h));
}

/* ── Rows, buttons, glow ────────────────────────────────────────────────── */

void ust_glow(lx_canvas_t *c, int x, int y, int w, int h, int r)
{
    const theme_t *t = &THEMES[s_theme];
    int64_t now = ust_ms();
    int p = (int)(128 + 127 * sinf(now * 0.004f));
    uint16_t edge = mixh(t->accent, t->bronze, p);
    ust_round_frame(c, x, y, w, h, r, edge);
    ust_round_frame(c, x + 1, y + 1, w - 2, h - 2, r - 1, edge);
    ust_round_frame(c, x - 1, y - 1, w + 2, h + 2, r + 1, mixh(t->bg, t->accent, p / 3));
    ust_round_frame(c, x - 2, y - 2, w + 4, h + 4, r + 2, mixh(t->bg, t->accent, p / 6));
    /* a light runs along the straight top and bottom edges */
    int span = w - 2 * r, lx = x + r + (int)((now / 3) % (span + 160)) - 80;
    for (int i = -50; i <= 50; i++) {
        int px = lx + i;
        if (px < x + r || px >= x + w - r) continue;
        int k = 255 - abs(i) * 255 / 50;
        uint16_t col = mixh(t->accent, 0xFFFFFF, k * 2 / 3);
        lx_blend(c, px, y, col, k); lx_blend(c, px, y + 1, col, k / 2);
        lx_blend(c, px, y + h - 1, col, k); lx_blend(c, px, y + h - 2, col, k / 2);
    }
}

/* marquee offset for a label `over` pixels too wide: wait, scroll, wait, back */
static int marquee(int64_t ms, int over)
{
    const int64_t wait = 1200, run = (int64_t)over * 1000 / 70;
    int64_t t = ms % (2 * wait + run);
    if (t < wait) return 0;
    if (t < wait + run) return (int)((t - wait) * 70 / 1000);
    return over;
}

void ust_row(lx_canvas_t *c, int x, int y, int w, int h, const char *label, const char *value, uint16_t label_color,
             bool sel, int64_t sel_ms, ust_font_t f, int indent)
{
    const int r = h / 4 > 12 ? 12 : h / 4;
    ust_round(c, x, y, w, h, r, sel ? UT.hilite : UT.panel);
    int fh = ust_font_h(f), ty = y + (h - fh) / 2;
    int x1 = x + w - 16;
    if (value && *value) {
        int vw = ust_text_w(value, f);
        ust_text(c, x1 - vw, ty, value, UT.accent, f, 0, 0);
        x1 -= vw + 16;
    }
    int x0 = x + 16 + indent, lw = ust_text_w(label, f);
    if (lw <= x1 - x0) {
        ust_text(c, x0, ty, label, label_color, f, 0, 0);
    } else if (sel) {
        int off = marquee(ust_ms() - sel_ms, lw - (x1 - x0));
        ust_text(c, x0 - off, ty, label, label_color, f, x0, x1);
    } else {
        char t[256];
        ust_fit(t, sizeof t, label, f, x1 - x0);
        ust_text(c, x0, ty, t, label_color, f, 0, 0);
    }
    if (sel) ust_glow(c, x, y, w, h, r);
}

void ust_button(lx_canvas_t *c, int x, int y, int w, int h, const char *label, bool hot, ust_font_t f)
{
    const int r = h / 4 > 10 ? 10 : h / 4;
    ust_round(c, x, y, w, h, r, hot ? UT.hilite : UT.panel);
    char t[64];
    ust_fit(t, sizeof t, label, f, w - 12);
    ust_text(c, x + (w - ust_text_w(t, f)) / 2, y + (h - ust_font_h(f)) / 2, t, UT.text, f, 0, 0);
    if (hot) ust_glow(c, x, y, w, h, r);
}

int ust_box(lx_canvas_t *c, int x, int y, int w, int h, const char *title)
{
    const theme_t *t = &THEMES[s_theme];
    const int sh = 52;
    /* soft shadow, then the box: panel body, header strip with the bronze edge */
    for (int k = 6; k >= 1; k--) ust_round_frame(c, x - k, y - k + 3, w + 2 * k, h + 2 * k, 14 + k, mixh(0, t->bg, 255 - k * 20));
    ust_round(c, x, y, w, h, 14, UT.bg);
    ust_round_frame(c, x, y, w, h, 14, UT.bronze);
    for (int j = 1; j < sh; j++) {
        int in = j < 14 ? 14 - (int)sqrtf((float)(14 * 14 - (14 - j) * (14 - j))) : 0;
        lx_fill(c, x + 1 + in, y + j, w - 2 - 2 * in, 1, hdr_color(j, sh));
    }
    if (title && *title) {
        char tt[160];
        ust_fit(tt, sizeof tt, title, UF_TITLE, w - 40);
        int tx = ust_text(c, x + 20, y + (sh - EDGE - ust_font_h(UF_TITLE)) / 2, tt, UT.text, UF_TITLE, 0, 0);
        /* stars in the strip's free part */
        stars(c, y, sh, tx + 12, x + w - 12);
    }
    return y + sh;
}

void ust_pad_icon(lx_canvas_t *c, int cx, int cy, char letter)
{
    uint32_t ring;
    switch (letter) {
    case 'A': ring = 0x60C850; break;
    case 'B': ring = 0xF05850; break;
    case 'X': ring = 0x5890F0; break;
    case 'Y': ring = 0xF0C840; break;
    default:  ring = 0xC8CCD4; break;
    }
    const int r = 12;
    for (int j = -r; j <= r; j++)
        for (int i = -r; i <= r; i++) {
            int a = cover((float)i, (float)j, (float)r);
            if (a) lx_blend(c, cx + i, cy + j, h565(ring), a);
        }
    char s[2] = { letter, 0 };
    ust_text(c, cx - ust_text_w(s, UF_SMALL) / 2, cy - ust_font_h(UF_SMALL) / 2, s, LX_RGB(16, 16, 16), UF_SMALL, 0, 0);
}

int ust_hint(lx_canvas_t *c, int x_right, int yc, char letter, const char *label)
{
    int lw = label ? ust_text_w(label, UF_ROW) : 0;
    if (!letter) {                                  /* touch-only button: the label alone */
        int x = x_right - lw;
        if (label) ust_text(c, x, yc - ust_font_h(UF_ROW) / 2, label, UT.text, UF_ROW, 0, 0);
        return x;
    }
    int x = x_right - lw - (label ? 8 : 0) - 26;
    ust_pad_icon(c, x + 13, yc, letter);
    if (label) ust_text(c, x + 34, yc - ust_font_h(UF_ROW) / 2, label, UT.text, UF_ROW, 0, 0);
    return x;
}

/* ── Screensaver: the wireframe H@N rocking over stars flying past ─────── */

#define SAVER_STARS 120
static void wline(lx_canvas_t *c, int x0, int y0, int x1, int y1, uint16_t col)
{
    int dx = abs(x1 - x0), dy = -abs(y1 - y0), sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, e = dx + dy;
    if (dx > 4000 || dy < -4000) return;
    for (;;) {
        lx_pixel(c, x0, y0, col);
        lx_pixel(c, x0 + 1, y0, col);               /* 2 px wide: it is a big screen */
        if (x0 == x1 && y0 == y1) return;
        int e2 = 2 * e;
        if (e2 >= dy) { e += dy; x0 += sx; }
        if (e2 <= dx) { e += dx; y0 += sy; }
    }
}

void ust_saver_frame(lx_canvas_t *c, float t)
{
    const theme_t *th = &THEMES[s_theme];
    static struct { float x, y, z; } st[SAVER_STARS];
    static bool seeded;
    if (!seeded) {
        uint32_t r = esp_random();
        for (int i = 0; i < SAVER_STARS; i++) {
            r = r * 1103515245u + 12345u; st[i].x = ((r >> 8) & 0xFFFF) / 32767.5f - 1;
            r = r * 1103515245u + 12345u; st[i].y = ((r >> 8) & 0xFFFF) / 32767.5f - 1;
            r = r * 1103515245u + 12345u; st[i].z = ((r >> 8) & 0xFFFF) / 65535.0f;
        }
        seeded = true;
    }
    lx_fill(c, 0, 0, c->w, c->h, UT.bg);
    const float cx = c->w / 2.0f, cy = c->h * 0.55f;
    for (int i = 0; i < SAVER_STARS; i++) {
        float z = fmodf(st[i].z - t * 0.25f + 8.0f, 1.0f) + 0.05f;
        int x = (int)(cx + st[i].x * c->w * 0.2f / z), y = (int)(c->h / 2 + st[i].y * c->h * 0.25f / z);
        int lvl = z > 0.75f ? 70 : z > 0.5f ? 130 : z > 0.25f ? 190 : 250;
        uint16_t col = mixh(th->bg, th->text, lvl);
        lx_pixel(c, x, y, col);
        if (lvl == 250) { lx_pixel(c, x + 1, y, col); lx_pixel(c, x, y + 1, col); lx_pixel(c, x + 1, y + 1, col); }
    }
    const float hpx = fminf(c->h * 0.42f, c->w * 0.82f / (WIRE_LOGO_ASPECT / 256.0f));
    const float ay = sinf(t * 1.2f) * 0.35f, ax = sinf(t * 0.9f) * 0.2f, dist = 6.0f;
    const float fov = hpx * 6.0f, depth = 0.2f, ca = cosf(ay), sa = sinf(ay), cb = cosf(ax), sb = sinf(ax);
    const uint16_t c_front = h565(th->accent), c_back = h565(th->bronze), c_side = h565(th->dim);
    int16_t fx[80], fy[80], bx[80], by[80];
    int p = 0;
    for (size_t k = 0; k < sizeof WIRE_LEN; k++) {
        int n = WIRE_LEN[k];
        for (int i = 0; i < n; i++) {
            float x = WIRE_PTS[p + i][0] / 256.0f, y = WIRE_PTS[p + i][1] / 256.0f;
            for (int side = 0; side < 2; side++) {
                float z = side ? depth : -depth;
                float x2 = x * ca - z * sa, z2 = x * sa + z * ca;
                float y2 = y * cb - z2 * sb, z3 = y * sb + z2 * cb + dist;
                if (z3 < 0.2f) z3 = 0.2f;
                int16_t px = (int16_t)(cx + x2 * fov / z3), py = (int16_t)(cy + y2 * fov / z3);
                if (side) { bx[i] = px; by[i] = py; } else { fx[i] = px; fy[i] = py; }
            }
        }
        for (int i = 0; i < n; i++) wline(c, bx[i], by[i], bx[(i + 1) % n], by[(i + 1) % n], c_back);
        for (int i = 0; i < n; i += n > 20 ? 4 : 1) wline(c, fx[i], fy[i], bx[i], by[i], c_side);
        for (int i = 0; i < n; i++) wline(c, fx[i], fy[i], fx[(i + 1) % n], fy[(i + 1) % n], c_front);
        p += n;
    }
}
