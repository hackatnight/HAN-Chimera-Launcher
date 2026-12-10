/*
 * Neo Geo for the P4: gngeo (shared/cores/gngeo) on the shared emulator frame (shared/frontend).
 * Games: /sd/ROMS/NEOGEO/<game>.zip (MAME names) with neogeo.zip (BIOS) and gngeo_data.zip (the emulator's
 * game list and decryption tables) in the same folder; both are hidden in the browser.
 * Differences from the launcher's neogeo app (apps/neogeo/esp32_platform.c + neogeo_run.c), all here:
 *   - one thread: the Z80 + YM2610 run inline each frame (no Z80, audio or video tasks); the 68K's sound
 *     command NMI runs the Z80 at once, as gngeo does without its second-CPU path
 *   - the core draws its 352x256 frame (16-pixel margins) once; the PPA crops the visible 304x224 into the
 *     shell's surface (papp_disp_blit), no CPU copy and no extra LCD frame buffers (NEO_CPU_COPY=1: CPU rows)
 *   - 22.08 kHz stereo (368 samples a frame, the old app 11.025 kHz), paced by the shell's audio queue
 *   - NVRAM (MVS backup RAM) and the memory card written crash-safe when they change; states .sta
 *   - saves in /sd/SAVES/NEOGEO, the sprite / ADPCM stream caches of big games in /sd/SAVES/NEOGEO/cache/<game>
 * Buttons: A/B/X/Y = Neo Geo A/B/C/D, Start = Start, Select = Coin; menu = L2/R2/L3/R3.
 * Args: [rom path]. No args = ROM browser.
 */
#include "emu_shell.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <sys/stat.h>
#include "SDL.h"
#include "emu.h"
#include "screen.h"
#include "conf.h"
#include "sound.h"
#include "event.h"
#include "messages.h"
#include "video.h"
#include "memory.h"
#include "state.h"
#include "roms.h"
#include "frame_skip.h"
#include "gnutil.h"
#include "menu.h"
#include "lx_gfx.h"

PAPP_MANIFEST(.id = "hn.neogeo", .name = "Neo Geo", .version = PAPP_APP_VERSION, .main_stack = 65536);

#define DIR       "/sd/ROMS/NEOGEO"
#define SAVES     "/sd/SAVES/NEOGEO"
#define RATE_SPF  368                          /* samples a frame: 368 * 60 = 22080 Hz */
#define FB_W      352                          /* the core's frame: 16-pixel margins around 320x224 */
#define FB_H      256
#define VIS_X     16
#define VIS_Y     16
#define VIS_W     304
#define VIS_H     224

void neo_frame(void);                          /* emu.c (P4 addition) */
void cpu_z80_nmi(void);
void cpu_z80_run(int nbcycle);
void YM2610Update_stream(int length);
extern SDL_Surface *state_img_tmp;

/* ── globals the core expects from its platform layer ── */
struct gngeo_conf conf;
SDL_Surface *screen, *buffer, *sprbuf, *fps_buf, *scan, *fontbuf, *state_img;
static SDL_Surface s_buffer, s_state;
static SDL_PixelFormat s_fmt = { 16, 2, 0xF800, 0x07E0, 0x001F, 0 };
SDL_Rect visible_area;
int yscreenpadding;
Uint8 interpolation, nblitter, neffect, scale = 1, fullscreen;
Uint8 state_version = 3;
char fps_str[32];
int pending_save_state, pending_load_state, show_fps, autoframeskip, sleep_idle, show_keysym, dbg_step;
char input_buf[256];
Uint8 key[SDLK_LAST];
Uint8 *joy_button[2];
Sint32 *joy_axe[2];
Uint32 joy_numaxes[2];
JOYMAP *jmap;
Uint8 joy_state[2][GN_MAX_KEY];
RGB2YUV *rgb2yuv;
Uint16 *play_buffer;
static SDL_AudioSpec s_spec;
SDL_AudioSpec *desired = &s_spec, *obtain = &s_spec;

static uint16_t *s_fb;                         /* the core's frame (PSRAM: the PPA reads it) */
static uint16_t *s_shot;                       /* state picture, 304x224, made on the first state save/load */
static uint8_t *s_nv, *s_card;                 /* last written NVRAM / memory card */
static char s_game[64], s_nv_path[300];

