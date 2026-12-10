/*
 * Atari 2600 for the P4: the Stella core (shared/cores/stella) on the shared emulator frame (shared/frontend).
 * ROMs: /sd/ROMS/A26/ (.bin, .a26). States: /sd/SAVES/A26/<rom>.sta (the launcher's a26 app kept them as
 * /sd/SAVES/a26/<rom file>.sav: moved once). The 2600 has no battery saves.
 * Differences from the launcher's a26 app (apps/a26/core/stella_run.cpp), here or marked "P4" in the core:
 *   - the TIA draws into a two-line ring in FAST memory and hands each finished line over; it goes straight into
 *     the surface as RGB565, each pixel doubled with one 32-bit write (no 2 x 51 KB frames, no 80 KB copies,
 *     no 150 KB display buffer, no video task)
 *   - phosphor games (props Display_Phosphor) blend with the previous frame's line (8-bit copy only for them)
 *   - one frame of sound per frame, the sample count follows the game's frame rate (31.4 kHz stereo)
 *   - game list packed (MD5 + emulation fields, 61 KB, no pointers); player reset table computed (-205 KB)
 * Buttons: d-pad + A (fire; paddles: left/right + A); Select = Game Select, Start = Game Reset;
 * L1 / R1 = left / right difficulty (toggles A/B). Menu: X or Y.
 * Args: [rom path]. No args = ROM browser.
 */
extern "C" {
#include "emu_shell.h"
}
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include "Console.hxx"
#include "M6532.hxx"
#include "Cart.hxx"
#include "Props.hxx"
#include "PropsSet.hxx"
#include "MD5.hxx"
#include "OSystem.hxx"
#include "Settings.hxx"
#include "TIA.hxx"
#include "Switches.hxx"
#include "SoundSDL.hxx"
#include "Control.hxx"
#include "Event.hxx"
#include "Serializer.hxx"
using std::string;

PAPP_MANIFEST(.id = "hn.a26", .name = "Atari 2600", .version = PAPP_APP_VERSION, .main_stack = 65536);

#define RATE 31400
#define WIDTH 320                           /* 160 TIA pixels, each drawn twice */

static OSystem *s_os;
static Console *s_con;
static uint16_t s_pal[256];
static uint16_t *s_dst;                     /* surface while a frame runs, else NULL */
static int s_stride, s_ystart, s_height;
static uint8_t *s_prev;                     /* phosphor games: last frame's lines (160 x height), else NULL */
static int16_t s_snd[2 * 1100];
static float s_snd_acc;
static bool s_ldiff_b, s_rdiff_b;           /* difficulty switch at B */
static uint32_t s_last;

/* ── each finished TIA line, straight into the surface ── */
static void line_out(uInt32 row, const uInt8 *px)
{
    int y = (int)row - s_ystart;
    if (!s_dst || y < 0 || y >= s_height) return;
    uint32_t *d = (uint32_t *)(s_dst + y * s_stride);
    if (!s_prev) {
        for (int x = 0; x < 160; x++) d[x] = s_pal[px[x]] * 0x10001u;
        return;
    }
    uint8_t *p = s_prev + y * 160;              /* per-component maximum of this and the last frame */
    for (int x = 0; x < 160; x++) {
        uint32_t a = s_pal[px[x]], b = s_pal[p[x]];
        uint32_t c = ((a & 0xF800) > (b & 0xF800) ? a & 0xF800 : b & 0xF800) |
                     ((a & 0x07E0) > (b & 0x07E0) ? a & 0x07E0 : b & 0x07E0) |
                     ((a & 0x001F) > (b & 0x001F) ? a & 0x001F : b & 0x001F);
        d[x] = c * 0x10001u;
        p[x] = px[x];
    }
}

/* ── shell hooks ── */
static int state_save(const char *path)
{
    Serializer ser{string(path)};
    if (!ser.isValid()) return -1;
    ser.reset();
    return s_con->save(ser) ? 0 : -1;
}

static int state_load(const char *path)
{
    Serializer ser(string(path), true);
    if (!ser.isValid()) return -1;
    ser.reset();
    return s_con->load(ser) ? 0 : -1;
}

static void reset(void) { s_con->system().reset(); }

/* Cheats: the RIOT's 128 bytes of RAM at 0080-00FF */
static int cheat_mem(emu_mem_t *o, int max)
{
    if (!s_con || max < 1) return 0;
    o[0] = (emu_mem_t){ s_con->riot().getRAM(), 0x80, 0x80, 0, -1 };
    return 1;
}

