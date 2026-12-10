/* The shared emulator frame (see emu_shell.h). */
#include "emu_shell.h"
#include "p4_stats.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>

static const emu_shell_t *s_app;
static const char *s_name = "";
static char s_save_dir[64], s_base[200], s_rom[256];
static papp_audio_stream_t *s_audio;
static papp_surface_t *s_surf;
static int s_pic, s_stats;      /* s_pic: 0 sharp (integer), 1 fit aspect, 2 stretch to screen */
static int64_t s_audio_wait;                    /* time blocked on audio = pacing, not emulation */

/* ── ROM and paths ── */
int shell_pick(int argc, char **argv, const char *name, const emu_system_t *sys, int n,
               const char *exts, char *rom, size_t rom_n)
{
    s_name = name;
    if (argc > 1 && argv[1][0]) {
        snprintf(rom, rom_n, "%s", argv[1]);
        for (int i = 0; i < n; i++) {
            char d[48];
            int l = snprintf(d, sizeof d, "/sd/ROMS/%s/", sys[i].dir);
            if (!strncasecmp(rom, d, (size_t)l)) return i;
        }
        return 0;
    }
    /* /sd/ROMS/<dir> per system; ask which when more than one exists; Back there leaves the app */
    int have[8], m = 0;
    const char *titles[8];
    for (int i = 0; i < n && m < 8; i++) {
        char d[48];
        papp_stat_t st;
        snprintf(d, sizeof d, "/sd/ROMS/%s", sys[i].dir);
        if (papp_fs()->stat(d, &st) == 0 && st.is_dir) { have[m] = i; titles[m++] = sys[i].title; }
    }
    if (!m) { have[0] = 0; m = 1; }
    for (;;) {
        int k = m > 1 ? papp_ui_menu(name, titles, m, 0) : 0;
        if (k < 0) return -1;
        char d[48];
        snprintf(d, sizeof d, "/sd/ROMS/%s", sys[have[k]].dir);
        const emu_system_t *s = &sys[have[k]];
        papp_pick_cfg_t cfg = { .title = s->title, .root = d, .extensions = s->exts ? s->exts : exts,
                                .flags = s->exclude ? PAPP_PICK_EXCLUDE_F : 0, .exclude = s->exclude };
        papp_pick_result_t r;
        if (papp_ui_pick_file(&cfg, &r) != PAPP_PICK_CANCEL) { snprintf(rom, rom_n, "%s", r.path); return have[k]; }
        if (m == 1 || papp_exit_requested()) return -1;
    }
}

void shell_saves(const char *sys, const char *rom)
{
    snprintf(s_rom, sizeof s_rom, "%s", rom);
    const char *base = strrchr(rom, '/') ? strrchr(rom, '/') + 1 : rom;
    const char *dot = strrchr(base, '.');
    snprintf(s_base, sizeof s_base, "%.*s", dot ? (int)(dot - base) : (int)strlen(base), base);
    snprintf(s_save_dir, sizeof s_save_dir, "/sd/SAVES/%s", sys);
    (papp_fs()->mkdir)("/sd/SAVES");
    (papp_fs()->mkdir)(s_save_dir);
}

void shell_path(char *out, size_t n, const char *ext)
{
    snprintf(out, n, "%s/%s%s", s_save_dir, s_base, ext);
}

uint8_t *shell_read_file(const char *path, long *n)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    *n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *b = papp_alloc((size_t)*n + 1, PAPP_MEM_LARGE, 64);
    if (b && fread(b, 1, (size_t)*n, f) != (size_t)*n) { papp_free(b); b = NULL; }
    fclose(f);
    return b;
}

/* Crash-safe: a crash mid-write leaves the old file whole. */
int shell_write_safe(const char *path, const void *data, size_t n)
{
    char tmp[310];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return -1;
    size_t w = fwrite(data, 1, n, f);
    if (fclose(f) != 0 || w != n) { remove(tmp); return -1; }
    return (papp_fs()->rename)(tmp, path);           /* the FS interface replaces an existing file everywhere */
}

/* ── audio, input ── */
void shell_audio(const short *s, int n)
{
    if (!s_audio || n <= 0) return;
    int64_t t = papp_time_us();
    papp_audio_write(s_audio, s, (size_t)n, 100);
    s_audio_wait += papp_time_us() - t;
}

