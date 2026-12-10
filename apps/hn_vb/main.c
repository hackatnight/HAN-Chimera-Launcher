/*
 * Virtual Boy for the P4: Beetle VB (Mednafen VB, GPLv2; shared/cores/beetle_vb) on the shared emulator frame.
 * ROMs: /sd/ROMS/VB/ (.vb). Cart RAM saves: /sd/SAVES/VB/<rom>.sav (only once the game wrote any); states .sta.
 * Mono: only the left eye is drawn (the core skips the right eye's worlds), 384x224 RGB565 at 50 Hz, in one of
 * three palettes (Display > Color: red, grey, green).
 * Buttons: A, B; L1/R1 = L/R; Start, Select; d-pad = left d-pad. Right d-pad: the right stick, or with
 * Display > Right pad: face buttons, X/B/Y/A = up/down/left/right, and VB A/B move to R2/L2 (menu: L3 or R3).
 * Args: [rom path]. No args = ROM browser.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "emu_shell.h"
#include "vb_p4.h"

PAPP_MANIFEST(.id = "hn.vb", .name = "Virtual Boy", .version = PAPP_APP_VERSION, .main_stack = 65536);

#define AUDIO_MAX 2048                     /* stereo frames per run: 44100 / 50.27 = 878 */
#define STICK_DEAD 12000

static int16_t s_snd[AUDIO_MAX * 2];
static char s_sav[300];
static uint8_t *s_sram_copy;
static size_t s_sram_n;
static int s_sram_file;                    /* a .sav existed or was written: keep saving */
static char s_title[64];

static const struct { const char *name; uint32_t rgb; } s_colors[] = {
    { "Color: red", 0xFF0000 }, { "Color: grey", 0xFFFFFF }, { "Color: green", 0x30FF50 } };
static int s_color;
static int s_face;                         /* right d-pad on the face buttons */

static emu_shell_t app;

/* ── shell hooks ── */
static void save(int force)
{
    size_t n;
    uint8_t *ram = vbp4_sram(&n);
    if (!ram || !s_sram_copy || n != s_sram_n || !memcmp(ram, s_sram_copy, n)) return;
    if (!s_sram_file && !force) {            /* never written by the game yet: all zero = nothing to save */
        size_t i = 0;
        while (i < n && !ram[i]) i++;
        if (i == n) return;
    }
    if (shell_write_safe(s_sav, ram, n) == 0) {
        memcpy(s_sram_copy, ram, n);
        s_sram_file = 1;
    }
}

static int state_save(const char *path)
{
    size_t n = 0;
    uint8_t *buf = vbp4_state_save(&n);
    if (!buf) return -1;
    int r = shell_write_safe(path, buf, n);
    free(buf);
    return r;
}

static int state_load(const char *path)
{
    long n = 0;
    uint8_t *buf = shell_read_file(path, &n);
    if (!buf) return -1;
    int ok = vbp4_state_load(buf, (size_t)n);
    papp_free(buf);
    return ok ? 0 : -1;
}

static void reset(void) { vbp4_reset(); }

/* Cheats: work RAM (64 KB at 0x05000000) and cart RAM (0x06000000) */
static int cheat_mem(emu_mem_t *o, int max)
{
    int k = 0;
    size_t n;
    if (k < max) o[k++] = (emu_mem_t){ vbp4_wram(), 0x05000000, 0x10000, 0, -1 };
    uint8_t *s = vbp4_sram(&n);
    if (s && k < max) o[k++] = (emu_mem_t){ s, 0x06000000, (uint32_t)n, 0, -1 };
    return k;
}

static uint16_t keys(uint32_t b)
{
    uint16_t k = 0;
    if (b & PAPP_BTN_UP)     k |= VBP4_LU;
    if (b & PAPP_BTN_DOWN)   k |= VBP4_LD;
    if (b & PAPP_BTN_LEFT)   k |= VBP4_LL;
    if (b & PAPP_BTN_RIGHT)  k |= VBP4_LR;
    if (b & PAPP_BTN_START)  k |= VBP4_START;
    if (b & PAPP_BTN_SELECT) k |= VBP4_SELECT;
    if (b & PAPP_BTN_L1)     k |= VBP4_L;
    if (b & PAPP_BTN_R1)     k |= VBP4_R;
    if (s_face) {
        if (b & PAPP_BTN_X)  k |= VBP4_RU;
        if (b & PAPP_BTN_B)  k |= VBP4_RD;
        if (b & PAPP_BTN_Y)  k |= VBP4_RL;
        if (b & PAPP_BTN_A)  k |= VBP4_RR;
        if (b & PAPP_BTN_R2) k |= VBP4_A;
        if (b & PAPP_BTN_L2) k |= VBP4_B;
    } else {
        if (b & PAPP_BTN_A)  k |= VBP4_A;
        if (b & PAPP_BTN_B)  k |= VBP4_B;
    }
    papp_gamepad_t g;                       /* right stick = right d-pad (both modes) */
    for (int p = 0; p < 2; p++) {
        if (!papp_input_gamepad(p, &g)) continue;
        if (g.rx < -STICK_DEAD) k |= VBP4_RL;
        if (g.rx >  STICK_DEAD) k |= VBP4_RR;
        if (g.ry < -STICK_DEAD) k |= VBP4_RU;
        if (g.ry >  STICK_DEAD) k |= VBP4_RD;
    }
    /* the pad can't press opposite directions */
    if ((k & (VBP4_LL | VBP4_LR)) == (VBP4_LL | VBP4_LR)) k &= ~(VBP4_LL | VBP4_LR);
    if ((k & (VBP4_LU | VBP4_LD)) == (VBP4_LU | VBP4_LD)) k &= ~(VBP4_LU | VBP4_LD);
    if ((k & (VBP4_RL | VBP4_RR)) == (VBP4_RL | VBP4_RR)) k &= ~(VBP4_RL | VBP4_RR);
    if ((k & (VBP4_RU | VBP4_RD)) == (VBP4_RU | VBP4_RD)) k &= ~(VBP4_RU | VBP4_RD);
    return k;
}

