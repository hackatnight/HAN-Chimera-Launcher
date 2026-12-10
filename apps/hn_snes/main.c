/*
 * SNES for the P4: snes9x (shared/cores/snes9x, the launcher's 2005-era fork) on the shared emulator frame.
 * ROMs: /sd/ROMS/SNES/ (.smc, .sfc; a 512-byte copier header is stripped). Saves: /sd/SAVES/SNES/<rom>.sav
 * (battery SRAM), .sta (states). Chips: DSP-1/2, C4, OBC1, S-RTC, SA-1 and SuperFX (the last two from upstream
 * snes9x2005); not S-DD1, SPC7110, Seta, DSP-3/4.
 * Differences from the launcher's snes app (apps/snes/snes_run.c):
 *   - the core draws straight into the shell's surface (256x240; 224-line games centred): no frame buffers of its
 *     own, no video task, no queue, no "buffer busy" skips
 *   - sound: the DSP mixes exactly one emulated frame per frame (532-533 samples NTSC, 640 PAL, fractional
 *     part carried) and the shell's audio queue paces the game: no audio task, no time-stretch
 *   - drawing is skipped (at most 2 frames in a row) when less than SKIP_BELOW_MS of sound is queued
 *   - SRAM written crash-safe (temp file + rename), only when it changed, every 5 s and on exit
 * Buttons: A B X Y L R Start Select as labelled (L1/R1 = L/R). X and Y are game buttons, so the in-game menu
 * is L2, R2, L3 or R3 (sim keyboard: E or R).
 * Args: [rom path]. No args = ROM browser.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "emu_shell.h"
#include "snes9x.h"
#include "soundux.h"
#include "memmap.h"
#include "apu.h"
#include "display.h"
#include "cpuexec.h"
#include "gfx.h"
#include "ppu.h"
#include "save.h"

PAPP_MANIFEST(.id = "hn.snes", .name = "SNES", .version = PAPP_APP_VERSION, .main_stack = 65536);

#define RATE          32000
#define SURF_W        256
#define SURF_H        240                              /* 239-line games + one spare line */
#define ZBUF_W        512                              /* mode 5/6 draws 512 wide: the Z buffers take it */
#define SKIP_BELOW_MS 30
#define SKIP_MAX      2

/* globals the core expects from its front end */
bool overclock_cycles = false;
int one_c = 4, slow_one_c = 5, two_c = 6;
extern uint8_t *saved_ZBuffer, *saved_SubZBuffer;     /* gfx.c repairs GFX.ZBuffer from these */

static uint32_t s_joy;                                 /* SNES_*_MASK bits for this frame */
static uint8_t *s_sram_copy;
static int s_sram_n;
static char s_sav[300];
static int s_skips;
static uint32_t s_acc;                                 /* fractional sound samples carried, x fps*1000 */
static int16_t s_snd[2 * 700];

#ifdef SNES_FRAMEHASH
/* Regression check (SNES_HASH=1 build): FNV-1a of every drawn picture and of the sound, logged every 60 frames.
 * Run --turbo without input: two builds must print the same lines if the change is meant to keep output equal. */
static uint32_t s_hash_v = 2166136261u, s_hash_a = 2166136261u, s_hash_n;
static uint32_t fnv(uint32_t h, const void *p, size_t n)
{
    const uint8_t *b = p;
    while (n--) h = (h ^ *b++) * 16777619u;
    return h;
}
#endif

/* ── core callbacks ── */
bool S9xInitDisplay(void)
{
    GFX.Pitch = SURF_W * 2;                            /* the surface's stride is set again each frame */
    GFX.ZPitch = SURF_W;
    GFX.SubScreen = papp_alloc(SURF_W * 2 * (SURF_H + 1), PAPP_MEM_ANY, 4);   /* + 1 line: mode 5/6 overrun */
    GFX.Screen = GFX.SubScreen;                        /* placeholder until the first frame */
    GFX.ZBuffer = papp_alloc(ZBUF_W * SURF_H, PAPP_MEM_ANY, 4);
    GFX.SubZBuffer = papp_alloc(ZBUF_W * SURF_H, PAPP_MEM_ANY, 4);
    if (!GFX.SubScreen || !GFX.ZBuffer || !GFX.SubZBuffer) return false;
    saved_ZBuffer = GFX.ZBuffer;
    saved_SubZBuffer = GFX.SubZBuffer;
    return true;
}
void S9xDeinitDisplay(void) {}
void S9xToggleSoundChannel(int32_t channel) { (void)channel; }
bool S9xReadMousePosition(int32_t which, int32_t *x, int32_t *y, uint32_t *buttons)
{ (void)which; (void)x; (void)y; (void)buttons; return false; }
bool S9xReadSuperScopePosition(int32_t *x, int32_t *y, uint32_t *buttons) { (void)x; (void)y; (void)buttons; return false; }
bool JustifierOffscreen(void) { return true; }
void JustifierButtons(uint32_t *justifiers) { (void)justifiers; }
uint32_t S9xReadJoypad(int32_t port) { return port == 0 ? s_joy : 0; }

