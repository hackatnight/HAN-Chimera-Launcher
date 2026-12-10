/*
 * Sega 8-bit + ColecoVision for the P4: the SMS Plus core (shared/cores/smsplus) on the shared emulator frame
 * (shared/frontend). One app, one core: Game Gear (/sd/ROMS/GG), Master System (/sd/ROMS/SMS), ColecoVision
 * (/sd/ROMS/COL, BIOS = /sd/ROMS/COL/BIOS.col).
 * Differences from the launcher's sms app (apps/sms/core/smsplus_run.c), all here and not in the core:
 *   - battery saves: cartridge RAM goes to /sd/SAVES/<GG|SMS>/<rom>.sav (the launcher kept none); states are .sta
 *   - stereo audio as the core makes it (the launcher swapped the channels and dropped the last sample)
 *   - audio is declared at samples-per-frame * fps, so the game runs at the panel's 60 Hz
 *   - each line goes straight into the surface with the palette of that moment
 * ColecoVision keypad: Start = 1, Select = 2, L2 = 3, R2 = 4, L1 = *, R1 = #; A/B = the two fire buttons.
 * One source, three apps (build.py): HN_SYS 0 = hn_gg, 1 = hn_sms, 2 = hn_col; each opens its own ROM folder.
 * Args: [rom path] (any of the three systems, by extension). No args = this app's ROM browser.
 */
#include "emu_shell.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "shared.h"

#ifndef HN_SYS
#define HN_SYS 1
#endif
#if HN_SYS == 0
PAPP_MANIFEST(.id = "hn.gg", .name = "Game Gear", .version = PAPP_APP_VERSION, .main_stack = 65536);
#elif HN_SYS == 2
PAPP_MANIFEST(.id = "hn.col", .name = "ColecoVision", .version = PAPP_APP_VERSION, .main_stack = 65536);
#else
PAPP_MANIFEST(.id = "hn.sms", .name = "Master System", .version = PAPP_APP_VERSION, .main_stack = 65536);
#endif

#define RATE      32000
#define SRAM_SIZE 0x8000

enum { SYS_GG, SYS_SMS, SYS_COL };

uint8 *ESP32_PSRAM;                       /* the core's ColecoVision BIOS pointer (load_rom only) */

static uint8_t *s_rom, *s_bitmap, *s_sram_copy, *s_bios;   /* ROM; the core's 8-bit picture (unused); last saved cart RAM; COL BIOS */
static int s_sram_loaded, s_sys;
static char s_sav[300];
static int16_t *s_audio;
static int s_audio_n;

/* ── core callback: cart RAM. LOAD at every reset = the last saved copy; saving is the shell's save hook ── */
void system_manage_sram(uint8 *sram, int slot, int mode)
{
    (void)slot;
    if (mode == SRAM_LOAD && s_sram_loaded) memcpy(sram, s_sram_copy, SRAM_SIZE);
}

/* ── shell hooks ── */
static void save(int force)
{
    (void)force;
    if (s_sys == SYS_COL || !sms.save || !memcmp(cart.sram, s_sram_copy, SRAM_SIZE)) return;
    if (shell_write_safe(s_sav, cart.sram, SRAM_SIZE) == 0) { memcpy(s_sram_copy, cart.sram, SRAM_SIZE); s_sram_loaded = 1; }
}

static int state_save(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    system_save_state(f);
    return fclose(f) ? -1 : 0;
}

static int state_load(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    system_load_state(f);
    fclose(f);
    return 0;
}

static void reset(void) { system_reset(); }

/* Cheats: work RAM C000-DFFF (SMS/GG), 1 KB at 6000 (ColecoVision) */
static int cheat_mem(emu_mem_t *o, int max)
{
    if (max < 1) return 0;
    o[0] = s_sys == SYS_COL ? (emu_mem_t){ sms.wram, 0x6000, 0x400, 0, -1 } : (emu_mem_t){ sms.wram, 0xC000, 0x2000, 0, -1 };
    return 1;
}

static const uint16_t *frame(uint16_t *px, int stride, uint32_t b)
{
    int pad = 0, sys = 0;
    if (b & PAPP_BTN_UP)     pad |= INPUT_UP;
    if (b & PAPP_BTN_DOWN)   pad |= INPUT_DOWN;
    if (b & PAPP_BTN_LEFT)   pad |= INPUT_LEFT;
    if (b & PAPP_BTN_RIGHT)  pad |= INPUT_RIGHT;
    if (b & PAPP_BTN_A)      pad |= INPUT_BUTTON2;
    if (b & PAPP_BTN_B)      pad |= INPUT_BUTTON1;
    input.pad[0] = pad;

    if (s_sys == SYS_COL) {
        /* one keypad key at a time (the controller's matrix reads only one) */
        static const struct { uint32_t btn; uint8_t key; } keys[] = {
            { PAPP_BTN_START, 1 }, { PAPP_BTN_SELECT, 2 }, { PAPP_BTN_L2, 3 }, { PAPP_BTN_R2, 4 },
            { PAPP_BTN_L1, 10 }, { PAPP_BTN_R1, 11 } };
        coleco.keypad[0] = 0xff;
        coleco.keypad[1] = 0xff;
        for (unsigned i = 0; i < sizeof keys / sizeof keys[0]; i++)
            if (b & keys[i].btn) { coleco.keypad[0] = keys[i].key; break; }
        input.system = 0;
    } else {
        if (b & PAPP_BTN_START)  sys |= INPUT_START;
        if (b & PAPP_BTN_SELECT) sys |= INPUT_PAUSE;
        input.system = sys;
    }

    /* Game Gear: the 160x144 LCD is VDP lines 24..167, columns 48..207; SMS and ColecoVision: all 256x192 */
    sms_line_dst = px;
    sms_line_stride = stride;
    if (s_sys == SYS_GG) { sms_line_x = 48; sms_line_y = 24; sms_line_w = 160; sms_line_h = 144; }
    else                 { sms_line_x = 0;  sms_line_y = 0;  sms_line_w = 256; sms_line_h = 192; }
    system_frame(0);

    if (s_audio_n < snd.sample_count) {
        papp_free(s_audio);
        s_audio_n = snd.sample_count;
        s_audio = papp_alloc((size_t)s_audio_n * 4, PAPP_MEM_ANY, 4);
    }
    for (int i = 0; i < snd.sample_count; i++) { s_audio[2 * i] = snd.output[0][i]; s_audio[2 * i + 1] = snd.output[1][i]; }
    shell_audio(s_audio, snd.sample_count);
    return px;
}

