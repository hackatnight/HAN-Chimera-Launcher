/*
 * Nintendo DS for the P4: melonDS (shared/cores/melonds, interpreter, DS mode only) on the shared emulator frame.
 * ROMs: /sd/ROMS/DS/*.nds, streamed from the card (shared/cores/melonds/hn_rom.*): small ROMs are loaded whole.
 * BIOS: optional /sd/ROMS/DS/BIOS/bios9.bin + bios7.bin (else melonDS's FreeBIOS + direct boot);
 *       firmware /sd/ROMS/DS/BIOS/firmware.bin (else a generated one).
 * Saves: /sd/SAVES/DS/<rom>.sav. Screens side by side or stacked, in 4 orientations (menu > Display > Screens /
 * Orientation, kept in /sd/config/nds_screens.txt); touch on the bottom screen = DS touch screen.
 * Buttons: A B X Y L1 R1 Select Start as on the DS; menu = L3/R3 or the screen edges.
 * Args: [rom path]. No args = ROM browser.
 */
extern "C" {
#include "emu_shell.h"
}
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <memory>
#include "NDS.h"
#include "NDSCart.h"
#include "GPU.h"
#include "GPU_Soft.h"
#include "SPU.h"
#include "Args.h"
#include "SPI_Firmware.h"
#include "hn_rom.h"
#include "hn_prof.h"

using namespace melonDS;

PAPP_MANIFEST(.id = "hn.nds", .name = "Nintendo DS", .version = PAPP_APP_VERSION, .main_stack = 131072);

#define RESIDENT_MAX (8u << 20)      /* ROMs up to this size are loaded whole */
#define HEAD_LEN     0x8000u         /* else: header + secure area resident */
#define CACHE_BYTES  (4u << 20)      /* page cache for streamed ROMs */

static NDS *s_nds;
static FILE *s_romf;
static char s_sav[300];
static u8 *s_save;                   /* last save data the core reported */
static u32 s_save_len;
static volatile int s_save_dirty;
static int64_t s_save_time;          /* last time the game wrote its save memory */
static s16 s_audio[2 * 2048];
static int s_touch_down;

/* DS step 2 profile: every 300 frames one log line (per-frame averages), then cleared. */
HnProf hn_prof;
bool hn_idle_skip = true;     /* off: /sd/config/nds_idleskip.txt starting with '0' */
bool hn_2d_thread = true;     /* off: /sd/config/nds_2dthread.txt starting with '0' */
bool hn_copy_fast = true;     /* off: /sd/config/nds_copyfast.txt starting with '0' */
bool hn_long_slice = true;   /* off: /sd/config/nds_longslice.txt starting with '0' */
bool hn_copy_long = true;    /* copy runs past the slice; nds_copyfast.txt "1" = slice-capped */
bool hn_copy_gx = true;      /* geometry-command feed loops in the fast path; nds_copyfast.txt "2" = off */
bool hn_2d_adaptive = true;   /* "2" in that file = worker every frame (older behaviour) */
extern "C" int64_t hn_prof_us(void) { return papp_time_us(); }
static int64_t s_us_run, s_us_conv;
static int s_prof_frames;

static void prof_frame(void)
{
    if (++s_prof_frames < 300) return;
    const double f = s_prof_frames, c9 = 2.0 * 560190 * f, c7 = 560190.0 * f;
    HnProf p = hn_prof;
    papp_log("NDS prof: ARM9 %.0fk instr/f busy %.0f%% %.2f ms | ARM7 %.0fk instr/f busy %.0f%% %.2f ms | run %.2f ms "
             "(2D %.2f [B on core 1 %s%s %u/%d f %.2f, wait %.2f], geo %.2f, SPU %.2f, 3D wait %.2f) 3D %.2f ms on %u/%d f, %.0f polys | conv %.2f ms\n",
             p.i9 / f / 1000, 100.0 * (1 - p.idle9 / c9), p.us9 / f / 1000,
             p.i7 / f / 1000, 100.0 * (1 - p.idle7 / c7), p.us7 / f / 1000,
             s_us_run / f / 1000, p.us2d / f / 1000, hn_2d_thread ? "on" : "off", hn_2d_thread && hn_2d_adaptive ? " adaptive" : "", (unsigned)p.f2dw, s_prof_frames, p.us2db / f / 1000, p.us2bwait / f / 1000, p.usgeo / f / 1000, p.usspu / f / 1000, p.us3dwait / f / 1000,
             p.frames3d ? p.us3d / (double)p.frames3d / 1000 : 0.0, (unsigned)p.frames3d, s_prof_frames,
             p.frames3d ? p.polys / (double)p.frames3d : 0.0, s_us_conv / f / 1000);
    /* second line: papp_log cuts lines past its buffer (the c40/c41 skip % were cut off) */
    papp_log("NDS prof2: idle-loop skip %s 9:%.0f%% 7:%.0f%% | long slices %s %.0f/f covering %.0f%% | copy fast path %s %.1fk it/f (%.1fk long, %.1fk gx)\n",
             hn_idle_skip ? "on" : "off", 100.0 * p.skip9 / c9, 100.0 * p.skip7 / c7,
             hn_long_slice ? "on" : "off", p.slong / f, 100.0 * p.cyclong / c7,
             !hn_copy_fast ? "off" : hn_copy_long ? "long" : "slice", p.copyit / f / 1000, p.copylong / f / 1000, p.gxit / f / 1000);
    hn_prof = HnProf();
    s_us_run = s_us_conv = 0;
    s_prof_frames = 0;
}

