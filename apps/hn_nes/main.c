/*
 * NES for the P4: the H@N CYD nofrendo core (shared/cores/nofrendo) on the shared emulator frame (shared/frontend).
 * P4 differences, all here (plus NES_AUDIO_S16 in the glue): 16-bit audio, the ROM in PSRAM,
 * lines straight into a 256x224 surface the launcher scales (sharp 2x by default), crash-safe saves and states.
 * Args: [rom path]. No args = ROM browser in /sd/ROMS/NES.
 */
#include "emu_shell.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "nes_glue.h"

PAPP_MANIFEST(.id = "hn.nes", .name = "NES", .version = PAPP_APP_VERSION, .main_stack = 65536);

#define RATE    32000
#define ARENA   (2 * 1024 * 1024)

volatile int gb_lines_out, gb_lines_need;          /* the line handoff the glue shares with gnuboy on the CYD */
static char s_sram_path[300];
static int s_pal;
static uint32_t s_sram_sum;

void gb_audio_out(const uint8_t *s, int n) { (void)s; (void)n; }    /* 8-bit path: CYD only */
void nes_audio_out16(const short *s, int n) { shell_audio(s, n); }
void *gb_scratch(size_t *size)
{
    static void *arena;
    if (!arena) arena = papp_alloc(ARENA, PAPP_MEM_LARGE, 64);
    *size = arena ? ARENA : 0;
    return arena;
}
void gb_fatal(const char *file, int line, const char *fmt, ...)
{
    char msg[160];
    snprintf(msg, sizeof msg, "%s (%s:%d)", fmt, file, line);
    shell_message(msg);
    papp_exit(1);
}

static void save(int force)
{
    (void)force;                                     /* the checksum says whether it changed */
    if (nes_sram_size() <= 0) return;
    uint32_t sum = nes_sram_sum();
    if (sum != s_sram_sum && shell_write_safe(s_sram_path, nes_sram_ptr(), (size_t)nes_sram_size()) == 0) s_sram_sum = sum;
}

/* Each drawn line, converted to RGB565 straight into the surface while it's still in cache. */
static uint16_t *s_px;
static int s_stride;
static void line_hook(int y, const uint8_t *src)
{
    uint16_t *restrict dst = s_px + y * s_stride;
    const uint16_t *restrict pal = nes_pal565;
    for (int x = 0; x < NES_W; x++) dst[x] = pal[src[x]];
}

/* Cheats: work RAM 0000-07FF and PRG-RAM 6000-7FFF when the cart has it */
static int cheat_mem(emu_mem_t *o, int max)
{
    int n = 0;
    uint8_t *ram = nes_cheat_ram(), *prg = nes_cheat_prgram();
    if (!ram || max < 2) return 0;
    o[n++] = (emu_mem_t){ ram, 0x0000, 0x800, 0, -1 };
    if (prg) o[n++] = (emu_mem_t){ prg, 0x6000, 0x2000, 0, -1 };
    return n;
}

static const uint16_t *frame(uint16_t *px, int stride, uint32_t buttons)
{
    nes_set_pad(shell_pad8(buttons));
    s_px = px;
    s_stride = stride;
    nes_begin_frame();
    nes_run_frame(px != NULL);
    return px;
}

static const char *palette_item(int next)
{
    static char line[40];
    if (next) { s_pal = (s_pal + 1) % NES_NUM_PALETTES; nes_build_palette(s_pal, nes_pal565); }
    snprintf(line, sizeof line, "Palette: %s", NES_PALETTE_NAMES[s_pal]);
    return line;
}

int main(int argc, char **argv)
{
    static const emu_system_t sys[] = { { "NES", "NES" } };
    char rom_path[256];
    if (shell_pick(argc, argv, "NES", sys, 1, ".nes", rom_path, sizeof rom_path) < 0) return 0;
    long n = 0;
    uint8_t *rom = shell_read_file(rom_path, &n);
    if (!rom) return shell_message("Can't read the ROM.");
    shell_saves("NES", rom_path);
    shell_path(s_sram_path, sizeof s_sram_path, ".sav");

    int rc = nes_start(rom, (size_t)n, RATE, 0);
    if (rc) {
        char msg[80];
        snprintf(msg, sizeof msg, rc <= -10 ? "This game's mapper isn't supported (%d)." : "Can't start this ROM (%d).", rc);
        return shell_message(msg);
    }
    nes_line_hook = line_hook;                           /* no ring: lines go straight to the surface */
    if (nes_sram_size() > 0) {
        long sn = 0;
        uint8_t *old = shell_read_file(s_sram_path, &sn);
        if (old) { memcpy(nes_sram_ptr(), old, (size_t)(sn < nes_sram_size() ? sn : nes_sram_size())); papp_free(old); }
        s_sram_sum = nes_sram_sum();
    }
    nes_build_palette(s_pal, nes_pal565);
    papp_log("NES: %s, mapper %d, %s, %d KB battery RAM\n", rom_path, nes_mapper(), nes_is_pal() ? "PAL" : "NTSC", nes_sram_size() / 1024);

    static const emu_shell_t app = {
        .cheat_mem = cheat_mem,
        .name = "NES", .width = NES_W, .height = NES_H, .sharp = "sharp 2x", .audio_rate = RATE, .audio_channels = 1,
        .frame = frame, .display_item = palette_item, .reset = nes_reset_game, .save = save,
        .state_save = nes_state_save, .state_load = nes_state_load,
    };
    int r = shell_run(&app);
    nes_stop();
    return r;
}
