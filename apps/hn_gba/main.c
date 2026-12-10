/*
 * GBA for the P4: gpSP (shared/cores/gpsp, midworld's fork with a RISC-V JIT) through its libretro interface,
 * on the shared emulator frame (shared/frontend).
 *   video  240x160 RGB565: gpSP's own frame goes to the surface (present_ext), skipped frames aren't shown
 *   audio  32768 Hz stereo; gpSP skips drawing (at most 2 frames in a row) when less than 30 ms is queued
 *   JIT    executable PSRAM from the launcher (papp_code_alloc); the first 64 KB of RAM code in internal SRAM.
 *          The PC sim builds the interpreter (no GPSP_RV32_JIT).
 *   ROM    up to (free PSRAM - 7 MB) in memory, the rest paged from the card
 *   saves  /sd/SAVES/GBA/<rom>.sav (battery), .sta (state); BIOS /sd/ROMS/GBA/gba_bios.bin if present, else gpSP's open BIOS
 *   debug  files in /sd/SAVES/GBA: nojit, nofastjit (present = on), romlimit, maxskip (a number)
 * Args: [rom path]. No args = ROM browser in /sd/ROMS/GBA.
 */
#include "emu_shell.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "libretro.h"
#include "gpsp_rv32_platform.h"

PAPP_MANIFEST(.id = "hn.gba", .name = "GBA", .version = PAPP_APP_VERSION, .main_stack = 65536);

#define RATE        32768
#define SAVE_DIR    "/sd/SAVES/GBA"
#define SYSTEM_DIR  "/sd/ROMS/GBA"
#define SKIP_BELOW_MS 30                                 /* less sound queued than this: skip drawing */

bool gpsp_set_rom_buffer_limit(unsigned mib);            /* gba_memory.c */
extern uint32_t gpsp_frameskip_max;                      /* libretro.c */

/* A debug switch file in SAVE_DIR: -1 = absent, else the number in it (0 if none) */
static int switch_file(const char *name)
{
    char path[64];
    snprintf(path, sizeof path, SAVE_DIR "/%s", name);
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    char num[12] = { 0 };
    fread(num, 1, sizeof num - 1, f);
    fclose(f);
    return atoi(num);
}

/* ── JIT memory (board only) ── */
#if defined(GPSP_RV32_JIT)
static unsigned s_code_bytes;
static bool s_nojit, s_nofastjit;

static void *exec_alloc(size_t alignment, size_t size)
{
    (void)alignment;                                     /* 64 KB pages: aligned enough */
    void *p = s_nojit ? NULL : papp_code_alloc(size);
    if (p) s_code_bytes += size;
    return p;
}

/* First RAM-code chunk (IWRAM loops) in internal SRAM: instruction fetch from PSRAM stalls the core. */
PAPP_FAST_BSS static uint8_t s_fast_code[64 * 1024] __attribute__((aligned(64)));
void *gpsp_rv32_fast_ram_chunk(void)
{
    if (s_nojit || s_nofastjit || papp_code_sync(s_fast_code, 64) != PAPP_E_OK) return NULL;
    return s_fast_code;
}

static void exec_free(void *code) { if (code != s_fast_code) papp_code_free(code); }
static bool exec_publish(void *code, size_t size) { return papp_code_sync(code, size) == PAPP_E_OK; }
static void jit_vlog(gpsp_rv32_log_level level, const char *tag, const char *fmt, va_list ap)
{
    char line[160];
    vsnprintf(line, sizeof line, fmt, ap);
    papp_log("GBA %s%s: %s\n", level == GPSP_RV32_LOG_WARN ? "warning " : "", tag ? tag : "jit", line);
}
static const struct gpsp_rv32_platform_ops s_platform = { exec_alloc, exec_free, exec_publish, jit_vlog };

static void jit_setup(void)
{
    s_nojit = switch_file("nojit") >= 0;
    s_nofastjit = switch_file("nofastjit") >= 0;
    gpsp_rv32_set_platform(&s_platform);
}
static retro_perf_tick_t perf_counter(void) { uint32_t c; __asm__ volatile("rdcycle %0" : "=r"(c)); return c; }
#else
static unsigned s_code_bytes;
static void jit_setup(void) { }
static retro_perf_tick_t perf_counter(void) { return (retro_perf_tick_t)papp_time_us(); }
#endif

