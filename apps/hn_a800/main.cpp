/*
 * Atari 800 / XL / 5200 for the P4: atari800 (shared/cores/atari800, the launcher's libatari800 copy with the
 * Altirra OS and BASIC built in) on the shared emulator frame (shared/frontend).
 * Games: /sd/ROMS/A800/ (disks .atr .atx .xfd .dcm, programs .xex .com .bas, tapes .cas, cartridges .car .rom .bin
 * .a52). States: /sd/SAVES/A800/<rom>.sta (the launcher's a800 app kept them as /sd/SAVES/a800/<rom file>.sav:
 * moved once and still loaded). Disks are read-only (as in the old app), so a game that saves to its disk loses it.
 * Differences from the launcher's a800 app (apps/a800/core/atari800_run.cpp), here or marked "P4" in the core:
 *   - no 92 KB Screen_atari, no 2 x 77 KB 8-bit frames, no 150 KB RGB565 frame, no video or audio task: ANTIC
 *     draws into a two-line ring in FAST and each finished line goes as RGB565 straight into the surface
 *   - 336 x 240 (atari800's visible width; the old app cut to 320)
 *   - sound made at each POKEY write (SYNCHRONIZED_SOUND, fixed point), 31.4 kHz 16-bit mono with a DC blocker;
 *     the old app took one 15.7 kHz 8-bit block per frame from POKEY's last state (writes inside a frame were lost)
 *   - .com/.bas/.atx/.xfd/.dcm listed too (.bas starts with BASIC on); a USB keyboard types into the Atari
 *   - states hold only the bytes used (the old app wrote 300,000 B each time)
 * Buttons: d-pad = joystick, A / B = fire, Start = START, Select = SELECT, R1 = OPTION, L1 = on-screen keyboard
 * (d-pad moves, A types, B closes; SH / CT keys stick), menu X or Y. 5200: Start = 5200 Start.
 * Paddle games: the board's paddle (PAPP_ANALOG_PADDLE), else left / right turn it.
 * USB keyboard: keys as typed (US layout), F1 Help, F2 Option, F3 Select, F4 Start, Pause = Break.
 * Args: [rom path]. No args = ROM browser.
 */
extern "C" {
#include "emu_shell.h"
#include "esp_heap_caps.h"
#include "font8x16.h"
}
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "config.h"
#include "atari.h"
#include "akey.h"
#include "antic.h"
#include "input.h"
#include "memory.h"
#include "platform.h"
#include "pokeysnd.h"
#include "screen.h"
#include "sound.h"
#include "statesav.h"
#include "libatari800.h"
#include "libatari800_statesav.h"
#include "cassette.h"
#include "cpu.h"
#include "pia.h"
#include "pokey.h"
extern UBYTE *under_cart809F, *under_cartA0BF;   /* memory.cpp: allocated by the platform */

PAPP_MANIFEST(.id = "hn.a800", .name = "Atari 800", .version = PAPP_APP_VERSION, .main_stack = 65536);

#define WIDTH       336                         /* atari800's visible width: pixels 24..359 of 384 */
#define X0          24
#define HEIGHT      Screen_HEIGHT               /* 240 */
#define AUDIO_RATE  31440                       /* ~57 CPU cycles per sample */

/* Forward declaration for ext_is */
static bool ext_is(const char *rom, const char *e);
/* Global to hold the ROM path for the frame function */
static char s_rom_path[256];

/* â”€â”€ what the core asks of the platform â”€â”€ */
Sound_setup_t Sound_desired = { AUDIO_RATE, 2, 1, 0, 0 };   /* freq, 16-bit, mono */
unsigned char AtariPot = 228;
int PLATFORM_kbd_joy_0_enabled = 0;
int PLATFORM_kbd_joy_1_enabled = 0;
static int s_joy, s_trig;                       /* player 1: stick bits (1 up, 2 down, 4 left, 8 right), fire */

