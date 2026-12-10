/*
 * ZX Spectrum for the P4: Fuse (shared/cores/fuse, libretro's fuse-libretro with its own glue replaced by
 * src/p4_fuse.c) on the shared emulator frame (shared/frontend).
 * Content: /sd/ROMS/SPECTRUM/ (one folder per game): tapes .tap/.tzx/.pzx/.csw (loaded by Fuse's auto-load,
 * fast), snapshots .z80/.sna/.szx/.sp/.snp/.slt (.z80 + level data), +3 disks .dsk, .udi
 * disks (+3 or TR-DOS), TR-DOS disks .trd/.scl (need trdos.rom in
 * /sd/ROMS/SPECTRUM), Interface 2 cartridges .rom. 48K by default; 128K when a tape asks for it (TZX
 * hardware block, "128" in the name); snapshots pick their own machine; .dsk = +3.
 * States: /sd/SAVES/SPECTRUM/<game>.sta (SZX). The launcher's old spectrum app (Spectemu, 48K .z80/.sna only)
 * kept /sd/SAVES/spectrum/<file>.sav (a .z80 snapshot): moved to .sta once and loaded as a .z80.
 * Differences from the old app (apps/spectrum, Spectemu):
 *   - 48K, 128K, +2, +2A/+3, Pentagon-class TR-DOS via Beta 128; tapes, disks, cartridges (old: 48K snapshots)
 *   - Fuse draws 8-pixel chunks straight into the surface, only those that differ from what that buffer
 *     shows (no 150 KB frame, no 2 x 150 KB display buffers, no video task)
 *   - sound: beeper + AY through Fuse's band-limited synthesis, 31.25 kHz mono, one frame per frame
 * Buttons: d-pad = joystick (Kempston; Display menu: Sinclair 1/2, Cursor, QAOP), A = fire, B = up,
 * Start = ENTER, Select = SPACE, R1 = 1, R2 = 0, L1 = on-screen keyboard. Menu: X or Y.
 * USB keyboard: types (Shift = CAPS SHIFT, Ctrl/Alt = SYMBOL SHIFT, arrows, Backspace).
 * Args: [file]. No args = browser.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <dirent.h>
#include "emu_shell.h"
#include "font8x16.h"
#include "p4_fuse.h"
#include "memory_pages.h"
#include "input.h"
#include "peripherals/joystick.h"

PAPP_MANIFEST(.id = "hn.zx", .name = "ZX Spectrum", .version = PAPP_APP_VERSION, .main_stack = 65536);

#define W        P4_FUSE_W
#define H        P4_FUSE_H
#define SYS_DIR  "/sd/ROMS/SPECTRUM"
#define K_CS     INPUT_KEY_Shift_L
#define K_SS     INPUT_KEY_Control_R

static uint8_t *s_data;
static uint32_t s_last;
static int16_t s_snd[2048];
static int s_snd_n;

static void sound_sink(const int16_t *s, int n)
{
    if (n > (int)(sizeof s_snd / 2) - s_snd_n) n = (int)(sizeof s_snd / 2) - s_snd_n;
    memcpy(s_snd + s_snd_n, s, n * 2);
    s_snd_n += n;
}

/* ── joystick type (Display menu) ── */
enum { J_KEMPSTON, J_SINCLAIR1, J_SINCLAIR2, J_CURSOR, J_QAOP, J_N };
static const char *const s_jname[J_N] = { "Kempston", "Sinclair 1", "Sinclair 2", "Cursor", "QAOP + Space" };
static const int s_jtype[J_N] = { JOYSTICK_TYPE_KEMPSTON, JOYSTICK_TYPE_SINCLAIR_1, JOYSTICK_TYPE_SINCLAIR_2,
                                  JOYSTICK_TYPE_CURSOR, JOYSTICK_TYPE_NONE };
static int s_joy = J_KEMPSTON;

static const char *display_item(int next)
{
    static char b[40];
    if (next) {
        s_joy = (s_joy + 1) % J_N;
        p4_fuse_set_joystick(s_jtype[s_joy]);
    }
    snprintf(b, sizeof b, "Joystick: %s", s_jname[s_joy]);
    return b;
}

/* ── USB keyboard ── */
static uint16_t s_kbd[6];                       /* Fuse keys held, by the keyboard */
static uint8_t s_kbd_code[6];
static int s_kbd_n;

