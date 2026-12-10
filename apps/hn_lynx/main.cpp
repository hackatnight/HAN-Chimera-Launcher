/*
 * Atari Lynx for the P4: the Handy core (shared/cores/handy) on the shared emulator frame (shared/frontend).
 * ROMs: /sd/ROMS/LYNX/ (.lnx). Boot ROM: /sd/ROMS/LYNX/lynxboot.img or lynxboot.bin (512 B); without it the
 * core's built-in boot code (HLE) runs. EEPROM saves: /sd/SAVES/LYNX/<rom>.sav; states .sta.
 * Differences from the launcher's lynx app (apps/lynx/core/handy_run.cpp), all here or marked "P4" in the core:
 *   - each line goes straight into the surface as RGB565 (no raw frame copy, no video task, no 4096-entry table)
 *   - sideways games can be shown upright (Display > Turn: left/right, surface 102x160); the default comes from the
 *     .lnx header, which most dumps leave at 0
 *   - EEPROM written crash-safe to /sd/SAVES/LYNX (temp file + rename), only when it changed
 *   - the frame loop, CPU, Mikie and Susie run from FAST memory
 * Buttons: A, B; Start = Pause; Select or L1 = Option 1; R1 = Option 2.
 * Args: [rom path]. No args = ROM browser.
 */
extern "C" {
#include "emu_shell.h"
}
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "system.h"

PAPP_MANIFEST(.id = "hn.lynx", .name = "Lynx", .version = PAPP_APP_VERSION, .main_stack = 65536);

#define EEPROM_MAX 2048

static CSystem *s_lynx;
static char s_sav[300];
static uint8_t s_eeprom_copy[EEPROM_MAX];
static int s_eeprom_n;
static uint8_t s_dummy[4];                 /* the core wants a non-NULL display pointer; lines go to lynx_line_dst */

/* ── the core's allocator (myadd.h): "fast" requests (64 KB RAM, boot ROM, EEPROM) go to internal SRAM ── */
void *my_special_alloc(unsigned char speed, unsigned char bytes, unsigned long size)
{
    (void)bytes;
    void *p = NULL;
#ifndef LYNX_NO_FAST
    if (speed) p = papp_alloc(size, PAPP_MEM_FAST, 4);
#endif
    if (!p) p = papp_alloc(size, PAPP_MEM_ANY, 4);
    if (!p) { papp_log("lynx: out of memory (%lu B)\n", size); abort(); }
    return p;
}
void my_special_alloc_free(void *p) { papp_free(p); }

static UBYTE *display_done(ULONG) { gLynxFrameDone = true; return s_dummy; }

/* ── shell hooks ── */
static void save(int)
{
    if (!s_eeprom_n || !memcmp(s_lynx->mEEPROM->Data(), s_eeprom_copy, s_eeprom_n)) return;
    if (shell_write_safe(s_sav, s_lynx->mEEPROM->Data(), s_eeprom_n) == 0)
        memcpy(s_eeprom_copy, s_lynx->mEEPROM->Data(), s_eeprom_n);
}

static int state_save(const char *path) { return s_lynx->ContextSave(path) ? 0 : -1; }
static int state_load(const char *path) { return s_lynx->ContextLoad(path) ? 0 : -1; }

static void reset(void)
{
    s_lynx->Reset();                                 /* Reset() leaves the EEPROM as it is */
}

/* Cheats: the 64 KB of RAM (0000-FBFF is what games use; the top is hardware/ROM overlay) */
static int cheat_mem(emu_mem_t *o, int max)
{
    if (!s_lynx || !s_lynx->mRam || max < 1) return 0;
    o[0] = (emu_mem_t){ s_lynx->mRam->GetRamPointer(), 0x0000, 0xFC00, 0, -1 };
    return 1;
}