int PLATFORM_Keyboard(void) { return INPUT_key_code; }
int PLATFORM_PORT(int num) { return num == 0 ? (s_joy ^ 0xff) : 0xff; }
int PLATFORM_TRIG(int num) { return num == 0 ? (s_trig ^ 1) : 1; }
void LIBATARI800_Mouse(void) { }
int LIBATARI800_Input_Initialise(int *argc, char *argv[]) { return TRUE; }

/* â”€â”€ video: ANTIC hands over each finished line (palette indexes) â”€â”€ */
FAST_BSS static ULONG s_ring[(2 * Screen_WIDTH + 64) / 4];   /* + room for draws past the line's end */
FAST_BSS static uint16_t s_pal[256];
static uint16_t *s_out;
static int s_stride;

IRAM_ATTR static void line_out(int y, const UBYTE *line)
{
    if (!s_out || (unsigned)y >= HEIGHT) return;
    const uint32_t *in = (const uint32_t *)(line + X0);
    uint32_t *o = (uint32_t *)(s_out + y * s_stride);
    for (int i = 0; i < WIDTH / 4; i++) {
        uint32_t p = in[i];
        o[0] = s_pal[p & 0xff] | (uint32_t)s_pal[(p >> 8) & 0xff] << 16;
        o[1] = s_pal[(p >> 16) & 0xff] | (uint32_t)s_pal[p >> 24] << 16;
        o += 2;
    }
}

#include "palette.inc"                          /* atari_palette_rgb[256], the old app's */

/* â”€â”€ USB keyboard â”€â”€ */
static const short s_ascii[95] = {              /* ' ' .. '~' */
    AKEY_SPACE, AKEY_EXCLAMATION, AKEY_DBLQUOTE, AKEY_HASH, AKEY_DOLLAR, AKEY_PERCENT, AKEY_AMPERSAND, AKEY_QUOTE,
    AKEY_PARENLEFT, AKEY_PARENRIGHT, AKEY_ASTERISK, AKEY_PLUS, AKEY_COMMA, AKEY_MINUS, AKEY_FULLSTOP, AKEY_SLASH,
    AKEY_0, AKEY_1, AKEY_2, AKEY_3, AKEY_4, AKEY_5, AKEY_6, AKEY_7, AKEY_8, AKEY_9,
    AKEY_COLON, AKEY_SEMICOLON, AKEY_LESS, AKEY_EQUAL, AKEY_GREATER, AKEY_QUESTION, AKEY_AT,
    AKEY_A, AKEY_B, AKEY_C, AKEY_D, AKEY_E, AKEY_F, AKEY_G, AKEY_H, AKEY_I, AKEY_J, AKEY_K, AKEY_L, AKEY_M,
    AKEY_N, AKEY_O, AKEY_P, AKEY_Q, AKEY_R, AKEY_S, AKEY_T, AKEY_U, AKEY_V, AKEY_W, AKEY_X, AKEY_Y, AKEY_Z,
    AKEY_BRACKETLEFT, AKEY_BACKSLASH, AKEY_BRACKETRIGHT, AKEY_CIRCUMFLEX, AKEY_UNDERSCORE, AKEY_NONE,
    AKEY_a, AKEY_b, AKEY_c, AKEY_d, AKEY_e, AKEY_f, AKEY_g, AKEY_h, AKEY_i, AKEY_j, AKEY_k, AKEY_l, AKEY_m,
    AKEY_n, AKEY_o, AKEY_p, AKEY_q, AKEY_r, AKEY_s, AKEY_t, AKEY_u, AKEY_v, AKEY_w, AKEY_x, AKEY_y, AKEY_z,
    AKEY_NONE, AKEY_BAR, AKEY_NONE, AKEY_NONE,
};
static int s_key = AKEY_NONE, s_key_usage, s_kconsol;   /* held key, its HID usage; console keys held (bits) */