extern "C" void hn_nds_save_changed(const unsigned char *data, unsigned len)
{
    if (len != s_save_len) {
        papp_free(s_save);
        s_save = (u8 *)papp_alloc(len, PAPP_MEM_ANY, 4);
        s_save_len = s_save ? len : 0;
    }
    if (s_save) { memcpy(s_save, data, len); s_save_dirty = 1; s_save_time = papp_time_us(); }
}

static void save(int force)
{
    if (!s_save || (!s_save_dirty && !force)) return;
    /* a game writes its save over many frames: copy it only once the writes have stopped for 2 s */
    if (!force && papp_time_us() - s_save_time < 2000000) return;
    if (shell_write_safe(s_sav, s_save, s_save_len) == 0) s_save_dirty = 0;
}

static void reset(void)
{
    s_nds->Reset();
    if (s_nds->NeedsDirectBoot()) s_nds->SetupDirectBoot();
    s_nds->Start();
}

/* Screen layout, as the original CYD GBC: the screens side by side (512x192, top screen left) or stacked (256x384),
   in any of 4 orientations, cycled in the order the board is turned: normal, turned right (clockwise), upside down,
   turned left. In-game menu > Display > "Screens" and "Orientation"; kept in /sd/config/nds_screens.txt as two
   digits (layout, orientation). The surface is just the two screens, no border, scaled to the largest size that
   keeps the shape (emu_shell_t.fit): side by side 800x300 on 800x480, stacked 320x480, stacked turned 720x480.
   The d-pad is not turned by default (a USB pad stays in the hand as it was); "D-pad: turns with screen" (third
   digit 1) turns it with the orientation, as the CYD GBC does, for pads/buttons that turn with the board. */
enum { LAYOUT_SIDE = 0, LAYOUT_STACK = 1 };
static int s_layout = LAYOUT_SIDE, s_orient = 0, s_dpad_turn = 0;
static const char *const k_dpad_label[2] = { "D-pad: fixed", "D-pad: turns with screen" };
static const char *const k_layout_label[2] = { "Screens: side by side", "Screens: stacked" };
static const char *const k_orient_label[4] = { "Orientation: normal", "Orientation: turned right",
                                               "Orientation: upside down", "Orientation: turned left" };
static inline int base_w(void) { return s_layout == LAYOUT_SIDE ? 512 : 256; }
static inline int base_h(void) { return s_layout == LAYOUT_SIDE ? 192 : 384; }

/* surface (sx, sy) -> unturned layout (bx, by): bx = cx + ux*sx + vx*sy, by = cy + uy*sx + vy*sy.
   Board turned right = picture turned a quarter counter-clockwise on the panel, so it is upright in the hand. */
struct orient_map { int cx, ux, vx, cy, uy, vy; };
static orient_map orient_get(void)
{
    const int W = base_w() - 1, H = base_h() - 1;
    switch (s_orient) {
    case 1:  return { W, 0, -1, 0, 1, 0 };          /* bx = W - sy, by = sx */
    case 2:  return { W, -1, 0, H, 0, -1 };         /* bx = W - sx, by = H - sy */
    case 3:  return { 0, 0, 1, H, -1, 0 };          /* bx = sy, by = H - sx */
    default: return { 0, 1, 0, 0, 0, 1 };
    }
}

