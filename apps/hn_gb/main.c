/*
 * GB / GBC for the P4: the H@N CYD gnuboy core (shared/cores/gnuboy) on the shared emulator frame (shared/frontend).
 * Differences from the CYD build, all here and not in the core:
 *   - the whole ROM sits in PSRAM (no flash paging: 4 MB games run without stalls)
 *   - every battery-RAM page stays resident; saves are written to a temp file, then renamed
 *   - lines go straight into a 160x144 surface the launcher scales (sharp 3x by default)
 *   - audio is declared at 32000 * 60 / 59.7275 Hz so a 59.73 Hz game locks to the 60 Hz panel
 * Args: [rom path]. No args = ROM browser in /sd/ROMS/GBC and /sd/ROMS/GB.
 */
#include "emu_shell.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "gb_glue.h"
#include "mem.h"
#include "regs.h"
#include "hw.h"

/* One source, two apps (build.py): HN_GBC 0 = hn_gb (/sd/ROMS/GB), 1 = hn_gbc (/sd/ROMS/GBC) */
#if HN_GBC
PAPP_MANIFEST(.id = "hn.gbc", .name = "Game Boy Color", .version = PAPP_APP_VERSION, .main_stack = 65536);
#else
PAPP_MANIFEST(.id = "hn.gb", .name = "Game Boy", .version = PAPP_APP_VERSION, .main_stack = 65536);
#endif

#define RATE      32000
#define LCD_HZ    59.7275
#define PAGE      4096

int rom_load(const unsigned char *data, int len);

static const int DMG_PALETTES[][4] = {
    { 0xd5f3ef, 0x7ab6a3, 0x3b6137, 0x161c04 },   /* GB green */
    { 0xffffff, 0xaaaaaa, 0x555555, 0x000000 },   /* Gray */
    { 0xc4cfa1, 0x8b956d, 0x4d533c, 0x1f1f1f },   /* Pocket */
    { 0xd0f8e0, 0x70c088, 0x566834, 0x201808 },   /* Warm */
    { 0xffffff, 0x63a5ff, 0x0000ff, 0x000000 },   /* Red (GBC "left+A") */
};
static const char *const PAL_NAMES[] = { "GB green", "Gray", "Pocket", "Warm", "Red" };
#define NUM_PAL 5

static uint8_t *s_rom, *s_save;          /* ROM image; mirror of the battery save file */
static long s_rom_n;
static int s_save_n, s_save_changed, s_pal;
static char s_save_path[300], s_rtc_path[300];

/* ── core callbacks ── */
void gb_audio_out(const uint8_t *s, int n) { (void)s; (void)n; }   /* 8-bit mono: CYD only */
void gb_audio_out16(const short *s, int n) { shell_audio(s, n); }
void gb_fatal(const char *file, int line, const char *fmt, ...)
{
    char msg[160];
    snprintf(msg, sizeof msg, "%s (%s:%d)", fmt, file, line);
    shell_message(msg);
    papp_exit(1);
}
int gb_rom_read(unsigned off, uint8_t *buf, int len)            /* only the CYD pages ROM; kept for the linker */
{
    if (!s_rom || off + (unsigned)len > (unsigned)s_rom_n) return -1;
    memcpy(buf, s_rom + off, (size_t)len);
    return 0;
}
int gb_swap_read(int page, uint8_t *buf)
{
    if (!s_save || (page + 1) * PAGE > s_save_n) return -1;
    memcpy(buf, s_save + page * PAGE, PAGE);
    return 0;
}
int gb_swap_write(int page, const uint8_t *buf)
{
    if (!s_save || (page + 1) * PAGE > s_save_n) return -1;
    if (memcmp(s_save + page * PAGE, buf, PAGE)) { memcpy(s_save + page * PAGE, buf, PAGE); s_save_changed = 1; }
    return 0;
}