/* zlib's uncompress on stb_zlib (sprite cache .gno path) */
#include "stb_zlib.h"
int uncompress(uint8_t *dest, unsigned long *destLen, const uint8_t *source, unsigned long sourceLen)
{
    zbuf z;
    memset(&z, 0, sizeof z);
    z.zbuffer = (uint8 *)source;
    z.zbuffer_end = (uint8 *)source + sourceLen;
    int r = stbi_zlib_decode_noheader_stream(&z, (char *)dest, (int)*destLen);
    if (r < 0) return -1;
    *destLen = r;
    return 0;
}

/* gngeo's .gno dump writer (never used here) */
int compress(unsigned char *d, unsigned long *dl, const unsigned char *s, unsigned long sl) { (void)d; (void)dl; (void)s; (void)sl; return -1; }

/* ── screen: only the core's frame; the shell owns the display ── */
int screen_init(void)
{
    if (s_fb) return 0;
    s_fb = papp_alloc(FB_W * FB_H * 2, PAPP_MEM_DMA, 64);
    if (!s_fb) return -1;
    memset(s_fb, 0, FB_W * FB_H * 2);
    s_buffer = (SDL_Surface){ .format = &s_fmt, .w = FB_W, .h = FB_H, .pitch = FB_W * 2, .pixels = s_fb };
    buffer = &s_buffer;
    visible_area = (SDL_Rect){ VIS_X, VIS_Y, VIS_W, VIS_H };
    return 0;
}
int screen_reinit(void) { return screen_init(); }
int screen_resize(int w, int h) { (void)w; (void)h; return 0; }
void screen_update(void) {}
void screen_close(void) {}
void screen_fullscreen(void) {}
void init_sdl(void) { screen_init(); }
void init_rgb2yuv_table(void) {}

/* ── sound: the Z80 + YM2610 run inline in neo_frame / frame ── */
int init_sdl_audio(void)
{
    if (!play_buffer) play_buffer = papp_alloc(RATE_SPF * 4, PAPP_MEM_ANY, 4);
    return play_buffer ? 0 : -1;
}
void close_sdl_audio(void) {}
void pause_audio(int on) { (void)on; }
void esp32_z80_queue_nmi(void) { cpu_z80_nmi(); cpu_z80_run(300); }   /* the 68K wrote a sound command */
void esp32_z80_start_frame(void) {}
void esp32_z80_wait_frame(void) {}

/* ── input: joy_state is filled by frame(); the core's register layout (active low) ── */
int init_event(void) { return 0; }
void reset_event(void) {}
int wait_event(void) { return 0; }
int handle_event(void) { return 0; }
Uint32 run_menu(void) { return 0; }
void update_p1_key(void)
{
    static const uint8_t keys[8] = { GN_UP, GN_DOWN, GN_LEFT, GN_RIGHT, GN_A, GN_B, GN_C, GN_D };
    Uint8 v = 0xFF;
    for (int i = 0; i < 8; i++) if (joy_state[0][keys[i]]) v &= (Uint8)~(1u << i);
    memory.intern_p1 = v;
}
void update_p2_key(void) { memory.intern_p2 = 0xFF; }
void update_coin(void) { memory.intern_coin = joy_state[0][GN_SELECT_COIN] ? 0x3E : 0x3F; }
void update_start(void) { memory.intern_start = joy_state[0][GN_START] ? 0xFE : 0xFF; }

