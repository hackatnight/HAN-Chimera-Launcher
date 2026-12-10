/*
 * Launcher UI screens: content browser + message box (see lx_ui.h).
 *
 * Everything is redrawn in full on each change (a 800x480 software frame is a
 * few ms) through lx_comp_takeover_begin/end, so the browser works the same
 * over a running app and on the bare launcher. While a screen waits for input it
 * is repainted every 40 ms for its animation (header stars, the glowing selected
 * row, scrolling names); the look is lx_ui_style.c (the HAN-CYD-GBC menus).
 */
#include "lx_ui.h"
#include "lx_gfx.h"
#include "lx_ui_style.h"
#include "lx_comp.h"
#include "lx_usbdisk.h"
#include "lx_input.h"
#include "lx_audio.h"
#include "lx_net.h"
#include "nvs.h"
#include "bsp.h"
#include "lx_zip.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "lx_ui";

/* Paths are capped at PATH_LEN on purpose; a longer one is cut, not overflowed */
#pragma GCC diagnostic ignored "-Wformat-truncation"

#define DATA_DIR      "/sd/launcher"
#define FAV_FILE      DATA_DIR "/favorites.txt"
#define RECENT_FILE   DATA_DIR "/recent.txt"
#define MAX_RECENT    50
#define MAX_ENTRIES   32768        /* a folder of 14k Spectrum games fits (entries + names in PSRAM) */
#define PATH_LEN      256
#define SEARCH_LEN    32

/* Layout (landscape logical pixels; text = Montserrat, lx_ui_style.c) */
#define HDR_H     64
#define BAR_H     48          /* search bar, when there is a search */
#define ROW_H     54
#define FTR_H     56
#define MARGIN    16

/* Colors: the theme's (lx_ui_style.h), plus a few that mean something */
#define C_BG      UT.bg
#define C_SEL     UT.hilite
#define C_TEXT    UT.text
#define C_DIM     UT.dim
#define C_DIR     UT.accent
#define C_BOX     UT.panel
#define C_BTN     UT.panel
#define C_FAV     LX_RGB(250, 210, 60)
#define C_SAVE    LX_RGB(80, 220, 120)
#define C_WARN    LX_RGB(240, 110, 90)

/* ── Guard (SVC_ENTER/LEAVE of the caller) ─────────────────────────────── */

static void (*s_enter)(void), (*s_leave)(void);

void lx_ui_set_guard(void (*enter)(void), void (*leave)(void))
{
    s_enter = enter;
    s_leave = leave;
}

/* What modal boxes are drawn on: the browser list, or a frozen copy of the
 * app's picture (menus and messages an app calls up over its own screen). */
static uint16_t *s_backdrop;

static void guard_in(void)  { if (s_enter) s_enter(); }
static void guard_out(void) { if (s_leave) s_leave(); }

/* ── Small helpers ─────────────────────────────────────────────────────── */

static void *ps_alloc(size_t n)            { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM); }
static void *ps_realloc(void *p, size_t n) { return heap_caps_realloc(p, n, MALLOC_CAP_SPIRAM); }

static const char *base_name(const char *path)
{
    const char *s = strrchr(path, '/');
    return s ? s + 1 : path;
}

static bool ci_contains(const char *hay, const char *needle)
{
    size_t n = strlen(needle);
    if (!n) return true;
    for (; *hay; hay++)
        if (strncasecmp(hay, needle, n) == 0) return true;
    return false;
}

static bool s_real_names;               /* file manager: show names as they are */
/* File manager's last pick (until reboot): the next call opens on it */
static EXT_RAM_BSS_ATTR char s_fm_cfg_root[256], s_fm_root[256], s_fm_last[256];   /* PSRAM */
static bool s_fm_on_usb;

/* ── Line files (favorites, recents) ───────────────────────────────────── */

typedef struct {
    char  *buf;
    char **line;
    int    n;
} lines_t;

static void lines_free(lines_t *l)
{
    heap_caps_free(l->buf);
    heap_caps_free(l->line);
    memset(l, 0, sizeof(*l));
}

static void lines_load(lines_t *l, const char *path)
{
    lines_free(l);
    FILE *f = fopen(path, "rb");
    if (!f) return;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 256 * 1024 || !(l->buf = ps_alloc(sz + 1))) {
        fclose(f);
        return;
    }
    sz = (long)fread(l->buf, 1, sz, f);
    fclose(f);
    l->buf[sz] = 0;
    int cap = 1;
    for (long i = 0; i < sz; i++) cap += l->buf[i] == '\n';
    l->line = ps_alloc(cap * sizeof(char *));
    if (!l->line) return;
    for (char *p = l->buf; *p;) {
        char *e = strchr(p, '\n');
        if (e) *e = 0;
        size_t k = strlen(p);
        while (k && (p[k - 1] == '\r' || p[k - 1] == ' ')) p[--k] = 0;
        if (k) l->line[l->n++] = p;
        if (!e) break;
        p = e + 1;
    }
}

static int lines_find(const lines_t *l, const char *s)
{
    for (int i = 0; i < l->n; i++)
        if (strcmp(l->line[i], s) == 0) return i;
    return -1;
}

/* Rewrites `path` as: [first] + every line of l except `drop`, at most max lines. */
static void lines_write(const lines_t *l, const char *path, const char *first, const char *drop, int max)
{
    mkdir(DATA_DIR, 0775);
    FILE *f = fopen(path, "wb");
    if (!f) {
        ESP_LOGW(TAG, "cannot write %s", path);
        return;
    }
    int n = 0;
    if (first) { fprintf(f, "%s\n", first); n++; }
    for (int i = 0; i < l->n && n < max; i++) {
        if (drop && strcmp(l->line[i], drop) == 0) continue;
        fprintf(f, "%s\n", l->line[i]);
        n++;
    }
    fclose(f);
}

/* ── Browser state ─────────────────────────────────────────────────────── */

enum { TAB_ALL, TAB_FAV, TAB_RECENT, TAB_COUNT };
/* ── Display names ──────────────────────────────────────────────────────
 * "<root>/gamenames.txt": lines "mslug=Metal Slug", the ROM's file name
 * without extension = the name shown, sorted and searched (the Neo Geo set
 * uses short MAME names; same file as RetroESP32_P4's). */
#define NAMES_FILE "gamenames.txt"
static lines_t s_names;                 /* line[i] = key, then its name after the 0 that replaced "=" */

static int names_cmp(const void *a, const void *b)
{
    return strcasecmp(*(char *const *)a, *(char *const *)b);
}

static void names_load(const char *root)
{
    char path[PATH_LEN];
    snprintf(path, sizeof(path), "%s/" NAMES_FILE, root);
    lines_load(&s_names, path);
    int n = 0;
    for (int i = 0; i < s_names.n; i++) {
        char *eq = strchr(s_names.line[i], '=');
        if (!eq || eq == s_names.line[i] || !eq[1]) continue;
        *eq = 0;
        s_names.line[n++] = s_names.line[i];
    }
    s_names.n = n;
    if (n > 1) qsort(s_names.line, n, sizeof(char *), names_cmp);
    if (n) ESP_LOGI(TAG, "%d display names from %s", n, path);
}

static const char *names_find(const char *file)
{
    if (!s_names.n) return NULL;
    char key[64];
    snprintf(key, sizeof(key), "%s", file);
    char *dot = strrchr(key, '.');
    if (dot && dot != key) *dot = 0;
    const char *k = key;
    char **hit = bsearch(&k, s_names.line, s_names.n, sizeof(char *), names_cmp);
    return hit ? *hit + strlen(*hit) + 1 : NULL;
}

/* "Super_Mario Bros (U).nes" -> "Super Mario Bros (U)"; "mslug.zip" -> "Metal Slug" with gamenames.txt */
static void pretty(const char *name, bool is_dir, char *out, size_t len)
{
    snprintf(out, len, "%s", name);
    if (s_real_names) return;
    if (!is_dir) {
        const char *full = names_find(name);
        if (full) {
            snprintf(out, len, "%s", full);
            return;
        }
        char *dot = strrchr(out, '.');
        if (dot && dot != out) *dot = 0;
    }
    for (char *p = out; *p; p++)
        if (*p == '_') *p = ' ';
}

static const char *const TAB_NAME[TAB_COUNT] = { "All", "Favorites", "Recent" };

enum { E_DIR = 1, E_SAVE_KNOWN = 2, E_SAVE = 4 };

typedef struct {
    const char *name;            /* TAB_ALL: file name; other tabs: full path */
    uint32_t    off;             /* while loading TAB_ALL: offset into pool   */
    uint8_t     flags;
} ent_t;

static struct {
    const papp_pick_cfg_t *cfg;
    char        root[PATH_LEN];
    char        sd_root[PATH_LEN];   /* the app's root, on the SD card ("" if it isn't) */
    bool        on_usb;          /* browsing the USB drive's copy of it instead */
    char        dir[PATH_LEN];   /* TAB_ALL's folder */
    int         tab;
    ent_t      *ents;
    int         n;
    int        *view;            /* indices into ents passing the search */
    int         nview;
    char       *pool;
    size_t      pool_len, pool_cap;
    lines_t     favs, recents;
    char        search[SEARCH_LEN];
    int         sel, top;
    int         off;             /* pixels the list sits above row `top`: a finger is moving it */
    bool        kb;              /* on-screen keyboard shown */
    lx_canvas_t cv;
} S;

void lx_ui_reset(void)
{
    heap_caps_free(s_backdrop);
    s_backdrop = NULL;
    heap_caps_free(S.ents);
    heap_caps_free(S.view);
    heap_caps_free(S.pool);
    lines_free(&S.favs);
    lines_free(&S.recents);
    lines_free(&s_names);
    memset(&S, 0, sizeof(S));
}

/* name (a file name or a path) is in the comma-separated list */
static bool in_list(const char *list, const char *name)
{
    const char *slash = strrchr(name, '/');
    if (slash) name = slash + 1;
    size_t n = strlen(name);
    for (const char *p = list; *p;) {
        const char *e = strchr(p, ',');
        size_t k = e ? (size_t)(e - p) : strlen(p);
        if (k == n && strncasecmp(p, name, n) == 0) return true;
        if (!e) break;
        p = e + 1;
    }
    return false;
}

static bool ext_listed(const char *exts, const char *dot)
{
    size_t n = strlen(dot);
    for (const char *p = exts; *p;) {
        const char *e = strchr(p, ',');
        size_t k = e ? (size_t)(e - p) : strlen(p);
        if (k == n && strncasecmp(p, dot, n) == 0) return true;
        if (!e) break;
        p = e + 1;
    }
    return false;
}

/* Zipped ROMs: an emulator whose list has no .zip of its own also sees .zip files; the one picked
 * is handed over under its virtual name (Zelda.zip with Zelda.nes inside -> Zelda.nes), which the
 * launcher's file service unpacks on open (lx_zip.h). */
static bool zip_mode(void)
{
    const char *exts = S.cfg->extensions;
    return !s_real_names && exts && *exts && !ext_listed(exts, ".zip");
}

static bool is_zip(const char *name)
{
    const char *dot = strrchr(name, '.');
    return dot && strcasecmp(dot, ".zip") == 0;
}

static bool ext_ok(const char *name)
{
    if ((S.cfg->flags & PAPP_PICK_EXCLUDE_F) && S.cfg->exclude && in_list(S.cfg->exclude, name))
        return false;
    const char *exts = S.cfg->extensions;
    if (!exts || !*exts) return true;
    const char *dot = strrchr(name, '.');
    if (!dot) return false;
    if (zip_mode() && is_zip(name)) return true;
    return ext_listed(exts, dot);
}

