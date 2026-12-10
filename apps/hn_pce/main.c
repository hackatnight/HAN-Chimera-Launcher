/*
 * PC Engine / TurboGrafx-16 for the P4: HuExpress (shared/cores/huexpress) on the shared emulator frame.
 * ROMs: /sd/ROMS/PCE/ (.pce HuCards; a 512-byte header is skipped by the core).
 * Saves: /sd/SAVES/PCE/<rom>.sav = backup RAM (8 KB, written when it changes), <rom>.sta = states.
 * Differences from the launcher's pce app (apps/pce/core/huexpress_run.c):
 *   - exe_go() runs one frame and returns; the shell's sound queue paces it (no 60 Hz sleep, no tasks)
 *   - each chunk of lines the core renders (8-bit, its fixed 3-3-2 colours) is converted to RGB565 straight
 *     into the shell's surface right after it is drawn (two pixels per 32-bit store, 256-entry table in FAST):
 *     no 320x240 copies, no display task, no palette snapshot, one render buffer instead of two
 *   - the surface is as wide as the game's mode (256, 320, 336, 512...; the old app cut everything to 320)
 *   - the 6 PSG channels are made and mixed once per frame on this thread (22.05 kHz stereo)
 *   - drawing is skipped (at most 2 frames in a row) when less than SKIP_BELOW_MS of sound is queued
 *   - backup RAM is kept per game (the old app never wrote it)
 * Buttons as the launcher's app: A = I, B = II, Start = Run, Select. Menu: X or Y.
 * Args: [rom path]. No args = ROM browser.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "emu_shell.h"
#include "esp_heap_caps.h"
#include "pce.h"
#include "h6280.h"
#include "romdb.h"
#include "zipmgr.h"
#include "sys_gfx.h"
#include "gfx.h"
#include "sound.h"
#include "sys_inp.h"

PAPP_MANIFEST(.id = "hn.pce", .name = "PC Engine", .version = PAPP_APP_VERSION, .main_stack = 32768);

#define SURF_H        240
#define RATE          22050
#define FRAME_MHZ_X   59826          /* PCE frame rate x 1000: 7.15909 MHz / (455 x 263) */
#define SAMPLES_MAX   400            /* per frame */
#define SKIP_BELOW_MS 30
#define SKIP_MAX      2
#define PATH_N        256

/* ── globals the core expects from its front end ── */
uchar *XBuf, *osd_gfx_buffer;
bool skipNextFrame;
uint16_t *my_palette;                /* unused (the core's SetPalette writes through osd_gfx_set_color) */
char *sbuf[6];                       /* PSG channel buffers (the core's own are in sound.c's #if 0) */
uint32 sbuf_size;
uchar sound_driver, current_config;
char synchro;
int gamepad_driver;
static char s_initial_path[4];
char *initial_path = s_initial_path;
input_config config[16];             /* the SDL keyboard driver's tables (osd_keyboard.c, not built) */
extern char *cart_name, *short_cart_name, *short_iso_name, *rom_file_name, *config_basepath, *sav_path,
            *sav_basepath, *tmp_basepath, *video_path, *ISO_filename, *syscard_filename, *cdsystem_path, *log_filename;
extern uint32 *spr_init_pos;
extern uchar *SPM_raw, *SPM;
extern uchar pce_frame_end;
extern int ROM_size;
extern void exe_go_reset(void);
extern void WriteBuffer(char *buf, int ch, unsigned dwSize);

static emu_shell_t app;
static uint16_t *s_px;               /* this frame's surface (NULL = not drawn) */
static int s_stride, s_top, s_skip_y, s_rows_lo, s_rows_hi, s_w;
static PAPP_FAST_BSS uint16_t s_rgb[256];   /* the core's 8-bit colour (GGGRRRBB) -> RGB565 */
static int s_skips, s_acc;
static int16_t s_snd[SAMPLES_MAX * 2];
static PAPP_FAST_BSS char s_chan[6][SAMPLES_MAX * 2];
static uint8_t s_bram[0x2000];       /* backup RAM as last saved */