/* ── loading screen: the game name and a bar while the ROMs load (first run of a big game: caches built) ── */
static papp_surface_t *s_load;
static int s_pbar_total = 1, s_pbar_pct = -1;
static char s_pbar_msg[48];
static void load_draw(int pct)
{
    if (!s_load) return;
    int stride = 320;
    uint16_t *px = papp_disp_lock(s_load, &stride);
    if (!px) return;
    lx_canvas_t c;
    lx_canvas_init(&c, px, stride, 240, 0);
    lx_fill(&c, 0, 0, 320, 240, 0x0000);
    lx_text(&c, (320 - lx_text_width(s_game, 2)) / 2, 70, s_game, 0xFFFF, 2);
    lx_text(&c, (320 - lx_text_width(s_pbar_msg, 1)) / 2, 120, s_pbar_msg, 0xAD55, 1);
    lx_fill(&c, 40, 150, 240, 12, 0x3186);
    lx_fill(&c, 40, 150, 240 * pct / 100, 12, 0x07E0);
    papp_disp_present(s_load);
}
void gn_init_pbar(char *name, int size) { (void)name; s_pbar_total = size > 0 ? size : 1; s_pbar_pct = -1; gn_update_pbar(0); }
void gn_update_pbar(int pos)
{
    int pct = (int)((int64_t)pos * 100 / s_pbar_total);
    if (pct > 100) pct = 100;
    if (pct / 5 != s_pbar_pct / 5) { s_pbar_pct = pct; load_draw(pct); }
}
void gn_terminate_pbar(void) { load_draw(100); }
void gn_reset_pbar(void) {}
int gn_init_skin(void) { return 0; }
void gn_loading_info(const char *msg)
{
    if (msg) snprintf(s_pbar_msg, sizeof s_pbar_msg, "%s", msg);
    load_draw(s_pbar_pct < 0 ? 0 : s_pbar_pct);
}
void gn_set_loading_game(const char *name) { (void)name; }
void gn_popup_error(char *name, char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    char m[160];
    vsnprintf(m, sizeof m, fmt, ap);
    va_end(ap);
    papp_log("Neo Geo: %s %s\n", name ? name : "", m);
}
int gn_popup_question(char *name, char *fmt, ...) { (void)name; (void)fmt; return 0; }
void draw_message(const char *s) { (void)s; }
void stop_message(int p) { (void)p; }
void SDL_textout(SDL_Surface *d, int x, int y, const char *s) { (void)d; (void)x; (void)y; (void)s; }
void text_input(const char *m, int x, int y, char *s, int n) { (void)m; (void)x; (void)y; if (s && n > 0) s[0] = 0; }
void error_box(char *fmt, ...) { (void)fmt; }

/* ── debugger hooks (unused) ── */
void show_bt(void) {}
void add_bt(Uint32 pc) { (void)pc; }
int check_bp(int pc) { (void)pc; return 0; }
void add_bp(int pc) { (void)pc; }
void del_bp(int pc) { (void)pc; }
int dbg_68k_run(Uint32 n) { (void)n; return 0; }

/* ── configuration: fixed items (gngeo reads them by name) ── */
#define STR(n, v)  { .name = n, .type = CFT_STRING, .data.dt_str = { .str = v } }
#define INT(n, v)  { .name = n, .type = CFT_INT, .data.dt_int = { .val = v } }
#define BOOL(n, v) { .name = n, .type = CFT_BOOLEAN, .data.dt_bool = { .boolean = v } }
static CONF_ITEM s_cf[] = {
    STR("rompath", DIR), STR("biospath", DIR), STR("datafile", DIR "/gngeo_data.zip"), STR("blitter", "soft"),
    STR("effect", "none"), STR("transpack", ""), STR("system", "arcade"), STR("country", "usa"), STR("libglpath", ""),
    INT("68kclock", 0), INT("z80clock", 0), INT("interpolation", 0), INT("scale", 1), INT("samplerate", RATE_SPF * 60),
    BOOL("debug", 0), BOOL("raster", 0), BOOL("sound", 1), BOOL("fullscreen", 0), BOOL("autoframeskip", 0),
    BOOL("showfps", 0), BOOL("sleepidle", 0), BOOL("screen320", 0), BOOL("pal", 0), BOOL("bench", 0), BOOL("dump", 0),
};
CONF_ITEM *cf_get_item_by_name(const char *name)
{
    for (unsigned i = 0; i < sizeof s_cf / sizeof s_cf[0]; i++) if (!strcmp(s_cf[i].name, name)) return &s_cf[i];
    static CONF_ITEM dummy = INT("dummy", 0);
    return &dummy;
}
void cf_init(void) {}
void cf_reset_to_default(void) {}
int cf_open_file(char *f) { (void)f; return 0; }
int cf_save_file(char *f, int fl) { (void)f; (void)fl; return 0; }
int cf_save_option(char *f, char *o, int fl) { (void)f; (void)o; (void)fl; return 0; }
void cf_create_bool_item(const char *n, const char *h, char so, int d) { (void)n; (void)h; (void)so; (void)d; }
void cf_create_action_item(const char *n, const char *h, char so, int (*a)(struct CONF_ITEM *)) { (void)n; (void)h; (void)so; (void)a; }
void cf_create_action_arg_item(const char *n, const char *h, const char *ha, char so, int (*a)(struct CONF_ITEM *)) { (void)n; (void)h; (void)ha; (void)so; (void)a; }
void cf_create_string_item(const char *n, const char *h, const char *ha, char so, const char *d) { (void)n; (void)h; (void)ha; (void)so; (void)d; }
void cf_create_int_item(const char *n, const char *h, const char *ha, char so, int d) { (void)n; (void)h; (void)ha; (void)so; (void)d; }
void cf_create_array_item(const char *n, const char *h, const char *ha, char so, int sz, int *d) { (void)n; (void)h; (void)ha; (void)so; (void)sz; (void)d; }
void cf_create_str_array_item(const char *n, const char *h, const char *ha, char so, char *d) { (void)n; (void)h; (void)ha; (void)so; (void)d; }
void cf_init_cmd_line(void) {}
int cf_get_non_opt_index(int argc, char *argv[]) { (void)argc; (void)argv; return 0; }