int shell_audio_queued_ms(void)
{
    if (!s_audio || !s_app) return -1;
    papp_audio_stats_t st;
    papp_audio_stats(s_audio, &st);
    return (int)((uint64_t)st.queued_frames * 1000 / s_app->audio_rate);
}

uint8_t shell_pad8(uint32_t b)
{
    return (uint8_t)(((b & PAPP_BTN_RIGHT) ? 0x01 : 0) | ((b & PAPP_BTN_LEFT) ? 0x02 : 0) | ((b & PAPP_BTN_UP) ? 0x04 : 0) |
                     ((b & PAPP_BTN_DOWN) ? 0x08 : 0) | ((b & PAPP_BTN_A) ? 0x10 : 0) | ((b & PAPP_BTN_B) ? 0x20 : 0) |
                     ((b & PAPP_BTN_SELECT) ? 0x40 : 0) | ((b & PAPP_BTN_START) ? 0x80 : 0));
}

int shell_message(const char *msg)
{
    papp_ui_message(s_name, msg);
    return 1;
}

/* ── menus ── */
papp_surface_t *shell_surface(void) { return s_surf; }

static int s_surf_w, s_surf_h;

static void make_surface(void)
{
    if (s_surf) papp_disp_surface_destroy(s_surf);
    s_surf_w = s_app->width;
    s_surf_h = s_app->height;
    /* integer scaling that would leave the picture at 1x in a much bigger screen (PS1 512/368-wide modes on 800x480:
     * a small window in the middle) fits it to the screen instead */
    int fit = (s_pic == 1 || s_app->fit) ? 1 : 0;
    papp_disp_info_t di;
    if (!fit && s_pic == 0 && papp_disp_info(&di) && s_app->width > 0 && s_app->height > 0) {
        int kx = di.width / s_app->width, ky = di.height / s_app->height;
        int k = kx < ky ? kx : ky;
        if (k <= 1 && (s_app->width * 5 < di.width * 4 && s_app->height * 5 < di.height * 4)) fit = 1;
    }
    /* a 4:3 picture in a frame of another shape (PS1 512x240, 368x480): the PPA can't stretch to 4:3 exactly,
     * filling the screen is closest (much bigger than 1x, not squashed as aspect-fitting the frame would be) */
    if (s_app->aspect43 && s_app->height > 0) {
        int r = s_app->width * 300 / s_app->height;            /* 400 = 4:3 */
        if (r < 370 || r > 430) fit = 2;
    }
    papp_surface_cfg_t cfg = { .width = s_app->width, .height = s_app->height, .format = PAPP_PIXFMT_RGB565,
                               .scale = (s_pic == 2 || fit == 2) ? PAPP_SCALE_STRETCH
                                        : (s_pic == 1 || fit) ? PAPP_SCALE_FIT_ASPECT : PAPP_SCALE_INTEGER,
                               .buffers = 2 };
    s_surf = papp_disp_surface_create(&cfg);
}

/* "Palette: GB green" -> "Palette\tGB green" (UI v6 shows the value on the right) */
static const char *as_value(const char *s, char *buf, size_t n)
{
    const char *c = s ? strstr(s, ": ") : NULL;
    if (!c || papp_ui_version() < 6) return s;
    snprintf(buf, n, "%.*s\t%s", (int)(c - s), s, c + 2);
    return buf;
}

static void display_menu(void)
{
    const emu_shell_t *a = s_app;
    const int v6 = papp_ui_version() >= 6;   /* UI v6: values, 24 items, settings, favorite, volume_level */
    for (int sel = 0;;) {
        char scale[40], stats[24], b0[80], b1[80], b2[80];
        const char *items[6];
        int n = 0, extra = a->display_item != NULL, extra2 = extra && a->display_item2 != NULL;
        int extra3 = extra2 && a->display_item3 != NULL;
        if (extra) items[n++] = as_value(a->display_item(0), b0, sizeof b0);
        if (extra2) items[n++] = as_value(a->display_item2(0), b1, sizeof b1);
        if (extra3) items[n++] = as_value(a->display_item3(0), b2, sizeof b2);
        snprintf(scale, sizeof scale, "Picture: %s", s_pic == 2 ? "stretch" : s_pic == 1 ? "fit" : a->sharp);
        snprintf(stats, sizeof stats, "Stats: %s", s_stats ? "on" : "off");
        const int pic = !a->fit && !v6;                            /* fit apps have no Picture line */
        if (pic) items[n++] = scale;
        if (!v6) items[n++] = stats;
        items[n++] = "Back";
        sel = papp_ui_menu("Display", items, n, sel);
        if (sel < 0) return;
        int k = sel - extra - extra2 - extra3 + !pic;             /* k: 0 Picture, 1 Stats, 2 Back */
        if (v6 && k >= 1) k = 2;
        if ((sel == 0 && extra) || (sel == 1 && extra2) || (sel == 2 && extra3)) {
            int w = a->width, h = a->height;
            if (sel == 0) a->display_item(1);
            else if (sel == 1) a->display_item2(1);
            else a->display_item3(1);
            if (a->width != w || a->height != h) make_surface();   /* e.g. a turned picture */
        }
        else if (k == 0) { s_pic = (s_pic + 1) % 3; make_surface(); }
        else if (k == 1) s_stats ^= 1;
        else return;
    }
}

