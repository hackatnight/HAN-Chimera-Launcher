/*
 * Genesis / Mega Drive for the P4: gwenesis (shared/cores/gwenesis) on the shared emulator frame.
 * ROMs: /sd/ROMS/GEN/ (.md, .gen, .bin; SMD-interleaved dumps are converted by the core).
 * Saves: /sd/SAVES/GEN/<rom>.sta (states; gwenesis has no battery RAM).
 * Differences from the launcher's genesis app (apps/genesis/genesis_run.c):
 *   - the VDP draws each line as RGB565 straight into the shell's surface (320x240; 224-line games centred,
 *     H32 games 256 wide centred), with the palette as it is on that line: no 8-bit frames, no full-frame
 *     conversion, no video task; mid-frame palette changes show
 *   - sound: YM2612 + PSG run up to each register write (GWENESIS_AUDIO_ACCURATE, so DAC samples play), mixed
 *     and halved to ~26.6 kHz mono, one emulated frame per frame; the shell's audio queue paces the game:
 *     no audio task, no real-time timer loop
 *   - drawing is skipped (at most 2 frames in a row) when less than SKIP_BELOW_MS of sound is queued
 * Buttons as the launcher's app: A = Genesis B, B = C, X or Y = A, Start. X/Y are game buttons, so the
 * in-game menu is L2, R2, L3 or R3 (sim keyboard: E or R).
 * Args: [rom path]. No args = ROM browser.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "emu_shell.h"
#include "esp_heap_caps.h"
#include "m68k.h"
#include "z80inst.h"
#include "ym2612.h"
#include "gwenesis_bus.h"
#include "gwenesis_io.h"
#include "gwenesis_vdp.h"
#include "gwenesis_savestate.h"
#include "gwenesis_sn76489.h"

PAPP_MANIFEST(.id = "hn.genesis", .name = "Genesis", .version = PAPP_APP_VERSION, .main_stack = 49152);

#define SURF_W        320
#define SURF_H        240
#define RATE          (GWENESIS_AUDIO_FREQ_NTSC / 2)   /* 2:1 from the chips' rate */
#define AUDIO_BUF_LEN 1056                              /* PAL frame at the chips' rate */
#define SKIP_BELOW_MS 30
#define SKIP_MAX      2

/* globals the core expects from its front end */
unsigned char *M68K_RAM, *ZRAM;
int16_t *gwenesis_sn76489_buffer, *gwenesis_ym2612_buffer;
int sn76489_index, sn76489_clock, ym2612_index, ym2612_clock;
int scan_line;
extern int zclk, hint_pending, screen_width, screen_height;
extern unsigned char *gwenesis_vdp_regs, *VRAM, *SAT_CACHE;
extern unsigned short gwenesis_vdp_status, *CRAM, *CRAM565, *VSRAM, *fifo;
extern uint8_t *render_buffer, *sprite_buffer, *OPNREGS;
extern unsigned char *ROM_DATA;
extern m68ki_cpu_core *m68k;

static FILE *s_state;                                   /* open state file while saving / loading */
static int s_skips;
static int16_t s_snd[AUDIO_BUF_LEN / 2 + 2];

#ifdef GEN_VDP_THREAD
/* VDP lines drawn on core 1 (GEN_VDP_THREAD, default on; GEN_VDP_THREAD=0 build = all on one core).
 * The CPUs run on, the "gen_vdp" thread draws every line posted so far; gwenesis_vdp_write_memory_16 waits
 * for it before any VDP port write, and the frame ends with all lines drawn, so the picture is exactly the
 * one-core picture. Counters only grow within a frame; both are reset with the renderer idle. */
volatile int gwenesis_vdp_posted, gwenesis_vdp_drawn;
static volatile int s_vdp_sleeping, s_vdp_quit;
static papp_sem_t *s_vdp_sem;
static papp_thread_t *s_vdp_thread;
static uint32_t s_vdp_waits;                            /* waits for the renderer (logged at exit) */