static const uint16_t *frame(uint16_t *px, int stride, uint32_t b)
{
    Event &ev = s_os->eventHandler().event();
    uint32_t down = b & ~s_last;
    s_last = b;
    ev.set(Event::JoystickZeroUp,    (b & PAPP_BTN_UP) != 0);
    ev.set(Event::JoystickZeroDown,  (b & PAPP_BTN_DOWN) != 0);
    ev.set(Event::JoystickZeroLeft,  (b & PAPP_BTN_LEFT) != 0);
    ev.set(Event::JoystickZeroRight, (b & PAPP_BTN_RIGHT) != 0);
    ev.set(Event::JoystickZeroFire,  (b & PAPP_BTN_A) != 0);
    ev.set(Event::ConsoleSelect,     (b & PAPP_BTN_SELECT) != 0);
    ev.set(Event::ConsoleReset,      (b & PAPP_BTN_START) != 0);
    if (down & PAPP_BTN_L1) s_ldiff_b = !s_ldiff_b;
    if (down & PAPP_BTN_R1) s_rdiff_b = !s_rdiff_b;
    ev.set(Event::ConsoleLeftDiffA,  (down & PAPP_BTN_L1) && !s_ldiff_b);
    ev.set(Event::ConsoleLeftDiffB,  (down & PAPP_BTN_L1) && s_ldiff_b);
    ev.set(Event::ConsoleRightDiffA, (down & PAPP_BTN_R1) && !s_rdiff_b);
    ev.set(Event::ConsoleRightDiffB, (down & PAPP_BTN_R1) && s_rdiff_b);
    s_con->controller(Controller::Left).update();
    s_con->controller(Controller::Right).update();
    s_con->switches().update();

    TIA &tia = s_con->tia();
    s_dst = px;
    s_stride = stride;
    tia.update();
    s_dst = NULL;                                    /* menus and states never draw into a stale surface */
    int done = (int)tia.rowsOut() - s_ystart;        /* a shorter frame: the rest is black, as in Stella */
    if (done < 0) done = 0;
    for (int y = done; y < s_height; y++) memset(px + y * stride, 0, WIDTH * 2);

    s_snd_acc += RATE / s_con->getFramerate();
    int n = (int)s_snd_acc;
    if (n > (int)(sizeof s_snd / 4)) n = sizeof s_snd / 4;
    s_snd_acc -= n;
    ((SoundSDL &)s_os->sound()).processFragment(s_snd, n);
    shell_audio(s_snd, n);
    return px;
}

/* the launcher's a26 app: /sd/SAVES/a26/<rom file>.sav (FAT: same folder as A26) */
static void move_old_state(const char *rom, const char *sta)
{
    FILE *f = fopen(sta, "rb");
    if (f) { fclose(f); return; }
    const char *base = strrchr(rom, '/');
    char old[300];
    snprintf(old, sizeof old, "/sd/SAVES/A26/%s.sav", base ? base + 1 : rom);
    if (rename(old, sta) == 0) papp_log("A26: moved %s -> %s\n", old, sta);
}

static emu_shell_t app;

int main(int argc, char **argv)
{
    static const emu_system_t sys[] = { { "Atari 2600", "A26", ".bin,.a26" } };
    char rom[256];
    if (shell_pick(argc, argv, "Atari 2600", sys, 1, ".bin,.a26", rom, sizeof rom) < 0) return 0;

    long size = 0;
    uint8_t *data = shell_read_file(rom, &size);
    if (!data || size <= 0) return shell_message("Can't read this ROM.");
    string md5 = MD5(data, (uInt32)size);

    s_os = new OSystem();
    Properties props;
    s_os->propSet().getMD5(md5, props);
    string type = props.get(Cartridge_Type), id;
    Settings *settings = new Settings(s_os);
    settings->setValue("romloadcount", false);
    Cartridge *cart = Cartridge::create(data, (uInt32)size, md5, type, id, *s_os, *settings);
    papp_free(data);                                 /* the cartridge keeps its own copy */
    if (!cart) return shell_message("Can't load this Atari 2600 ROM.");
    s_con = new Console(s_os, cart, props);
    s_os->myConsole = s_con;
    s_con->initializeVideo();
    s_con->initializeAudio();

    TIA &tia = s_con->tia();
    s_ystart = (int)tia.ystart();
    s_height = (int)tia.height();
    const uInt32 *pal = s_con->getPalette(0);
    for (int i = 0; i < 256; i++) {
        uint32_t c = pal[i];
        s_pal[i] = (uint16_t)(((c >> 8) & 0xF800) | ((c >> 5) & 0x07E0) | ((c & 0xFF) >> 3));
    }
    if (props.get(Display_Phosphor) == "YES") {
        s_prev = (uint8_t *)papp_alloc(160 * s_height, PAPP_MEM_ANY, 4);
        if (s_prev) memset(s_prev, 0, 160 * s_height);
    }
    s_ldiff_b = props.get(Console_LeftDifficulty) == "B";
    s_rdiff_b = props.get(Console_RightDifficulty) == "B";
    tia_line_out = line_out;

    shell_saves("A26", rom);
    char sta[300];
    shell_path(sta, sizeof sta, ".sta");
    move_old_state(rom, sta);
    papp_log("A26: %s, md5 %s, type %s, %dx%d from line %d, %.2f fps, phosphor %s\n", rom, md5.c_str(),
             cart->name().c_str(), WIDTH, s_height, s_ystart, s_con->getFramerate(), s_prev ? "on" : "off");

    app.name = "Atari 2600";
    app.width = WIDTH;
    app.height = s_height;
    app.sharp = "sharp 2x";
    app.audio_rate = RATE;
    app.audio_channels = 2;
    app.frame = frame;
    app.cheat_mem = cheat_mem;
    app.reset = reset;
    app.state_save = state_save;
    app.state_load = state_load;
    return shell_run(&app);
}