/* The name the app opens: rom itself, or for a zip "dir/stem<ext of its ROM member>"; false if
 * the zip holds no file the emulator takes */
static bool rom_name(const char *rom, char *out, size_t len)
{
    snprintf(out, len, "%s", rom);
    if (!zip_mode() || !is_zip(rom)) return true;
    lx_zip_member_t m;
    if (!lx_zip_find(rom, S.cfg->extensions, &m)) return false;
    const char *dot = strrchr(m.name, '.');
    snprintf(out + strlen(rom) - 4, len - (strlen(rom) - 4), "%s", dot);
    return true;
}

static void full_path(const ent_t *e, char *out, size_t len)
{
    if (S.tab == TAB_ALL) snprintf(out, len, "%s/%s", S.dir, e->name);
    else snprintf(out, len, "%s", e->name);
}

static void save_path(const char *rom, char *out, size_t len)
{
    out[0] = 0;
    if (!S.cfg->save_dir || !*S.cfg->save_dir) return;
    char name[PATH_LEN];
    snprintf(name, sizeof(name), "%s", base_name(rom));
    if (S.cfg->flags & PAPP_PICK_SAVE_NOEXT_F) {
        char *dot = strrchr(name, '.');
        if (dot && dot != name) *dot = 0;
    }
    snprintf(out, len, "%s/%s%s", S.cfg->save_dir, name, S.cfg->save_ext ? S.cfg->save_ext : ".sav");
}

static bool has_save(ent_t *e)
{
    if (e->flags & E_DIR) return false;
    if (!(e->flags & E_SAVE_KNOWN)) {
        char rom[PATH_LEN], sv[PATH_LEN];
        full_path(e, rom, sizeof(rom));
        char name[PATH_LEN];
        if ((S.cfg->flags & PAPP_PICK_SAVE_NOEXT_F) || !rom_name(rom, name, sizeof(name)))
            snprintf(name, sizeof(name), "%s", rom);
        save_path(name, sv, sizeof(sv));
        struct stat st;
        if (sv[0] && stat(sv, &st) == 0 && st.st_size > 0) e->flags |= E_SAVE;
        e->flags |= E_SAVE_KNOWN;
    }
    return e->flags & E_SAVE;
}

static bool is_fav(const ent_t *e)
{
    if (e->flags & E_DIR) return false;
    char rom[PATH_LEN];
    full_path(e, rom, sizeof(rom));
    return lines_find(&S.favs, rom) >= 0;
}

static int ent_cmp(const void *a, const void *b)
{
    const ent_t *x = a, *y = b;
    if ((x->flags & E_DIR) != (y->flags & E_DIR)) return (y->flags & E_DIR) - (x->flags & E_DIR);
    if (!s_names.n) return strcasecmp(base_name(x->name), base_name(y->name));
    char a1[PATH_LEN], b1[PATH_LEN];
    pretty(base_name(x->name), x->flags & E_DIR, a1, sizeof(a1));
    pretty(base_name(y->name), y->flags & E_DIR, b1, sizeof(b1));
    return strcasecmp(a1, b1);
}

static bool add_ent(const char *name, uint8_t flags, bool pooled)
{
    if (S.n >= MAX_ENTRIES) return false;
    if (S.n % 256 == 0) {
        ent_t *ne = ps_realloc(S.ents, (S.n + 256) * sizeof(ent_t));
        if (!ne) return false;
        S.ents = ne;
    }
    ent_t *e = &S.ents[S.n];
    memset(e, 0, sizeof(*e));
    e->flags = flags;
    if (pooled) {
        size_t k = strlen(name) + 1;
        if (S.pool_len + k > S.pool_cap) {
            size_t cap = S.pool_cap ? S.pool_cap * 2 : 16384;
            while (cap < S.pool_len + k) cap *= 2;
            char *np = ps_realloc(S.pool, cap);
            if (!np) return false;
            S.pool = np;
            S.pool_cap = cap;
        }
        memcpy(S.pool + S.pool_len, name, k);
        e->off = S.pool_len;
        S.pool_len += k;
    } else {
        e->name = name;
    }
    S.n++;
    return true;
}

static void apply_filter(void)
{
    const ent_t *keep = (S.nview && S.sel < S.nview) ? &S.ents[S.view[S.sel]] : NULL;
    heap_caps_free(S.view);
    S.view = ps_alloc((S.n ? S.n : 1) * sizeof(int));
    S.nview = 0;
    int sel = 0;
    char disp[PATH_LEN];
    for (int i = 0; i < S.n && S.view; i++) {
        pretty(base_name(S.ents[i].name), S.ents[i].flags & E_DIR, disp, sizeof(disp));
        if (!ci_contains(disp, S.search)) continue;
        if (&S.ents[i] == keep) sel = S.nview;
        S.view[S.nview++] = i;
    }
    S.sel = sel;
    S.top = 0;
    S.off = 0;
}

/* Left / Right in the list: start of the previous / next first letter (digits and signs count as '#'), so a
 * folder of thousands of games is a few presses from any letter. Folders and files are grouped apart. */
static int letter_of(int v)
{
    const ent_t *e = &S.ents[S.view[v]];
    const char *s = base_name(e->name);
    while (*s && !isalnum((unsigned char)*s)) s++;
    int c = toupper((unsigned char)*s);
    return (c >= 'A' && c <= 'Z' ? c : '#') | (e->flags & E_DIR ? 0x100 : 0);
}

static int letter_jump(int sel, int dir)
{
    if (S.nview < 2) return sel;
    int g = letter_of(sel), i = sel;
    if (dir > 0) {
        while (i < S.nview - 1 && letter_of(i) == g) i++;
        return letter_of(i) == g ? sel : i;
    }
    while (i > 0 && letter_of(i - 1) == g) i--;          /* start of this letter */
    if (i == sel && i > 0) {                             /* already there: start of the one before */
        int g2 = letter_of(--i);
        while (i > 0 && letter_of(i - 1) == g2) i--;
    }
    return i;
}

static void select_name(const char *name)
{
    for (int i = 0; i < S.nview; i++)
        if (strcmp(base_name(S.ents[S.view[i]].name), name) == 0) { S.sel = i; return; }
}

static void load_tab(void)
{
    S.n = 0;
    S.pool_len = 0;
    S.nview = 0;
    if (S.tab == TAB_ALL) {
        DIR *d = opendir(S.dir);
        if (d) {
            struct dirent *de;
            while ((de = readdir(d))) {
                if (de->d_name[0] == '.') continue;
                bool dir = de->d_type == DT_DIR;
                if (dir && (S.cfg->flags & PAPP_PICK_NO_DIRS_F)) continue;
                if (!dir && !ext_ok(de->d_name)) continue;
                if (!add_ent(de->d_name, dir ? E_DIR : 0, true)) break;
            }
            closedir(d);
        }
        for (int i = 0; i < S.n; i++) S.ents[i].name = S.pool + S.ents[i].off;
    } else {
        const lines_t *l = S.tab == TAB_FAV ? &S.favs : &S.recents;
        size_t rl = strlen(S.root);
        for (int i = 0; i < l->n; i++)
            if (strncmp(l->line[i], S.root, rl) == 0 && l->line[i][rl] == '/' && ext_ok(l->line[i]))
                add_ent(l->line[i], 0, false);
    }
    if (S.tab != TAB_RECENT && S.n > 1) qsort(S.ents, S.n, sizeof(ent_t), ent_cmp);
    S.sel = 0;
    apply_filter();
}

/* ── Drawing ───────────────────────────────────────────────────────────── */

static bool frame_begin(void)
{
    guard_in();
    uint16_t *fb = lx_comp_takeover_begin();
    if (!fb) {
        guard_out();
        return false;
    }
    const bsp_info_t *b = bsp_info();
    lx_canvas_init(&S.cv, fb, b->display_w, b->display_h, b->display_rot);
    return true;
}

static void frame_end(void)
{
    lx_comp_launcher_end();
    guard_out();
}

static void button(int x, int y, int w, int h, const char *label, bool hot)
{
    ust_button(&S.cv, x, y, w, h, label, hot, UF_ROW);
}

/* ── Repaint + animation ───────────────────────────────────────────────────
 * Each screen paints itself through show(): the painter is kept, and wait_action repaints it every
 * 40 ms while nothing happens, which is what moves the header's stars, the selected row's glow and a
 * long name that scrolls. sel_track() notes when the selection changed (a long name starts at its
 * beginning again). */
static void (*s_paint)(void);
static int64_t s_sel_ms;
static int s_sel_key = -1;

static void sel_track(int key)
{
    if (key != s_sel_key) { s_sel_key = key; s_sel_ms = ust_ms(); }
}

static void show(void (*paint)(void))
{
    s_paint = paint;
    if (frame_begin()) {
        paint();
        frame_end();
    }
}

/* Footer hints (touch targets too), right-aligned */
typedef struct { char key; const char *label; int act; int x, w; } fbtn_t;
enum { A_NONE, A_UP, A_DOWN, A_LEFT, A_RIGHT, A_OK, A_BACK, A_FAV, A_SEARCH, A_TABP, A_TABN, A_RUN,
       A_CHAR, A_DEL, A_CLEAR, A_PGUP, A_PGDN, A_TAP, A_SCROLL, A_ABORT, A_MENU, A_EXIT, A_DRIVE };
/* Drive (touch, F2): SD card <-> USB drive, shown while a USB drive is mounted and the root is on the card.
 * Exit (touch only): leaves the browser from any folder (B Back climbs one folder at a time). Key 0 = no pad icon. */
static fbtn_t s_fbtn[] = { { 0, "USB", A_DRIVE, 0, 0 }, { 'Y', "Search", A_SEARCH, 0, 0 }, { 'X', "Favorite", A_FAV, 0, 0 },
                           { 'B', "Back", A_BACK, 0, 0 }, { 0, "Exit", A_EXIT, 0, 0 } };
#define N_FBTN (sizeof(s_fbtn) / sizeof(s_fbtn[0]))
static int s_gear_x;                    /* the header's menu-settings button (tap) */

/* Footer: the header's bar upside down, a left text and pad hints on the right */
static void draw_footer(const char *left, fbtn_t *b, int nb)
{
    lx_canvas_t *c = &S.cv;
    int fy = c->h - FTR_H, yc = fy + FTR_H / 2 + 1;
    ust_footer(c, fy, FTR_H);
    if (left) ust_text(c, MARGIN + 4, yc - ust_font_h(UF_ROW) / 2, left, C_DIM, UF_ROW, 0, 0);
    int x = c->w - MARGIN;
    for (int k = nb - 1; k >= 0; k--) {
        if (!b[k].label) { b[k].w = 0; continue; }      /* hidden (the USB button without a drive) */
        int x0 = ust_hint(c, x, yc, b[k].key, b[k].label);
        b[k].x = x0 - 6;
        b[k].w = x - x0 + 12;
        x = x0 - 22;
    }
}

static int list_top(void) { return HDR_H + (S.search[0] || S.kb ? BAR_H : 0); }

/* The SD/USB button: the app's root is on the card, and a USB drive is mounted (or we are on it) */
static bool drive_switch_ok(void)
{
    if (!S.sd_root[0]) return false;
    if (S.on_usb) return true;
    lx_usbdisk_info_t u;
    lx_usbdisk_info(&u);
    return u.mounted;
}