/* ── shell hooks ── */
static void save(int force)
{
    if (!force && !gb_sram_dirty()) return;
    if (s_save && gb_sram_flush() == 0 && s_save_changed && shell_write_safe(s_save_path, s_save, (size_t)s_save_n) == 0) {
        s_save_changed = 0;
        gb_sram_clear_dirty();
    }
    if (gb_has_rtc()) shell_write_safe(s_rtc_path, gb_rtc_ptr(), (size_t)gb_rtc_size());
}

static const char *palette_item(int next)
{
    static char line[32];
    if (next && !gb_is_cgb()) { s_pal = (s_pal + 1) % NUM_PAL; lcd_set_dmg_palette(DMG_PALETTES[s_pal]); }
    snprintf(line, sizeof line, "Palette: %s", gb_is_cgb() ? "(GBC colors)" : PAL_NAMES[s_pal]);
    return line;
}

/* MBC7 carts (Kirby Tilt 'n' Tumble): the d-pad tilts (eased towards 0x60 = ~0.86 g, so a tap is
 * a small tilt), L1/R1 = a flick, added to the board's accelerometer where it has one (Tab5; axes not checked yet). */
extern int gb_tilt_x, gb_tilt_y;
static void tilt(uint8_t pad, uint32_t buttons)
{
    static int tx, ty, flick;
    static uint32_t old;
    int gx = (pad & 1) ? -0x60 : (pad & 2) ? 0x60 : 0;     /* R L U D order: bit0 R, bit1 L; right = lower X */
    int gy = (pad & 4) ? 0x60 : (pad & 8) ? -0x60 : 0;     /* bit2 U, bit3 D; down = lower Y */
    tx += gx > tx ? 8 : gx < tx ? -8 : 0;
    ty += gy > ty ? 8 : gy < ty ? -8 : 0;
    int ax = papp_input_analog(PAPP_ANALOG_ACCEL_X), ay = papp_input_analog(PAPP_ANALOG_ACCEL_Y);
    gb_tilt_x = tx + (ax >= 0 ? (ax - 32768) * 0x70 / 4096 : 0);
    gb_tilt_y = ty + (ay >= 0 ? (ay - 32768) * 0x70 / 4096 : 0);
    if ((buttons & ~old & (PAPP_BTN_L1 | PAPP_BTN_R1)) && !flick) flick = 6;   /* L1/R1 = flick up (Kirby jumps) */
    old = buttons;
    if (flick) { flick--; gb_tilt_y = flick > 3 ? 0x200 : -0x200; }
}

static const uint16_t *frame(uint16_t *px, int stride, uint32_t buttons)
{
    uint8_t pad = shell_pad8(buttons);
    gb_set_pad(pad);
    tilt(pad, buttons);
    gb_line_dst = px;                                    /* lines go straight into the surface */
    gb_line_stride = stride;
    gb_set_framebuffer(NULL, 1);
    gb_run_vblank();
    gb_run_visible();
    gb_frame_end();
    return px;
}

/* Cheats: work RAM C000 (bank 0), D000 (the bank switched in, then the GBC's other banks for codes that name
 * one) and high RAM. Cartridge RAM is paged from the card and left out. */
static int cheat_mem(emu_mem_t *o, int max)
{
    int n = 0;
    if (!ram.ibank[0] || max < 4) return 0;
    o[n++] = (emu_mem_t){ ram.ibank[0], 0xC000, 0x1000, 0, -1 };
    int cur = hw.cgb ? (R_SVBK & gb_svbk_mask) : 1;
    if (!cur) cur = 1;
    if (ram.ibank[cur]) o[n++] = (emu_mem_t){ ram.ibank[cur], 0xD000, 0x1000, 0, (int8_t)(hw.cgb ? cur : -1) };
    for (int b = 1; hw.cgb && b < 8 && n < max - 1; b++)
        if (b != cur && ram.ibank[b]) o[n++] = (emu_mem_t){ ram.ibank[b], 0xD000, 0x1000, 0, (int8_t)b };
    o[n++] = (emu_mem_t){ ram.hi + 0x80, 0xFF80, 0x7F, 0, -1 };
    return n;
}

