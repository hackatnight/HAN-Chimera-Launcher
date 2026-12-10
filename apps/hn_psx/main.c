/*
 * PlayStation for the P4: PCSX-ReARMed (shared/cores/pcsx_rearmed) through its libretro interface, on the
 * shared emulator frame (shared/frontend).
 *   video  256..640 x 240..480 RGB565 lines copied into the surface, which follows the display size
 *   audio  44100 Hz stereo through the shell (paces the game)
 *   BIOS   /sd/ROMS/PSX (scph1001.bin, scph5501.bin, ...: the core picks one by region)
 *   saves  memory cards and states in /sd/SAVES/PSX; menu = L3/R3 or the screen edges
 * Step 1 (correctness): interpreter, gpu_unai, no threads. Planned: GPU on core 1 behind a command FIFO,
 * texture/CLUT cache in FAST, display area of VRAM -> PPA (no CPU copy), dynarec (board).
 * Args: [rom path]. No args = ROM browser in /sd/ROMS/PSX.
 */
#include "emu_shell.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "libretro.h"
PAPP_MANIFEST(.id = "hn.psx", .name = "PSX", .version = PAPP_APP_VERSION, .main_stack = 65536);

#define RATE        44100
#define SAVE_DIR    "/sd/SAVES/PSX"
#define SYSTEM_DIR  "/sd/ROMS/PSX"

/* core options; anything not listed = the core's default */
static const struct { const char *key, *value; } s_options[] = {
    { "pcsx_rearmed_bios", "auto" },
    { "pcsx_rearmed_region", "auto" },
    { "pcsx_rearmed_drc", "disabled" },
    { "pcsx_rearmed_frameskip_type", "disabled" },
    { "pcsx_rearmed_spu_interpolation", "simple" },
    { "pcsx_rearmed_spu_reverb", "enabled" },
    { "pcsx_rearmed_show_bios_bootlogo", "enabled" },
    { "pcsx_rearmed_async_cd", "sync" },
#ifdef HN_PSX_NO_GPU_THREAD
    { "pcsx_rearmed_gpu_thread_rendering", "disabled" }, /* build A/B: PSX_GPU_THREAD=0 */
#else
    { "pcsx_rearmed_gpu_thread_rendering", "enabled" },  /* gpulib's command FIFO -> GPU thread on core 1 */
#endif
    { "pcsx_rearmed_spu_thread", "disabled" },
    { "pcsx_rearmed_memcard1", "serial" },            /* one card per game: SAVE_DIR/<serial>_1.mcd */
    { "pcsx_rearmed_memcard2", "disabled" },
    { "pcsx_rearmed_display_internal_fps", "disabled" },
};

/* Video: the PS1 display size changes at run time; the shell remakes the surface when app.width/height change */
static emu_shell_t app;
static uint16_t *s_px;
static int s_stride;
static bool s_have_frame;
static unsigned s_frames, s_direct, s_copied;          /* frames shown; written into the surface / copied */