void *my_special_alloc(unsigned char speed, unsigned char bytes, unsigned long size)
{
    (void)bytes;
    void *p = heap_caps_malloc(size, speed ? MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT : MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!p) { papp_log("PC Engine: out of memory (%lu B)\n", size); abort(); }
    return p;
}

/* ── video ── */
static void make_rgb(void)
{
    for (int i = 0; i < 256; i++) {
        int g = i >> 5, r = (i >> 2) & 7, b = i & 3;
        s_rgb[i] = (uint16_t)((((r << 2) | (r >> 1)) << 11) | (((g << 3) | g) << 5) | ((b << 3) | (b << 1) | (b >> 1)));
    }
}

/* Rows y1..y2-1 (display lines) were just drawn into the core's buffer: convert them into the surface. */
PAPP_FAST void pce_rows_out(int y1, int y2)
{
    if (!s_px) return;
    int lo = y1 - s_skip_y, hi = y2 - s_skip_y;
    if (lo < 0) lo = 0;
    if (hi > SURF_H - s_top) hi = SURF_H - s_top;
    const int w = s_w >> 1;
    for (int y = lo; y < hi; y++) {
        const uint8_t *restrict src = osd_gfx_buffer + (y + s_skip_y) * XBUF_WIDTH;
        uint32_t *restrict dst = (uint32_t *)(s_px + (y + s_top) * s_stride);
        for (int x = 0; x < w; x++, src += 2) dst[x] = s_rgb[src[0]] | ((uint32_t)s_rgb[src[1]] << 16);
    }
    if (lo < hi) {
        if (lo + s_top < s_rows_lo) s_rows_lo = lo + s_top;
        if (hi + s_top > s_rows_hi) s_rows_hi = hi + s_top;
    }
}

void osd_gfx_set_color(uchar index, uchar r, uchar g, uchar b) { (void)index; (void)r; (void)g; (void)b; }
static int gfx_ok(void) { return 1; }
static void gfx_none(void) {}
osd_gfx_driver osd_gfx_driver_list[1] = { { gfx_ok, gfx_ok, gfx_none, gfx_none } };
void osd_gfx_set_message(char *message) { papp_log("PC Engine: %s\n", message ? message : ""); }
uint16 osd_gfx_savepict(void) { return 0; }
void update_display_task(int width) { (void)width; }

/* ── the rest of the OSD layer: unused ── */
int  osd_snd_init_sound(void) { return 1; }
void osd_snd_trash_sound(void) {}
void osd_snd_set_volume(uchar v) { (void)v; }
int  osd_init_machine(void) { return 0; }
void osd_shut_machine(void) {}
int  osd_init_input(void) { return 0; }
void osd_shutdown_input(void) {}
int  osd_init_netplay(void) { return 0; }
void osd_shutdown_netplay(void) {}
char osd_keypressed(void) { return 0; }
int  osd_keyboard(void) { return 0; }
uint16 osd_readkey(void) { return 0; }
uint32 zipmgr_probe_file(char *z, char *f) { (void)z; (void)f; return ZIP_ERROR; }
uint32 zipmgr_extract_to_disk(char *z, char *d) { (void)z; (void)d; return 0; }
char *zipmgr_extract_to_memory(char *z, char *c, size_t *n) { (void)z; (void)c; (void)n; return NULL; }
bool QuickLoadState(FILE *f) { (void)f; return false; }
bool QuickSaveState(FILE *f) { (void)f; return false; }
void QuickSaveSetBuffer(void *data) { (void)data; }