static uint16_t hid_key(const papp_input_event_t *ev)
{
    uint8_t c = ev->code;
    if (c >= 0x04 && c <= 0x1d) return INPUT_KEY_a + (c - 0x04);
    if (c >= 0x1e && c <= 0x26) return INPUT_KEY_0 + 1 + (c - 0x1e);
    switch (c) {
    case 0x27: return INPUT_KEY_0;
    case 0x28: return INPUT_KEY_Return;
    case 0x2a: return INPUT_KEY_BackSpace;
    case 0x2c: return INPUT_KEY_space;
    case 0x4f: return INPUT_KEY_Right;
    case 0x50: return INPUT_KEY_Left;
    case 0x51: return INPUT_KEY_Down;
    case 0x52: return INPUT_KEY_Up;
    case 0xe1: case 0xe5: return K_CS;          /* shifts */
    case 0xe0: case 0xe4: case 0xe2: case 0xe6: return K_SS;   /* ctrl, alt */
    }
    return 0;
}

static void keyboard(void)
{
    papp_input_event_t ev;
    while (papp_input_poll_event(&ev)) {
        if (ev.type == PAPP_EV_KEY_DOWN) {
            uint16_t k = hid_key(&ev);
            if (k && s_kbd_n < 6) { s_kbd[s_kbd_n] = k; s_kbd_code[s_kbd_n++] = ev.code; }
        } else if (ev.type == PAPP_EV_KEY_UP) {
            for (int i = 0; i < s_kbd_n; i++)
                if (s_kbd_code[i] == ev.code) {
                    s_kbd_n--;
                    s_kbd[i] = s_kbd[s_kbd_n];
                    s_kbd_code[i] = s_kbd_code[s_kbd_n];
                    break;
                }
        }
    }
}

/* ── on-screen keyboard: the Spectrum's own 40 keys; CAPS / SYMBOL SHIFT latch until the next key ── */
#define VKB_COLS 10
#define VKB_ROWS 4
#define VKB_W    30
#define VKB_H    16
#define VKB_X    ((W - VKB_COLS * VKB_W) / 2)
#define VKB_Y    (H - VKB_ROWS * VKB_H - 6)
static const char *const s_vkb_label[VKB_ROWS][VKB_COLS] = {
    { "1","2","3","4","5","6","7","8","9","0" },
    { "Q","W","E","R","T","Y","U","I","O","P" },
    { "A","S","D","F","G","H","J","K","L","EN" },
    { "CS","Z","X","C","V","B","N","M","SS","SP" },
};
static const uint16_t s_vkb_key[VKB_ROWS][VKB_COLS] = {
    { '1','2','3','4','5','6','7','8','9','0' },
    { 'q','w','e','r','t','y','u','i','o','p' },
    { 'a','s','d','f','g','h','j','k','l',INPUT_KEY_Return },
    { K_CS,'z','x','c','v','b','n','m',K_SS,INPUT_KEY_space },
};
static bool s_vkb, s_vkb_cs, s_vkb_ss, s_vkb_was;
static int s_vkb_row, s_vkb_col, s_vkb_delay, s_vkb_hold;
static uint16_t s_vkb_down;                     /* the key being typed (held a few frames) */

static void fill(uint16_t *px, int stride, int x, int y, int w, int h, uint16_t c)
{
    for (int r = y; r < y + h; r++)
        for (int i = x; i < x + w; i++) px[r * stride + i] = c;
}

static void text(uint16_t *px, int stride, int x, int y, const char *s, uint16_t c)   /* 8x16 font, every 2nd row */
{
    for (; *s; s++, x += 8) {
        if (*s < 32 || *s > 126 || x < 0 || x + 8 > W) continue;
        const uint8_t *g = FONT_8x16[*s - 32];
        for (int r = 0; r < 8; r++)
            for (int b = 0; b < 8; b++)
                if (g[r * 2 + 1] & (0x80 >> b)) px[(y + r) * stride + x + b] = c;
    }
}

static void vkb_draw(uint16_t *px, int stride)
{
    fill(px, stride, VKB_X - 4, VKB_Y - 4, VKB_COLS * VKB_W + 8, VKB_ROWS * VKB_H + 8, 0);
    for (int r = 0; r < VKB_ROWS; r++)
        for (int c = 0; c < VKB_COLS; c++) {
            int k = s_vkb_key[r][c], x = VKB_X + c * VKB_W, y = VKB_Y + r * VKB_H;
            bool sel = r == s_vkb_row && c == s_vkb_col;
            bool on = (k == K_CS && s_vkb_cs) || (k == K_SS && s_vkb_ss);
            uint16_t bg = sel ? 0xffe0 : on ? 0x07e0 : 0x0010, fg = sel || on ? 0 : 0xffff;
            fill(px, stride, x, y, VKB_W, VKB_H, 0x4208);
            fill(px, stride, x + 1, y + 1, VKB_W - 2, VKB_H - 2, bg);
            const char *l = s_vkb_label[r][c];
            text(px, stride, x + (VKB_W - 8 * (int)strlen(l)) / 2, y + 4, l, fg);
        }
}