static void state(int save)
{
    char path[310], tmp[320];
    shell_path(path, sizeof path, ".sta");
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    int r = save ? s_app->state_save(tmp) : s_app->state_load(path);
    if (save && r == 0) r = (papp_fs()->rename)(tmp, path);
    if (save && r) remove(tmp);
    if (r) shell_message(save ? "Couldn't save the state." : "No state for this game.");
}

/* The pad's directions as the core sees them when the picture is turned (emu_shell_t.turn):
 * screen up must reach the core as the direction that the turn shows as up. */
static uint32_t turn_dpad(uint32_t b, int turn)
{
    const uint32_t u = b & PAPP_BTN_UP, d = b & PAPP_BTN_DOWN, l = b & PAPP_BTN_LEFT, r = b & PAPP_BTN_RIGHT;
    b &= ~(PAPP_BTN_UP | PAPP_BTN_DOWN | PAPP_BTN_LEFT | PAPP_BTN_RIGHT);
    switch (turn) {
    case 1:  /* picture turned clockwise: core left shows as up */
        return b | (u ? PAPP_BTN_LEFT : 0) | (l ? PAPP_BTN_DOWN : 0) | (d ? PAPP_BTN_RIGHT : 0) | (r ? PAPP_BTN_UP : 0);
    case 2:  /* counter-clockwise: core right shows as up */
        return b | (u ? PAPP_BTN_RIGHT : 0) | (r ? PAPP_BTN_DOWN : 0) | (d ? PAPP_BTN_LEFT : 0) | (l ? PAPP_BTN_UP : 0);
    default: /* half turn */
        return b | (u ? PAPP_BTN_DOWN : 0) | (d ? PAPP_BTN_UP : 0) | (l ? PAPP_BTN_RIGHT : 0) | (r ? PAPP_BTN_LEFT : 0);
    }
}

#include "emu_cheats.inc"

enum { M_RESUME, M_MEDIA, M_SSAVE, M_SLOAD, M_SAVE, M_DISPLAY, M_RESET, M_EXIT,
       M_CHEATS, M_FAV, M_VOLUME, M_SCALE, M_FPS, M_MENUS };

static bool s_quit_to_list;     /* "Save & quit to list": relaunch the app into its own ROM browser */

static int file_exists(const char *path)
{
    papp_stat_t st;
    return papp_fs()->stat(path, &st) == 0;
}

/* The ROM as the browser lists it: a game picked from a .zip is the .zip */
static const char *fav_path(char *buf, size_t n)
{
    if (!s_rom[0] || file_exists(s_rom)) return s_rom;
    const char *dot = strrchr(s_rom, '.'), *slash = strrchr(s_rom, '/');
    if (dot && (!slash || dot > slash)) {
        snprintf(buf, n, "%.*s.zip", (int)(dot - s_rom), s_rom);
        if (file_exists(buf)) return buf;
    }
    return s_rom;
}