/* "/sd/roms/nes" <-> "/usb/roms/nes" (or "/usb" when the drive has no such folder) */
static void names_reload(void);
static void switch_drive(void)
{
    char r[PATH_LEN];
    if (S.on_usb) {
        snprintf(r, sizeof(r), "%s", S.sd_root);
    } else {
        struct stat st;
        snprintf(r, sizeof(r), LX_USBDISK_PATH "%s", S.sd_root + 3);
        guard_in();
        if (stat(r, &st) != 0 || !S_ISDIR(st.st_mode)) snprintf(r, sizeof(r), LX_USBDISK_PATH);
        guard_out();
    }
    S.on_usb = !S.on_usb;
    snprintf(S.root, sizeof(S.root), "%s", r);
    snprintf(S.dir, sizeof(S.dir), "%s", r);
    S.tab = TAB_ALL;
    S.search[0] = 0;
    S.sel = S.top = S.off = 0;
    guard_in();
    names_reload();
    load_tab();
    guard_out();
}

static int kb_top(void);

static int list_rows(void)
{
    int bottom = S.kb ? kb_top() : S.cv.h - FTR_H;
    return (bottom - list_top()) / ROW_H;
}

static int tab_w(int t) { return ust_text_w(TAB_NAME[t], UF_ROW) + 28; }

static void draw_list_body(void)
{
    lx_canvas_t *c = &S.cv;
    lx_fill(c, 0, 0, c->w, c->h, C_BG);

    /* Rows first: a list a finger is moving sits part of a row up, and the header and the footer are
     * drawn over its two ends */
    int rows = list_rows(), y0 = list_top();
    if (S.kb) S.off = 0;
    if (S.sel < S.top + (S.off > 0)) { S.top = S.sel; S.off = 0; }
    if (S.sel >= S.top + rows) { S.top = S.sel - rows + 1; S.off = 0; }
    if (S.top < 0) S.top = 0;
    if (S.nview == 0) {
        const char *msg = S.search[0] ? "No matches" :
                          S.tab == TAB_FAV ? "No favorites yet (X adds one)" :
                          S.tab == TAB_RECENT ? "Nothing played yet" : "No files here";
        ust_text(c, MARGIN + 40, y0 + 24, msg, C_DIM, UF_TITLE, 0, 0);
    } else {
        sel_track(S.view[S.sel]);
    }
    const bool bar = S.nview > rows;
    const int rx = 12, rw = c->w - 24 - (bar ? 12 : 0), rh = ROW_H - 8;
    char disp[PATH_LEN];
    for (int r = 0; r < rows + (S.off > 0) && S.top + r < S.nview; r++) {
        int i = S.top + r;
        ent_t *e = &S.ents[S.view[i]];
        int y = y0 + 4 + r * ROW_H - S.off;
        bool dir = e->flags & E_DIR, fav = !dir && is_fav(e), sv = !dir && has_save(e);
        pretty(base_name(e->name), dir, disp, sizeof(disp));
        ust_row(c, rx, y, rw, rh, disp, NULL, dir ? C_DIR : C_TEXT, i == S.sel, s_sel_ms, UF_TITLE, 44);
        int iy = y + (rh - ust_font_h(UF_TITLE)) / 2, ix = rx + 18;
        if (dir) ust_sym(c, ix, iy, SYM_DIR, UT.bronze, UF_TITLE);
        else if (fav) ust_star(c, ix + 12, y + rh / 2, 12, C_FAV);
        else ust_star(c, ix + 12, y + rh / 2, 5, lx_mix565(i == S.sel ? C_SEL : C_BOX, C_DIM, 110));
        if (sv) ust_sym(c, rx + rw - 18 - ust_sym_w(SYM_SAVE, UF_ROW), y + (rh - ust_font_h(UF_ROW)) / 2, SYM_SAVE, C_SAVE, UF_ROW);
    }
    if (bar) {                                           /* scroll bar */
        int avail = rows * ROW_H, h = avail * rows / S.nview;
        if (h < 24) h = 24;
        int px = S.top * ROW_H + S.off, maxpx = (S.nview - rows) * ROW_H;
        int yb = y0 + (maxpx > 0 ? (avail - h) * px / maxpx : 0);
        ust_round(c, c->w - 14, y0 + 4, 6, avail - 8, 3, C_BOX);
        ust_round(c, c->w - 14, yb + 4, 6, h - 8, 3, UT.accent);
    }

    /* Header: title + location, then the menu-settings button and the tabs on the right */
    char where[160];
    if (S.tab == TAB_ALL && strlen(S.dir) > strlen(S.root))
        snprintf(where, sizeof(where), "%s%s", S.cfg->title ? S.cfg->title : "", S.dir + strlen(S.root));
    else
        snprintf(where, sizeof(where), "%s", S.cfg->title ? S.cfg->title : "Browse");
    int tx = c->w - MARGIN;
    for (int t = TAB_COUNT - 1; t >= 0; t--) tx -= tab_w(t) + 8;
    s_gear_x = tx - 52;
    ust_header(c, 0, HDR_H, where, s_gear_x - 8);
    int px = tx + 8, ty = 12, th = HDR_H - 27;
    for (int t = 0; t < TAB_COUNT; t++) {
        int w = tab_w(t);
        ust_round(c, px, ty, w, th, th / 2, t == S.tab ? UT.hilite : UT.panel);
        if (t == S.tab) ust_round_frame(c, px, ty, w, th, th / 2, UT.accent);
        ust_text(c, px + 14, ty + (th - ust_font_h(UF_ROW)) / 2, TAB_NAME[t], t == S.tab ? C_TEXT : C_DIM, UF_ROW, 0, 0);
        px += w + 8;
    }
    ust_round(c, s_gear_x, ty, 44, th, th / 2, UT.panel);
    ust_sym(c, s_gear_x + (44 - ust_sym_w(SYM_SETTINGS, UF_ROW)) / 2, ty + (th - ust_font_h(UF_ROW)) / 2, SYM_SETTINGS,
            C_DIM, UF_ROW);

    /* Search bar */
    if (S.search[0] || S.kb) {
        char bar_t[80];
        int by = HDR_H + 4, bh = BAR_H - 8;
        ust_round(c, 12, by, c->w - 24, bh, bh / 2, C_BOX);
        ust_round_frame(c, 12, by, c->w - 24, bh, bh / 2, UT.bronze);
        int x = ust_sym(c, 30, by + (bh - ust_font_h(UF_ROW)) / 2, SYM_KEYBOARD, UT.accent, UF_ROW);
        snprintf(bar_t, sizeof(bar_t), "%s%s", S.search, S.kb ? "_" : "");
        ust_text(c, x + 14, by + (bh - ust_font_h(UF_ROW)) / 2, bar_t, C_TEXT, UF_ROW, 0, 0);
        snprintf(bar_t, sizeof(bar_t), "%d match%s", S.nview, S.nview == 1 ? "" : "es");
        ust_text(c, c->w - 34 - ust_text_w(bar_t, UF_ROW), by + (bh - ust_font_h(UF_ROW)) / 2, bar_t, C_DIM, UF_ROW, 0, 0);
    }

    /* Footer: position + pad hints */
    if (!S.kb) {
        char pos[32];
        snprintf(pos, sizeof(pos), "%d / %d", S.nview ? S.sel + 1 : 0, S.nview);
        s_fbtn[0].label = !drive_switch_ok() ? NULL : S.on_usb ? "SD card" : "USB";
        draw_footer(pos, s_fbtn, N_FBTN);
    }
}

/* ── Input → actions ───────────────────────────────────────────────────── */

typedef struct { int act; int ch; int x, y; } act_t;

static struct {
    int     rep_act;             /* held direction for auto-repeat */
    int     rep_code;            /* button bit or key usage that started it (+0x10000 for keys) */
    int64_t rep_next;
    bool    touch_down;
    bool    touch_held;          /* a finger down when the screen opened: ignored until lifted */
    int     tx0, ty0, tx, ty;
    bool    drag_ok;             /* the file list is up: a finger moves it (elsewhere a swipe is a page) */
    bool    dragging;
    bool    no_tap;              /* this touch stopped a coasting list: its release picks nothing */
    int     px0;                 /* where the list was when the finger came down */
    int     y_prev;              /* finger speed: last sample */
    int64_t t_prev;
    float   vel;                 /* list speed, pixels a second, + = toward the end */
    int     dir;                 /* which way it was last going */
    int64_t coast_t;
} I;

#define REPEAT_DELAY_US 350000
#define REPEAT_RATE_US   70000

/* ── The list under a finger ───────────────────────────────────────────── */

#define DRAG_START     16        /* pixels a finger moves before the list goes with it */
#define FLING_MIN     200        /* pixels a second at lift-off, under which the list just stops */
#define FLING_MAX   12000
#define COAST_MIN     160        /* coasting slower than this, it settles on a whole row */
#define COAST_TAU    0.33f       /* seconds for a coasting list to lose 63% of its speed */
#define SETTLE_SPEED  400

static int scroll_px(void) { return S.top * ROW_H + S.off; }

/* Puts the list at px, kept inside its ends; the selection stays on a row that is wholly shown.
 * False if it was there already. */
static bool scroll_to(int px)
{
    int rows = list_rows(), max = (S.nview - rows) * ROW_H;
    if (max < 0) max = 0;
    if (px > max) px = max;
    if (px < 0) px = 0;
    if (px == scroll_px()) return false;
    S.top = px / ROW_H;
    S.off = px % ROW_H;
    int lo = S.top + (S.off > 0), hi = S.top + rows - 1;
    if (hi > S.nview - 1) hi = S.nview - 1;
    if (S.sel < lo) S.sel = lo;
    if (S.sel > hi) S.sel = hi;
    return true;
}

/* A finger is down at I.tx, I.ty: true if the list moved under it */
static bool list_drag(int64_t now)
{
    int dy = I.ty - I.ty0;
    if (!I.dragging) {
        if (I.ty0 < list_top() || I.ty0 >= S.cv.h - FTR_H) return false;    /* began on the header or footer */
        if (abs(dy) < DRAG_START || abs(dy) < abs(I.tx - I.tx0)) return false;
        I.dragging = true;
    }
    if (I.ty != I.y_prev || now - I.t_prev > 60000) {       /* its speed, for when it lifts */
        float v = (float)(I.y_prev - I.ty) * 1e6f / (float)(now - I.t_prev + 1);
        I.vel = I.vel * 0.4f + v * 0.6f;
        I.y_prev = I.ty;
        I.t_prev = now;
    }
    return scroll_to(I.px0 - dy);
}

/* No finger: the list coasts on from a flick, then comes to rest on a whole row. True if it moved. */
static bool list_coast(int64_t now)
{
    if (I.vel == 0 && S.off == 0) return false;
    float dt = (float)(now - I.coast_t) / 1e6f;
    if (dt < 0.004f) return false;
    if (dt > 0.1f) dt = 0.1f;
    I.coast_t = now;
    float speed = I.vel < 0 ? -I.vel : I.vel;
    if (speed >= COAST_MIN) {
        I.dir = I.vel < 0 ? -1 : 1;
        int step = (int)(speed * dt + 0.5f);
        if (step < 1) step = 1;
        I.vel -= I.vel * dt / COAST_TAU;
        if (!scroll_to(scroll_px() + I.dir * step)) I.vel = 0;     /* at an end */
        return true;
    }
    I.vel = 0;
    if (S.off == 0) return false;
    int dir = I.dir ? I.dir : S.off >= ROW_H / 2 ? 1 : -1;
    int goal = (S.top + (dir > 0)) * ROW_H, step = (int)(SETTLE_SPEED * dt + 0.5f), px = scroll_px();
    if (step < 1) step = 1;
    px = dir > 0 ? (px + step > goal ? goal : px + step) : (px - step < goal ? goal : px - step);
    if (!scroll_to(px)) S.off = 0;
    return true;
}