/* d-pad moves, A types (the key is down while A is held, at least 4 frames, with the latched shifts), B closes */
static void vkb_input(uint32_t b, uint32_t down, p4_input_t *in)
{
    if (s_vkb_delay > 0) s_vkb_delay--;
    if (!s_vkb_delay) {
        int dr = (b & PAPP_BTN_DOWN ? 1 : 0) - (b & PAPP_BTN_UP ? 1 : 0);
        int dc = (b & PAPP_BTN_RIGHT ? 1 : 0) - (b & PAPP_BTN_LEFT ? 1 : 0);
        if (dr || dc) {
            s_vkb_row = (s_vkb_row + dr + VKB_ROWS) % VKB_ROWS;
            s_vkb_col = (s_vkb_col + dc + VKB_COLS) % VKB_COLS;
            s_vkb_delay = 8;
        }
    }
    if (down & PAPP_BTN_B) { s_vkb = s_vkb_cs = s_vkb_ss = false; return; }
    if (down & PAPP_BTN_A) {
        uint16_t k = s_vkb_key[s_vkb_row][s_vkb_col];
        if (k == K_CS) s_vkb_cs = !s_vkb_cs;
        else if (k == K_SS) s_vkb_ss = !s_vkb_ss;
        else { s_vkb_down = k; s_vkb_hold = 4; }
    }
    if (s_vkb_down && (b & PAPP_BTN_A) && s_vkb_hold < 1) s_vkb_hold = 1;
    if (s_vkb_hold > 0) {
        if (s_vkb_cs) in->keys[in->nkeys++] = K_CS;
        if (s_vkb_ss) in->keys[in->nkeys++] = K_SS;
        in->keys[in->nkeys++] = s_vkb_down;
        if (--s_vkb_hold == 0 && !(b & PAPP_BTN_A)) { s_vkb_cs = s_vkb_ss = false; s_vkb_down = 0; }
    }
}

/* ── shell hooks ── */
static uint16_t *s_buf[2];
static int64_t s_t_last;

static int buffer_index(uint16_t *px)
{
    for (int i = 0; i < 2; i++) if (s_buf[i] == px) return i;
    for (int i = 0; i < 2; i++) if (!s_buf[i]) { s_buf[i] = px; return i; }
    s_buf[0] = px;                                  /* a new surface: start over */
    s_buf[1] = NULL;
    p4_fuse_redraw();
    return 0;
}

static void add_key(p4_input_t *in, uint16_t k)
{
    if (in->nkeys < (int)(sizeof in->keys / sizeof in->keys[0])) in->keys[in->nkeys++] = k;
}

/* Cheats: RAM 4000-FFFF as paged in now (128K banks move with the paging), 2 KB pages merged into runs */
static int cheat_mem(emu_mem_t *o, int max)
{
    int n = 0;
    for (int i = 0x4000 / MEMORY_PAGE_SIZE; i < MEMORY_PAGES_IN_64K; i++) {
        const memory_page *m = &memory_map_write[i];
        uint32_t a = (uint32_t)i * MEMORY_PAGE_SIZE;
        if (!m->page || !m->writable) continue;
        if (n && o[n - 1].base + o[n - 1].size == a && o[n - 1].p + o[n - 1].size == m->page) { o[n - 1].size += MEMORY_PAGE_SIZE; continue; }
        if (n >= max) break;
        o[n++] = (emu_mem_t){ m->page, a, MEMORY_PAGE_SIZE, 0, -1 };
    }
    return n;
}