static void core_log(enum retro_log_level level, const char *fmt, ...)
{
    (void)level;
    char line[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    size_t n = strlen(line);
    papp_log("PSX core: %s%s", line, n && line[n - 1] == '\n' ? "" : "\n");
}

static bool environment(unsigned cmd, void *data)
{
    switch (cmd) {
    case RETRO_ENVIRONMENT_GET_VARIABLE: {
        struct retro_variable *v = data;
        if (!v || !v->key) return false;
        for (size_t i = 0; i < sizeof s_options / sizeof s_options[0]; i++)
            if (!strcmp(v->key, s_options[i].key)) { v->value = s_options[i].value; return true; }
        v->value = NULL;
        return false;
    }
    case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
        if (!data) return false;
        *(bool *)data = false;
        return true;
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
        return data && *(enum retro_pixel_format *)data == RETRO_PIXEL_FORMAT_RGB565;
    case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
    case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
        if (!data) return false;
        *(const char **)data = cmd == RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY ? SYSTEM_DIR : SAVE_DIR;
        return true;
    case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
        if (!data) return false;
        ((struct retro_log_callback *)data)->log = core_log;
        return true;
    case RETRO_ENVIRONMENT_SET_GEOMETRY:                /* sizes come with each frame */
    case RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO:
    case RETRO_ENVIRONMENT_GET_INPUT_BITMASKS:
        return true;
    case RETRO_ENVIRONMENT_GET_CURRENT_SOFTWARE_FRAMEBUFFER: {
        /* the core converts the VRAM display area straight into the shell's surface (no copy of the frame);
         * the shell's present then has the PPA scale it. Not while the size is changing (surface remade first) */
        struct retro_framebuffer *fb = data;
        if (!fb || !s_px || (int)fb->width != app.width || (int)fb->height != app.height) return false;
        fb->data = s_px;
        fb->pitch = (size_t)s_stride * 2;
        fb->format = RETRO_PIXEL_FORMAT_RGB565;
        return true;
    }
    case RETRO_ENVIRONMENT_GET_CAN_DUPE:
        if (!data) return false;
        *(bool *)data = true;
        return true;
    default:
        return false;
    }
}

static void video_refresh(const void *data, unsigned w, unsigned h, size_t pitch)
{
    if (!data || !w || !h) return;                      /* dupe: no new picture */
    if ((int)w != app.width || (int)h != app.height) {  /* new display size: new surface before the next frame */
        app.width = (int)w;
        app.height = (int)h;
        return;                                         /* this one doesn't fit the current surface */
    }
    if (!s_px) return;
    s_have_frame = true;
    if (data == s_px) { s_direct++; return; }          /* converted straight into the surface */
    s_copied++;
    const uint8_t *src = data;
    for (unsigned y = 0; y < h; y++)
        memcpy(s_px + (size_t)y * s_stride, src + (size_t)y * pitch, (size_t)w * 2);
}

static size_t audio_batch(const int16_t *data, size_t frames)
{
    shell_audio((const short *)data, (int)frames);
    return frames;
}

static void audio_sample(int16_t l, int16_t r)
{
    int16_t s[2] = { l, r };
    shell_audio(s, 1);
}

/* Input: pad 1 = the shell's buttons. A = Circle, B = Cross, X = Triangle, Y = Square (the PS1 layout) */
static uint16_t s_buttons;
static void input_poll(void) { }
static int16_t input_state(unsigned port, unsigned device, unsigned index, unsigned id)
{
    (void)index;
    if (port || device != RETRO_DEVICE_JOYPAD) return 0;
    if (id == RETRO_DEVICE_ID_JOYPAD_MASK) return (int16_t)s_buttons;
    return (int16_t)(id < 16 ? (s_buttons >> id) & 1 : 0);
}

/* CLUT + texture-page cache in FAST (gpu_unai/hn_texcache.h). SAVE_DIR/texcache.txt = one digit, flags:
 * 1 = CLUTs (default), 2 = texture pages (sim: thrashes in 3D games, board A/B only), 4 = verify every hit against
 * VRAM (stale counts must stay 0); 0 = off */
extern int hn_texcache_mode;
extern struct hn_tc_stats {
    unsigned page_hits, page_misses, clut_hits, clut_misses, kb_copied, drops, stale_pages, stale_cluts;
} hn_tc_stats;

static void texcache_setup(void)
{
    long n = 0;
    uint8_t *t = shell_read_file(SAVE_DIR "/texcache.txt", &n);
    hn_texcache_mode = t && n > 0 && t[0] >= '0' && t[0] <= '7' ? t[0] - '0' : 1;
    if (t) papp_free(t);
    papp_log("PSX: texture cache: CLUTs %s, pages %s%s\n", hn_texcache_mode & 1 ? "on" : "off",
             hn_texcache_mode & 2 ? "on" : "off", hn_texcache_mode & 4 ? ", verify" : "");
}

static void texcache_report(void)
{
    static struct hn_tc_stats last;
    struct hn_tc_stats s = hn_tc_stats, d;          /* written by the GPU thread: a snapshot is good enough */
    d.page_hits = s.page_hits - last.page_hits; d.page_misses = s.page_misses - last.page_misses;
    d.clut_hits = s.clut_hits - last.clut_hits; d.clut_misses = s.clut_misses - last.clut_misses;
    d.kb_copied = s.kb_copied - last.kb_copied; d.drops = s.drops - last.drops;
    last = s;
    if (hn_texcache_mode)
        papp_log("PSX: texcache 5 s: pages %u hit %u miss (%u KB), CLUTs %u hit %u miss, %u drops, stale %u/%u\n",
                 d.page_hits, d.page_misses, d.kb_copied, d.clut_hits, d.clut_misses, d.drops,
                 s.stale_pages, s.stale_cluts);
}

/* Cheats: the 2 MB of main RAM at 80000000 (KSEG0; GameShark 80/30 codes and the finder use it) */
static int cheat_mem(emu_mem_t *o, int max)
{
    uint8_t *ram = (uint8_t *)retro_get_memory_data(RETRO_MEMORY_SYSTEM_RAM);
    if (!ram || max < 1) return 0;
    o[0] = (emu_mem_t){ ram, 0x80000000u, (uint32_t)retro_get_memory_size(RETRO_MEMORY_SYSTEM_RAM), 0, -1 };
    return 1;
}

static const uint16_t *frame(uint16_t *px, int stride, uint32_t b)
{
    /* Face buttons follow the pad *labels* (A=Cross, B=Circle, X=Square, Y=Triangle), not the
       SNES-style positions: libretro B/A/Y/X are south/east/west/north. */
    static const struct { uint32_t papp; uint8_t retro; } map[] = {
        { PAPP_BTN_B, RETRO_DEVICE_ID_JOYPAD_A }, { PAPP_BTN_Y, RETRO_DEVICE_ID_JOYPAD_X },
        { PAPP_BTN_SELECT, RETRO_DEVICE_ID_JOYPAD_SELECT }, { PAPP_BTN_START, RETRO_DEVICE_ID_JOYPAD_START },
        { PAPP_BTN_UP, RETRO_DEVICE_ID_JOYPAD_UP }, { PAPP_BTN_DOWN, RETRO_DEVICE_ID_JOYPAD_DOWN },
        { PAPP_BTN_LEFT, RETRO_DEVICE_ID_JOYPAD_LEFT }, { PAPP_BTN_RIGHT, RETRO_DEVICE_ID_JOYPAD_RIGHT },
        { PAPP_BTN_A, RETRO_DEVICE_ID_JOYPAD_B }, { PAPP_BTN_X, RETRO_DEVICE_ID_JOYPAD_Y },
        { PAPP_BTN_L1, RETRO_DEVICE_ID_JOYPAD_L }, { PAPP_BTN_R1, RETRO_DEVICE_ID_JOYPAD_R },
        { PAPP_BTN_L2, RETRO_DEVICE_ID_JOYPAD_L2 }, { PAPP_BTN_R2, RETRO_DEVICE_ID_JOYPAD_R2 },
    };
    uint16_t r = 0;
    for (size_t i = 0; i < sizeof map / sizeof map[0]; i++)
        if (b & map[i].papp) r |= (uint16_t)(1u << map[i].retro);
    s_buttons = r;
    s_px = px;
    s_stride = stride;
    s_have_frame = false;
    retro_run();
    s_px = NULL;
    if (!s_have_frame) return NULL;                     /* nothing new: the shell presents nothing */
    s_frames++;
    static int64_t next_report;
    int64_t now = papp_time_us();
    if (now >= next_report) { if (next_report) texcache_report(); next_report = now + 5000000; }
    return px;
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

int main(int argc, char **argv)
{
    static const emu_system_t sys[] = { { "PlayStation", "PSX" } };
    char rom[256];
    if (shell_pick(argc, argv, "PSX", sys, 1, ".cue,.chd,.bin,.img,.iso,.pbp", rom, sizeof rom) < 0) return 0;
    shell_saves("PSX", rom);                            /* also makes SAVE_DIR for the memory cards */
    papp_log("PSX: %s (BIOS dir %s)\n", rom, SYSTEM_DIR);
    texcache_setup();
    retro_set_environment(environment);
    retro_set_video_refresh(video_refresh);
    retro_set_audio_sample(audio_sample);
    retro_set_audio_sample_batch(audio_batch);
    retro_set_input_poll(input_poll);
    retro_set_input_state(input_state);
    retro_init();
    struct retro_game_info info = { .path = rom };
    if (!retro_load_game(&info)) {
        papp_log("PSX: could not load %s\n", rom);
        retro_deinit();
        shell_message("Can't load this PSX game.");
        return 1;
    }
    app = (emu_shell_t){
        .name = "PSX", .width = 320, .height = 240, .sharp = "sharp 2x", .aspect43 = 1,
        .menu_buttons = PAPP_BTN_L3 | PAPP_BTN_R3,      /* every face and shoulder button is a PS1 button */
        .audio_rate = RATE, .audio_channels = 2,
        .cheat_mem = cheat_mem,
        .frame = frame, .reset = retro_reset, .state_save = state_save, .state_load = state_load,
    };
    int r = shell_run(&app);
    texcache_report();
    retro_unload_game();
    retro_deinit();
    papp_log("PSX: %u frames shown (%u written straight into the surface, %u copied)\n", s_frames, s_direct,
             s_copied);
    return r;
}