static int vdp_thread(void *arg)
{
    (void)arg;
    for (;;) {
        int d = gwenesis_vdp_drawn;
        if (d != __atomic_load_n(&gwenesis_vdp_posted, __ATOMIC_ACQUIRE)) {
            gwenesis_vdp_render_line(d);
            __atomic_store_n(&gwenesis_vdp_drawn, d + 1, __ATOMIC_RELEASE);
            continue;
        }
        if (s_vdp_quit) break;
        __atomic_store_n(&s_vdp_sleeping, 1, __ATOMIC_SEQ_CST);
        if (d != __atomic_load_n(&gwenesis_vdp_posted, __ATOMIC_SEQ_CST) || s_vdp_quit) {
            /* work came in: take the flag back, unless the poster already did (then its give is coming) */
            if (__atomic_exchange_n(&s_vdp_sleeping, 0, __ATOMIC_SEQ_CST)) continue;
        }
        papp_sem_take(s_vdp_sem, PAPP_WAIT_FOREVER);
    }
    return 0;
}

static void vdp_post(int line)
{
    __atomic_store_n(&gwenesis_vdp_posted, line + 1, __ATOMIC_SEQ_CST);
    if (__atomic_exchange_n(&s_vdp_sleeping, 0, __ATOMIC_SEQ_CST)) papp_sem_give(s_vdp_sem);
}

void gwenesis_vdp_render_wait(void)
{
    s_vdp_waits++;
    while (__atomic_load_n(&gwenesis_vdp_drawn, __ATOMIC_ACQUIRE) != gwenesis_vdp_posted) { }
}

static bool vdp_thread_start(void)
{
    if (!(s_vdp_sem = papp_sem_create(0, 1))) return false;
    papp_thread_cfg_t cfg = { .name = "gen_vdp", .stack_size = 8192, .prio = PAPP_PRIO_HIGH, .core = 1 };
    if (!(s_vdp_thread = papp_thread_create(vdp_thread, NULL, &cfg))) { papp_sem_destroy(s_vdp_sem); s_vdp_sem = NULL; return false; }
    papp_log("Genesis: VDP lines drawn on core 1\n");
    return true;
}

static void vdp_thread_stop(void)
{
    if (!s_vdp_thread) return;
    s_vdp_quit = 1;
    vdp_post(gwenesis_vdp_posted - 1);                  /* wakes it */
    papp_thread_join(s_vdp_thread, PAPP_WAIT_FOREVER, NULL);
    papp_sem_destroy(s_vdp_sem);
    s_vdp_thread = NULL;
}
#endif

#ifdef GEN_FRAMEHASH
/* Regression check (GEN_HASH=1 build): FNV-1a of every drawn picture and of the sound, logged every 60 frames.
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
void gwenesis_io_get_buttons(void) {}                   /* buttons are set once per frame */

/* states: tagged records <key[28], length, data>, the launcher's app's format */
typedef struct { char key[28]; uint32_t length; } svar_t;
SaveState *saveGwenesisStateOpenForRead(const char *name) { (void)name; return (SaveState *)1; }
SaveState *saveGwenesisStateOpenForWrite(const char *name) { (void)name; return (SaveState *)1; }

void saveGwenesisStateGetBuffer(SaveState *state, const char *tag, void *buffer, int length)
{
    (void)state;
    if (!s_state) return;
    long start = ftell(s_state);
    bool wrapped = false;
    svar_t v;
    while (!wrapped || ftell(s_state) < start) {
        if (fread(&v, sizeof v, 1, s_state) != 1) {
            if (wrapped) break;
            fseek(s_state, 0, SEEK_SET);
            wrapped = true;
            continue;
        }
        if (!strncmp(v.key, tag, sizeof v.key)) {
            if (fread(buffer, 1, (int)v.length < length ? v.length : (size_t)length, s_state)) {}
            if ((int)v.length > length) fseek(s_state, (long)v.length - length, SEEK_CUR);
            return;
        }
        fseek(s_state, (long)v.length, SEEK_CUR);
    }
    papp_log("Genesis: state has no '%s'\n", tag);
}