static int app_w(void);
static int app_h(void);

static inline uint16_t to565(u32 c) { return (uint16_t)(((c >> 8) & 0xF800) | ((c >> 5) & 0x07E0) | ((c >> 3) & 0x001F)); }

/* Cheats: main RAM at 02000000 (4 MB on a DS; Action Replay 0/1/2 codes and the finder use it) */
static int cheat_mem(emu_mem_t *o, int max)
{
    if (!s_nds || !s_nds->MainRAM || max < 1) return 0;
    o[0] = (emu_mem_t){ s_nds->MainRAM, 0x02000000u, s_nds->MainRAMMask + 1, 0, -1 };
    return 1;
}

static const uint16_t *frame(uint16_t *px, int stride, uint32_t b)
{
    /* DS key mask: bit cleared = pressed. A B Select Start Right Left Up Down R L X Y */
    static const uint32_t map[12] = { PAPP_BTN_A, PAPP_BTN_B, PAPP_BTN_SELECT, PAPP_BTN_START, PAPP_BTN_RIGHT,
                                      PAPP_BTN_LEFT, PAPP_BTN_UP, PAPP_BTN_DOWN, PAPP_BTN_R1, PAPP_BTN_L1,
                                      PAPP_BTN_X, PAPP_BTN_Y };
    if (s_dpad_turn && s_orient) {
        /* clockwise order; the board turned right = the panel's up points right in the hand */
        static const uint32_t cw[4] = { PAPP_BTN_UP, PAPP_BTN_RIGHT, PAPP_BTN_DOWN, PAPP_BTN_LEFT };
        uint32_t d = 0;
        for (int i = 0; i < 4; i++) if (b & cw[i]) d |= cw[(i + s_orient) & 3];
        b = (b & ~(PAPP_BTN_UP | PAPP_BTN_RIGHT | PAPP_BTN_DOWN | PAPP_BTN_LEFT)) | d;
    }
    u32 mask = 0xFFF;
    for (int i = 0; i < 12; i++) if (b & map[i]) mask &= ~(1u << i);    s_nds->SetKeyMask(mask);

    /* touch in surface pixels -> unturned layout -> the DS touch screen (the bottom screen) */
    papp_touch_point_t tp[1];
    int nt = shell_surface() ? papp_disp_touch(shell_surface(), tp, 1) : 0;
    int tx = -1, ty = -1;
    if (nt > 0 && tp[0].x >= 0 && tp[0].y >= 0) {
        const orient_map m = orient_get();
        const int bx = m.cx + m.ux * tp[0].x + m.vx * tp[0].y, by = m.cy + m.uy * tp[0].x + m.vy * tp[0].y;
        if (bx >= 0 && by >= 0 && bx < base_w() && by < base_h()) {
            if (s_layout == LAYOUT_SIDE) { if (bx >= 256) { tx = bx - 256; ty = by; } }
            else if (by >= 192)          { tx = bx; ty = by - 192; }
        }
    }
    if (tx >= 0) {
        s_nds->TouchScreen((u16)tx, (u16)ty);
        s_touch_down = 1;
    } else if (s_touch_down) {
        s_nds->ReleaseScreen();
        s_touch_down = 0;
    }

    int64_t t0 = papp_time_us();
    s_nds->RunFrame();
    int64_t t1 = papp_time_us();
    s_us_run += t1 - t0;

    void *top, *bot;
    if (s_nds->GPU.GetFramebuffers(&top, &bot)) {
        /* One pass for every layout and orientation, in 16x16 tiles: each destination line is written in
           16-pixel runs and a turned picture reads 16 source lines that stay in the cache, so a turn costs about
           what the plain copy does and the PPA only scales, as always. 192, 256, 384 and 512 are multiples of 16,
           so a tile never straddles the two screens and its source address moves by a fixed step. */
        const u32 *src[2] = { (const u32 *)top, (const u32 *)bot };
        const orient_map m = orient_get();
        const int sw = app_w(), sh = app_h();
        const int stepx = m.ux + 256 * m.uy, stepy = m.vx + 256 * m.vy;     /* source step per sx / per sy */
        for (int sy0 = 0; sy0 < sh; sy0 += 16)
            for (int sx0 = 0; sx0 < sw; sx0 += 16) {
                const int bx = m.cx + m.ux * sx0 + m.vx * sy0, by = m.cy + m.uy * sx0 + m.vy * sy0;
                const u32 *p0 = s_layout == LAYOUT_SIDE ? src[bx >> 8] + by * 256 + (bx & 255)
                                                        : src[by >= 192] + (by % 192) * 256 + bx;
                for (int j = 0; j < 16; j++) {
                    const u32 *p = p0 + j * stepy;
                    uint16_t *d = px + (sy0 + j) * stride + sx0;
                    for (int i = 0; i < 16; i++, p += stepx) d[i] = to565(*p);
                }
            }
    }

    s_us_conv += papp_time_us() - t1;
    prof_frame();

    int n;
    while ((n = s_nds->SPU.ReadOutput(s_audio, 2048)) > 0) shell_audio(s_audio, n);
    return px;
}