/* ── sound: the 6 PSG channels for one frame, mixed with the master volume ── */
static void make_sound(void)
{
    s_acc += RATE * 1000;
    int n = s_acc / FRAME_MHZ_X;
    s_acc -= n * FRAME_MHZ_X;
    if (n > SAMPLES_MAX) n = SAMPLES_MAX;
    for (int c = 0; c < 6; c++) WriteBuffer(s_chan[c], c, (unsigned)n * 2);
    const int lvol = ((io.psg_volume >> 4) * 78) >> 6, rvol = ((io.psg_volume & 15) * 78) >> 6;   /* x 1.22 */
    for (int i = 0; i < n * 2; i += 2) {
        int l = 0, r = 0;
        for (int c = 0; c < 6; c++) { l += (signed char)s_chan[c][i]; r += (signed char)s_chan[c][i + 1]; }
        l *= lvol;
        r *= rvol;
        s_snd[i] = (int16_t)(l > 32767 ? 32767 : l < -32768 ? -32768 : l);
        s_snd[i + 1] = (int16_t)(r > 32767 ? 32767 : r < -32768 ? -32768 : r);
    }
    shell_audio(s_snd, n);
}

/* ── frame ── */
static uint8_t pad(uint32_t b)
{
    return (b & PAPP_BTN_A ? 0x01 : 0) | (b & PAPP_BTN_B ? 0x02 : 0) | (b & PAPP_BTN_SELECT ? 0x04 : 0) |
           (b & PAPP_BTN_START ? 0x08 : 0) | (b & PAPP_BTN_UP ? 0x10 : 0) | (b & PAPP_BTN_RIGHT ? 0x20 : 0) |
           (b & PAPP_BTN_DOWN ? 0x40 : 0) | (b & PAPP_BTN_LEFT ? 0x80 : 0);
}

static int mode_width(void)
{
    int w = io.screen_w & ~1;
    return w < 64 ? 256 : w > 512 ? 512 : w;
}

/* Cheats: the 8 KB work RAM at its physical address (bank F8 = 1F0000-1F1FFF) */
static int cheat_mem(emu_mem_t *o, int max)
{
    if (!RAM || max < 1) return 0;
    o[0] = (emu_mem_t){ RAM, 0x1F0000, 0x2000, 0, -1 };
    return 1;
}

static const uint16_t *run_frame(uint16_t *px, int stride, uint32_t b)
{
    io.JOY[0] = pad(b);
    int q = shell_audio_queued_ms();
    bool draw = px && stride >= app.width && (q < 0 || q >= SKIP_BELOW_MS || s_skips >= SKIP_MAX);
    s_skips = draw ? 0 : s_skips + 1;
    s_px = draw ? px : NULL;
    s_stride = stride;
    s_w = app.width;
    const int h = io.screen_h > 0 ? io.screen_h : 224;
    s_top = h < SURF_H ? (SURF_H - h) / 2 : 0;
    s_skip_y = h > SURF_H ? (h - SURF_H) / 2 : 0;
    s_rows_lo = SURF_H;
    s_rows_hi = 0;
    skipNextFrame = !draw;

    exe_go();
    make_sound();

    if (mode_width() != app.width) {         /* the game changed its mode: the shell remakes the surface */
        app.width = mode_width();
        papp_log("PC Engine: %dx%d\n", app.width, h);
        return NULL;
    }
    if (!draw) return NULL;
    /* black outside what the core drew this frame */
    if (s_rows_lo > s_rows_hi) s_rows_lo = s_rows_hi = 0;
    for (int y = 0; y < s_rows_lo; y++) memset(px + y * stride, 0, (size_t)app.width * 2);
    for (int y = s_rows_hi; y < SURF_H; y++) memset(px + y * stride, 0, (size_t)app.width * 2);
    return px;
}

static void reset(void)
{
    ResetPCE();
    UCount = 0;
    gfx_need_video_mode_change = 1;
    pce_resume_cr_protect = 0;
    exe_go_reset();
}

/* ── backup RAM: /sd/SAVES/PCE/<rom>.sav when it changed ── */
static void save(int force)
{
    (void)force;
    if (!memcmp(s_bram, WRAM, sizeof s_bram)) return;   /* nothing new (also when forced: no empty files) */
    char path[300];
    shell_path(path, sizeof path, ".sav");
    if (shell_write_safe(path, WRAM, sizeof s_bram) == 0) memcpy(s_bram, WRAM, sizeof s_bram);
}