void saveGwenesisStateSetBuffer(SaveState *state, const char *tag, const void *buffer, int length)
{
    (void)state;
    if (!s_state) return;
    svar_t v = { { 0 }, (uint32_t)length };
    strncpy(v.key, tag, sizeof v.key - 1);
    fwrite(&v, sizeof v, 1, s_state);
    fwrite(buffer, 1, (size_t)length, s_state);
}

int saveGwenesisStateGet(SaveState *state, const char *tag)
{
    int v = 0;
    saveGwenesisStateGetBuffer(state, tag, &v, sizeof v);
    return v;
}

void saveGwenesisStateSet(SaveState *state, const char *tag, int value)
{
    saveGwenesisStateSetBuffer(state, tag, &value, sizeof value);
}

/* ── shell hooks ── */
static int state_save(const char *path)
{
    if (!(s_state = fopen(path, "wb"))) return -1;
    gwenesis_save_state();
    int bad = ferror(s_state);
    fclose(s_state);
    s_state = NULL;
    return bad ? -1 : 0;
}

static int state_load(const char *path)
{
    if (!(s_state = fopen(path, "rb"))) return -1;
    gwenesis_load_state();
    fclose(s_state);
    s_state = NULL;
    return 0;
}

static void reset(void) { reset_emulation(); }

static void set_pad(uint32_t b)
{
    static const struct { uint32_t btn; int pad; } map[] = {
        { PAPP_BTN_UP, PAD_UP }, { PAPP_BTN_DOWN, PAD_DOWN }, { PAPP_BTN_LEFT, PAD_LEFT }, { PAPP_BTN_RIGHT, PAD_RIGHT },
        { PAPP_BTN_A, PAD_B }, { PAPP_BTN_B, PAD_C }, { PAPP_BTN_START, PAD_S },
    };
    for (unsigned i = 0; i < sizeof map / sizeof map[0]; i++) {
        if (b & map[i].btn) gwenesis_io_pad_press_button(0, map[i].pad);
        else gwenesis_io_pad_release_button(0, map[i].pad);
    }
    if (b & (PAPP_BTN_X | PAPP_BTN_Y)) gwenesis_io_pad_press_button(0, PAD_A);
    else gwenesis_io_pad_release_button(0, PAD_A);
}

/* One emulated frame, line by line (the launcher's loop). */
static void run_frame(bool draw)
{
    const int lines = REG1_PAL ? LINES_PER_FRAME_PAL : LINES_PER_FRAME_NTSC;
    int hint_counter = gwenesis_vdp_regs[10];
    int system_clock = 0;
    zclk = 0;
#ifdef GEN_VDP_THREAD
    gwenesis_vdp_posted = gwenesis_vdp_drawn = 0;       /* renderer idle: the last frame ended drawn */
#endif
    for (scan_line = 0; scan_line < lines;) {
        system_clock += VDP_CYCLES_PER_LINE;
        m68k_run(system_clock);
        z80_run(system_clock);
        if (draw && scan_line < screen_height) {
#ifdef GEN_VDP_THREAD
            if (s_vdp_thread) vdp_post(scan_line);
            else
#endif
            gwenesis_vdp_render_line(scan_line);
        }

        if (scan_line == 0 || scan_line > screen_height) hint_counter = REG10_LINE_COUNTER;
        if (--hint_counter < 0) {
            if (REG0_LINE_INTERRUPT != 0 && scan_line <= screen_height) {
                hint_pending = 1;
                if ((gwenesis_vdp_status & STATUS_VIRQPENDING) == 0) m68k_update_irq(4);
            }
            hint_counter = REG10_LINE_COUNTER;
        }
        scan_line++;
        if (scan_line == screen_height) {
            if (REG1_VBLANK_INTERRUPT != 0) {
                gwenesis_vdp_status |= STATUS_VIRQPENDING;
                m68k_set_irq(6);
            }
            z80_irq_line(1);
        }
        if (scan_line == screen_height + 1) z80_irq_line(0);
    }
    m68k->cycles -= system_clock;
#ifdef GEN_VDP_THREAD
    if (s_vdp_thread) gwenesis_vdp_render_wait();       /* the frame is complete before it is shown */
#endif

    /* the rest of the frame's sound, then mix PSG + FM and halve the rate (pairs averaged, x 2/3) */
    gwenesis_SN76489_run(system_clock);
    ym2612_run(system_clock);
    const int len = sn76489_index > ym2612_index ? sn76489_index : ym2612_index;
    int n = 0;
    for (int i = 0; i + 1 < len; i += 2, n++) {
        int32_t s0 = (i < sn76489_index ? gwenesis_sn76489_buffer[i] : 0) + (i < ym2612_index ? gwenesis_ym2612_buffer[i] : 0);
        int32_t s1 = (i + 1 < sn76489_index ? gwenesis_sn76489_buffer[i + 1] : 0) + (i + 1 < ym2612_index ? gwenesis_ym2612_buffer[i + 1] : 0);
        int32_t s = ((s0 + s1) / 2) * 2 / 3;
        s_snd[n] = (int16_t)(s > 32767 ? 32767 : s < -32768 ? -32768 : s);
    }
    sn76489_clock = sn76489_index = ym2612_clock = ym2612_index = 0;
    shell_audio(s_snd, n);
#ifdef GEN_FRAMEHASH
    s_hash_a = fnv(s_hash_a, s_snd, (size_t)n * 2);
#endif
}