static emu_shell_t app;
static char s_title[64];
static const char *title(void) { return s_title; }

static int app_w(void) { return app.width; }
static int app_h(void) { return app.height; }

static void layout_size(void)
{
    const int odd = s_orient & 1;
    app.width = odd ? base_h() : base_w();
    app.height = odd ? base_w() : base_h();
}

static void layout_save(void)
{
    const char c[3] = { (char)('0' + s_layout), (char)('0' + s_orient), (char)('0' + s_dpad_turn) };
    shell_write_safe("/sd/config/nds_screens.txt", c, 3);
}

/* Display menu lines; next = step it (the shell remakes the surface for the new size) */
static const char *display_item(int next)
{
    if (next) { s_layout ^= 1; layout_size(); layout_save(); }
    return k_layout_label[s_layout];
}

static const char *display_item2(int next)
{
    if (next) { s_orient = (s_orient + 1) & 3; layout_size(); layout_save(); }
    return k_orient_label[s_orient];
}

static const char *display_item3(int next)
{
    if (next) { s_dpad_turn ^= 1; layout_save(); }
    return k_dpad_label[s_dpad_turn];
}

static u8 *read_small(const char *path, long want, long *got)
{
    long n = 0;
    u8 *d = shell_read_file(path, &n);
    if (d && want && n != want) { papp_free(d); return NULL; }
    if (got) *got = n;
    return d;
}