static void load_bram(void)
{
    char path[300];
    shell_path(path, sizeof path, ".sav");
    FILE *f = fopen(path, "rb");
    if (f) {
        if (fread(WRAM, 1, sizeof s_bram, f) != sizeof s_bram) papp_log("PC Engine: short %s\n", path);
        fclose(f);
    }
    memcpy(s_bram, WRAM, sizeof s_bram);
}

/* ── states: the launcher's pce app format ("PCES" v4), so its states load ── */
#define PCE_STATE_MAGIC 0x50434553
#define PCE_STATE_VER   4

static bool io_state(FILE *f, bool w, void *p, size_t n)
{
    return (w ? fwrite(p, 1, n, f) : fread(p, 1, n, f)) == n;
}

static bool state_body(FILE *f, bool w)
{
    bool ok = true;
#define S(p, n) (ok = ok && io_state(f, w, (p), (n)))
    uint16_t pc16 = (uint16_t)reg_pc;
    uchar r[5] = { reg_a, reg_x, reg_y, reg_p, reg_s };
    S(&pc16, 2);
    S(r, 5);
    if (!w) { reg_pc = pc16; reg_a = r[0]; reg_x = r[1]; reg_y = r[2]; reg_p = r[3]; reg_s = r[4]; }
    S(&hard_pce->s_cyclecount, 4);
    S(&hard_pce->s_cyclecountold, 4);
    S(&cycles_, 4);
    S(&hard_pce->s_scanline, 4);
    S(hard_pce->mmr, 8);
    S(hard_pce->RAM, 0x8000);
    S(hard_pce->WRAM, 0x2000);
    S(hard_pce->VRAM, VRAMSIZE);
    S(hard_pce->SPRAM, 64 * 4 * sizeof(uint16));
    S(hard_pce->Pal, 512);
    S(hard_pce->vchange, VRAMSIZE / 32);
    S(hard_pce->vchanges, VRAMSIZE / 128);
    S(hard_pce->s_io.VCE, 0x200 * sizeof(pair));
    S(&hard_pce->s_io.vce_reg, sizeof(pair));
    S(&hard_pce->s_io.vce_ratch, 1);
    S(hard_pce->s_io.VDC, 32 * sizeof(pair));
    pair *vdc[] = { &IO_VDC_00_MAWR, &IO_VDC_01_MARR, &IO_VDC_02_VWR, &IO_VDC_03_vdc3, &IO_VDC_04_vdc4, &IO_VDC_05_CR,
                    &IO_VDC_06_RCR, &IO_VDC_07_BXR, &IO_VDC_08_BYR, &IO_VDC_09_MWR, &IO_VDC_0A_HSR, &IO_VDC_0B_HDR,
                    &IO_VDC_0C_VPR, &IO_VDC_0D_VDW, &IO_VDC_0E_VCR, &IO_VDC_0F_DCR, &IO_VDC_10_SOUR, &IO_VDC_11_DISTR,
                    &IO_VDC_12_LENR, &IO_VDC_13_SATB, &IO_VDC_14 };
    for (unsigned i = 0; i < sizeof vdc / sizeof vdc[0]; i++) S(vdc[i], sizeof(pair));
    S(&hard_pce->s_io.vdc_inc, 2);
    S(&hard_pce->s_io.vdc_raster_count, 2);
    S(&hard_pce->s_io.vdc_reg, 1);
    S(&hard_pce->s_io.vdc_status, 1);
    S(&hard_pce->s_io.vdc_ratch, 1);
    S(&hard_pce->s_io.vdc_satb, 1);
    S(&hard_pce->s_io.vdc_pendvsync, 1);
    S(&hard_pce->s_io.bg_h, 4);
    S(&hard_pce->s_io.bg_w, 4);
    S(&hard_pce->s_io.screen_w, 4);
    S(&hard_pce->s_io.screen_h, 4);
    S(&hard_pce->s_io.scroll_y, 4);
    S(&hard_pce->s_io.minline, 4);
    S(&hard_pce->s_io.maxline, 4);
    S(&hard_pce->s_io.vdc_min_display, 2);
    S(&hard_pce->s_io.vdc_max_display, 2);
    S(hard_pce->s_io.JOY, 16);
    S(&hard_pce->s_io.joy_select, 1);
    S(&hard_pce->s_io.joy_counter, 1);
    S(hard_pce->s_io.PSG, sizeof(hard_pce->s_io.PSG));
    S(hard_pce->s_io.wave, sizeof(hard_pce->s_io.wave));
    S(&hard_pce->s_io.psg_ch, 1);
    S(&hard_pce->s_io.psg_volume, 1);
    S(&hard_pce->s_io.psg_lfo_freq, 1);
    S(&hard_pce->s_io.psg_lfo_ctrl, 1);
    for (int i = 0; i < 6; i++) S(hard_pce->s_io.psg_da_data[i], PSG_DIRECT_ACCESS_BUFSIZE);
    S(hard_pce->s_io.psg_da_index, sizeof(hard_pce->s_io.psg_da_index));
    S(hard_pce->s_io.psg_da_count, sizeof(hard_pce->s_io.psg_da_count));
    S(&hard_pce->s_io.timer_reload, 1);
    S(&hard_pce->s_io.timer_start, 1);
    S(&hard_pce->s_io.timer_counter, 1);
    S(&hard_pce->s_io.irq_mask, 1);
    S(&hard_pce->s_io.irq_status, 1);
    S(&hard_pce->s_io.io_buffer, 1);
    S(saved_gfx_context, sizeof(gfx_context) * MAX_GFX_CONTEXT_SLOT_NUMBER);
    S(&gfx_need_redraw, sizeof(gfx_need_redraw));
#undef S
    return ok;
}

