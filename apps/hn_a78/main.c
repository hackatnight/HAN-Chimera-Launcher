/*
 * Atari 7800 for the P4: ProSystem (shared/cores/prosystem, libretro's prosystem-libretro with the launcher fork's
 * paged memory) on the shared emulator frame (shared/frontend).
 * ROMs: /sd/ROMS/A78/ (.a78 with header, .bin without). States: /sd/SAVES/A78/<rom>.sta (the launcher's a78 app
 * kept them as /sd/SAVES/a78/<rom file>.sav: moved once and still loaded). The 7800 has no battery saves.
 * Differences from the launcher's a78 app (apps/a78/core/prosystem_run.c), here or marked "P4" in the core:
 *   - libretro's core: POKEY at $0440/$0450/$0800, SOUPER carts, full states (sound chips, cart RAM);
 *     no abort() on a state of a cart with RAM
 *   - SuperGame carts of 256 / 512 KB (7800basic) map their last bank at $C000 (libretro took them as 144 KB carts)
 *   - MARIA writes each visible line as RGB565 straight into the surface (no 93 KB surface, no 2 x 77 KB display
 *     buffers, no frame copies, no video task); every frame is drawn (the old app drew every second one)
 *   - a bank switch moves page pointers (libretro copied 16 KB); the 64 KB address space in FAST when it fits
 *   - sound: TIA + POKEY at the core's own rate (2 samples per line, 31.4 kHz), 16-bit with a DC blocker
 *     (the old app resampled 8-bit to 32 kHz)
 * Buttons: d-pad, A / B = the two fire buttons, Start = Reset, Select = Select, L2 or R2 = Pause,
 * L1 / R1 = left / right difficulty (toggles A/B). Menu: X or Y.
 * Args: [rom path]. No args = ROM browser.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "emu_shell.h"
#include "esp_heap_caps.h"
#include "Bios.h"
#include "Cartridge.h"
#include "Database.h"
#include "Maria.h"
#include "Memory.h"
#include "Palette.h"
#include "Pokey.h"
#include "ProSystem.h"
#include "Region.h"
#include "Tia.h"

PAPP_MANIFEST(.id = "hn.a78", .name = "Atari 7800", .version = PAPP_APP_VERSION, .main_stack = 32768);

#define WIDTH        320
#define STATE_MAX    90000                      /* libretro's full state is 83,968 B at most */
#define OLD_STATE_N  32829                      /* the launcher's a78 app: CPU + RAM only (libretro's slow format) */

static uint8_t *s_rom;
static uint8_t s_keys[17];                      /* ProSystem's input: see riot_SetInput */
static bool s_ldiff_b = true, s_rdiff_b;        /* as both apps: left B (beginner), right A (Tower Toppler) */
static uint32_t s_last;
static int16_t s_snd[TIA_BUFFER_SIZE];
static int32_t s_dc_x, s_dc_y;                  /* DC blocker: the chips' output never goes below 0 */

/* ── shell hooks ── */
/* Cheats: the 4 KB of RAM at 1800-27FF (memory_ram holds it at the same offsets) */
static int cheat_mem(emu_mem_t *o, int max)
{
    if (!memory_ram || max < 1) return 0;
    o[0] = (emu_mem_t){ memory_ram + 0x1800, 0x1800, 0x1000, 0, -1 };
    return 1;
}

static const uint16_t *frame(uint16_t *px, int stride, uint32_t b)
{
    uint32_t down = b & ~s_last;
    s_last = b;
    s_keys[0]  = (b & PAPP_BTN_RIGHT) != 0;
    s_keys[1]  = (b & PAPP_BTN_LEFT) != 0;
    s_keys[2]  = (b & PAPP_BTN_DOWN) != 0;
    s_keys[3]  = (b & PAPP_BTN_UP) != 0;
    s_keys[4]  = (b & PAPP_BTN_B) != 0;
    s_keys[5]  = (b & PAPP_BTN_A) != 0;
    s_keys[12] = (b & PAPP_BTN_START) != 0;               /* Reset */
    s_keys[13] = (b & PAPP_BTN_SELECT) != 0;
    s_keys[14] = (b & (PAPP_BTN_L2 | PAPP_BTN_R2)) != 0;  /* Pause */
    if (down & PAPP_BTN_L1) s_ldiff_b = !s_ldiff_b;
    if (down & PAPP_BTN_R1) s_rdiff_b = !s_rdiff_b;
    s_keys[15] = s_ldiff_b;
    s_keys[16] = s_rdiff_b;

    maria_out = px;
    maria_out_stride = stride;
    prosystem_ExecuteFrame(s_keys);
    maria_out = NULL;                                      /* menus and states never draw into a stale surface */

    /* one frame of sound: TIA (0..30) and POKEY (8..248) per sample, equal weight per channel */
    int n = (int)tia_size;
    bool pokey = cartridge_pokey_address != 0;
    for (int i = 0; i < n; i++) {
        int32_t x = tia_buffer[i] * 256 + (pokey ? pokey_buffer[i] * 64 : 0);
        s_dc_y = x - s_dc_x + ((s_dc_y * 255) >> 8);
        s_dc_x = x;
        int32_t y = s_dc_y;
        s_snd[i] = (int16_t)(y > 32767 ? 32767 : y < -32768 ? -32768 : y);
    }
    shell_audio(s_snd, n);
    return px;
}