/* UI v6 (launcher 0.40+): the CYD GBC's pause menu, values on the right */
static int game_menu_v5(void)
{
    const emu_shell_t *a = s_app;
    static int sel;
    for (;;) {
        const char *items[16], *media = a->media_item ? a->media_item(0) : NULL;
        char st_save[40], st_load[40], fav[40], vol[40], scale[60], fps[40], cheats[48], favbuf[260];
        int ids[16], n = 0;
#define ADD(id, label) (ids[n] = (id), items[n++] = (label))
        ADD(M_RESUME, "Resume");
        if (media) ADD(M_MEDIA, media);
        if (a->state_save) {
            char sp[310];
            shell_path(sp, sizeof sp, ".sta");
            int have = file_exists(sp);
            snprintf(st_save, sizeof st_save, "Save state%s", have ? "\treplace" : "");
            snprintf(st_load, sizeof st_load, "Load state%s", have ? "" : "\tempty");
            ADD(M_SSAVE, st_save);
            ADD(M_SLOAD, st_load);
        } else {
            ADD(M_SSAVE, "Save state\tnot available");
            ADD(M_SLOAD, "Load state\tnot available");
        }
        if (a->save) ADD(M_SAVE, "Save now");
        else ADD(M_SAVE, "Save battery\tnot needed");
        if (a->cheat_mem && s_ch) {
            if (s_ch_on) snprintf(cheats, sizeof cheats, "Cheats\t%d on", s_ch_on);
            else snprintf(cheats, sizeof cheats, "Cheats\t>");
        } else snprintf(cheats, sizeof cheats, "Cheats\t%s", a->cheat_mem ? "none" : "not available");
        ADD(M_CHEATS, cheats);
        const char *fp = fav_path(favbuf, sizeof favbuf);
        if (fp[0]) snprintf(fav, sizeof fav, "Favorite\t%s", papp_ui_favorite(fp, -1) == 1 ? "Yes" : "No");
        else snprintf(fav, sizeof fav, "Favorite\tnot available");
        ADD(M_FAV, fav);
        int v = papp_ui_volume_level();
        if (v >= 0) {
            if (v) snprintf(vol, sizeof vol, "Volume\t%d%%", v);
            else snprintf(vol, sizeof vol, "Volume\tMute");
        } else snprintf(vol, sizeof vol, "Volume\tnot available");
        ADD(M_VOLUME, vol);
        if (a->fit) snprintf(scale, sizeof scale, "Scaling\tFit (fixed)");
        else snprintf(scale, sizeof scale, "Scaling\t%s", s_pic == 2 ? "Stretch" : s_pic == 1 ? "Fit" : a->sharp);
        ADD(M_SCALE, scale);
        snprintf(fps, sizeof fps, "Show FPS\t%s", s_stats ? "On" : "Off");
        ADD(M_FPS, fps);
        ADD(M_DISPLAY, (a->display_item || a->display_item2 || a->display_item3) ? "Display\t>" : "Display\tnot available");
        ADD(M_MENUS, "Menus\t>");
        ADD(M_RESET, a->reset ? "Reset game" : "Reset game\tnot available");
        ADD(M_EXIT, "Save & quit to list");
#undef ADD
        int k = 0;
        while (k < n && ids[k] != sel) k++;
        int r = papp_ui_menu(a->title ? a->title() : a->name, items, n, k < n ? k : 0);
        int id = r < 0 ? M_RESUME : ids[r];
        if (papp_exit_requested()) return 1;
        sel = id;
        switch (id) {
        case M_RESUME:  return 0;
        case M_MEDIA:   a->media_item(1); return 0;
        case M_SSAVE:
            if (a->state_save) state(1);
            else shell_message("This core has no save states.");
            return 0;
        case M_SLOAD:
            if (a->state_save) state(0);
            else shell_message("This core has no save states.");
            return 0;
        case M_SAVE:
            if (a->save) a->save(1);
            else shell_message("This core has no battery save.");
            return 0;
        case M_RESET:
            if (a->reset) a->reset();
            else shell_message("This core cannot reset the game.");
            return 0;
        case M_EXIT:    s_quit_to_list = true; return 1;
        case M_CHEATS:
            if (a->cheat_mem && s_ch) shell_cheats_menu();
            else shell_message("No cheats for this core.");
            break;
        case M_FAV:
            if (fp[0]) papp_ui_favorite(fp, papp_ui_favorite(fp, -1) != 1);
            else shell_message("No ROM is selected.");
            break;
        case M_VOLUME:
            if (papp_ui_volume_level() >= 0) papp_ui_volume();
            else shell_message("Volume is not available.");
            break;
        case M_SCALE:
            if (a->fit) shell_message("This core always fits the screen.");
            else { s_pic = (s_pic + 1) % 3; make_surface(); }
            break;
        case M_FPS:     s_stats ^= 1; break;
        case M_DISPLAY:
            if (a->display_item || a->display_item2 || a->display_item3) display_menu();
            else shell_message("No display options for this core.");
            break;
        case M_MENUS:   papp_ui_settings(); break;
        }
    }
}