static const uint16_t *frame(uint16_t *px, int stride, uint32_t b)
{
    uint32_t down = b & ~s_last;
    s_last = b;
    keyboard();
    if (down & PAPP_BTN_L1) { s_vkb = !s_vkb; s_vkb_cs = s_vkb_ss = false; }

    p4_input_t in = { 0 };
    uint32_t pad = s_vkb ? 0 : b;
    if (s_vkb) vkb_input(b, down, &in);
    uint32_t joy = (pad & (PAPP_BTN_UP | PAPP_BTN_B) ? 1 : 0) | (pad & PAPP_BTN_DOWN ? 2 : 0) |
                   (pad & PAPP_BTN_LEFT ? 4 : 0) | (pad & PAPP_BTN_RIGHT ? 8 : 0) | (pad & PAPP_BTN_A ? 16 : 0);
    if (s_joy == J_QAOP) {
        static const uint16_t qaop[5] = { 'q', 'a', 'o', 'p', INPUT_KEY_space };
        for (int i = 0; i < 5; i++) if (joy & (1u << i)) add_key(&in, qaop[i]);
        joy = 0;
    }
    in.joy = joy;
    if (pad & PAPP_BTN_START) add_key(&in, INPUT_KEY_Return);
    if (pad & PAPP_BTN_SELECT) add_key(&in, INPUT_KEY_space);
    if (pad & PAPP_BTN_R1) add_key(&in, '1');
    if (pad & PAPP_BTN_R2) add_key(&in, '0');
    for (int i = 0; i < s_kbd_n; i++) add_key(&in, s_kbd[i]);
    p4_input = in;

    /* an overlay (keyboard, stats, a menu) was drawn into the surface: redraw what it covered */
    int64_t now = papp_time_us();
    if (s_vkb || s_vkb_was || now - s_t_last > 100000) p4_fuse_redraw();
    s_vkb_was = s_vkb;

    s_snd_n = 0;
    int buf = buffer_index(px);
    /* while a tape loads flat out (no sound), run frames for up to 15 ms and show the last */
    while (p4_fuse_frame(px, stride, buf) && papp_time_us() - now < 15000) {}
    s_t_last = papp_time_us();
    if (s_vkb) vkb_draw(px, stride);
    if (s_snd_n) shell_audio(s_snd, s_snd_n);
    return px;
}

/* ── tape sides / disks: files in the game's folder whose names differ only in "(Side B)", "(Tape 2 of 3)",
   "(Part 1 of 2)", "(Disk 2 of 2)" tags and [flags], with the same extension; the menu steps through them in
   name order ── */
#define MEDIA_MAX 8
static char s_media[MEDIA_MAX][256];
static int s_media_n, s_media_i;
static char s_dir[256];

static int media_tag(const char *p)             /* p at '(': length of a side/part tag, else 0 */
{
    static const char *const w[] = { "Side ", "Part ", "Tape ", "Disk " };
    for (int i = 0; i < 4; i++)
        if (!strncasecmp(p + 1, w[i], 5)) {
            const char *e = strchr(p, ')');
            return e ? (int)(e - p + 1) : 0;
        }
    return 0;
}

static void media_key(const char *name, char *key, size_t n, char *tags, size_t tn)   /* name without tags */
{
    size_t k = 0, t = 0;
    for (const char *p = name; *p && k + 1 < n; ) {
        int l = *p == '(' ? media_tag(p) : 0;
        if (l) {
            if (tags && t + l < tn) { if (t) tags[t++] = ' '; memcpy(tags + t, p + 1, l - 2); t += l - 2; }
            p += l;
            continue;
        }
        if (*p == '[' && strchr(p, ']')) {      /* dump flags ("[SpeedLock 7]") often differ between sides */
            p = strchr(p, ']') + 1;
            continue;
        }
        key[k++] = (char)tolower((unsigned char)*p++);
    }
    key[k] = 0;
    if (tags) tags[t] = 0;
}

static void media_scan(const char *rom)
{
    const char *slash = strrchr(rom, '/');
    if (!slash) return;
    snprintf(s_dir, sizeof s_dir, "%.*s", (int)(slash - rom), rom);
    char key[256], tags[64], k2[256];
    media_key(slash + 1, key, sizeof key, tags, sizeof tags);
    if (!tags[0]) return;                       /* not a multi-part file */
    DIR *d = opendir(s_dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL && s_media_n < MEDIA_MAX) {
        media_key(e->d_name, k2, sizeof k2, NULL, 0);
        if (!strcmp(k2, key)) snprintf(s_media[s_media_n++], sizeof s_media[0], "%s", e->d_name);
    }
    closedir(d);
    for (int i = 1; i < s_media_n; i++)         /* name order */
        for (int j = i; j > 0 && strcasecmp(s_media[j - 1], s_media[j]) > 0; j--) {
            char t[256];
            memcpy(t, s_media[j], sizeof t); memcpy(s_media[j], s_media[j - 1], sizeof t); memcpy(s_media[j - 1], t, sizeof t);
        }
    for (int i = 0; i < s_media_n; i++) if (!strcmp(s_media[i], slash + 1)) s_media_i = i;
    if (s_media_n < 2) s_media_n = 0;
}