/* States are saved between frames (in VBLANK, where games may have blanked the VDC): the control register
 * captured at the start of the picture is what gets stored, as the launcher's app did. */
static int state_save(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    uint32_t hdr[2] = { PCE_STATE_MAGIC, PCE_STATE_VER };
    pair cr = IO_VDC_05_CR, vdc5 = hard_pce->s_io.VDC[5];
    uint16 ctx_cr = saved_gfx_context[0].cr;
    if (pce_display_cr) IO_VDC_05_CR.W = saved_gfx_context[0].cr = pce_display_cr;
    hard_pce->s_io.VDC[5].W = saved_gfx_context[0].cr;
    bool ok = fwrite(hdr, sizeof hdr, 1, f) == 1 && state_body(f, true) &&
              (!pce_sf2 || fwrite(&pce_sf2_sel, 1, 1, f) == 1);   /* SF2 mapper bank: optional tail */
    IO_VDC_05_CR = cr;
    hard_pce->s_io.VDC[5] = vdc5;
    saved_gfx_context[0].cr = ctx_cr;
    ok = fclose(f) == 0 && ok;
    return ok ? 0 : -1;
}

static int state_load(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    uint32_t hdr[2];
    bool ok = fread(hdr, sizeof hdr, 1, f) == 1 && hdr[0] == PCE_STATE_MAGIC && hdr[1] == PCE_STATE_VER &&
              state_body(f, false);
    uchar sf2 = 0;                                       /* optional tail (not in the old app's states) */
    if (ok && pce_sf2 && fread(&sf2, 1, 1, f) == 1) pce_sf2_bank(sf2 & 3);
    fclose(f);
    if (!ok) { papp_log("PC Engine: bad state %s\n", path); return -1; }
    for (int i = 0; i < 8; i++) bank_set(i, hard_pce->mmr[i]);
    IO_VDC_active_set(io.vdc_reg);
    static const uchar bgw[] = { 32, 64, 128, 128 }, inc[] = { 1, 32, 64, 128 };
    io.bg_h = (IO_VDC_09_MWR.B.l & 0x40) ? 64 : 32;
    io.bg_w = bgw[(IO_VDC_09_MWR.B.l >> 4) & 3];
    io.vdc_inc = inc[(IO_VDC_05_CR.B.h >> 3) & 3];
    io.screen_w = (IO_VDC_0B_HDR.B.l + 1) * 8;
    IO_VDC_05_CR.W = saved_gfx_context[0].cr;
    gfx_need_video_mode_change = 1;
    memset(hard_pce->vchange, 1, VRAMSIZE / 32);        /* rebuild the decoded tile caches */
    memset(hard_pce->vchanges, 1, VRAMSIZE / 128);
    pce_resume_cr_value = saved_gfx_context[0].cr;      /* games may blank the VDC in their first VBLANKs */
    pce_resume_cr_protect = 120;
    return 0;
}