/* ── shell hooks ── */
static void save(int force)
{
    (void)force;
    if (!s_sram_n || !memcmp(Memory.SRAM, s_sram_copy, s_sram_n)) return;
    if (shell_write_safe(s_sav, Memory.SRAM, s_sram_n) == 0) memcpy(s_sram_copy, Memory.SRAM, s_sram_n);
}

static int state_save(const char *path) { return S9xSaveState(path) ? 0 : -1; }
static int state_load(const char *path) { return S9xLoadState(path) ? 0 : -1; }
static void reset(void) { S9xReset(); }               /* battery SRAM is kept */
static const char *title(void) { return Memory.ROMName[0] ? Memory.ROMName : "SNES"; }

/* Cheats: the 128 KB WRAM at 7E0000-7FFFFF (Pro Action Replay addresses) */
static int cheat_mem(emu_mem_t *o, int max)
{
    if (!Memory.RAM || max < 1) return 0;
    o[0] = (emu_mem_t){ Memory.RAM, 0x7E0000, 0x20000, 0, -1 };
    return 1;
}

static const uint16_t *frame(uint16_t *px, int stride, uint32_t b)
{
    uint32_t j = 0;
    if (b & PAPP_BTN_UP)     j |= SNES_UP_MASK;
    if (b & PAPP_BTN_DOWN)   j |= SNES_DOWN_MASK;
    if (b & PAPP_BTN_LEFT)   j |= SNES_LEFT_MASK;
    if (b & PAPP_BTN_RIGHT)  j |= SNES_RIGHT_MASK;
    if (b & PAPP_BTN_A)      j |= SNES_A_MASK;
    if (b & PAPP_BTN_B)      j |= SNES_B_MASK;
    if (b & PAPP_BTN_X)      j |= SNES_X_MASK;
    if (b & PAPP_BTN_Y)      j |= SNES_Y_MASK;
    if (b & PAPP_BTN_L1)     j |= SNES_TL_MASK;
    if (b & PAPP_BTN_R1)     j |= SNES_TR_MASK;
    if (b & PAPP_BTN_SELECT) j |= SNES_SELECT_MASK;
    if (b & PAPP_BTN_START)  j |= SNES_START_MASK;
    s_joy = j;

    /* draw unless the sound runs low (then at most SKIP_MAX frames in a row go undrawn) */
    int q = shell_audio_queued_ms();
    bool draw = px && stride <= SURF_W && (q < 0 || q >= SKIP_BELOW_MS || s_skips >= SKIP_MAX);
    s_skips = draw ? 0 : s_skips + 1;
    IPPU.RenderThisFrame = draw;
    const int top = PPU.ScreenHeight == SNES_HEIGHT ? (SURF_H - SNES_HEIGHT) / 2 : 0;   /* centre 224-line games */
    if (draw) {
        GFX.RealPitch = GFX.Pitch = GFX.Pitch2 = stride * 2;
        GFX.PPL = stride;                              /* gfx.c sets the per-mode values from these */
        GFX.PPLx2 = stride * 2;
        GFX.ZPitch = stride;
        GFX.Screen = (uint8_t *)(px + top * stride);
        GFX.Delta = (GFX.SubScreen - GFX.Screen) >> 1;
    }

    S9xMainLoop();

    const int fps1000 = Settings.PAL ? 50007 : 60099;
    s_acc += RATE * 1000u;
    int n = (int)(s_acc / fps1000);
    s_acc -= (uint32_t)n * fps1000;
    S9xMixSamples(s_snd, n * 2);
    shell_audio(s_snd, n);
#ifdef SNES_FRAMEHASH
    s_hash_a = fnv(s_hash_a, s_snd, (size_t)n * 4);
    if (draw)
        for (int y = 0; y < IPPU.RenderedScreenHeight; y++)
            s_hash_v = fnv(s_hash_v, px + (top + y) * stride, SURF_W * 2);
    if (++s_hash_n % 60 == 0) papp_log("hash %u: video %08x audio %08x\n", s_hash_n, s_hash_v, s_hash_a);
#endif

    if (!draw) return NULL;
    const int h = IPPU.RenderedScreenHeight;           /* black outside the picture */
    if (top) memset(px, 0, (size_t)top * stride * 2);
    if (top + h < SURF_H) memset(px + (top + h) * stride, 0, (size_t)(SURF_H - top - h) * stride * 2);
    return px;
}