int main(int argc, char **argv)
{
    static const emu_system_t sys[] = { { "Nintendo DS", "DS", ".nds" } };
    char rom[256];
    if (shell_pick(argc, argv, "Nintendo DS", sys, 1, ".nds", rom, sizeof rom) < 0) return 0;

    s_romf = fopen(rom, "rb");
    if (!s_romf) return shell_message("Can't open this DS ROM.");
    fseek(s_romf, 0, SEEK_END);
    long len = ftell(s_romf);
    fseek(s_romf, 0, SEEK_SET);
    if (len < 0x200) return shell_message("This DS ROM is too small.");
    u32 headlen = (u32)len <= RESIDENT_MAX ? (u32)len : HEAD_LEN;
    std::unique_ptr<u8[]> head(new (std::nothrow) u8[headlen]);
    if (!head || fread(head.get(), 1, headlen, s_romf) != headlen) return shell_message("Can't read this DS ROM.");
    if (!HnRom::Open(s_romf, (u32)len, head.get(), headlen, headlen < (u32)len ? CACHE_BYTES : 0))
        return shell_message("Not enough memory for the ROM cache.");

    {
        long cn = 0;
        u8 *c = shell_read_file("/sd/config/nds_idleskip.txt", &cn);
        if (c) { if (cn > 0 && c[0] == '0') hn_idle_skip = false; papp_free(c); }
    }
    {
        long cn = 0;
        u8 *c = shell_read_file("/sd/config/nds_longslice.txt", &cn);
        if (c) { if (cn > 0 && c[0] == '0') hn_long_slice = false; papp_free(c); }
    }
    {
        long cn = 0;
        u8 *c = shell_read_file("/sd/config/nds_copyfast.txt", &cn);
        if (c) { if (cn > 0 && c[0] == '0') hn_copy_fast = false; if (cn > 0 && c[0] == '1') hn_copy_long = false; if (cn > 0 && c[0] == '2') hn_copy_gx = false; papp_free(c); }
    }
    {
        long cn = 0;
        u8 *c = shell_read_file("/sd/config/nds_2dthread.txt", &cn);
        if (c) { if (cn > 0 && c[0] == '0') hn_2d_thread = false; if (cn > 0 && c[0] == '2') hn_2d_adaptive = false; papp_free(c); }
    }

    NDSArgs args {};
    args.JIT = std::nullopt;
    args.OutputSampleRate = 32768.0;
    long n9 = 0, n7 = 0;
    u8 *b9 = read_small("/sd/ROMS/DS/BIOS/bios9.bin", ARM9BIOSSize, &n9);
    u8 *b7 = read_small("/sd/ROMS/DS/BIOS/bios7.bin", ARM7BIOSSize, &n7);
    bool real_bios = b9 && b7;
    if (real_bios) {
        memcpy(args.ARM9BIOS->data(), b9, ARM9BIOSSize);
        memcpy(args.ARM7BIOS->data(), b7, ARM7BIOSSize);
    }
    papp_free(b9); papp_free(b7);
    long nf = 0;
    u8 *fw = read_small("/sd/ROMS/DS/BIOS/firmware.bin", 0, &nf);
    if (fw && (nf == 0x20000 || nf == 0x40000 || nf == 0x80000)) args.Firmware = Firmware(fw, (u32)nf);
    else args.Firmware = Firmware(0);
    bool real_fw = fw != NULL;
    papp_free(fw);
    for (auto &u : args.Firmware.GetUserData()) {      /* games in English, whatever the firmware's language */
        u.Settings &= ~Firmware::Language::Reserved;
        u.Settings |= Firmware::Language::English;
        u.ExtendedSettings.ExtendedLanguage = Firmware::Language::English;
    }
    args.Firmware.UpdateChecksums();

    s_nds = new NDS(std::move(args), nullptr);
    s_nds->GPU.SetRenderer(std::make_unique<SoftRenderer>(*s_nds));
    RendererSettings rs {};
    rs.ScaleFactor = 1;
    rs.Threaded = true;
    s_nds->GPU.GetRenderer().SetRenderSettings(rs);
    s_nds->Reset();

    shell_saves("DS", rom);
    shell_path(s_sav, sizeof s_sav, ".sav");
    NDSCart::NDSCartArgs cargs {};
    long sn = 0;
    u8 *sv = shell_read_file(s_sav, &sn);
    if (sv && sn > 0) {
        cargs.SRAM = std::make_unique<u8[]>((size_t)sn);
        memcpy(cargs.SRAM.get(), sv, (size_t)sn);
        cargs.SRAMLength = (u32)sn;
    }
    papp_free(sv);

    auto cart = NDSCart::ParseROM(std::move(head), (u32)len, nullptr, std::move(cargs));
    if (!cart) return shell_message("This DS ROM is not supported.");
    snprintf(s_title, sizeof s_title, "%.12s (%.4s)", cart->GetHeader().GameTitle, cart->GetHeader().GameCode);
    s_nds->SetNDSCart(std::move(cart));
    if (s_nds->NeedsDirectBoot()) s_nds->SetupDirectBoot(rom);
    s_nds->Start();
    papp_log("NDS: mem after cart: %u KB free\n", (unsigned)(papp_mem_free_size(PAPP_MEM_ANY) >> 10));
    papp_log("NDS: %s, ROM %ld KB (%s), %s BIOS, %s firmware\n", s_title, len / 1024,
             headlen < (u32)len ? "streamed" : "resident", real_bios ? "real" : "free", real_fw ? "card" : "generated");

    app.name = "Nintendo DS";
    {
        long cn = 0;
        u8 *c = shell_read_file("/sd/config/nds_screens.txt", &cn);
        if (c) {
            if (cn > 0) s_layout = c[0] == '1' ? LAYOUT_STACK : LAYOUT_SIDE;
            if (cn > 1 && c[1] >= '0' && c[1] <= '3') s_orient = c[1] - '0';
            if (cn > 2) s_dpad_turn = c[2] == '1';
            papp_free(c);
        }
    }
    layout_size();
    app.fit = 1;
    app.display_item = display_item;
    app.display_item2 = display_item2;
    app.display_item3 = display_item3;
    app.sharp = "sharp 1x";
    app.menu_buttons = PAPP_BTN_L3 | PAPP_BTN_R3;
    app.audio_rate = 32768;
    app.audio_channels = 2;
    app.frame = frame;
    app.cheat_mem = cheat_mem;
    app.title = title;
    app.reset = reset;
    app.save = save;
    int r = shell_run(&app);
    save(1);
    s_nds->Stop();
    delete s_nds;
    HnRom::Close();
    fclose(s_romf);
    return r;
}