/* ── libretro callbacks ── */
static const struct { const char *key, *value; } s_options[] = {
    { "gpsp_bios", "auto" },                 /* the real BIOS if it's on the card */
    { "gpsp_boot_mode", "game" },
    { "gpsp_sound_rate", "32768" },
    { "gpsp_frameskip", "auto" },            /* skip drawing when the sound runs low */
    { "gpsp_color_correction", "disabled" },
    { "gpsp_frame_mixing", "disabled" },
    { "gpsp_rtc", "auto" },
    { "gpsp_rumble", "disabled" },
    { "gpsp_serial", "disabled" },
    { "gpsp_sprlim", "enabled" },
    { "gpsp_drc", "enabled" },
};

static void core_log(enum retro_log_level level, const char *fmt, ...)
{
    if (level < RETRO_LOG_INFO) return;
    char line[200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    size_t n = strlen(line);
    papp_log("gpSP: %s%s", line, n && line[n - 1] == '\n' ? "" : "\n");
}

static retro_time_t perf_usec(void)                     { return papp_time_us(); }
static uint64_t perf_cpu_features(void)                 { return 0; }
static void perf_log(void)                              { }
static void perf_register(struct retro_perf_counter *c) { c->registered = true; }
static void perf_start(struct retro_perf_counter *c)    { (void)c; }
static void perf_stop(struct retro_perf_counter *c)     { (void)c; }

static retro_audio_buffer_status_callback_t s_audio_status;   /* gpSP's frameskip input */

static bool environment(unsigned cmd, void *data)
{
    switch (cmd) {
    case RETRO_ENVIRONMENT_SET_AUDIO_BUFFER_STATUS_CALLBACK: {
        const struct retro_audio_buffer_status_callback *cb = data;
        s_audio_status = cb ? cb->callback : NULL;
        return true;
    }
    case RETRO_ENVIRONMENT_GET_VARIABLE: {
        struct retro_variable *v = data;
        for (size_t i = 0; i < sizeof s_options / sizeof s_options[0]; i++)
            if (!strcmp(v->key, s_options[i].key)) { v->value = s_options[i].value; return true; }
        v->value = NULL;
        return false;
    }
    case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
        *(bool *)data = false;
        return true;
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
        return *(enum retro_pixel_format *)data == RETRO_PIXEL_FORMAT_RGB565;
    case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
    case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
        *(const char **)data = cmd == RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY ? SYSTEM_DIR : SAVE_DIR;
        return true;
    case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
        ((struct retro_log_callback *)data)->log = core_log;
        return true;
    case RETRO_ENVIRONMENT_GET_PERF_INTERFACE: {
        struct retro_perf_callback *p = data;
        p->get_time_usec = perf_usec;
        p->get_cpu_features = perf_cpu_features;
        p->get_perf_counter = perf_counter;
        p->perf_register = perf_register;
        p->perf_start = perf_start;
        p->perf_stop = perf_stop;
        p->perf_log = perf_log;
        return true;
    }
    case RETRO_ENVIRONMENT_SET_MESSAGE: {
        const struct retro_message *m = data;
        if (m && m->msg) papp_log("gpSP: %s\n", m->msg);
        return true;
    }
    case RETRO_ENVIRONMENT_GET_INPUT_BITMASKS:
    case RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS:
    case RETRO_ENVIRONMENT_SET_MEMORY_MAPS:
    case RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO:
        return true;
    default:
        return false;
    }
}

static const uint16_t *s_out;                           /* this frame's picture, NULL = skipped */
static void video_refresh(const void *data, unsigned w, unsigned h, size_t pitch)
{
    (void)h;
    s_out = data && pitch == w * 2 ? data : NULL;       /* gpSP: pitch 240 */
}
static size_t audio_batch(const int16_t *data, size_t frames) { shell_audio(data, (int)frames); return frames; }
static void audio_sample(int16_t l, int16_t r) { int16_t s[2] = { l, r }; shell_audio(s, 1); }

static uint16_t s_buttons;                              /* RETRO_DEVICE_ID_JOYPAD_* bits */
static void input_poll(void) { }
static int16_t input_state(unsigned port, unsigned device, unsigned index, unsigned id)
{
    (void)index;
    if (port || device != RETRO_DEVICE_JOYPAD) return 0;
    if (id == RETRO_DEVICE_ID_JOYPAD_MASK) return (int16_t)s_buttons;
    return id < 16 ? (s_buttons >> id) & 1 : 0;
}

/* ── shell hooks ── */
#if defined(GPSP_BENCHMARK)
/* Profiling build (GBA_BENCH=1 python apps/hn_gba/build.py; from the launcher's gba_run.c): where a
 * frame's time goes, summed over 5 s. CPU cycles per us from the chip: 400 MHz on v3.x, 360 on v1.x */
#include "gpsp_benchmark.h"
static struct { uint64_t cycles[GPSP_BENCHMARK_TIMING_BUCKET_COUNT]; uint32_t enters[GPSP_BENCHMARK_TIMING_BUCKET_COUNT];
                uint64_t instret[GPSP_BENCHMARK_TIMING_BUCKET_COUNT];
                uint64_t exec_us, audio_us, video_us; uint32_t frames; } s_bench;
static unsigned s_bench_mhz = 360;

#if defined(GPSP_BENCHMARK_INSTRET)
static uint32_t read_instret(void) { uint32_t n; __asm__ volatile("rdinstret %0" : "=r"(n)); return n; }
#endif

static void bench_frame(void)
{
    struct gpsp_benchmark_frame f;
    gpsp_benchmark_get_last_frame(&f);
    for (int i = 0; i < GPSP_BENCHMARK_TIMING_BUCKET_COUNT; i++) {
        s_bench.cycles[i] += f.cpu.cycles[i];
        s_bench.enters[i] += f.cpu.enters[i];
        s_bench.instret[i] += f.cpu.instret[i];
    }
    s_bench.exec_us += f.execute_us;
    s_bench.audio_us += f.audio_us;
    s_bench.video_us += f.video_us;
    s_bench.frames++;
}

static void bench_print(void)
{
    static const char *const name[GPSP_BENCHMARK_TIMING_BUCKET_COUNT] = { "cpu", "sched", "timer", "dma", "sound",
                                                                         "scanline", "vsetup" };
    if (!s_bench.frames) return;
    char line[256];
    int n = snprintf(line, sizeof(line), "GBA bench/frame: exec %u us (", (unsigned)(s_bench.exec_us / s_bench.frames));
    for (int i = 0; i < GPSP_BENCHMARK_TIMING_BUCKET_COUNT && n < (int)sizeof(line); i++)
        n += snprintf(line + n, sizeof(line) - n, "%s%s %u us x%u", i ? ", " : "", name[i],
                      (unsigned)(s_bench.cycles[i] / s_bench_mhz / s_bench.frames), (unsigned)(s_bench.enters[i] / s_bench.frames));
    if (n < (int)sizeof(line))
        snprintf(line + n, sizeof(line) - n, "), audio %u us, video %u us",
                 (unsigned)(s_bench.audio_us / s_bench.frames), (unsigned)(s_bench.video_us / s_bench.frames));
    papp_log("%s\n", line);
#if defined(GPSP_BENCHMARK_INSTRET)
    papp_log("GBA bench/frame: cpu %u instructions in %u cycles (IPC x100 %u), scanline IPC x100 %u\n",
             (unsigned)(s_bench.instret[0] / s_bench.frames), (unsigned)(s_bench.cycles[0] / s_bench.frames),
             (unsigned)(s_bench.instret[0] * 100 / (s_bench.cycles[0] + 1)),
             (unsigned)(s_bench.instret[5] * 100 / (s_bench.cycles[5] + 1)));
#endif

    /* the JIT engine: per frame, from the change since the last print */
    static struct gpsp_benchmark_engine prev;
    static struct gpsp_benchmark_engine e;
    gpsp_benchmark_get_engine(&e);
    unsigned f = s_bench.frames;
#define D(x) ((unsigned)((e.x - prev.x) / f))
#define US(x) ((unsigned)((e.x - prev.x) / s_bench_mhz / f))
    papp_log("GBA bench/frame: blocks %u (bios %u ewram %u iwram %u rom %u), interp steps %u runs %u; "
             "us: total %u lookup %u blocks %u interp %u\n",
             D(blocks), D(block_region.bios), D(block_region.ewram), D(block_region.iwram), D(block_region.rom),
             D(scalar_steps), D(scalar_runs), US(total_cycles), US(lookup_cycles), US(block_cycles), US(scalar_cycles));
#if defined(GPSP_BENCHMARK_JIT_DETAIL)
    papp_log("GBA bench/frame us: code %u helpers %u (x%u), memory %u (x%u: rom %u ram %u io %u other %u, stores %u); "
             "blocks bios %u ewram %u iwram %u rom %u; ram ld fast/slow %u/%u st %u/%u\n",
             US(jit_detail.code_cycles), US(jit_detail.helper_cycles), D(jit_detail.helper_calls),
             US(jit_detail.memory_cycles), D(jit_detail.memory_calls), D(jit_detail.memory_rom_loads),
             D(jit_detail.memory_ram_loads), D(jit_detail.memory_io_loads), D(jit_detail.memory_other_loads),
             D(jit_detail.memory_stores), US(jit_detail.block_cycles.bios), US(jit_detail.block_cycles.ewram),
             US(jit_detail.block_cycles.iwram), US(jit_detail.block_cycles.rom), D(jit_detail.ram_load_fast),
             D(jit_detail.ram_load_slow), D(jit_detail.ram_store_fast), D(jit_detail.ram_store_slow));
    struct gpsp_benchmark_jit_hot_sites hot;
    gpsp_benchmark_take_hot_sites(&hot);
    papp_log("GBA bench hot: %08x %u, %08x %u, %08x %u, %08x %u (of %u samples)\n",
             (unsigned)hot.top[0].pc, (unsigned)hot.top[0].samples, (unsigned)hot.top[1].pc, (unsigned)hot.top[1].samples,
             (unsigned)hot.top[2].pc, (unsigned)hot.top[2].samples, (unsigned)hot.top[3].pc, (unsigned)hot.top[3].samples,
             (unsigned)hot.samples);
#endif
#undef D
#undef US
    prev = e;
    memset(&s_bench, 0, sizeof(s_bench));
}
#endif

/* Cheats: EWRAM 2000000 (256 KB) and IWRAM 3000000 (32 KB; gpSP keeps it in the upper half of iwram[]) */
extern uint8_t ewram[], iwram[];
static int cheat_mem(emu_mem_t *o, int max)
{
    if (max < 2) return 0;
    o[0] = (emu_mem_t){ ewram, 0x2000000, 0x40000, 0, -1 };
    o[1] = (emu_mem_t){ iwram + 0x8000, 0x3000000, 0x8000, 0, -1 };
    return 2;
}

static const uint16_t *frame(uint16_t *px, int stride, uint32_t b)
{
    (void)px; (void)stride;
    static const struct { uint32_t papp; int retro; } map[] = {
        { PAPP_BTN_A, RETRO_DEVICE_ID_JOYPAD_A }, { PAPP_BTN_B, RETRO_DEVICE_ID_JOYPAD_B },
        { PAPP_BTN_SELECT, RETRO_DEVICE_ID_JOYPAD_SELECT }, { PAPP_BTN_START, RETRO_DEVICE_ID_JOYPAD_START },
        { PAPP_BTN_UP, RETRO_DEVICE_ID_JOYPAD_UP }, { PAPP_BTN_DOWN, RETRO_DEVICE_ID_JOYPAD_DOWN },
        { PAPP_BTN_LEFT, RETRO_DEVICE_ID_JOYPAD_LEFT }, { PAPP_BTN_RIGHT, RETRO_DEVICE_ID_JOYPAD_RIGHT },
        { PAPP_BTN_L1, RETRO_DEVICE_ID_JOYPAD_L }, { PAPP_BTN_R1, RETRO_DEVICE_ID_JOYPAD_R },
    };
    uint16_t r = 0;
    for (size_t i = 0; i < sizeof map / sizeof map[0]; i++) if (b & map[i].papp) r |= 1 << map[i].retro;
    s_buttons = r;
    if (s_audio_status) {
        int ms = shell_audio_queued_ms();
        if (ms >= 0) s_audio_status(true, (unsigned)(ms > 100 ? 100 : ms), ms < SKIP_BELOW_MS);
    }
    s_out = NULL;
    retro_run();
#if defined(GPSP_BENCHMARK)
    bench_frame();
    { static int64_t t; int64_t now = papp_time_us(); if (!t) { t = now; s_bench_mhz = papp_chip_rev() >= 300 ? 400 : 360; }
      if (now - t >= 5000000) { t = now; bench_print(); } }
#endif
    return s_out;                                       /* gpSP's own 240-wide frame */
}

static char s_srm[300];
static uint8_t *s_srm_copy;                             /* what's on the card */

static void save(int force)                             /* battery save, when the game changed it */
{
    (void)force;
    uint8_t *mem = retro_get_memory_data(RETRO_MEMORY_SAVE_RAM);
    size_t size = retro_get_memory_size(RETRO_MEMORY_SAVE_RAM);
    if (!mem || !size || (s_srm_copy && !memcmp(mem, s_srm_copy, size))) return;
    if (shell_write_safe(s_srm, mem, size) == 0 && s_srm_copy) memcpy(s_srm_copy, mem, size);
}

static int state_save(const char *path)
{
    size_t size = retro_serialize_size();
    void *buf = size ? malloc(size) : NULL;
    int ok = buf && retro_serialize(buf, size);
    FILE *f = ok ? fopen(path, "wb") : NULL;
    ok = f && fwrite(buf, 1, size, f) == size;
    if (f && fclose(f)) ok = 0;
    free(buf);
    return ok ? 0 : -1;
}

static int state_load(const char *path)
{
    long n = 0;
    uint8_t *buf = shell_read_file(path, &n);
    int ok = buf && (size_t)n == retro_serialize_size() && retro_unserialize(buf, (size_t)n);
    if (buf) papp_free(buf);
    return ok ? 0 : -1;
}

/* Logs the cartridge header (title, game code) */
static void log_header(const char *rom)
{
    uint8_t h[0xC0];
    FILE *f = fopen(rom, "rb");
    int ok = f && fread(h, 1, sizeof h, f) == sizeof h;
    if (f) fclose(f);
    if (!ok) return;
    char title[13], code[5];
    for (int i = 0; i < 12; i++) title[i] = h[0xA0 + i] >= 32 && h[0xA0 + i] < 127 ? (char)h[0xA0 + i] : '.';
    for (int i = 0; i < 4; i++) code[i] = h[0xAC + i] >= 32 && h[0xAC + i] < 127 ? (char)h[0xAC + i] : '.';
    title[12] = code[4] = 0;
    papp_log("GBA: cartridge \"%s\" code %s\n", title, code);
}

int main(int argc, char **argv)
{
    static const emu_system_t sys[] = { { "Game Boy Advance", "GBA" } };
    char rom[256];
    if (shell_pick(argc, argv, "GBA", sys, 1, ".gba,.agb", rom, sizeof rom) < 0) return 0;
    shell_saves("GBA", rom);
    shell_path(s_srm, sizeof s_srm, ".sav");
    log_header(rom);
    jit_setup();

    /* ROM in PSRAM up to this many MB, the rest paged from the card; room left for the JIT caches and the app */
    size_t free_psram = papp_mem_free_size(PAPP_MEM_LARGE);
    unsigned rom_mib = free_psram > (9u << 20) ? (unsigned)((free_psram - (7u << 20)) >> 20) : 2;
    if (rom_mib > 32) rom_mib = 32;
    int v = switch_file("romlimit");
    if (v >= 1 && (unsigned)v < rom_mib) rom_mib = (unsigned)v;
    gpsp_set_rom_buffer_limit(rom_mib);
    if ((v = switch_file("maxskip")) >= 0) gpsp_frameskip_max = (uint32_t)v;

    retro_set_environment(environment);
    retro_set_video_refresh(video_refresh);
    retro_set_audio_sample(audio_sample);
    retro_set_audio_sample_batch(audio_batch);
    retro_set_input_poll(input_poll);
    retro_set_input_state(input_state);
    retro_init();
    struct retro_game_info info = { .path = rom };
    int64_t t0 = papp_time_us();
    if (!retro_load_game(&info)) {
        retro_deinit();
        return shell_message("Can't load this ROM.");
    }
    papp_log("GBA: loaded in %d ms, ROM buffer %u MB, JIT code %u KB%s\n", (int)((papp_time_us() - t0) / 1000), rom_mib,
             s_code_bytes / 1024, s_code_bytes ? "" : " (interpreter)");

    uint8_t *mem = retro_get_memory_data(RETRO_MEMORY_SAVE_RAM);
    size_t size = retro_get_memory_size(RETRO_MEMORY_SAVE_RAM);
    if (mem && size) {
        FILE *f = fopen(s_srm, "rb");
        if (f) { fread(mem, 1, size, f); fclose(f); }
        if ((s_srm_copy = malloc(size))) memcpy(s_srm_copy, mem, size);
    }

    static const emu_shell_t app = {
        .cheat_mem = cheat_mem,
        .name = "GBA", .width = 240, .height = 160, .sharp = "sharp 3x", .audio_rate = RATE, .audio_channels = 2,
        .frame = frame, .reset = retro_reset, .save = save, .state_save = state_save, .state_load = state_load,
    };
    int r = shell_run(&app);
    free(s_srm_copy);
    retro_unload_game();
    retro_deinit();
    return r;
}