static const uint16_t *frame(uint16_t *px, int stride, uint32_t b)
{
    static uint16_t *scratch;               /* no surface (menus closing, headless): the core still needs a target */
    if (!px) {
        if (!scratch) scratch = papp_alloc(VBP4_W * VBP4_H * 2, PAPP_MEM_ANY, 4);
        if (!scratch) return NULL;
        px = scratch;
        stride = VBP4_W;
    }
    int n = vbp4_run(px, stride, keys(b), s_snd, AUDIO_MAX);
    if (n > 0) shell_audio(s_snd, n);
    return px == scratch ? NULL : px;
}

static const char *color_item(int next)
{
    if (next) {
        s_color = (s_color + 1) % 3;
        vbp4_set_color(s_colors[s_color].rgb);
    }
    return s_colors[s_color].name;
}

static const char *pad_item(int next)
{
    if (next) {
        s_face ^= 1;
        app.menu_buttons = s_face ? (PAPP_BTN_L3 | PAPP_BTN_R3) : 0;
    }
    return s_face ? "Right pad: face buttons" : "Right pad: right stick";
}

static const char *title(void) { return s_title[0] ? s_title : "Virtual Boy"; }

int main(int argc, char **argv)
{
    static const emu_system_t sys[] = { { "Virtual Boy", "VB", ".vb" } };
    char rom[256];
    if (shell_pick(argc, argv, "Virtual Boy", sys, 1, ".vb", rom, sizeof rom) < 0) return 0;

    long n = 0;
    uint8_t *data = shell_read_file(rom, &n);
    if (!data) return shell_message("Can't read this ROM.");
    int ok = vbp4_load(data, (size_t)n);
    if (ok) {                               /* header title: 20 bytes at ROM end - 0x220 (Shift-JIS, ASCII for USA games) */
        const uint8_t *h = data + n - 0x220;
        int k = 0;
        for (int i = 0; i < 20 && n >= 0x220; i++) s_title[k++] = (h[i] >= 0x20 && h[i] < 0x7F) ? (char)h[i] : ' ';
        while (k > 0 && s_title[k - 1] == ' ') k--;
        s_title[k] = 0;
    }
    papp_free(data);
    if (!ok) return shell_message("Can't load this Virtual Boy ROM.");

    shell_saves("VB", rom);
    shell_path(s_sav, sizeof s_sav, ".sav");
    size_t sn;
    uint8_t *sram = vbp4_sram(&sn);
    s_sram_n = sn;
    s_sram_copy = papp_alloc(sn, PAPP_MEM_ANY, 4);
    long fn = 0;
    uint8_t *old = shell_read_file(s_sav, &fn);
    if (old) {
        if ((size_t)fn == sn) { memcpy(sram, old, sn); s_sram_file = 1; }
        papp_free(old);
    }
    if (s_sram_copy) memcpy(s_sram_copy, sram, sn);
    vbp4_set_color(s_colors[0].rgb);
    papp_log("VB: \"%s\", %ld KB ROM, cart RAM %u B%s\n", s_title, n / 1024, (unsigned)sn, s_sram_file ? " (loaded)" : "");

    app.name = "Virtual Boy";
    app.width = VBP4_W;
    app.height = VBP4_H;
    app.sharp = "sharp 2x";
    app.audio_rate = VBP4_AUDIO_RATE;
    app.audio_channels = 2;
    app.frame = frame;
    app.cheat_mem = cheat_mem;
    app.title = title;
    app.display_item = color_item;
    app.display_item2 = pad_item;
    app.reset = reset;
    app.save = save;
    app.state_save = state_save;
    app.state_load = state_load;
    int r = shell_run(&app);
    vbp4_unload();
    return r;
}