static const uint16_t *frame(uint16_t *px, int stride, uint32_t b)
{
    ULONG k = 0;
    if (b & PAPP_BTN_A)      k |= BUTTON_A;
    if (b & PAPP_BTN_B)      k |= BUTTON_B;
    if (b & PAPP_BTN_UP)     k |= BUTTON_UP;
    if (b & PAPP_BTN_DOWN)   k |= BUTTON_DOWN;
    if (b & PAPP_BTN_LEFT)   k |= BUTTON_LEFT;
    if (b & PAPP_BTN_RIGHT)  k |= BUTTON_RIGHT;
    if (b & PAPP_BTN_START)  k |= BUTTON_PAUSE;
    if (b & (PAPP_BTN_SELECT | PAPP_BTN_L1)) k |= BUTTON_OPT1;
    if (b & PAPP_BTN_R1)     k |= BUTTON_OPT2;
    s_lynx->SetButtonData(k);

    lynx_line_dst = px;
    lynx_line_stride = stride;
    s_lynx->RunFrame();
    lynx_line_dst = NULL;                            /* menus and states never draw into a stale surface */

    int n = (int)gAudioBufferPointer / 4;            /* 16-bit stereo */
    if (n > 0) shell_audio((const short *)gAudioBuffer, n);
    gAudioBufferPointer = 0;
    return px;
}

static emu_shell_t app;

static void set_rotation(int rot)
{
    lynx_line_rot = rot;
    app.width = rot ? 102 : 160;
    app.height = rot ? 160 : 102;
    app.sharp = rot ? "sharp 3x" : "sharp 4x";
    app.turn = rot;                     /* "left" draws Lynx right as screen down = clockwise (1), "right" = 2 */
}

static const char *display_item(int next)
{
    static const char *const names[] = { "Turn: off", "Turn: left", "Turn: right" };
    if (next) set_rotation((lynx_line_rot + 1) % 3);
    return names[lynx_line_rot];
}

static const char *title(void) { return s_lynx->mCart->CartGetName(); }

int main(int argc, char **argv)
{
    static const emu_system_t sys[] = { { "Atari Lynx", "LYNX", ".lnx" } };
    char rom[256];
    if (shell_pick(argc, argv, "Atari Lynx", sys, 1, ".lnx", rom, sizeof rom) < 0) return 0;

    const char *boot = "";
    static const char *const boots[] = { "/sd/ROMS/LYNX/lynxboot.img", "/sd/ROMS/LYNX/lynxboot.bin" };
    for (unsigned i = 0; i < 2 && !*boot; i++) {
        FILE *f = fopen(boots[i], "rb");
        if (f) { fclose(f); boot = boots[i]; }
    }

    s_lynx = new CSystem(rom, boot, true);
    if (!s_lynx || s_lynx->mFileType != HANDY_FILETYPE_LNX)
        return shell_message("Can't load this Lynx ROM.");

    shell_saves("LYNX", rom);
    shell_path(s_sav, sizeof s_sav, ".sav");
    s_eeprom_n = s_lynx->mEEPROM->Available() ? s_lynx->mEEPROM->Size() : 0;
    if (s_eeprom_n > EEPROM_MAX) s_eeprom_n = EEPROM_MAX;
    if (s_eeprom_n) {
        long n = 0;
        uint8_t *old = shell_read_file(s_sav, &n);
        if (old) {
            if (n == s_eeprom_n) memcpy(s_lynx->mEEPROM->Data(), old, (size_t)n);
            papp_free(old);
        }
        memcpy(s_eeprom_copy, s_lynx->mEEPROM->Data(), s_eeprom_n);
    }

    const ULONG rot = s_lynx->CartGetRotate();
    set_rotation(rot == CART_ROTATE_LEFT ? 1 : rot == CART_ROTATE_RIGHT ? 2 : 0);
    gAudioEnabled = true;
    gAudioBufferPointer = 0;
    s_lynx->DisplaySetAttributes(MIKIE_NO_ROTATE, MIKIE_PIXEL_FORMAT_RAW, 0, display_done, 0);
    papp_log("Lynx: %s, %s boot ROM, rotation %d, EEPROM %d B\n", s_lynx->mCart->CartGetName(),
             *boot ? "real" : "built-in", lynx_line_rot, s_eeprom_n);

    app.name = "Lynx";
    app.audio_rate = HANDY_AUDIO_SAMPLE_FREQ;
    app.audio_channels = 2;
    app.frame = frame;
    app.cheat_mem = cheat_mem;
    app.title = title;
    app.display_item = display_item;
    app.reset = reset;
    app.save = save;
    app.state_save = state_save;
    app.state_load = state_load;
    return shell_run(&app);
}