int main(int argc, char **argv)
{
    static const emu_system_t sys[] = {
        [SYS_GG]  = { "Game Gear", "GG", ".gg" },
        [SYS_SMS] = { "Master System", "SMS", ".sms" },
        [SYS_COL] = { "ColecoVision", "COL", ".col", "BIOS.col" } };
    static const char *const dirs[] = { "GG", "SMS", "COL" };
    char rom_path[256];
    if (shell_pick(argc, argv, sys[HN_SYS].title, &sys[HN_SYS], 1, sys[HN_SYS].exts, rom_path, sizeof rom_path) < 0) return 0;
    s_sys = HN_SYS;
    if (argc > 1) {                                       /* a path from outside /sd/ROMS: go by the extension */
        const char *dot = strrchr(rom_path, '.');
        if (dot && !strcasecmp(dot, ".sms")) s_sys = SYS_SMS;
        else if (dot && !strcasecmp(dot, ".col")) s_sys = SYS_COL;
        else if (dot && !strcasecmp(dot, ".gg")) s_sys = SYS_GG;
    }

    if (s_sys == SYS_COL) {
        long bn = 0;
        s_bios = shell_read_file("/sd/ROMS/COL/BIOS.col", &bn);
        if (!s_bios || bn < 0x2000) return shell_message("ColecoVision needs its BIOS: /sd/ROMS/COL/BIOS.col (8 KB).");
    }

    long n = 0;
    uint8_t *file = shell_read_file(rom_path, &n);
    if (!file) return shell_message("Can't read the ROM.");
    size_t cap = (size_t)n < 0x8000 ? 0x8000 : (size_t)n;  /* the core maps 16 KB (SMS) / 32 KB (COL) at least */
    s_rom = papp_alloc(cap, PAPP_MEM_ANY, 64);
    s_bitmap = papp_alloc(256 * 192, PAPP_MEM_ANY, 64);
    s_sram_copy = papp_alloc(SRAM_SIZE, PAPP_MEM_ANY, 4);
    if (!s_rom || !s_bitmap || !s_sram_copy) return shell_message("Out of memory.");
    memset(s_rom, 0xFF, cap);
    memcpy(s_rom, file, (size_t)n);
    papp_free(file);

    shell_saves(dirs[s_sys], rom_path);
    shell_path(s_sav, sizeof s_sav, ".sav");
    if (s_sys != SYS_COL) {
        long sn = 0;
        uint8_t *old = shell_read_file(s_sav, &sn);
        if (old) {                                       /* exactly 32 KB: the launcher wrote states here as .sav */
            if (sn == SRAM_SIZE) { memcpy(s_sram_copy, old, SRAM_SIZE); s_sram_loaded = 1; }
            papp_free(old);
        }
    }

    set_option_defaults();
    option.sndrate = RATE;
    option.overscan = 0;
    option.extra_gg = 0;
    if (s_sys == SYS_COL) { coleco.rom = s_bios; option.console = 6; }
    load_rom_mem(s_rom, (size_t)n);
    sms.use_fm = 0;
    bitmap.width = 256;
    bitmap.height = 192;
    bitmap.pitch = 256;
    bitmap.data = s_bitmap;
    system_init2();
    system_reset();
    if (!s_sram_loaded) memcpy(s_sram_copy, cart.sram, SRAM_SIZE);   /* compare against power-on contents */
    papp_log("%s: %ld KB ROM, crc %08lx, console %02x, %d samples/frame at %d fps%s\n", sys[s_sys].title, n / 1024,
             (unsigned long)cart.crc, sms.console, snd.sample_count, snd.fps, s_sram_loaded ? ", battery save loaded" : "");

    static emu_shell_t app = { .sharp = "sharp 3x", .audio_channels = 2, .cheat_mem = cheat_mem,
        .frame = frame, .reset = reset, .save = save, .state_save = state_save, .state_load = state_load };
    app.name = sys[s_sys].title;
    if (s_sys == SYS_GG) { app.width = 160; app.height = 144; }
    else                 { app.width = 256; app.height = 192; app.sharp = "sharp 2x"; }
    app.audio_rate = (uint32_t)snd.sample_count * (uint32_t)snd.fps;
    return shell_run(&app);
}