static int state_save(const char *path)
{
    char *buf = (char *)malloc(STATE_MAX);
    if (!buf) return -1;
    memset(buf, 0, STATE_MAX);
    uint32_t n = prosystem_Save(buf, true);
    int r = -1;
    FILE *f = n && n <= STATE_MAX ? fopen(path, "wb") : NULL;
    if (f) {
        r = fwrite(buf, 1, n, f) == n ? 0 : -1;
        if (fclose(f) != 0) r = -1;
    }
    free(buf);
    return r;
}

static int state_load(const char *path)
{
    long n = 0;
    uint8_t *data = shell_read_file(path, &n);
    if (!data) return -1;
    int r = -1;
    char *buf = (char *)malloc(STATE_MAX);
    if (buf && n > 0 && n <= STATE_MAX) {
        memset(buf, 0, STATE_MAX);
        memcpy(buf, data, n);
        r = prosystem_Load(buf, n != OLD_STATE_N) ? 0 : -1;     /* the old app's states lack the sound chips */
    }
    free(buf);
    papp_free(data);
    if (r) papp_log("A7800: bad state %s\n", path);
    return r;
}

static void reset(void) { prosystem_Reset(); }

/* the launcher's a78 app: /sd/SAVES/a78/<rom file>.sav (FAT: same folder as A78) */
static void move_old_state(const char *rom, const char *sta)
{
    FILE *f = fopen(sta, "rb");
    if (f) { fclose(f); return; }
    const char *base = strrchr(rom, '/');
    char old[300];
    snprintf(old, sizeof old, "/sd/SAVES/A78/%s.sav", base ? base + 1 : rom);
    if (rename(old, sta) == 0) papp_log("A7800: moved %s -> %s\n", old, sta);
}

static emu_shell_t app;

int main(int argc, char **argv)
{
    static const emu_system_t sys[] = { { "Atari 7800", "A78", ".a78,.bin" } };
    char rom[256];
    if (shell_pick(argc, argv, "Atari 7800", sys, 1, ".a78,.bin", rom, sizeof rom) < 0) return 0;

    long size = 0;
    s_rom = shell_read_file(rom, &size);                   /* kept: the cartridge pages point into it */
    if (!s_rom || size <= 128) return shell_message("Can't read this ROM.");
    size_t fast_free = papp_mem_free_size(PAPP_MEM_FAST);
    if (!memory_Init()) return shell_message("Not enough memory.");
    bool ram_fast = fast_free - papp_mem_free_size(PAPP_MEM_FAST) >= MEMORY_SIZE;
    if (!cartridge_Load(true, s_rom, (uint32_t)size)) return shell_message("Can't load this Atari 7800 ROM.");
    database_Load(cartridge_digest);
    prosystem_Reset();
    if (cartridge_type == CARTRIDGE_TYPE_SOUPER && !memory_souper_ram) return shell_message("Not enough memory.");
    for (int i = 0; i < 256; i++) {
        uint32_t r = palette_data[i * 3], g = palette_data[i * 3 + 1], bl = palette_data[i * 3 + 2];
        maria_pal16[i] = (uint16_t)(((r << 8) & 0xF800) | ((g << 3) & 0x07E0) | (bl >> 3));
    }

    shell_saves("A78", rom);
    char sta[300];
    shell_path(sta, sizeof sta, ".sta");
    move_old_state(rom, sta);
    int height = maria_visibleArea.bottom - maria_visibleArea.top + 1;
    papp_log("A7800: %s, md5 %s, type %d, POKEY %#x, %s %dx%d, %d lines, %u Hz, RAM in %s\n", rom, cartridge_digest,
             cartridge_type, cartridge_pokey_address, cartridge_region ? "PAL" : "NTSC", WIDTH, height,
             prosystem_scanlines, (unsigned)(prosystem_frequency * prosystem_scanlines * 2),
             ram_fast ? "FAST" : "PSRAM");

    app.name = "Atari 7800";
    app.width = WIDTH;
    app.height = height;
    app.sharp = "sharp 2x";
    app.audio_rate = prosystem_frequency * prosystem_scanlines * 2;
    app.audio_channels = 1;
    app.frame = frame;
    app.cheat_mem = cheat_mem;
    app.reset = reset;
    app.state_save = state_save;
    app.state_load = state_load;
    return shell_run(&app);
}