/* Cheats: 68000 work RAM FF0000-FFFFFF, kept as host-order 16-bit words (byte a at [a ^ 1], FETCH8RAM) */
static int cheat_mem(emu_mem_t *o, int max)
{
    if (!M68K_RAM || max < 1) return 0;
    o[0] = (emu_mem_t){ M68K_RAM, 0xFF0000, 0x10000, EMU_MEM_SWAP16 | EMU_MEM_BE, -1 };
    return 1;
}

static const uint16_t *frame(uint16_t *px, int stride, uint32_t b)
{
    set_pad(b);
    screen_width = REG12_MODE_H40 ? 320 : 256;
    screen_height = REG1_PAL ? 240 : 224;
    gwenesis_vdp_render_config();

    int q = shell_audio_queued_ms();
    bool draw = px && stride >= SURF_W && (q < 0 || q >= SKIP_BELOW_MS || s_skips >= SKIP_MAX);
#ifdef GEN_FRAMEHASH
    draw = px && stride >= SURF_W;                    /* hash runs: every frame drawn (skips follow real-time audio) */
#endif
    s_skips = draw ? 0 : s_skips + 1;
    const int top = (SURF_H - screen_height) / 2, left = (SURF_W - screen_width) / 2;
    gwenesis_vdp_set_output565(draw ? px + top * stride + left : NULL, stride);

    run_frame(draw);
    if (!draw) return NULL;

    /* black outside the picture (the mode may change from frame to frame) */
    if (top) {
        memset(px, 0, (size_t)top * stride * 2);
        memset(px + (top + screen_height) * stride, 0, (size_t)(SURF_H - top - screen_height) * stride * 2);
    }
    if (left)
        for (int y = top; y < top + screen_height; y++) {
            memset(px + y * stride, 0, left * 2);
            memset(px + y * stride + left + screen_width, 0, left * 2);
        }
#ifdef GEN_FRAMEHASH
    for (int y = 0; y < SURF_H; y++) s_hash_v = fnv(s_hash_v, px + y * stride, SURF_W * 2);
    if (++s_hash_n % 60 == 0) papp_log("hash %u: video %08x audio %08x\n", s_hash_n, s_hash_v, s_hash_a);
#endif
    return px;
}