/* Games that need the per-line (raster) 68K loop: mid-frame IRQ2 effects (the old app's list) */
static int raster_game(const char *g)
{
    static const char *const list[] = { "ridhero", "lbowling", "ssideki", "ssideki2", "ssideki3", "ssideki4",
                                        "turfmast", "ironclad" };
    for (unsigned i = 0; i < sizeof list / sizeof list[0]; i++) if (!strcmp(g, list[i])) return 1;
    return 0;
}

/* ── shell hooks ── */
static void save(int force)
{
    (void)force;
    if (s_nv && memcmp(s_nv, memory.sram, sizeof memory.sram) &&
        shell_write_safe(s_nv_path, memory.sram, sizeof memory.sram) == 0)
        memcpy(s_nv, memory.sram, sizeof memory.sram);
    if (s_card && memcmp(s_card, memory.memcard, sizeof memory.memcard) &&
        shell_write_safe(SAVES "/memcard", memory.memcard, sizeof memory.memcard) == 0)
        memcpy(s_card, memory.memcard, sizeof memory.memcard);
}

/* gngeo's state format starts with a 304x224 picture: both state surfaces share one buffer */
static int shot_buffer(void)
{
    if (!s_shot) s_shot = papp_alloc(VIS_W * VIS_H * 2, PAPP_MEM_ANY, 4);
    if (!s_shot) return -1;
    s_state = (SDL_Surface){ .format = &s_fmt, .w = VIS_W, .h = VIS_H, .pitch = VIS_W * 2, .pixels = s_shot };
    state_img = state_img_tmp = &s_state;
    return 0;
}

static int state_save(const char *path)
{
    if (shot_buffer()) return -1;
    for (int y = 0; y < VIS_H; y++) memcpy(s_shot + y * VIS_W, s_fb + (VIS_Y + y) * FB_W + VIS_X, VIS_W * 2);
    return save_state((char *)path, 0) == GN_TRUE ? 0 : -1;
}

static int state_load(const char *path)
{
    if (shot_buffer()) return -1;
    return load_state((char *)path, 0) == GN_TRUE ? 0 : -1;
}

static void reset(void) { neogeo_reset(); cpu_z80_init(); }

/* Cheats: 68000 work RAM 100000-10FFFF. Generator68K keeps it in bus byte order (READ_BYTE_ROM = plain byte) */
static int cheat_mem(emu_mem_t *o, int max)
{
    if (!neogeo_fast_ram || max < 1) return 0;
    o[0] = (emu_mem_t){ neogeo_fast_ram, 0x100000, 0x10000, EMU_MEM_BE, -1 };
    return 1;
}

static const uint16_t *frame(uint16_t *px, int stride, uint32_t b)
{
    Uint8 *j = joy_state[0];
    j[GN_UP] = !!(b & PAPP_BTN_UP);
    j[GN_DOWN] = !!(b & PAPP_BTN_DOWN);
    j[GN_LEFT] = !!(b & PAPP_BTN_LEFT);
    j[GN_RIGHT] = !!(b & PAPP_BTN_RIGHT);
    j[GN_A] = !!(b & PAPP_BTN_A);
    j[GN_B] = !!(b & PAPP_BTN_B);
    j[GN_C] = !!(b & PAPP_BTN_X);
    j[GN_D] = !!(b & PAPP_BTN_Y);
    j[GN_START] = !!(b & PAPP_BTN_START);
    j[GN_SELECT_COIN] = !!(b & PAPP_BTN_SELECT);

    neo_frame();
    YM2610Update_stream(RATE_SPF);
    shell_audio((const short *)play_buffer, RATE_SPF);

    if (!px) return NULL;
#ifdef NEO_CPU_COPY
    for (int y = 0; y < VIS_H; y++) memcpy(px + y * stride, s_fb + (VIS_Y + y) * FB_W + VIS_X, VIS_W * 2);
#else
    papp_blit_t bl = { .pixels = s_fb + VIS_Y * FB_W + VIS_X, .w = VIS_W, .h = VIS_H, .stride = FB_W,
                       .format = PAPP_BLIT_RGB565, .alpha = 255 };
    if (papp_disp_blit(shell_surface(), &bl) != 0)       /* no PPA (older launcher): CPU rows */
        for (int y = 0; y < VIS_H; y++) memcpy(px + y * stride, s_fb + (VIS_Y + y) * FB_W + VIS_X, VIS_W * 2);
#endif
    return px;
}