/* The launcher's pce app kept its state as /sd/SAVES/pce/<rom file>.sav: moved to PCE/<rom>.sta once. */
static void migrate_old_state(const char *rom)
{
    char old[300], sta[300];
    const char *base = strrchr(rom, '/');
    snprintf(old, sizeof old, "/sd/SAVES/pce/%s.sav", base ? base + 1 : rom);
    shell_path(sta, sizeof sta, ".sta");
    FILE *f = fopen(sta, "rb");
    if (f) { fclose(f); return; }
    if (rename(old, sta) == 0) papp_log("PC Engine: old state moved to %s\n", sta);
}

static bool init_core(const char *rom)
{
    char **paths[] = { &cart_name, &short_cart_name, &short_iso_name, &rom_file_name, &config_basepath, &sav_path,
                       &sav_basepath, &tmp_basepath, &video_path, &ISO_filename, &syscard_filename, &cdsystem_path,
                       &log_filename };
    for (unsigned i = 0; i < sizeof paths / sizeof paths[0]; i++)
        if (!(*paths[i] = calloc(1, PATH_N))) return false;
    strcpy(config_basepath, "/sd/SAVES/PCE");
    strcpy(sav_basepath, "/sd/SAVES");
    strcpy(sav_path, "PCE");

    spr_init_pos = calloc(1024, sizeof(uint32));
    SPM_raw = calloc(1, XBUF_WIDTH * XBUF_HEIGHT);
    XBuf = calloc(1, XBUF_WIDTH * XBUF_HEIGHT);           /* one render buffer: it is converted as it is drawn */
    if (!spr_init_pos || !SPM_raw || !XBuf) return false;
    SPM = SPM_raw + XBUF_WIDTH * 64 + 32;
    osd_gfx_buffer = XBuf + 32 + 64 * XBUF_WIDTH;

    host.sound.stereo = 1;
    host.sound.signed_sound = 0;
    host.sound.freq = RATE;
    host.sound.sample_size = 1;
    for (int c = 0; c < 6; c++) sbuf[c] = s_chan[c];

    if (InitPCE((char *)rom)) return false;
    make_rgb();
    return ResetPCE() == 0;
}

int main(int argc, char **argv)
{
    static const emu_system_t sys[] = { { "PC Engine", "PCE", ".pce" } };
    char rom[256];
    if (shell_pick(argc, argv, "PC Engine", sys, 1, ".pce", rom, sizeof rom) < 0) return 0;
    shell_saves("PCE", rom);
    if (!init_core(rom)) return shell_message("Can't start this game.");
    load_bram();
    migrate_old_state(rom);
    papp_log("PC Engine: %u KB ROM, internal SRAM free after the core: %u KB\n", (unsigned)ROM_size * 8,
             (unsigned)(papp_mem_free_size(PAPP_MEM_FAST) / 1024));

    app.name = "PC Engine";
    app.width = mode_width();
    app.height = SURF_H;
    app.sharp = "sharp 2x";
    app.audio_rate = RATE;
    app.audio_channels = 2;
    app.frame = run_frame;
    app.cheat_mem = cheat_mem;
    app.reset = reset;
    app.save = save;
    app.state_save = state_save;
    app.state_load = state_load;
    return shell_run(&app);
}