static int hid_akey(const papp_input_event_t *ev)
{
    bool ctrl = ev->mods & (PAPP_MOD_LCTRL | PAPP_MOD_RCTRL), shift = ev->mods & (PAPP_MOD_LSHIFT | PAPP_MOD_RSHIFT);
    switch (ev->code) {
    case 0x28: return AKEY_RETURN;
    case 0x29: return AKEY_ESCAPE;
    case 0x2a: return shift ? AKEY_DELETE_LINE : AKEY_BACKSPACE;
    case 0x2b: return AKEY_TAB;
    case 0x39: return AKEY_CAPSTOGGLE;
    case 0x3a: return AKEY_HELP;                                  /* F1 */
    case 0x48: return AKEY_BREAK;                                 /* Pause */
    case 0x49: return shift ? AKEY_INSERT_LINE : AKEY_INSERT_CHAR;
    case 0x4a: return AKEY_CLEAR;                                 /* Home */
    case 0x4c: return shift ? AKEY_DELETE_LINE : AKEY_DELETE_CHAR;
    case 0x4f: return AKEY_RIGHT;
    case 0x50: return AKEY_LEFT;
    case 0x51: return AKEY_DOWN;
    case 0x52: return AKEY_UP;
    }
    int c = ev->text;
    if (ctrl && ev->code >= 0x04 && ev->code <= 0x1d) return s_ascii['a' - 32 + ev->code - 0x04] | AKEY_CTRL;
    return c >= 32 && c < 127 ? s_ascii[c - 32] : AKEY_NONE;
}

static void keyboard(void)
{
    papp_input_event_t ev;
    while (papp_input_poll_event(&ev)) {
        int con = ev.code >= 0x3b && ev.code <= 0x3d ? 4 >> (ev.code - 0x3b) : 0;  /* F2 Option, F3 Select, F4 Start */
        if (ev.type == PAPP_EV_KEY_DOWN) {
            if (con) { s_kconsol |= con; continue; }
            int k = hid_akey(&ev);
            if (k != AKEY_NONE) { s_key = k; s_key_usage = ev.code; }
        } else if (ev.type == PAPP_EV_KEY_UP) {
            if (con) s_kconsol &= ~con;
            else if (ev.code == s_key_usage) s_key = AKEY_NONE;
        }
    }
}

/* â”€â”€ on-screen keyboard (the old app's layout), drawn over the frame â”€â”€ */
#define VKB_COLS 13
#define VKB_ROWS 5
#define VKB_W    24
#define VKB_H    14
#define VKB_X    ((WIDTH - VKB_COLS * VKB_W) / 2)
#define VKB_Y    (HEIGHT - VKB_ROWS * VKB_H - 4)
#define VKB_SHIFT (-100)
#define VKB_CTRL  (-101)
static const char *const s_vkb_label[VKB_ROWS][VKB_COLS] = {
    { "1","2","3","4","5","6","7","8","9","0","<",">","" },
    { "Q","W","E","R","T","Y","U","I","O","P","-","+","=" },
    { "A","S","D","F","G","H","J","K","L",";","*","RT","DL" },
    { "Z","X","C","V","B","N","M",",",".","/","ES","SH","CT" },
    { "","","","SPACE","","","","BS","TB","HL","OP","ST","SE" },
};
static const short s_vkb_key[VKB_ROWS][VKB_COLS] = {
    { AKEY_1, AKEY_2, AKEY_3, AKEY_4, AKEY_5, AKEY_6, AKEY_7, AKEY_8, AKEY_9, AKEY_0, AKEY_LESS, AKEY_GREATER, AKEY_NONE },
    { AKEY_q, AKEY_w, AKEY_e, AKEY_r, AKEY_t, AKEY_y, AKEY_u, AKEY_i, AKEY_o, AKEY_p, AKEY_MINUS, AKEY_PLUS, AKEY_EQUAL },
    { AKEY_a, AKEY_s, AKEY_d, AKEY_f, AKEY_g, AKEY_h, AKEY_j, AKEY_k, AKEY_l, AKEY_SEMICOLON, AKEY_ASTERISK, AKEY_RETURN,
      AKEY_DELETE_CHAR },
    { AKEY_z, AKEY_x, AKEY_c, AKEY_v, AKEY_b, AKEY_n, AKEY_m, AKEY_COMMA, AKEY_FULLSTOP, AKEY_SLASH, AKEY_ESCAPE,
      VKB_SHIFT, VKB_CTRL },
    { AKEY_SPACE, AKEY_SPACE, AKEY_SPACE, AKEY_SPACE, AKEY_SPACE, AKEY_SPACE, AKEY_SPACE, AKEY_BACKSPACE, AKEY_TAB,
      AKEY_HELP, AKEY_OPTION, AKEY_START, AKEY_SELECT },
};
static bool s_vkb, s_vkb_shift, s_vkb_ctrl;
static int s_vkb_row, s_vkb_col, s_vkb_delay;