static int gb_state_write(void *ctx, void *buf, int len)
{
    return fwrite(buf, 1, (size_t)len, (FILE *)ctx) == (size_t)len ? 0 : -1;
}

static int gb_state_read(void *ctx, void *buf, int len)
{
    return fread(buf, 1, (size_t)len, (FILE *)ctx) == (size_t)len ? 0 : -1;
}

static int state_save(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    int r = gb_state_save(gb_state_write, f);
    if (fclose(f) != 0) r = -1;
    return r;
}

static int state_load(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    int r = gb_state_load(gb_state_read, f);
    fclose(f);
    return r;
}

int main(int argc, char **argv)
{
    static const emu_system_t sys[] = { { HN_GBC ? "Game Boy Color" : "Game Boy", HN_GBC ? "GBC" : "GB" } };
    char rom_path[256];
    if (shell_pick(argc, argv, sys[0].title, sys, 1, ".gb,.gbc,.sgb", rom_path, sizeof rom_path) < 0) return 0;

    s_rom = shell_read_file(rom_path, &s_rom_n);
    if (!s_rom) return shell_message("Can't read the ROM.");

    /* saves: /sd/SAVES/<GB|GBC by file extension>/<rom name>.sav (.rtc for the clock) */
    const char *dot = strrchr(rom_path, '.');
    shell_saves(dot && !strcasecmp(dot, ".gbc") ? "GBC" : "GB", rom_path);
    shell_path(s_save_path, sizeof s_save_path, ".sav");
    shell_path(s_rtc_path, sizeof s_rtc_path, ".rtc");

    if (gb_glue_init(RATE)) return shell_message("Out of memory (audio).");
    gb_ring_alloc(1);                                    /* unused here (lines go straight to the surface), kept small */
    if (rom_load(s_rom, (int)s_rom_n)) return shell_message("Not a Game Boy ROM.");
    if (gb_alloc_wram()) return shell_message("Out of memory (WRAM).");

    int pages = gb_sram_pages();
    if (pages > 0) {
        s_save_n = pages * PAGE;
        s_save = papp_alloc((size_t)s_save_n, PAPP_MEM_ANY, 64);
        memset(s_save, 0xFF, (size_t)s_save_n);
        long n = 0;
        uint8_t *old = shell_read_file(s_save_path, &n);
        if (old) { memcpy(s_save, old, (size_t)(n < s_save_n ? n : s_save_n)); papp_free(old); }
        gb_sram_setup(pages, 1);                         /* every page resident: no swapping */
    }
    if (gb_has_rtc()) {
        long n = 0;
        uint8_t *rtc = shell_read_file(s_rtc_path, &n);
        if (rtc) { if (n == gb_rtc_size()) memcpy(gb_rtc_ptr(), rtc, (size_t)n); papp_free(rtc); }
    }
    gb_sram_clear_dirty();
    gb_reset();
    if (!gb_is_cgb()) lcd_set_dmg_palette(DMG_PALETTES[s_pal]);
    papp_log("%s: %s (%s, %ld KB ROM, %d save pages)\n", sys[0].title, gb_rom_title(), gb_is_cgb() ? "GBC" : "GB", s_rom_n / 1024, pages);

    static const emu_shell_t app = {
        .cheat_mem = cheat_mem,
        .name = HN_GBC ? "Game Boy Color" : "Game Boy", .width = 160, .height = 144, .sharp = "sharp 3x",
        .audio_rate = (uint32_t)(RATE * 60.0 / LCD_HZ + 0.5), .audio_channels = 2,
        .frame = frame, .title = gb_rom_title, .display_item = palette_item, .reset = gb_reset, .save = save,
        .state_save = state_save, .state_load = state_load,
    };
    return shell_run(&app);
}