static const char *media_item(int next)
{
    static char b[96];
    if (s_media_n < 2) return NULL;
    int j = (s_media_i + 1) % s_media_n;
    if (next) {
        char path[520];
        snprintf(path, sizeof path, "%s/%s", s_dir, s_media[j]);
        long size = 0;
        uint8_t *d = shell_read_file(path, &size);
        if (!d || size <= 0 || p4_fuse_insert(path, d, (size_t)size)) {
            if (d) papp_free(d);
            shell_message("Can't read this file.");
            return NULL;
        }
        papp_free(s_data);                      /* Fuse copied the old one when it was opened */
        s_data = d;
        s_media_i = j;
        papp_log("Spectrum: inserted %s\n", path);
        return NULL;
    }
    char t1[64], t2[64], k[256];
    media_key(s_media[s_media_i], k, sizeof k, t1, sizeof t1);
    media_key(s_media[j], k, sizeof k, t2, sizeof t2);
    const char *ext = strrchr(s_media[j], '.');
    int disk = ext && (!strcasecmp(ext, ".dsk") || !strcasecmp(ext, ".trd") || !strcasecmp(ext, ".scl") || !strcasecmp(ext, ".udi"));
    snprintf(b, sizeof b, "%s: %s > %s", disk ? "Disk" : "Tape", t1, t2);
    return b;
}

static int state_save(const char *path)
{
    const uint8_t *d;
    size_t n;
    if (p4_fuse_state_save(&d, &n)) return -1;
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    int r = fwrite(d, 1, n, f) == n ? 0 : -1;
    if (fclose(f) != 0) r = -1;
    return r;
}

static int state_load(const char *path)
{
    long n = 0;
    uint8_t *d = shell_read_file(path, &n);
    if (!d) return -1;
    int r = n > 0 ? p4_fuse_state_load(d, (size_t)n) : -1;
    papp_free(d);
    if (r) papp_log("Spectrum: bad state %s\n", path);
    s_buf[0] = s_buf[1] = NULL;
    return r;
}

static void reset(void) { p4_fuse_reset(); }

/* the launcher's spectrum app: /sd/SAVES/spectrum/<file>.sav, a .z80 snapshot (FAT: same folder as SPECTRUM) */
static void move_old_state(const char *rom, const char *sta)
{
    FILE *f = fopen(sta, "rb");
    if (f) { fclose(f); return; }
    const char *base = strrchr(rom, '/');
    char old[300];
    snprintf(old, sizeof old, "/sd/SAVES/SPECTRUM/%s.sav", base ? base + 1 : rom);
    if (rename(old, sta) == 0) papp_log("Spectrum: moved %s -> %s\n", old, sta);
}

static const char *title(void) { return p4_fuse_machine_name(); }

static emu_shell_t app;

int main(int argc, char **argv)
{
    static const emu_system_t sys[] = {
        { "ZX Spectrum", "SPECTRUM", ".tap,.tzx,.pzx,.csw,.z80,.sna,.szx,.sp,.snp,.slt,.dsk,.udi,.trd,.scl,.rom", "trdos.rom" } };
    char rom[256];
    if (shell_pick(argc, argv, "ZX Spectrum", sys, 1, sys[0].exts, rom, sizeof rom) < 0) return 0;

    long size = 0;
    s_data = shell_read_file(rom, &size);              /* kept: Fuse reads the content from it */
    if (!s_data || size <= 0) return shell_message("Can't read this file.");
    p4_fuse_sound = sound_sink;
    char err[160];
    if (p4_fuse_load(rom, s_data, (size_t)size, SYS_DIR, err, sizeof err)) return shell_message(err);

    media_scan(rom);
    shell_saves("SPECTRUM", rom);
    char sta[300];
    shell_path(sta, sizeof sta, ".sta");
    move_old_state(rom, sta);
    papp_log("Spectrum: %s, %s, %ld B\n", rom, p4_fuse_machine_name(), size);

    app.name = "ZX Spectrum";
    app.width = W;
    app.height = H;
    app.sharp = "sharp 2x";
    app.audio_rate = P4_FUSE_RATE;
    app.audio_channels = 1;
    app.frame = frame;
    app.cheat_mem = cheat_mem;
    app.title = title;
    app.display_item = display_item;
    app.reset = reset;
    app.state_save = state_save;
    app.state_load = state_load;
    app.media_item = media_item;
    return shell_run(&app);
}