static int pad_action(int bit)
{
    switch (bit) {
    case 0:  return A_OK;        /* A */
    case 1:  return A_BACK;      /* B */
    case 2:  return A_FAV;       /* X */
    case 3:  return A_SEARCH;    /* Y */
    case 4:  return A_TABP;      /* L1 */
    case 5:  return A_TABN;      /* R1 */
    case 6:  return A_PGUP;      /* L2 */
    case 7:  return A_PGDN;      /* R2 */
    case 8:  return A_MENU;      /* SELECT: the menus' settings */
    case 9:  return A_RUN;       /* START */
    case 16: return A_UP;
    case 17: return A_DOWN;
    case 18: return A_LEFT;
    case 19: return A_RIGHT;
    default: return A_NONE;
    }
}

static int key_action(int usage)
{
    switch (usage) {
    case 0x52: return A_UP;
    case 0x51: return A_DOWN;
    case 0x50: return A_LEFT;
    case 0x4F: return A_RIGHT;
    case 0x28: case 0x58: return A_OK;     /* Enter, keypad Enter */
    case 0x29: return A_BACK;              /* Esc */
    case 0x2A: return A_DEL;               /* Backspace */
    case 0x4C: return A_CLEAR;             /* Delete */
    case 0x4B: return A_PGUP;
    case 0x4E: return A_PGDN;
    case 0x2B: return A_TABN;              /* Tab */
    case 0x3A: return A_MENU;              /* F1 */
    case 0x3B: return A_DRIVE;             /* F2: SD card <-> USB drive */
    default:   return A_NONE;
    }
}

static bool repeats(int act)
{
    return act == A_UP || act == A_DOWN || act == A_LEFT || act == A_RIGHT || act == A_PGUP ||
           act == A_PGDN || act == A_DEL;
}

static bool poll_action(act_t *a)
{
    int64_t now = esp_timer_get_time();
    papp_input_event_t ev;
    while (lx_input_poll_event(&ev)) {
        int act = A_NONE, code = -1;
        if (ev.type == PAPP_EV_BUTTON_DOWN || ev.type == PAPP_EV_BUTTON_UP) {
            act = pad_action(ev.code);
            code = ev.code;
        } else if (ev.type == PAPP_EV_KEY_DOWN || ev.type == PAPP_EV_KEY_UP) {
            act = key_action(ev.code);
            code = 0x10000 + ev.code;
            if (act == A_NONE && ev.type == PAPP_EV_KEY_DOWN && ev.text >= 32 && ev.text < 127) {
                *a = (act_t){ .act = A_CHAR, .ch = ev.text };
                return true;
            }
        }
        if (act == A_NONE) continue;
        if (ev.type == PAPP_EV_BUTTON_UP || ev.type == PAPP_EV_KEY_UP) {
            if (I.rep_code == code) I.rep_act = A_NONE;
            continue;
        }
        if (repeats(act)) {
            I.rep_act = act;
            I.rep_code = code;
            I.rep_next = now + REPEAT_DELAY_US;
        }
        *a = (act_t){ .act = act, .ch = code >= 0x10000 ? -1 : 0 };     /* ch -1: from a keyboard */
        return true;
    }
    if (I.rep_act != A_NONE && now >= I.rep_next) {
        I.rep_next = now + REPEAT_RATE_US;
        *a = (act_t){ .act = I.rep_act };
        return true;
    }

    /* Touch: tap = short press that didn't move; vertical swipe = page */
    if (bsp_info()->caps & BSP_CAP_TOUCH) {
        bsp_touch_point_t p[1];
        int n = bsp_touch_read(p, 1);
        if (n == 0) I.touch_held = false;
        if (n > 0 && I.touch_held) {
            /* the touch that opened the screen (an app's edge tap): its release is no tap here */
        } else if (n > 0) {
            if (!I.touch_down) {
                I.tx0 = p[0].x;
                I.ty0 = p[0].y;
                I.no_tap = I.drag_ok && I.vel != 0;
                I.dragging = false;
                I.vel = 0;
                I.dir = 0;
                I.px0 = scroll_px();
                I.y_prev = p[0].y;
                I.t_prev = now;
            }
            I.touch_down = true;
            I.tx = p[0].x;
            I.ty = p[0].y;
            if (I.drag_ok && list_drag(now)) {
                *a = (act_t){ .act = A_SCROLL };
                return true;
            }
        } else if (n == 0 && I.touch_down) {
            I.touch_down = false;
            I.coast_t = now;
            int dx = I.tx - I.tx0, dy = I.ty - I.ty0;
            if (I.drag_ok && (I.dragging || I.no_tap)) {
                /* the list goes on by itself if the finger was still moving when it left */
                float speed = I.vel < 0 ? -I.vel : I.vel;
                if (!I.dragging || speed < FLING_MIN || now - I.t_prev > 120000) I.vel = 0;
                else if (speed > FLING_MAX) I.vel = I.vel < 0 ? -FLING_MAX : FLING_MAX;
                I.dragging = false;
            } else if (I.drag_ok && abs(dy) >= 24) {
                /* up or down, but not on the list: nothing */
            } else if (abs(dy) > 60 && abs(dy) > abs(dx)) {
                *a = (act_t){ .act = dy < 0 ? A_PGDN : A_PGUP };
                return true;
            } else if (abs(dx) < 24 && abs(dy) < 24) {
                *a = (act_t){ .act = A_TAP, .x = I.tx0, .y = I.ty0 };
                return true;
            }
        }
    }
    if (I.drag_ok && !I.touch_down && list_coast(now)) {
        *a = (act_t){ .act = A_SCROLL };
        return true;
    }
    return false;
}

static void input_reset(void)
{
    memset(&I, 0, sizeof(I));
    bsp_touch_point_t p[1];
    I.touch_held = (bsp_info()->caps & BSP_CAP_TOUCH) && bsp_touch_read(p, 1) > 0;
    lx_input_flush();
}