/* Core memory: hot state in FAST SRAM (falls back to PSRAM; GEN_NO_FAST=1 build = all PSRAM, A/B). */
static bool alloc_core(void)
{
#define FAST(p, n) (((p) = heap_caps_calloc(1, (n), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)) != NULL)
    return FAST(m68k, sizeof(m68ki_cpu_core)) && FAST(M68K_RAM, MAX_RAM_SIZE) && FAST(ZRAM, MAX_Z80_RAM_SIZE) &&
           FAST(gwenesis_vdp_regs, REG_SIZE) && FAST(CRAM, CRAM_MAX_SIZE * 2) && FAST(CRAM565, CRAM_MAX_SIZE * 4 * 2) &&
           FAST(VSRAM, VSRAM_MAX_SIZE * 2) && FAST(SAT_CACHE, SAT_CACHE_MAX_SIZE) && FAST(fifo, FIFO_SIZE * 2) &&
           FAST(render_buffer, SCREEN_WIDTH + PIX_OVERFLOW * 2) && FAST(sprite_buffer, SCREEN_WIDTH + PIX_OVERFLOW * 2) &&
           FAST(ym2612, sizeof(YM2612)) && FAST(OPNREGS, 512) &&
           FAST(gwenesis_sn76489_buffer, AUDIO_BUF_LEN * 2) && FAST(gwenesis_ym2612_buffer, AUDIO_BUF_LEN * 2) &&
           FAST(VRAM, VRAM_MAX_SIZE);
#undef FAST
}

/* The launcher's genesis app kept its state as /sd/SAVES/genesis/<rom>.sav: moved to GEN/<rom>.sta once. */
static void migrate_old_state(const char *rom)
{
    char old[300], sta[300];
    const char *base = strrchr(rom, '/');
    base = base ? base + 1 : rom;
    const char *dot = strrchr(base, '.');
    snprintf(old, sizeof old, "/sd/SAVES/genesis/%.*s.sav", dot ? (int)(dot - base) : (int)strlen(base), base);
    shell_path(sta, sizeof sta, ".sta");
    FILE *f = fopen(sta, "rb");
    if (f) { fclose(f); return; }
    if (rename(old, sta) == 0) papp_log("Genesis: old state moved to %s\n", sta);
}

int main(int argc, char **argv)
{
    static const emu_system_t sys[] = { { "Genesis", "GEN", ".md,.gen,.bin" } };
    char rom[256];
    if (shell_pick(argc, argv, "Genesis", sys, 1, ".md,.gen,.bin", rom, sizeof rom) < 0) return 0;
    if (!alloc_core()) return shell_message("Not enough memory for the Genesis core.");

    long n = 0;
    uint8_t *data = shell_read_file(rom, &n);
    if (!data) return shell_message("Can't read this ROM.");
    if (n > MAX_ROM_SIZE || n < 0x200) { papp_free(data); return shell_message("This isn't a Genesis ROM (8 MB at most)."); }
    load_cartridge(data, (size_t)n);                     /* the core keeps the buffer (ROM_DATA) */
    power_on();
    reset_emulation();

    shell_saves("GEN", rom);
    migrate_old_state(rom);
    papp_log("Genesis: %ld KB ROM, internal SRAM free after the core: %u KB\n", n / 1024,
             (unsigned)(papp_mem_free_size(PAPP_MEM_FAST) / 1024));

    static emu_shell_t app;
    app.name = "Genesis";
    app.width = SURF_W;
    app.height = SURF_H;
    app.sharp = "sharp 2x";
    app.menu_buttons = PAPP_BTN_L2 | PAPP_BTN_R2 | PAPP_BTN_L3 | PAPP_BTN_R3;
    app.audio_rate = RATE;
    app.audio_channels = 1;
    app.frame = frame;
    app.cheat_mem = cheat_mem;
    app.reset = reset;
    app.state_save = state_save;
    app.state_load = state_load;
#ifdef GEN_VDP_THREAD
    if (!vdp_thread_start()) papp_log("Genesis: no VDP thread, lines drawn on this core\n");
#endif
    int r = shell_run(&app);
#ifdef GEN_VDP_THREAD
    vdp_thread_stop();
    papp_log("Genesis: %u VDP waits (incl. one per drawn frame)\n", (unsigned)s_vdp_waits);
#endif
    return r;
}