static int game_menu(void)              /* 1 = leave */
{
    const emu_shell_t *a = s_app;
    papp_audio_pause(s_audio, true);
    if (papp_ui_version() >= 6) {
        int leave = game_menu_v5();
        papp_audio_pause(s_audio, false);
        return leave;
    }
    const char *items[8], *media = a->media_item ? a->media_item(0) : NULL;
    int ids[8], n = 0;
#define ADD(id, label) (ids[n] = (id), items[n++] = (label))
    ADD(M_RESUME, "Resume");
    if (media) ADD(M_MEDIA, media);
    if (a->state_save) { ADD(M_SSAVE, "Save state"); ADD(M_SLOAD, "Load state"); }
    else if (a->save) ADD(M_SAVE, "Save now");
    ADD(M_DISPLAY, "Display...");
    if (a->reset) ADD(M_RESET, "Reset");
    ADD(M_EXIT, "Exit game");
#undef ADD
    int r = papp_ui_menu(a->title ? a->title() : a->name, items, n, 0);
    int id = r < 0 ? M_EXIT : ids[r];
    switch (id) {
    case M_MEDIA:   a->media_item(1); break;
    case M_SSAVE:   state(1); break;
    case M_SLOAD:   state(0); break;
    case M_SAVE:    a->save(1); break;
    case M_DISPLAY: display_menu(); break;
    case M_RESET:   a->reset(); break;
    }
    papp_audio_pause(s_audio, false);
    if (id == M_EXIT) s_quit_to_list = true;
    return id == M_EXIT;
}

/* ── main loop ── */
int shell_run(const emu_shell_t *a)
{
    s_app = a;
    s_quit_to_list = false;
    s_name = a->name;
    papp_audio_cfg_t acfg = { .rate = a->audio_rate, .channels = (uint8_t)a->audio_channels,
                              .format = PAPP_AUDIO_S16, .latency_ms = 80 };
    s_audio = papp_audio_open(&acfg);
    make_surface();
    if (a->cheat_mem && s_save_dir[0]) cheats_load(s_save_dir + 10, s_base);   /* "/sd/SAVES/<sys>" */

    uint32_t prev = 0;
    int frame = 0, shown = 0;
    int64_t t_emu = 0, t0 = papp_time_us();
    while (!papp_exit_requested()) {
        papp_gamepad_t g;
        uint32_t b = 0;
        for (int p = 0; p < 2; p++) if (papp_input_gamepad(p, &g)) b |= g.buttons;
        if ((b & ~prev & (a->menu_buttons ? a->menu_buttons : PAPP_BTN_X | PAPP_BTN_Y)) && game_menu()) break;
        prev = b;

        if (s_surf_w != a->width || s_surf_h != a->height) make_surface();   /* the frame hook changed the size */
        int64_t t = papp_time_us();
        int stride = a->width;
        uint16_t *px = s_surf ? papp_disp_lock(s_surf, &stride) : NULL;
        cheats_apply();
        const uint16_t *out = a->frame(px, stride, a->turn ? turn_dpad(b, a->turn) : b);
        int64_t e = papp_time_us() - t - s_audio_wait;
        s_audio_wait = 0;
        t_emu += e;
        p4_stats_frame(e);
        if (out && s_surf) {
            int os = out == px ? stride : a->width;
            if (s_stats) p4_stats_draw((uint16_t *)out, os, a->width);
            if (out == px) papp_disp_present(s_surf);
            else papp_disp_present_ext(s_surf, out);
            shown++;
        }

        if (++frame % 300 == 0) {                     /* every 5 s: save if changed, log speed */
            if (a->save) a->save(0);
            int64_t now = papp_time_us();
            papp_log("%s: %.1f fps (%d shown), emulation %.2f ms/frame\n", a->name, 300e6 / (now - t0), shown,
                     t_emu / 300.0 / 1000.0);
            t0 = now;
            t_emu = 0;
            shown = 0;
        }
    }
    if (a->save) a->save(1);
    cheats_end();
    papp_audio_close(s_audio);
    papp_disp_surface_destroy(s_surf);
    s_audio = NULL;
    s_surf = NULL;
    return s_quit_to_list ? PAPP_EXIT_RELAUNCH : 0;
}