/* Screensaver: the wireframe H@N until any button, key or touch (that press is swallowed). */
static void screensaver(volatile bool *abort)
{
    int64_t t0 = ust_ms();
    papp_input_event_t ev;
    lx_input_flush();
    for (;;) {
        if (abort && *abort) break;
        if (frame_begin()) {
            ust_saver_frame(&S.cv, (ust_ms() - t0) / 1000.0f);
            frame_end();
        }
        bool any = false;
        while (lx_input_poll_event(&ev))
            if (ev.type == PAPP_EV_BUTTON_DOWN || ev.type == PAPP_EV_KEY_DOWN) any = true;
        bsp_touch_point_t p[1];
        if ((bsp_info()->caps & BSP_CAP_TOUCH) && bsp_touch_read(p, 1) > 0) any = true;
        if (any) break;
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    input_reset();
}

static act_t wait_action(volatile bool *abort)
{
    act_t a;
    int64_t last = ust_ms(), idle0 = last;
    for (;;) {
        if (abort && *abort) return (act_t){ .act = A_ABORT };
        if (poll_action(&a)) return a;
        int64_t now = ust_ms();
        if (ust_saver_min() && now - idle0 >= (int64_t)ust_saver_min() * 60000) {
            screensaver(abort);
            idle0 = last = ust_ms();
            if (s_paint) show(s_paint);
            continue;
        }
        if (s_paint && now - last >= 40) {
            last = now;
            if (frame_begin()) {
                s_paint();
                frame_end();
            }
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

/* ── Modal pieces: menu, confirm, message ──────────────────────────────── */

typedef struct { const char *label; int id; } item_t;

static void paint_background(void)
{
    if (S.cfg) {
        draw_list_body();
        ust_darken(S.cv.fb, (size_t)S.cv.w * S.cv.h);
    } else if (s_backdrop) {
        memcpy(S.cv.fb, s_backdrop, (size_t)S.cv.w * S.cv.h * 2);    /* dimmed once, at capture */
    } else {
        lx_fill(&S.cv, 0, 0, S.cv.w, S.cv.h, C_BG);
    }
}

static void backdrop_capture(void)
{
    if (S.cfg || s_backdrop) return;
    const bsp_info_t *b = bsp_info();
    guard_in();
    s_backdrop = ps_alloc((size_t)b->display_w * b->display_h * 2);
    if (s_backdrop) {
        lx_comp_copy_visible(s_backdrop);
        ust_darken(s_backdrop, (size_t)b->display_w * b->display_h);   /* the box stands out over it */
    }
    guard_out();
}

static void backdrop_release(void)
{
    guard_in();
    heap_caps_free(s_backdrop);
    s_backdrop = NULL;
    guard_out();
}

#define ITEM_H    56           /* menu row pitch */
#define HINT_H    44           /* pad hints under a box's rows */
#define STRIP_H   52           /* a box's header strip (ust_box) */

static int box_w(void) { return S.cv.w - 80 < 640 ? S.cv.w - 80 : 640; }

/* A label "Text\tValue": the value part, or NULL */
static const char *item_value(const char *label, char *lbuf, size_t n)
{
    const char *tab = strchr(label, '\t');
    if (!tab) { snprintf(lbuf, n, "%s", label); return NULL; }
    snprintf(lbuf, n, "%.*s", (int)(tab - label), label);
    return tab + 1;
}

/* Pad hints right-aligned at the box's bottom, left-aligned extra text */
static void box_hints(int bx, int bw, int y, const char *ok, const char *back)
{
    int yc = y + HINT_H / 2, x = bx + bw - 20;
    if (back) x = ust_hint(&S.cv, x, yc, 'B', back) - 22;
    if (ok) ust_hint(&S.cv, x, yc, 'A', ok);
}

static struct {
    const char *title;
    const item_t *it;
    int n, sel, top, vis;
} M;

static int menu_geometry(int *bx, int *by)
{
    int maxvis = (S.cv.h - 40 - STRIP_H - 16 - HINT_H) / ITEM_H;
    M.vis = M.n < maxvis ? M.n : maxvis;
    int h = STRIP_H + 8 + M.vis * ITEM_H + HINT_H;
    *bx = (S.cv.w - box_w()) / 2;
    *by = (S.cv.h - h) / 2;
    return h;
}

static void paint_menu(void)
{
    paint_background();
    int bx, by, h = menu_geometry(&bx, &by), bw = box_w();
    if (M.sel < M.top) M.top = M.sel;
    if (M.sel >= M.top + M.vis) M.top = M.sel - M.vis + 1;
    sel_track(M.sel * 7919 + M.n);
    int y = ust_box(&S.cv, bx, by, bw, h, M.title) + 8;
    const bool bar = M.n > M.vis;
    char lb[160];
    for (int i = M.top; i < M.top + M.vis && i < M.n; i++) {
        const char *val = item_value(M.it[i].label, lb, sizeof(lb));
        ust_row(&S.cv, bx + 14, y + (i - M.top) * ITEM_H, bw - 28 - (bar ? 12 : 0), ITEM_H - 8, lb, val, C_TEXT,
                i == M.sel, s_sel_ms, UF_TITLE, 0);
    }
    if (bar) {
        int avail = M.vis * ITEM_H - 8, th = avail * M.vis / M.n, ty = y + (avail - th) * M.top / (M.n - M.vis);
        ust_round(&S.cv, bx + bw - 22, y, 6, avail, 3, C_BOX);
        ust_round(&S.cv, bx + bw - 22, ty, 6, th, 3, UT.accent);
    }
    box_hints(bx, bw, by + h - HINT_H, "OK", "Back");
}

/* Returns the chosen item's id, or -1 (back / abort). */
static int run_menu(const char *title, const item_t *it, int n, int sel, volatile bool *abort)
{
    M.title = title; M.it = it; M.n = n; M.sel = sel; M.top = 0;
    for (;;) {
        show(paint_menu);
        act_t a = wait_action(abort);
        switch (a.act) {
        case A_UP:    M.sel = (M.sel + n - 1) % n; break;
        case A_DOWN:  M.sel = (M.sel + 1) % n; break;
        case A_PGUP:  M.sel = M.sel - M.vis < 0 ? 0 : M.sel - M.vis; break;
        case A_PGDN:  M.sel = M.sel + M.vis >= n ? n - 1 : M.sel + M.vis; break;
        case A_OK:
        case A_RUN:   s_paint = NULL; return it[M.sel].id;
        case A_BACK:
        case A_ABORT: s_paint = NULL; return -1;
        case A_TAP: {
            int bx, by, h = menu_geometry(&bx, &by);
            int y0 = by + STRIP_H + 8, k = (a.y - y0) / ITEM_H + M.top;
            if (a.x < bx || a.x >= bx + box_w() || a.y < by || a.y >= by + h) { s_paint = NULL; return -1; }
            if (a.y >= y0 && a.y < y0 + M.vis * ITEM_H && k >= 0 && k < n) { s_paint = NULL; return it[k].id; }
            if (a.y >= by + h - HINT_H) {                               /* the hints are buttons too */
                if (a.x >= bx + box_w() - 140) { s_paint = NULL; return -1; }
                s_paint = NULL;
                return it[M.sel].id;
            }
            break;
        }
        default: break;
        }
    }
}

/* Word-wraps text to w pixels; returns the number of lines drawn (or that would be). */
static int wrap_text(int x, int y, int w, const char *text, bool draw)
{
    char line[160];
    int lines = 0, lh = ust_font_h(UF_ROW) + 8;
    const char *p = text;
    while (*p) {
        int n = 0, cut = -1;
        for (;;) {
            if (!p[n] || p[n] == '\n' || n >= (int)sizeof(line) - 1) break;
            snprintf(line, sizeof(line), "%.*s", n + 1, p);
            if (ust_text_w(line, UF_ROW) > w) break;
            if (p[n] == ' ') cut = n;
            n++;
        }
        if (p[n] && p[n] != '\n' && cut > 0) n = cut;
        if (n == 0 && p[0] && p[0] != '\n') n = 1;
        snprintf(line, sizeof(line), "%.*s", n, p);
        if (draw) ust_text(&S.cv, x, y + lines * lh, line, C_TEXT, UF_ROW, 0, 0);
        lines++;
        p += n;
        if (*p == '\n') p++;
        else while (*p == ' ') p++;
    }
    return lines;
}

static struct { const char *title, *text, *button; } MB;

static int msg_geometry(int *bx, int *by)
{
    int lines = wrap_text(0, 0, box_w() - 48, MB.text, false);
    int h = STRIP_H + 20 + lines * (ust_font_h(UF_ROW) + 8) + 16 + HINT_H;
    *bx = (S.cv.w - box_w()) / 2;
    *by = (S.cv.h - h) / 2;
    return h;
}

static void paint_message(void)
{
    paint_background();
    int bx, by, h = msg_geometry(&bx, &by), bw = box_w();
    int y = ust_box(&S.cv, bx, by, bw, h, MB.title);
    wrap_text(bx + 24, y + 20, bw - 48, MB.text, true);
    box_hints(bx, bw, by + h - HINT_H, MB.button, NULL);
}

static void message_box(const char *title, const char *text, const char *button_label, bool over_list)
{
    (void)over_list;
    MB.title = title; MB.text = text; MB.button = button_label;
    show(paint_message);
}

static bool confirm(const char *title, const char *question, volatile bool *abort)
{
    item_t it[] = { { "No", 0 }, { "Yes", 1 } };
    (void)question;
    return run_menu(title, it, 2, 0, abort) == 1;
}

void lx_ui_message(const char *title, const char *text, volatile bool *abort)
{
    ust_init();
    input_reset();
    backdrop_capture();
    message_box(title ? title : "", text ? text : "", "OK", true);
    for (;;) {
        act_t a = wait_action(abort);
        if (a.act == A_OK || a.act == A_BACK || a.act == A_TAP || a.act == A_ABORT || a.act == A_RUN) break;
    }
    s_paint = NULL;
    backdrop_release();
    lx_input_flush();
}

int lx_ui_menu(const char *title, const char *const *items, int n, int initial, volatile bool *abort)
{
    item_t it[LX_UI_MENU_MAX];
    if (n > LX_UI_MENU_MAX) n = LX_UI_MENU_MAX;
    if (n <= 0) return -1;
    ust_init();
    for (int i = 0; i < n; i++) it[i] = (item_t){ items[i] ? items[i] : "", i };
    input_reset();
    backdrop_capture();
    int r = run_menu(title ? title : "", it, n, initial >= 0 && initial < n ? initial : 0, abort);
    backdrop_release();
    lx_input_flush();
    return r;
}

/* ── Menu settings: theme + screensaver (UI v5; Select in the browser) ─── */

static const int SAVER_CHOICES[] = { 0, 1, 2, 5, 10, 30 };
#define N_SAVER ((int)(sizeof(SAVER_CHOICES) / sizeof(SAVER_CHOICES[0])))

void lx_ui_settings(volatile bool *abort)
{
    ust_init();
    bool own_backdrop = !S.cfg && !s_backdrop;
    if (own_backdrop) { input_reset(); backdrop_capture(); }
    int sel = 0, theme0 = ust_theme(), saver0 = ust_saver_min();
    for (;;) {
        char th[48], sv[48];
        snprintf(th, sizeof(th), "Theme\t%s", ust_theme_name(ust_theme()));
        if (ust_saver_min()) snprintf(sv, sizeof(sv), "Screensaver\t%d min", ust_saver_min());
        else snprintf(sv, sizeof(sv), "Screensaver\tNever");
        item_t it[] = { { th, 0 }, { sv, 1 }, { "Preview screensaver", 2 }, { "Done", 3 } };
        int id = run_menu("Menus", it, 4, sel, abort);
        if (id < 0 || id == 3) break;
        sel = id;
        if (id == 0) ust_theme_set(ust_theme() + 1);
        else if (id == 1) {
            int k = 0;
            while (k < N_SAVER && SAVER_CHOICES[k] != ust_saver_min()) k++;
            ust_saver_set(SAVER_CHOICES[(k + 1) % N_SAVER]);
        } else if (id == 2) {
            screensaver(abort);
        }
        if (abort && *abort) break;
    }
    if (ust_theme() != theme0 || ust_saver_min() != saver0) {
        guard_in();
        ust_settings_save();
        guard_out();
    }
    if (own_backdrop) { backdrop_release(); lx_input_flush(); }
}

/* ── Volume overlay (Y in emulators) ───────────────────────────────────── */

#define VOL_STEP  10
#define VOL_IDLE_US 3000000

static int s_vol_level;

static void vol_geometry(int *bx, int *by, int *barx, int *bary, int *barw)
{
    int h = STRIP_H + 112 + HINT_H;
    *bx = (S.cv.w - box_w()) / 2;
    *by = (S.cv.h - h) / 2;
    *barx = *bx + 84;
    *bary = *by + STRIP_H + 44;
    *barw = box_w() - 84 - 96;
}

static void paint_volume(void)
{
    paint_background();
    int bx, by, barx, bary, barw, bw = box_w(), h = STRIP_H + 112 + HINT_H, level = s_vol_level;
    vol_geometry(&bx, &by, &barx, &bary, &barw);
    ust_box(&S.cv, bx, by, bw, h, "Volume");
    ust_sym(&S.cv, bx + 30, bary + 14 - ust_font_h(UF_BIG) / 2, level ? SYM_VOLUME : SYM_MUTE, UT.accent, UF_BIG);
    ust_round(&S.cv, barx, bary, barw, 28, 14, C_BOX);
    if (level) {
        int fw = barw * level / 100;
        ust_round(&S.cv, barx, bary, fw < 28 ? 28 : fw, 28, 14, UT.accent);
        ust_glow(&S.cv, barx, bary, fw < 28 ? 28 : fw, 28, 14);
    }
    for (int i = 1; i < 100 / VOL_STEP; i++)                /* step ticks */
        lx_fill(&S.cv, barx + barw * i * VOL_STEP / 100, bary + 6, 2, 16, lx_mix565(C_BOX, C_BG, 128));
    char pct[8];
    snprintf(pct, sizeof(pct), "%d%%", level);
    ust_text(&S.cv, barx + barw + 16, bary + 14 - ust_font_h(UF_TITLE) / 2, pct, C_TEXT, UF_TITLE, 0, 0);
    int yc = by + h - HINT_H / 2;
    ust_text(&S.cv, bx + 24, yc - ust_font_h(UF_ROW) / 2, "Left / Right adjust", C_DIM, UF_ROW, 0, 0);
    box_hints(bx, bw, by + h - HINT_H, NULL, "Close");
}

static void save_volume_task(void *arg)
{
    nvs_handle_t h;
    if (nvs_open("launcher", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u8(h, "volume", (uint8_t)(intptr_t)arg);  /* same key as the home screen */
        nvs_commit(h);
        nvs_close(h);
    }
    vTaskDelete(NULL);
}

/* NVS writes flash with the cache off, and the caller may be an app thread with
 * its stack in PSRAM (Quake, Duke3D): that aborts. Write from an internal stack. */
static void save_volume(int level)
{
    xTaskCreate(save_volume_task, "vol_save", 4096, (void *)(intptr_t)level, 5, NULL);
}

int lx_ui_volume(volatile bool *abort)
{
    ust_init();
    int level = lx_audio_master_volume_get(), start = level;
    input_reset();
    backdrop_capture();
    int64_t idle_since = esp_timer_get_time(), last = 0;
    bool done = false;
    s_vol_level = level;
    show(paint_volume);
    while (!done) {
        act_t a;
        for (;;) {
            if ((abort && *abort) || esp_timer_get_time() - idle_since > VOL_IDLE_US) { done = true; break; }
            if (poll_action(&a)) break;
            if (ust_ms() - last >= 40) { last = ust_ms(); show(paint_volume); }
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        if (done) break;
        idle_since = esp_timer_get_time();
        switch (a.act) {
        case A_LEFT: case A_DOWN: case A_DEL: case A_PGDN:
            level = level - VOL_STEP < 0 ? 0 : level - VOL_STEP;
            break;
        case A_RIGHT: case A_UP: case A_PGUP:
            level = level + VOL_STEP > 100 ? 100 : level + VOL_STEP;
            break;
        case A_TAP: {
            int bx, by, barx, bary, barw, h = STRIP_H + 112 + HINT_H;
            vol_geometry(&bx, &by, &barx, &bary, &barw);
            if (a.x < bx || a.x >= bx + box_w() || a.y < by || a.y >= by + h) { done = true; break; }
            if (a.y >= bary - 20 && a.y < bary + 48) {
                int v = (a.x - barx) * 100 / barw;
                v = (v + VOL_STEP / 2) / VOL_STEP * VOL_STEP;
                level = v < 0 ? 0 : v > 100 ? 100 : v;
            } else if (a.y >= by + h - HINT_H) {
                done = true;
            }
            break;
        }
        case A_NONE:
            break;
        default:                /* A, B, X, Y, Start: close */
            done = true;
            break;
        }
        lx_audio_master_volume(level);
        s_vol_level = level;
        show(paint_volume);
    }
    s_paint = NULL;
    if (level != start) save_volume(level);
    backdrop_release();
    lx_input_flush();
    return level;
}

/* ── On-screen keyboard ────────────────────────────────────────────────── */

static const char *const KB_ROWS[] = { "1234567890", "QWERTYUIOP", "ASDFGHJKL-", "ZXCVBNM._'" };
#define KB_COLS   10
#define KB_ROWN   4
#define KEY_W     72
#define KEY_H     46
enum { KB_SPACE, KB_DEL, KB_CLEAR, KB_DONE, KB_NSPECIAL };
static const char *const KB_SPECIAL[KB_NSPECIAL] = { "Space", "Del", "Clear", "Done" };

static int kb_top(void) { return S.cv.h - (KB_ROWN + 1) * (KEY_H + 4) - 12; }
static int kb_left(void) { return (S.cv.w - KB_COLS * (KEY_W + 4)) / 2; }

/* The keyboard's panel: the footer's bar behind the keys */
static void kb_panel(int y0)
{
    lx_canvas_t *c = &S.cv;
    for (int j = 0; j < c->h - y0 + 10; j++) lx_fill(c, 0, y0 - 10 + j, c->w, 1, j < 3 ? UT.bronze : lx_mix565(C_BG, C_BOX, 160));
}

static int s_kb_r, s_kb_col;

static void paint_keyboard(void)
{
    draw_list_body();
    lx_canvas_t *c = &S.cv;
    int r = s_kb_r, col = s_kb_col;
    int y0 = kb_top(), x0 = kb_left();
    kb_panel(y0);
    char k[2] = { 0, 0 };
    for (int i = 0; i < KB_ROWN; i++)
        for (int j = 0; j < KB_COLS; j++) {
            k[0] = KB_ROWS[i][j];
            button(x0 + j * (KEY_W + 4), y0 + i * (KEY_H + 4), KEY_W, KEY_H, k[0] == ' ' ? "_" : k, i == r && j == col);
        }
    int sw = (KB_COLS * (KEY_W + 4)) / KB_NSPECIAL;
    for (int j = 0; j < KB_NSPECIAL; j++)
        button(x0 + j * sw, y0 + KB_ROWN * (KEY_H + 4), sw - 4, KEY_H, KB_SPECIAL[j], r == KB_ROWN && j == col);
    (void)c;
}

static void draw_keyboard(int r, int col)
{
    s_kb_r = r;
    s_kb_col = col;
    show(paint_keyboard);
}

static void search_changed(void)
{
    apply_filter();
}

static void keyboard(volatile bool *abort)
{
    S.kb = true;
    int r = 1, kx = 0;          /* kx: column on the 10-wide rows; the special row maps it to 4 keys */
    for (;;) {
        int col = r < KB_ROWN ? kx : kx * KB_NSPECIAL / KB_COLS;
        draw_keyboard(r, col);
        act_t a = wait_action(abort);
        int press = -1;                     /* key to activate: row*16+col */
        switch (a.act) {
        case A_UP:    r = (r + KB_ROWN) % (KB_ROWN + 1); break;
        case A_DOWN:  r = (r + 1) % (KB_ROWN + 1); break;
        case A_LEFT:
        case A_RIGHT: {
            int d = a.act == A_LEFT ? -1 : 1;
            if (r < KB_ROWN) kx = (kx + d + KB_COLS) % KB_COLS;
            else kx = (((col + d + KB_NSPECIAL) % KB_NSPECIAL) * KB_COLS + KB_NSPECIAL / 2) / KB_NSPECIAL;
            break;
        }
        case A_OK:    press = r * 16 + col; break;
        case A_DEL:
        case A_FAV:   press = KB_ROWN * 16 + KB_DEL; break;        /* X = delete */
        case A_CLEAR: press = KB_ROWN * 16 + KB_CLEAR; break;
        case A_CHAR: {
            size_t n = strlen(S.search);
            if (n < SEARCH_LEN - 1) { S.search[n] = (char)a.ch; S.search[n + 1] = 0; search_changed(); }
            break;
        }
        case A_BACK: case A_SEARCH: case A_RUN: case A_ABORT:
            S.kb = false;
            return;
        case A_TAP: {
            int y0 = kb_top(), x0 = kb_left();
            int i = (a.y - y0) / (KEY_H + 4);
            if (a.y < y0 - 8) { S.kb = false; return; }            /* tap on the list closes */
            if (i >= 0 && i < KB_ROWN) {
                int j = (a.x - x0) / (KEY_W + 4);
                if (a.x >= x0 && j >= 0 && j < KB_COLS) { r = i; kx = j; press = i * 16 + j; }
            } else if (i == KB_ROWN) {
                int j = (a.x - x0) / ((KB_COLS * (KEY_W + 4)) / KB_NSPECIAL);
                if (a.x >= x0 && j >= 0 && j < KB_NSPECIAL) {
                    r = i;
                    kx = (j * KB_COLS + KB_NSPECIAL / 2) / KB_NSPECIAL;
                    press = i * 16 + j;
                }
            }
            break;
        }
        default: break;
        }
        if (press < 0) continue;
        int pr = press / 16, pc = press % 16;
        size_t n = strlen(S.search);
        if (pr < KB_ROWN) {
            if (n < SEARCH_LEN - 1) { S.search[n] = KB_ROWS[pr][pc]; S.search[n + 1] = 0; }
        } else if (pc == KB_SPACE) {
            if (n < SEARCH_LEN - 1) { S.search[n] = ' '; S.search[n + 1] = 0; }
        } else if (pc == KB_DEL) {
            if (n) S.search[n - 1] = 0;
        } else if (pc == KB_CLEAR) {
            S.search[0] = 0;
        } else {
            S.kb = false;
            search_changed();
            return;
        }
        search_changed();
    }
}

/* ── Browser ───────────────────────────────────────────────────────────── */

enum { M_RUN = 1, M_RESUME, M_RESTART, M_DELSAVE, M_FAV, M_BACK };

static void toggle_fav(const char *rom)
{
    guard_in();
    if (lines_find(&S.favs, rom) >= 0) lines_write(&S.favs, FAV_FILE, NULL, rom, 100000);
    else lines_write(&S.favs, FAV_FILE, rom, NULL, 100000);
    lines_load(&S.favs, FAV_FILE);
    guard_out();
    if (S.tab == TAB_FAV) {
        guard_in();
        load_tab();
        guard_out();
    }
}

int lx_ui_favorite(const char *rom, int set)
{
    if (!rom || !*rom) return 0;
    lines_t favs = { 0 };
    guard_in();
    lines_load(&favs, FAV_FILE);
    bool is = lines_find(&favs, rom) >= 0;
    if (set >= 0 && (set != 0) != is) {
        if (is) lines_write(&favs, FAV_FILE, NULL, rom, 100000);
        else lines_write(&favs, FAV_FILE, rom, NULL, 100000);
        is = set != 0;
    }
    lines_free(&favs);
    guard_out();
    return is;
}

/* Per-ROM menu. Returns PAPP_PICK_* to finish, or 0 to stay in the list. */
static int rom_menu(ent_t *e, volatile bool *abort)
{
    if (s_real_names) return PAPP_PICK_RUN;     /* the file manager has its own menu */
    char rom[PATH_LEN], disp[PATH_LEN];
    full_path(e, rom, sizeof(rom));
    pretty(base_name(rom), false, disp, sizeof(disp));
    for (;;) {
        item_t it[6];
        int n = 0;
        guard_in();
        bool saved = has_save(e), fav = is_fav(e);
        guard_out();
        if (saved) {
            it[n++] = (item_t){ "Resume", M_RESUME };
            it[n++] = (item_t){ "Restart", M_RESTART };
            it[n++] = (item_t){ "Delete save", M_DELSAVE };
        } else {
            it[n++] = (item_t){ "Run", M_RUN };
        }
        it[n++] = (item_t){ fav ? "Favorite\tYes" : "Favorite\tNo", M_FAV };
        it[n++] = (item_t){ "Back", M_BACK };
        int id = run_menu(disp, it, n, 0, abort);
        switch (id) {
        case M_RUN:     return PAPP_PICK_RUN;
        case M_RESUME:  return PAPP_PICK_RESUME;
        case M_RESTART: return PAPP_PICK_RESTART;
        case M_FAV:     toggle_fav(rom); break;
        case M_DELSAVE:
            if (confirm("Delete the save?", disp, abort)) {
                char sv[PATH_LEN], name[PATH_LEN];
                guard_in();
                if (!rom_name(rom, name, sizeof(name))) snprintf(name, sizeof(name), "%s", rom);
                save_path(name, sv, sizeof(sv));
                remove(sv);
                e->flags &= ~(E_SAVE | E_SAVE_KNOWN);
                guard_out();
            }
            break;
        default:
            return 0;
        }
        if (abort && *abort) return 0;
    }
}

static void names_reload(void)
{
    lines_free(&s_names);
    if (!s_real_names) names_load(S.root);
}

static void enter_dir(const char *name)
{
    size_t n = strlen(S.dir);
    snprintf(S.dir + n, sizeof(S.dir) - n, "/%s", name);
    S.search[0] = 0;
    guard_in();
    load_tab();
    guard_out();
}

static void leave_dir(void)
{
    char *slash = strrchr(S.dir, '/');
    if (!slash || strlen(S.dir) <= strlen(S.root)) return;
    char from[PATH_LEN];
    snprintf(from, sizeof(from), "%s", slash + 1);
    *slash = 0;
    S.search[0] = 0;
    guard_in();
    load_tab();
    guard_out();
    select_name(from);
}

static void switch_tab(int tab)
{
    S.tab = (tab + TAB_COUNT) % TAB_COUNT;
    S.search[0] = 0;
    guard_in();
    load_tab();
    guard_out();
}

static const char *s_loading;

static void paint_loading(void)
{
    lx_fill(&S.cv, 0, 0, S.cv.w, S.cv.h, C_BG);
    ust_header(&S.cv, 0, HDR_H, S.cfg->title ? S.cfg->title : "Browse", S.cv.w - 8);
    ust_text(&S.cv, MARGIN + 24, HDR_H + 32, s_loading, C_DIM, UF_TITLE, 0, 0);
}

static void draw_loading(const char *what)
{
    s_loading = what;
    show(paint_loading);
    s_paint = NULL;
}

int lx_ui_pick_file(const papp_pick_cfg_t *cfg, papp_pick_result_t *out, volatile bool *abort)
{
    memset(out, 0, sizeof(*out));
    if (!cfg || !cfg->root) return PAPP_PICK_CANCEL;
    ust_init();
    lx_ui_reset();
    S.cfg = cfg;
    snprintf(S.root, sizeof(S.root), "%s", cfg->root);
    size_t rl = strlen(S.root);
    while (rl > 1 && S.root[rl - 1] == '/') S.root[--rl] = 0;
    snprintf(S.dir, sizeof(S.dir), "%s", S.root);
    if (!strncmp(S.root, "/sd", 3) && (S.root[3] == 0 || S.root[3] == '/'))
        snprintf(S.sd_root, sizeof(S.sd_root), "%s", S.root);
    input_reset();
    draw_loading("Loading...");

    /* Start where the user left off: the most recent ROM under this root */
    guard_in();
    lines_load(&S.favs, FAV_FILE);
    lines_load(&S.recents, RECENT_FILE);
    char last[PATH_LEN] = "";
    for (int i = 0; i < S.recents.n; i++)
        if (strncmp(S.recents.line[i], S.root, rl) == 0 && S.recents.line[i][rl] == '/') {
            snprintf(last, sizeof(last), "%s", S.recents.line[i]);
            break;
        }
    s_real_names = cfg->flags & PAPP_PICK_FILES_F;
    if (s_real_names) {
        /* File manager: no recents, but it opens on the file picked last time (SD or USB) */
        last[0] = 0;
        struct stat st;
        if (s_fm_last[0] && !strcmp(s_fm_cfg_root, cfg->root) && stat(s_fm_root, &st) == 0) {
            snprintf(S.root, sizeof(S.root), "%s", s_fm_root);
            S.on_usb = s_fm_on_usb;
            snprintf(last, sizeof(last), "%s", s_fm_last);
        }
    } else {
        names_load(S.root);
    }
    if (last[0]) {
        snprintf(S.dir, sizeof(S.dir), "%s", last);
        *strrchr(S.dir, '/') = 0;
        struct stat st;
        if (stat(S.dir, &st) != 0) snprintf(S.dir, sizeof(S.dir), "%s", S.root);
    }
    load_tab();
    guard_out();
    if (last[0]) select_name(base_name(last));

    int result = PAPP_PICK_CANCEL;
    char rom[PATH_LEN] = "", name[PATH_LEN] = "";
    for (;;) {
        show(draw_list_body);
        I.drag_ok = true;                   /* a finger on the list moves it, and a flick sends it on */
        act_t a = wait_action(abort);
        I.drag_ok = false;
        int rows = list_rows();
        ent_t *e = S.nview ? &S.ents[S.view[S.sel]] : NULL;
        int act = a.act;
        if (act != A_SCROLL) I.vel = 0;

        if (act == A_TAP) {
            act = A_NONE;
            if (a.y < HDR_H) {                                  /* tabs, the settings button */
                int tx = S.cv.w - MARGIN;
                for (int t = TAB_COUNT - 1; t >= 0; t--) {
                    int w = tab_w(t);
                    tx -= w;
                    if (a.x >= tx && a.x < tx + w) { switch_tab(t); break; }
                    tx -= 8;
                }
                if (a.x >= s_gear_x - 6 && a.x < s_gear_x + 50) act = A_MENU;
            } else if (a.y >= S.cv.h - FTR_H) {                 /* footer buttons */
                for (size_t k = 0; k < N_FBTN; k++)
                    if (s_fbtn[k].w && a.x >= s_fbtn[k].x && a.x < s_fbtn[k].x + s_fbtn[k].w) act = s_fbtn[k].act;
            } else if (a.y >= list_top()) {                     /* rows */
                int i = S.top + (a.y - list_top() + S.off) / ROW_H;
                if (i < S.nview) {
                    if (i == S.sel) act = A_OK;
                    else S.sel = i;
                }
            } else {
                act = A_SEARCH;                                 /* the search bar */
            }
            e = S.nview ? &S.ents[S.view[S.sel]] : NULL;
        }

        switch (act) {
        case A_ABORT:
        case A_EXIT:
            goto done;
        case A_DRIVE:
            if (drive_switch_ok()) switch_drive();
            break;
        case A_UP:    if (S.nview) S.sel = (S.sel + S.nview - 1) % S.nview; break;
        case A_DOWN:  if (S.nview) S.sel = (S.sel + 1) % S.nview; break;
        case A_LEFT:  S.sel = letter_jump(S.sel, -1); break;
        case A_RIGHT: S.sel = letter_jump(S.sel, 1); break;
        case A_PGUP:  S.sel = S.sel - rows < 0 ? 0 : S.sel - rows; break;
        case A_PGDN:  S.sel = S.sel + rows >= S.nview ? (S.nview ? S.nview - 1 : 0) : S.sel + rows; break;
        case A_TABP:  switch_tab(S.tab - 1); break;
        case A_MENU:  lx_ui_settings(abort); break;
        case A_TABN:  switch_tab(S.tab + 1); break;
        case A_SEARCH: keyboard(abort); break;
        case A_CHAR: {
            size_t n = strlen(S.search);
            if (n < SEARCH_LEN - 1) { S.search[n] = (char)a.ch; S.search[n + 1] = 0; search_changed(); }
            break;
        }
        case A_DEL:
            if (S.search[0]) { S.search[strlen(S.search) - 1] = 0; search_changed(); }
            break;
        case A_CLEAR:
            S.search[0] = 0;
            search_changed();
            break;
        case A_FAV:
            if (e && !(e->flags & E_DIR)) {
                full_path(e, rom, sizeof(rom));
                toggle_fav(rom);
            }
            break;
        case A_BACK:
            if (S.search[0]) { S.search[0] = 0; search_changed(); }
            else if (S.tab == TAB_ALL && strlen(S.dir) > strlen(S.root)) leave_dir();
            else goto done;
            break;
        case A_OK:
        case A_RUN:
            if (!e) break;
            if (e->flags & E_DIR) { enter_dir(e->name); break; }
            guard_in();
            bool saved = has_save(e);
            guard_out();
            result = act == A_RUN ? (saved ? PAPP_PICK_RESUME : PAPP_PICK_RUN) : rom_menu(e, abort);
            if (result) {
                full_path(e, rom, sizeof(rom));
                guard_in();
                bool found = rom_name(rom, name, sizeof(name));
                guard_out();
                if (found) goto done;
                lx_ui_message("No game inside", "This zip holds no file this emulator can run.", abort);
                result = 0;
            }
            break;
        default:
            break;
        }
    }

done:
    if (result != PAPP_PICK_CANCEL && !(abort && *abort)) {
        out->action = result;
        if (!name[0]) snprintf(name, sizeof(name), "%s", rom);
        snprintf(out->path, sizeof(out->path), "%s", name);
        save_path(name, out->save_path, sizeof(out->save_path));
        guard_in();
        if (!s_real_names) lines_write(&S.recents, RECENT_FILE, rom, rom, MAX_RECENT);
        guard_out();
        if (s_real_names) {
            snprintf(s_fm_cfg_root, sizeof(s_fm_cfg_root), "%s", cfg->root);
            snprintf(s_fm_root, sizeof(s_fm_root), "%s", S.root);
            snprintf(s_fm_last, sizeof(s_fm_last), "%s", rom);
            s_fm_on_usb = S.on_usb;
        }
        ESP_LOGI(TAG, "picked %s (%s)", name, result == PAPP_PICK_RESUME ? "resume" :
                 result == PAPP_PICK_RESTART ? "restart" : "run");
    } else {
        result = PAPP_PICK_CANCEL;
    }
    guard_in();
    lx_ui_reset();
    guard_out();
    lx_input_flush();
    return result;
}

/* ── Wi-Fi picker (UI v4) ──────────────────────────────────────────────── */

#define WF_ROW_H   48
#define WF_PASS    64           /* WPA: up to 63 characters */
#define WF_SCAN_US   15000000
#define WF_JOIN_US   45000000

static const char *const PW_ROWS[3][KB_ROWN] = {
    { "1234567890", "qwertyuiop", "asdfghjkl@", "zxcvbnm.-_" },
    { "1234567890", "QWERTYUIOP", "ASDFGHJKL@", "ZXCVBNM.-_" },
    { "!@#$%^&*()", "~`-_=+[]{}", "\\|;:'\",.<>", "/?        " },     /* a blank is no key */
};
enum { PW_PAGE, PW_SPACE, PW_DEL, PW_SHOW, PW_BACK, PW_JOIN, PW_NSPECIAL };

static struct {
    lx_net_ap_t aps[LX_NET_MAX_APS];
    int  n, sel, top;
    char pass[WF_PASS];
} W;

static int wf_rows(void) { return (S.cv.h - HDR_H - FTR_H - 8) / WF_ROW_H; }

static bool wf_is_current(const char *ssid)
{
    return lx_net_state() == LX_NET_CONNECTED && strcmp(lx_net_ssid(), ssid) == 0;
}

static void wf_header(const char *title)
{
    lx_fill(&S.cv, 0, 0, S.cv.w, S.cv.h, C_BG);
    ust_header(&S.cv, 0, HDR_H, title, S.cv.w - 8);
}

static void wf_bars(int x, int y, int rssi)
{
    int n = rssi >= -55 ? 4 : rssi >= -67 ? 3 : rssi >= -75 ? 2 : 1;
    for (int i = 0; i < 4; i++) {
        int h = 8 + i * 6;
        ust_round(&S.cv, x + i * 9, y + 32 - h, 6, h, 2, i < n ? UT.accent : lx_mix565(C_BOX, C_DIM, 90));
    }
}

static void wf_lock(int x, int y, uint16_t c)
{
    ust_round_frame(&S.cv, x + 2, y, 12, 14, 5, c);
    ust_round_frame(&S.cv, x + 3, y + 1, 10, 12, 4, c);
    ust_round(&S.cv, x, y + 9, 16, 13, 3, c);
}

static const char *s_wf_status;
static fbtn_t s_wf_fb[] = { { 'A', "Join", A_OK, 0, 0 }, { 'Y', "Scan", A_SEARCH, 0, 0 }, { 'B', "Cancel", A_BACK, 0, 0 } };

static void paint_wifi_list(void)
{
    lx_canvas_t *c = &S.cv;
    wf_header("Choose a Wi-Fi network");
    if (s_wf_status) {
        wrap_text(MARGIN + 24, HDR_H + 28, c->w - 2 * MARGIN - 48, s_wf_status, true);
    } else {
        int rows = wf_rows();
        if (W.n) sel_track(W.sel);
        for (int i = W.top; i < W.n && i < W.top + rows; i++) {
            const lx_net_ap_t *ap = &W.aps[i];
            int y = HDR_H + 6 + (i - W.top) * WF_ROW_H;
            bool cur = wf_is_current(ap->ssid);
            ust_row(c, 12, y, c->w - 24, WF_ROW_H - 6, ap->ssid, cur ? "connected" : NULL, C_TEXT, i == W.sel, s_sel_ms,
                    UF_TITLE, 44 + (ap->secure ? 0 : 0));
            wf_bars(30, y + 4, ap->rssi);
            if (ap->secure) wf_lock(c->w - 50 - (cur ? ust_text_w("connected", UF_TITLE) + 16 : 0), y + 10, C_DIM);
        }
    }
    draw_footer(NULL, s_wf_fb, 3);
}

static void draw_wifi_list(const char *status)
{
    s_wf_status = status;
    show(paint_wifi_list);
}

/* Returns false when the user backs out (or the app must exit) while it looks */
static bool wf_scan(volatile bool *abort)
{
    draw_wifi_list("Looking for networks...");
    guard_in();
    lx_net_scan();
    guard_out();
    int64_t until = esp_timer_get_time() + WF_SCAN_US;
    int n = -1;
    while (n < 0 && esp_timer_get_time() < until) {
        if (abort && *abort) return false;
        act_t a;
        if (poll_action(&a) && a.act == A_BACK) return false;
        vTaskDelay(pdMS_TO_TICKS(100));
        guard_in();
        n = lx_net_scan_results(W.aps, LX_NET_MAX_APS);
        guard_out();
    }
    W.n = n < 0 ? 0 : n;
    W.sel = W.top = 0;
    for (int i = 0; i < W.n; i++)           /* start on the network in use */
        if (wf_is_current(W.aps[i].ssid)) W.sel = i;
    return true;
}

/* ── Password keyboard: lower case, upper case, symbols ── */

static int pw_spec_w(void) { return (KB_COLS * (KEY_W + 4)) / PW_NSPECIAL; }

static struct { const char *ssid; int page, r, col; bool show; } PW;

static void paint_password(void)
{
    lx_canvas_t *c = &S.cv;
    char title[64];
    snprintf(title, sizeof(title), "Password for %s", PW.ssid);
    wf_header(title);
    int fx = MARGIN, fy = HDR_H + 12, fw = c->w - 2 * MARGIN;
    ust_round(c, fx, fy, fw, 48, 24, C_BOX);
    ust_round_frame(c, fx, fy, fw, 48, 24, UT.bronze);
    char shown[WF_PASS + 1];
    size_t n = strlen(W.pass);
    for (size_t i = 0; i < n; i++) shown[i] = PW.show ? W.pass[i] : '*';
    shown[n] = '_';
    shown[n + 1] = 0;
    const char *t = shown;
    while (*t && ust_text_w(t, UF_TITLE) > fw - 48) t++;               /* the end, where you type */
    ust_text(c, fx + 24, fy + (48 - ust_font_h(UF_TITLE)) / 2, t, C_TEXT, UF_TITLE, 0, 0);
    ust_text(c, MARGIN + 8, fy + 58, "X Del   Y abc/ABC/#+=   START Join   B Back", C_DIM, UF_ROW, 0, 0);

    int y0 = kb_top(), x0 = kb_left();
    kb_panel(y0);
    char k[2] = { 0, 0 };
    for (int i = 0; i < KB_ROWN; i++)
        for (int j = 0; j < KB_COLS; j++) {
            k[0] = PW_ROWS[PW.page][i][j];
            if (k[0] != ' ') button(x0 + j * (KEY_W + 4), y0 + i * (KEY_H + 4), KEY_W, KEY_H, k, i == PW.r && j == PW.col);
        }
    static const char *const next_page[3] = { "ABC", "#+=", "abc" };
    const char *spec[PW_NSPECIAL] = { next_page[PW.page], "Space", "Del", PW.show ? "Hide" : "Show", "Back", "Join" };
    int sw = pw_spec_w();
    for (int j = 0; j < PW_NSPECIAL; j++)
        button(x0 + j * sw, y0 + KB_ROWN * (KEY_H + 4), sw - 4, KEY_H, spec[j], PW.r == KB_ROWN && j == PW.col);
}

static void draw_password(const char *ssid, int page, int r, int col, bool show_pw)
{
    PW.ssid = ssid; PW.page = page; PW.r = r; PW.col = col; PW.show = show_pw;
    show(paint_password);
}

static void pw_add(char ch)
{
    size_t n = strlen(W.pass);
    if (n < WF_PASS - 1) { W.pass[n] = ch; W.pass[n + 1] = 0; }
}

/* Edits W.pass. Returns 1 join, 0 back, -1 abort */
static int wf_password(const char *ssid, volatile bool *abort)
{
    static int page;            /* stays as the user left it */
    bool show = false;
    int r = 1, kx = 0;
    for (;;) {
        int col = r < KB_ROWN ? kx : kx * PW_NSPECIAL / KB_COLS;
        draw_password(ssid, page, r, col, show);
        act_t a = wait_action(abort);
        int press = -1;                     /* row*16+col */
        switch (a.act) {
        case A_UP:    r = (r + KB_ROWN) % (KB_ROWN + 1); break;
        case A_DOWN:  r = (r + 1) % (KB_ROWN + 1); break;
        case A_LEFT:
        case A_RIGHT: {
            int d = a.act == A_LEFT ? -1 : 1;
            if (r < KB_ROWN) kx = (kx + d + KB_COLS) % KB_COLS;
            else kx = (((col + d + PW_NSPECIAL) % PW_NSPECIAL) * KB_COLS + PW_NSPECIAL / 2) / PW_NSPECIAL;
            break;
        }
        case A_OK:
            if (a.ch < 0) return 1;         /* Enter on a keyboard */
            press = r * 16 + col;
            break;
        case A_RUN:    return 1;
        case A_DEL:
        case A_FAV:    press = KB_ROWN * 16 + PW_DEL; break;
        case A_SEARCH: press = KB_ROWN * 16 + PW_PAGE; break;
        case A_CLEAR:  W.pass[0] = 0; break;
        case A_CHAR:   pw_add((char)a.ch); break;
        case A_BACK:   return 0;
        case A_ABORT:  return -1;
        case A_TAP: {
            int y0 = kb_top(), x0 = kb_left();
            int i = (a.y - y0) / (KEY_H + 4);
            if (a.y < y0) break;
            if (i >= 0 && i < KB_ROWN) {
                int j = (a.x - x0) / (KEY_W + 4);
                if (a.x >= x0 && j >= 0 && j < KB_COLS) { r = i; kx = j; press = i * 16 + j; }
            } else if (i == KB_ROWN) {
                int j = (a.x - x0) / pw_spec_w();
                if (a.x >= x0 && j >= 0 && j < PW_NSPECIAL) {
                    r = i;
                    kx = (j * KB_COLS + PW_NSPECIAL / 2) / PW_NSPECIAL;
                    press = i * 16 + j;
                }
            }
            break;
        }
        default: break;
        }
        if (press < 0) continue;
        int pr = press / 16, pc = press % 16;
        if (pr < KB_ROWN) {
            char ch = PW_ROWS[page][pr][pc];
            if (ch != ' ') pw_add(ch);
        } else if (pc == PW_PAGE) {
            page = (page + 1) % 3;
        } else if (pc == PW_SPACE) {
            pw_add(' ');
        } else if (pc == PW_DEL) {
            size_t n = strlen(W.pass);
            if (n) W.pass[n - 1] = 0;
        } else if (pc == PW_SHOW) {
            show = !show;
        } else if (pc == PW_BACK) {
            return 0;
        } else {
            return 1;
        }
    }
}

/* Joins and waits. Returns 1 connected (and saved), 0 failed (told), 2 cancelled, -1 abort */
static int wf_join(const char *ssid, volatile bool *abort)
{
    char text[96];
    snprintf(text, sizeof(text), "Joining %s ...", ssid);
    message_box("Wi-Fi", text, "Cancel", false);
    guard_in();
    lx_net_connect(ssid, W.pass);
    guard_out();
    int64_t until = esp_timer_get_time() + WF_JOIN_US;
    for (;;) {
        if (abort && *abort) {
            lx_net_restore();
            return -1;
        }
        act_t a;
        if (poll_action(&a) && (a.act == A_BACK || a.act == A_OK || a.act == A_TAP)) {
            lx_net_restore();
            return 2;
        }
        lx_net_state_t st = lx_net_state();
        if (st == LX_NET_CONNECTED && strcmp(lx_net_ssid(), ssid) == 0) {
            snprintf(text, sizeof(text), "Connected to %s. Saved as this board's network.", ssid);
            message_box("Wi-Fi", text, "OK", false);
            vTaskDelay(pdMS_TO_TICKS(1200));
            return 1;
        }
        if (st == LX_NET_FAILED || st == LX_NET_NO_RADIO || esp_timer_get_time() > until) {
            lx_net_restore();
            snprintf(text, sizeof(text), "Could not join %s. Check the password and try again.", ssid);
            message_box("Wi-Fi", text, "OK", false);
            for (;;) {
                act_t b = wait_action(abort);
                if (b.act == A_ABORT) return -1;
                if (b.act == A_OK || b.act == A_BACK || b.act == A_TAP || b.act == A_RUN) break;
            }
            return 0;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

int lx_ui_wifi(volatile bool *abort)
{
    ust_init();
    input_reset();
    memset(&W, 0, sizeof(W));
    int r = 0;
    bool scan = true;
    for (;;) {
        if (scan) {
            scan = false;
            if (!wf_scan(abort)) { r = abort && *abort ? -1 : 0; break; }
        }
        draw_wifi_list(W.n ? NULL : "No networks found. Press Y or Scan to look again.");
        /* Wait for input; redraw when the connection changes (the "connected" mark) */
        bool was = lx_net_state() == LX_NET_CONNECTED;
        act_t a;
        int64_t last = ust_ms();
        for (;;) {
            if (abort && *abort) { a = (act_t){ .act = A_ABORT }; break; }
            if (poll_action(&a)) break;
            vTaskDelay(pdMS_TO_TICKS(15));
            if ((lx_net_state() == LX_NET_CONNECTED) != was) { a = (act_t){ .act = A_NONE }; break; }
            if (ust_ms() - last >= 40) { last = ust_ms(); show(paint_wifi_list); }     /* animation */
        }
        int rows = wf_rows(), pick = -1;
        switch (a.act) {
        case A_UP:     if (W.sel > 0) W.sel--; break;
        case A_DOWN:   if (W.sel < W.n - 1) W.sel++; break;
        case A_PGUP:   W.sel = W.sel > rows ? W.sel - rows : 0; break;
        case A_PGDN:   W.sel = W.sel + rows < W.n ? W.sel + rows : (W.n ? W.n - 1 : 0); break;
        case A_OK:
        case A_RUN:    pick = W.sel; break;
        case A_SEARCH: scan = true; break;
        case A_BACK:   r = 0; goto out;
        case A_ABORT:  r = -1; goto out;
        case A_TAP:
            if (a.y >= S.cv.h - FTR_H) {
                int act = A_NONE;
                for (int k = 0; k < 3; k++)
                    if (a.x >= s_wf_fb[k].x && a.x < s_wf_fb[k].x + s_wf_fb[k].w) act = s_wf_fb[k].act;
                if (act == A_BACK) { r = 0; goto out; }
                if (act == A_SEARCH) scan = true;
                if (act == A_OK) pick = W.sel;
            } else if (a.y >= HDR_H) {
                int i = W.top + (a.y - HDR_H - 4) / WF_ROW_H;
                if (i >= 0 && i < W.n) pick = W.sel = i;
            }
            break;
        default: break;
        }
        if (W.sel < W.top) W.top = W.sel;
        if (W.sel >= W.top + rows) W.top = W.sel - rows + 1;
        if (pick < 0 || pick >= W.n) continue;

        const lx_net_ap_t *ap = &W.aps[pick];
        if (wf_is_current(ap->ssid)) { r = 1; goto out; }
        memset(W.pass, 0, sizeof(W.pass));
        for (;;) {
            if (ap->secure) {
                int k = wf_password(ap->ssid, abort);
                if (k < 0) { r = -1; goto out; }
                if (k == 0) break;                      /* back to the list */
            }
            int j = wf_join(ap->ssid, abort);
            if (j == 1 || j < 0) { r = j; goto out; }
            if (j == 2 || !ap->secure) break;           /* cancelled, or an open network failed */
        }                                               /* failed: the password again, as typed */
    }
out:
    s_paint = NULL;
    memset(W.pass, 0, sizeof(W.pass));
    lx_input_flush();
    return r;
}