static void fill(uint16_t *px, int stride, int x, int y, int w, int h, uint16_t c)
{
    for (int r = y; r < y + h; r++)
        for (int i = x; i < x + w; i++) px[r * stride + i] = c;
}

static void text(uint16_t *px, int stride, int x, int y, const char *s, uint16_t c)   /* 8x16 font, every 2nd row */
{
    for (; *s; s++, x += 8) {
        if (*s < 32 || *s > 126 || x < 0 || x + 8 > WIDTH) continue;
        const uint8_t *g = FONT_8x16[*s - 32];
        for (int r = 0; r < 8; r++)
            for (int b = 0; b < 8; b++)
                if (g[r * 2 + 1] & (0x80 >> b)) px[(y + r) * stride + x + b] = c;
    }
}

static void vkb_draw(uint16_t *px, int stride)
{
    fill(px, stride, 0, VKB_Y - 12, WIDTH, VKB_ROWS * VKB_H + 16, 0);
    for (int r = 0; r < VKB_ROWS; r++)
        for (int c = 0; c < VKB_COLS; c++) {
            int k = s_vkb_key[r][c], x = VKB_X + c * VKB_W, y = VKB_Y + r * VKB_H;
            if (k == AKEY_NONE) continue;
            bool sel = r == s_vkb_row && c == s_vkb_col;
            bool on = (k == VKB_SHIFT && s_vkb_shift) || (k == VKB_CTRL && s_vkb_ctrl);
            uint16_t bg = sel ? 0xffe0 : on ? 0x07e0 : 0x0010, fg = sel || on ? 0 : 0xffff;
            fill(px, stride, x, y, VKB_W, VKB_H, 0x4208);
            fill(px, stride, x + 1, y + 1, VKB_W - 2, VKB_H - 2, bg);
            const char *l = s_vkb_label[r][c];
            text(px, stride, x + (VKB_W - 8 * (int)strlen(l)) / 2, y + 3, l, fg);
        }
    const char *st = s_vkb_shift && s_vkb_ctrl ? "SHIFT+CTRL" : s_vkb_shift ? "SHIFT" : s_vkb_ctrl ? "CTRL" : "";
    text(px, stride, (WIDTH - 8 * (int)strlen(st)) / 2, VKB_Y - 10, st, 0x07ff);
}

/* d-pad / A / B drive the keyboard while it is open; returns the key to press this frame */
static int vkb_input(uint32_t b, uint32_t down)
{
    if (s_vkb_delay > 0) s_vkb_delay--;
    if (!s_vkb_delay) {
        int dr = (b & PAPP_BTN_DOWN ? 1 : 0) - (b & PAPP_BTN_UP ? 1 : 0);
        int dc = (b & PAPP_BTN_RIGHT ? 1 : 0) - (b & PAPP_BTN_LEFT ? 1 : 0);
        if (dr || dc) {
            s_vkb_row = (s_vkb_row + dr + VKB_ROWS) % VKB_ROWS;
            s_vkb_col = (s_vkb_col + dc + VKB_COLS) % VKB_COLS;
            if (s_vkb_key[s_vkb_row][s_vkb_col] == AKEY_NONE) s_vkb_col = (s_vkb_col + (dc ? dc : -1) + VKB_COLS) % VKB_COLS;
            s_vkb_delay = 8;
        }
    }
    if (down & PAPP_BTN_B) { s_vkb = s_vkb_shift = s_vkb_ctrl = false; return AKEY_NONE; }
    int k = s_vkb_key[s_vkb_row][s_vkb_col];
    if (!(b & PAPP_BTN_A)) return AKEY_NONE;
    if (k == VKB_SHIFT || k == VKB_CTRL) {
        if (down & PAPP_BTN_A) (k == VKB_SHIFT ? s_vkb_shift : s_vkb_ctrl) ^= true;
        return AKEY_NONE;
    }
    if (k == AKEY_OPTION || k == AKEY_START || k == AKEY_SELECT) return k;
    return k | (s_vkb_shift ? AKEY_SHFT : 0) | (s_vkb_ctrl ? AKEY_CTRL : 0);
}