/* The launcher's old snes app kept battery SRAM as <rom>.srm and its state as <rom>.sav in /sd/SAVES/snes,
 * the same folder on FAT. Once per game: old .sav (a state) -> .sta, then .srm -> .sav (battery). */
static void migrate_old_saves(void)
{
    char srm[300], sta[300];
    shell_path(srm, sizeof srm, ".srm");
    FILE *f = fopen(srm, "rb");
    if (!f) return;
    fclose(f);
    shell_path(sta, sizeof sta, ".sta");
    if ((f = fopen(sta, "rb"))) fclose(f);
    else rename(s_sav, sta);                           /* fails harmlessly when there is no old state */
    remove(s_sav);
    if (rename(srm, s_sav) == 0) papp_log("SNES: old saves moved (.srm -> .sav, .sav -> .sta)\n");
}

static void init_core(void)
{
    Settings.CyclesPercentage = 100;
    Settings.H_Max = SNES_CYCLES_PER_SCANLINE;
    Settings.FrameTimePAL = 20000;
    Settings.FrameTimeNTSC = 16667;
    Settings.ControllerOption = SNES_JOYPAD;
    Settings.HBlankStart = (256 * Settings.H_Max) / SNES_HCOUNTER_MAX;
    Settings.SoundPlaybackRate = RATE;
    Settings.DisableSoundEcho = false;                 /* echo: DKC, FF6 ... */
    Settings.InterpolatedSound = true;
}

int main(int argc, char **argv)
{
    static const emu_system_t sys[] = { { "SNES", "SNES", ".smc,.sfc" } };
    char rom[256];
    if (shell_pick(argc, argv, "SNES", sys, 1, ".smc,.sfc", rom, sizeof rom) < 0) return 0;

    init_core();
    if (!S9xInitMemory() || !S9xInitAPU() || !S9xInitSound(0, 0) || !S9xInitDisplay() || !S9xInitGFX())
        return shell_message("Not enough memory for the SNES core.");
    S9xSetPlaybackRate(RATE);

    long n = 0;
    uint8_t *data = shell_read_file(rom, &n);
    if (!data) return shell_message("Can't read this ROM.");
    long skip = (n & 0x7FF) == 512 ? 512 : 0;          /* copier header */
    if (n - skip > MAX_ROM_SIZE) { papp_free(data); return shell_message("This ROM is too big (4 MB at most)."); }
    /* 6 MB: SuperFX games mirror their first 2 MB at 2-6 MB (SuperFXROMMap) */
    if (!Memory.ROM && !(Memory.ROM = papp_alloc(0x600000, PAPP_MEM_LARGE, 4))) {
        papp_free(data);
        return shell_message("Not enough memory for this ROM.");
    }
    memcpy(Memory.ROM, data + skip, (size_t)(n - skip));
    Memory.ROM_Size = (uint32_t)(n - skip);
    papp_free(data);
    if (!LoadROM(NULL)) return shell_message("Can't load this SNES ROM.");

    shell_saves("SNES", rom);
    shell_path(s_sav, sizeof s_sav, ".sav");
    migrate_old_saves();
    s_sram_n = Memory.SRAMSize ? (int)(Memory.SRAMMask + 1) : 0;
    if (s_sram_n > 0x20000) s_sram_n = 0x20000;
    if (s_sram_n) {
        long sn = 0;
        uint8_t *old = shell_read_file(s_sav, &sn);
        if (old) {
            memcpy(Memory.SRAM, old, (size_t)(sn < s_sram_n ? sn : s_sram_n));
            papp_free(old);
        }
        if ((s_sram_copy = papp_alloc((size_t)s_sram_n, PAPP_MEM_ANY, 4))) memcpy(s_sram_copy, Memory.SRAM, s_sram_n);
        else s_sram_n = 0;
    }
    papp_log("SNES: %s, %s %s, SRAM %d B%s%s\n", Memory.ROMName, Memory.HiROM ? "HiROM" : "LoROM",
             Settings.PAL ? "PAL" : "NTSC", s_sram_n, Settings.SA1 ? ", SA-1" : "", Settings.SuperFX ? ", SuperFX" : "");

    static emu_shell_t app;
    app.name = "SNES";
    app.width = SURF_W;
    app.height = SURF_H;
    app.sharp = "sharp 2x";
    app.menu_buttons = PAPP_BTN_L2 | PAPP_BTN_R2 | PAPP_BTN_L3 | PAPP_BTN_R3;
    app.audio_rate = RATE;
    app.audio_channels = 2;
    app.frame = frame;
    app.cheat_mem = cheat_mem;
    app.title = title;
    app.reset = reset;
    app.save = save;
    app.state_save = state_save;
    app.state_load = state_load;
    return shell_run(&app);
}