static void mkdirs(const char *path)                   /* each level of an absolute path */
{
    char p[300];
    snprintf(p, sizeof p, "%s", path);
    for (char *s = p + 1; *s; s++) if (*s == '/') { *s = 0; mkdir(p, 0777); *s = '/'; }
    mkdir(p, 0777);
}

int main(int argc, char **argv)
{
    static const emu_system_t sys[] = { { "Neo Geo", "NEOGEO", ".zip", "neogeo.zip,gngeo_data.zip" } };
    char rom[256];
    if (shell_pick(argc, argv, "Neo Geo", sys, 1, ".zip", rom, sizeof rom) < 0) return 0;

    struct stat st;
    if (stat(DIR "/neogeo.zip", &st)) return shell_message("Neo Geo needs its BIOS: /sd/ROMS/NEOGEO/neogeo.zip.");
    if (stat(DIR "/gngeo_data.zip", &st))
        return shell_message("Neo Geo needs the emulator's data: /sd/ROMS/NEOGEO/gngeo_data.zip.");

    const char *base = strrchr(rom, '/') ? strrchr(rom, '/') + 1 : rom;
    snprintf(s_game, sizeof s_game, "%s", base);
    char *dot = strrchr(s_game, '.');
    if (dot) *dot = 0;
    shell_saves("NEOGEO", rom);
    shell_path(s_nv_path, sizeof s_nv_path, ".nv");
    char cache[300];
    snprintf(cache, sizeof cache, SAVES "/cache/%s", s_game);
    mkdirs(cache);

    memset(&conf, 0, sizeof conf);
    conf.game = s_game;
    conf.x_start = VIS_X;
    conf.y_start = VIS_Y;
    conf.res_x = VIS_W;
    conf.res_y = VIS_H;
    conf.sample_rate = RATE_SPF * 60;
    conf.sound = 1;
    conf.system = SYS_ARCADE;
    conf.country = CTY_USA;
    conf.raster = raster_game(s_game);
    if (screen_init()) return shell_message("Out of memory.");

    papp_surface_cfg_t lc = { .width = 320, .height = 240, .format = PAPP_PIXFMT_RGB565, .scale = PAPP_SCALE_FIT_ASPECT, .buffers = 1 };
    s_load = papp_disp_surface_create(&lc);
    snprintf(s_pbar_msg, sizeof s_pbar_msg, "Loading");
    load_draw(0);
    snprintf(cf_get_item_by_name("rompath")->data.dt_str.str, CF_MAXSTRLEN, "%s", DIR);
    int ok = init_game(s_game) == GN_TRUE;
    if (s_load) { papp_disp_surface_destroy(s_load); s_load = NULL; }
    rmdir(cache);                                         /* stays only when the game streams from it */
    if (!ok) return shell_message("Can't load this game (see the log).");

    s_nv = papp_alloc(sizeof memory.sram, PAPP_MEM_ANY, 4);
    s_card = papp_alloc(sizeof memory.memcard, PAPP_MEM_ANY, 4);
    if (s_nv) memcpy(s_nv, memory.sram, sizeof memory.sram);
    if (s_card) memcpy(s_card, memory.memcard, sizeof memory.memcard);
    papp_log("Neo Geo: %s, P %u KB, tiles %u KB, ADPCM-A %u KB, M %u KB%s\n", s_game,
             (unsigned)(memory.rom.cpu_m68k.size / 1024), (unsigned)(memory.rom.tiles.size / 1024),
             (unsigned)(memory.rom.adpcma.size / 1024), (unsigned)(memory.rom.cpu_z80.size / 1024),
             conf.raster ? ", raster" : "");

    static emu_shell_t app = { .cheat_mem = cheat_mem, .name = "Neo Geo", .width = VIS_W, .height = VIS_H, .sharp = "sharp 2x",
        .audio_channels = 2, .audio_rate = RATE_SPF * 60,
        .menu_buttons = PAPP_BTN_L2 | PAPP_BTN_R2 | PAPP_BTN_L3 | PAPP_BTN_R3,
        .frame = frame, .reset = reset, .save = save, .state_save = state_save, .state_load = state_load };
    return shell_run(&app);
}