/* â”€â”€ sound â”€â”€ */
static int16_t s_snd[1024];
static int32_t s_dc_x, s_dc_y;                  /* DC blocker: POKEY's output never goes below 0 */

/* â”€â”€ shell hooks â”€â”€ */
static uint32_t s_last;
static int s_paddle_hold;

/* Cheats: RAM 0000-BFFF (cartridge ROM at A000-BFFF never changes, so the finder drops it) */
static int cheat_mem(emu_mem_t *o, int max)
{
    if (!MEMORY_mem || max < 1) return 0;
    o[0] = (emu_mem_t){ MEMORY_mem, 0x0000, 0xC000, 0, -1 };
    return 1;
}

static const uint16_t *frame(uint16_t *px, int stride, uint32_t b)
{
    uint32_t down = b & ~s_last;
    s_last = b;
    keyboard();
    if (down & PAPP_BTN_L1) { s_vkb = !s_vkb; s_vkb_shift = s_vkb_ctrl = false; }

    int vk = s_vkb ? vkb_input(b, down) : AKEY_NONE;
    uint32_t pad = s_vkb ? 0 : b;
    s_joy = (pad & PAPP_BTN_UP ? 1 : 0) | (pad & PAPP_BTN_DOWN ? 2 : 0) | (pad & PAPP_BTN_LEFT ? 4 : 0) |
            (pad & PAPP_BTN_RIGHT ? 8 : 0);
    s_trig = (pad & (PAPP_BTN_A | PAPP_BTN_B)) != 0;

    int pot = papp_input_analog(PAPP_ANALOG_PADDLE);
    if (pot >= 0) AtariPot = (unsigned char)(228 - (pot * 227 >> 16));
    else if (pad & (PAPP_BTN_LEFT | PAPP_BTN_RIGHT)) {      /* d-pad turns the paddle, faster when held */
        int step = ++s_paddle_hold >= 30 ? 6 : s_paddle_hold >= 15 ? 3 : 1;
        int p = AtariPot + (pad & PAPP_BTN_LEFT ? step : -step);
        AtariPot = (unsigned char)(p < 1 ? 1 : p > 228 ? 228 : p);
    } else s_paddle_hold = 0;

    int consol = s_kconsol | (b & PAPP_BTN_START ? 1 : 0) | (b & PAPP_BTN_SELECT ? 2 : 0) | (pad & PAPP_BTN_R1 ? 4 : 0);
    if (vk == AKEY_START) consol |= 1, vk = AKEY_NONE;
    else if (vk == AKEY_SELECT) consol |= 2, vk = AKEY_NONE;
    else if (vk == AKEY_OPTION) consol |= 4, vk = AKEY_NONE;
    INPUT_key_consol = INPUT_CONSOL_NONE & ~consol;
    INPUT_key_code = vk != AKEY_NONE ? vk : s_key;
    if (Atari800_machine_type == Atari800_MACHINE_5200 && INPUT_key_code == AKEY_NONE && (b & PAPP_BTN_START))
        INPUT_key_code = AKEY_5200_START;

    s_out = px;
    s_stride = stride;
    libatari800_next_frame(NULL);
    s_out = NULL;                                   /* menus and states never draw into a stale surface */
    if (s_vkb) vkb_draw(px, stride);

    /* Cassette boot into BASIC: one-shot after ~180 frames */
    static int s_cas_boot_done = 0;
    static int s_cas_boot_frame = 0;
    if (!s_cas_boot_done && ext_is(s_rom_path, "cas")) {
        if (++s_cas_boot_frame >= 180) {
            UWORD load_addr = 0, init_addr = 0;
            int recs = CASSETTE_BootIntoBasic(&load_addr, &init_addr);
            papp_log("A800 tapeboot: %d records, load $%04X init $%04X (have_basic %d disable %d builtin %d PORTB $%02X)\n",
                     recs, load_addr, init_addr, MEMORY_have_basic, Atari800_disable_basic, Atari800_builtin_basic,
                     PIA_PORTB | PIA_PORTB_mask);
            s_cas_boot_done = 1;
        }
    }

    /* Stall telemetry, one line every 5 s: where the CPU is, the keyboard shadow, tape motor/position, IRQs.
       The sim test scripts print the last one when a run stalls. */
    static unsigned s_trace_frame;
    ++s_trace_frame;
    bool trace = s_trace_frame % 300 == 0 || (s_trace_frame < 1200 && s_trace_frame % 30 == 0 && ext_is(s_rom_path, "cas"));
    if (trace)
        papp_log("A800 state: f=%u PC=$%04X CH=$%02X KBCODE=$%02X PORTA=$%02X PACTL=$%02X IRQEN=$%02X IRQST=$%02X "
                 "motor=%d tape=%u/%u code=%02X %02X %02X %02X %02X %02X\n", s_trace_frame, CPU_regPC,
                 MEMORY_mem[0x02FC], POKEY_KBCODE, PIA_PORTA, PIA_PACTL, POKEY_IRQEN, POKEY_IRQST, CASSETTE_GetMotor(),
                 CASSETTE_GetPosition(), CASSETTE_GetSize(), MEMORY_mem[(UWORD)CPU_regPC], MEMORY_mem[(UWORD)(CPU_regPC + 1)],
                 MEMORY_mem[(UWORD)(CPU_regPC + 2)], MEMORY_mem[(UWORD)(CPU_regPC + 3)], MEMORY_mem[(UWORD)(CPU_regPC + 4)],
                 MEMORY_mem[(UWORD)(CPU_regPC + 5)]);
    if (s_trace_frame == 600 && ext_is(s_rom_path, "cas")) {   /* tapes: screen text at 10 s (SAVMSC, 24 x 40 internal codes) */
        UWORD sv = MEMORY_mem[0x58] | MEMORY_mem[0x59] << 8;
        for (int r = 0; r < 24; r++) {
            char line[41]; int any = 0;
            for (int c = 0; c < 40; c++) {
                UBYTE ch = MEMORY_mem[(UWORD)(sv + r * 40 + c)] & 0x7F;
                ch = ch < 64 ? ch + 32 : ch < 96 ? ch - 64 : ch;
                line[c] = (ch >= 32 && ch < 127) ? ch : '.'; if (ch != ' ') any = 1;
            }
            line[40] = 0;
            if (any) papp_log("A800 screen %02d: %s\n", r, line);
        }
    }
    if (trace)   /* stack: S and the next 8 bytes (return addresses = how it got here) */
        papp_log("A800 stack: S=$%02X %02X %02X %02X %02X %02X %02X %02X %02X\n", CPU_regS,
                 MEMORY_mem[0x100 + (UBYTE)(CPU_regS + 1)], MEMORY_mem[0x100 + (UBYTE)(CPU_regS + 2)],
                 MEMORY_mem[0x100 + (UBYTE)(CPU_regS + 3)], MEMORY_mem[0x100 + (UBYTE)(CPU_regS + 4)],
                 MEMORY_mem[0x100 + (UBYTE)(CPU_regS + 5)], MEMORY_mem[0x100 + (UBYTE)(CPU_regS + 6)],
                 MEMORY_mem[0x100 + (UBYTE)(CPU_regS + 7)], MEMORY_mem[0x100 + (UBYTE)(CPU_regS + 8)]);

    int n = POKEYSND_UpdateProcessBuffer();
    if (n > (int)(sizeof s_snd / 2)) n = sizeof s_snd / 2;
    const UWORD *in = (const UWORD *)POKEYSND_process_buffer;
    static bool primed;
    if (!primed && n) { s_dc_x = in[0]; primed = true; }      /* no click from POKEY's idle level at power-on */
    for (int i = 0; i < n; i++) {
        int32_t x = in[i];                      /* 0..65280: POKEY 8-bit x 256 */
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
    emulator_state_t *st = (emulator_state_t *)heap_caps_malloc(sizeof(emulator_state_t), MALLOC_CAP_SPIRAM);
    if (!st) return -1;
    LIBATARI800_StateSave(st->state, &st->tags);
    size_t n = StateSav_Tell();
    int r = -1;
    FILE *f = n > 8 && n <= STATESAV_MAX_SIZE ? fopen(path, "wb") : NULL;
    if (f) {
        r = fwrite(st->state, 1, n, f) == n ? 0 : -1;
        if (fclose(f) != 0) r = -1;
    }
    heap_caps_free(st);
    return r;
}

static int state_load(const char *path)
{
    long n = 0;
    uint8_t *data = shell_read_file(path, &n);
    if (!data) return -1;
    int r = -1;
    if (n > 8 && n <= STATESAV_MAX_SIZE && !memcmp(data, "ATARI800", 8)) {
        UBYTE *buf = (UBYTE *)heap_caps_calloc(1, STATESAV_MAX_SIZE, MALLOC_CAP_SPIRAM);
        if (buf) {
            memcpy(buf, data, n);
            LIBATARI800_StateLoad(buf);
            heap_caps_free(buf);
            r = 0;
        }
    }
    papp_free(data);
    if (r) papp_log("A800: bad state %s\n", path);
    return r;
}

static void reset(void) { Atari800_Coldstart(); }

/* the launcher's a800 app: /sd/SAVES/a800/<rom file>.sav (FAT: same folder as A800) */
static void move_old_state(const char *rom, const char *sta)
{
    FILE *f = fopen(sta, "rb");
    if (f) { fclose(f); return; }
    const char *base = strrchr(rom, '/');
    char old[300];
    snprintf(old, sizeof old, "/sd/SAVES/A800/%s.sav", base ? base + 1 : rom);
    if (rename(old, sta) == 0) papp_log("A800: moved %s -> %s\n", old, sta);
}

static bool ext_is(const char *rom, const char *e)
{
    const char *d = strrchr(rom, '.');
    return d && !strcasecmp(d + 1, e);
}

static emu_shell_t app;

int main(int argc, char **argv)
{
    static const char exts[] = ".atr,.atx,.xfd,.dcm,.xex,.com,.bas,.cas,.car,.rom,.bin,.a52";
    static const emu_system_t sys[] = { { "Atari 800", "A800", exts } };
    char rom[256];
    if (shell_pick(argc, argv, "Atari 800", sys, 1, exts, rom, sizeof rom) < 0) return 0;
    strncpy(s_rom_path, rom, sizeof(s_rom_path) - 1);
    s_rom_path[sizeof(s_rom_path) - 1] = '\0';

    /* memory the core leaves to the platform: the 64 KB address space in FAST when it fits */
    size_t fast_free = papp_mem_free_size(PAPP_MEM_FAST);
    MEMORY_mem = (UBYTE *)heap_caps_calloc(1, 65536 + 4, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    bool ram_fast = fast_free - papp_mem_free_size(PAPP_MEM_FAST) >= 65536;
    under_atarixl_os = (UBYTE *)heap_caps_malloc(16384, MALLOC_CAP_SPIRAM);
    under_cart809F = (UBYTE *)heap_caps_malloc(8192, MALLOC_CAP_SPIRAM);
    under_cartA0BF = (UBYTE *)heap_caps_malloc(8192, MALLOC_CAP_SPIRAM);
    if (!MEMORY_mem || !under_atarixl_os || !under_cart809F || !under_cartA0BF) return shell_message("Not enough memory.");
    Screen_atari = s_ring;
    Screen_show_disk_led = Screen_show_1200_leds = Screen_show_atari_speed = Screen_show_sector_counter = FALSE;
    ANTIC_line_out = line_out;
    for (int i = 0; i < 256; i++) {
        uint32_t c = atari_palette_rgb[i];
        s_pal[i] = (uint16_t)(((c >> 8) & 0xf800) | ((c >> 5) & 0x07e0) | ((c & 0xff) >> 3));
    }

    /* machine and media as the old app chose them; .bas needs BASIC */
    const char *av[16];
    int ac = 0;
    av[ac++] = "atari800";
    long size = 0;
    FILE *f = fopen(rom, "rb");
    if (f) { fseek(f, 0, SEEK_END); size = ftell(f); fclose(f); }
    if (ext_is(rom, "a52") || ((ext_is(rom, "rom") || ext_is(rom, "bin")) && size == 0x8000)) {
        av[ac++] = "-5200"; av[ac++] = "-cart-type"; av[ac++] = "4"; av[ac++] = "-cart"; av[ac++] = rom;
    } else if ((ext_is(rom, "rom") || ext_is(rom, "bin")) && (size == 0x4000 || size == 0x2000)) {
        av[ac++] = "-atari"; av[ac++] = "-cart-type"; av[ac++] = size == 0x4000 ? "2" : "1"; av[ac++] = "-cart"; av[ac++] = rom;
    } else if (ext_is(rom, "cas")) {
        av[ac++] = "-xl"; av[ac++] = "-basic"; av[ac++] = "-tape"; av[ac++] = rom;
        /* Tape loaders that type into BASIC call Atari BASIC's own routines (Aliencounter: JSR $BBB6 = CLOAD,
           JMP $BB04 = RUN); Altirra BASIC has other addresses. Use a real Atari BASIC ROM when the card has one. */
        static const char *const basic_roms[] = { "/sd/ROMS/A800/ATARIBAS.ROM", "/sd/ROMS/A800/BASIC - Revision C.rom",
            "/sd/ROMS/A800/BASIC - Revision B.rom", "/sd/ROMS/A800/BASIC - Revision A.rom" };
        for (const char *b : basic_roms) {
            FILE *bf = fopen(b, "rb");
            if (bf) { fclose(bf); av[ac++] = "-basic_rom"; av[ac++] = b; papp_log("A800: BASIC ROM %s\n", b); break; }
        }
    } else {
        av[ac++] = "-xl";
        if (!ext_is(rom, "bas")) av[ac++] = "-nobasic";
        av[ac++] = rom;
    }
    av[ac++] = "-ntsc";
    if (!libatari800_init(ac, (char **)av)) return shell_message("Can't start this Atari 800 game.");

    shell_saves("A800", rom);
    char sta[300];
    shell_path(sta, sizeof sta, ".sta");
    move_old_state(rom, sta);
    papp_log("A800: %s, %ld B, machine %d, %s, %d lines, sound %u Hz (%u B/frame), RAM in %s\n", rom, size,
             Atari800_machine_type, Atari800_tv_mode == Atari800_TV_PAL ? "PAL" : "NTSC", Atari800_tv_mode,
             Sound_out.freq, POKEYSND_process_buffer_length, ram_fast ? "FAST" : "PSRAM");

    app.name = "Atari 800";
    app.width = WIDTH;
    app.height = HEIGHT;
    app.sharp = "sharp 2x";
    app.audio_rate = AUDIO_RATE;
    app.audio_channels = 1;
    app.frame = frame;
    app.cheat_mem = cheat_mem;
    app.reset = reset;
    app.state_save = state_save;
    app.state_load = state_load;
    return shell_run(&app);
}
