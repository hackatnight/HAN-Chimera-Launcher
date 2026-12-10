/*
 * The frame every emulator app shares: ROM browser, save paths, crash-safe files, audio pacing,
 * the screen surface, stats overlay, in-game menu (X or Y) and the main loop.
 * An app fills an emu_shell_t with its core's hooks and calls shell_run(); the cores never see this file.
 *
 *   static const emu_system_t sys[] = { { "NES", "NES" } };
 *   if (shell_pick(argc, argv, "NES", sys, 1, ".nes", rom, sizeof rom) < 0) return 0;
 *   shell_saves("NES", rom);                       // -> /sd/SAVES/NES/<rom name>.<ext>
 *   ... start the core ...
 *   return shell_run(&app);
 */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "papp/papp.h"

/* browser title; folder under /sd/ROMS; optional: this system's extensions (NULL = shell_pick's), files to hide */
typedef struct { const char *title, *dir, *exts, *exclude; } emu_system_t;
struct emu_mem;

typedef struct {
    const char *name;                      /* menu title and message boxes */
    int width, height;                     /* frame size (RGB565) */
    const char *sharp;                     /* label for integer scaling, e.g. "sharp 3x" */
    int aspect43;                          /* every frame size is a 4:3 picture (PS1): sizes that are not 4:3
                                            * (512x240, 368x480 ..) fill the screen instead of integer scaling */
    int turn;                              /* how the picture is turned on screen: 0 = not, 1 = quarter turn clockwise,
                                            * 2 = counter-clockwise, 3 = half turn. The shell turns the d-pad to match,
                                            * so up on the pad is always up on the screen; may change any time */
    uint32_t menu_buttons;                 /* PAPP_BTN_* that open the in-game menu; 0 = X or Y. Systems whose games
                                            * use X/Y (SNES, Genesis 6-button, Neo Geo) pick others, e.g. L2/R2/L3/R3 */
    uint32_t audio_rate;                   /* rate declared to the launcher */
    int audio_channels;                    /* 1 or 2, signed 16-bit */
    /* One frame. buttons = PAPP_BTN_* of both pads. Draw into px (stride in pixels) and return px,
     * or return the core's own width-stride frame, or NULL = no new picture (frame skipped). */
    const uint16_t *(*frame)(uint16_t *px, int stride, uint32_t buttons);
    /* Optional (NULL = not offered) */
    const char *(*title)(void);            /* in-game menu title (default: name) */
    const char *(*display_item)(int next); /* extra Display menu line, e.g. the palette; next = step it first */
                                           /* it may change width/height: the shell then remakes the surface */
    void (*reset)(void);
    void (*save)(int force);               /* battery save: every 5 s (force 0 = only if changed), menu, exit */
    int  (*state_save)(const char *path);  /* 0 = ok; the shell writes to a temp name, then renames */
    int  (*state_load)(const char *path);
    /* in-game menu line for the next tape side / disk of a multi-part game, e.g. "Tape: Side A > Side B";
       NULL = none for this game. next = switch to it (the menu then closes) */
    const char *(*media_item)(int next);
    int fit;                               /* always the largest size that keeps the frame's shape (DS layouts):
                                            * no integer scaling, no "Picture" line in the Display menu */
    const char *(*display_item2)(int next);/* a second Display menu line (after display_item), same rules */
    const char *(*display_item3)(int next);/* a third one (after display_item2), same rules */
    /* Cheats (emu_cheats.inc): the RAM a cheat may write, as regions at their CPU addresses, filled into
     * out (at most max); returns the count. Called every frame (pointers may move with bank switches).
     * NULL = no Cheats line in the menu. */
    int (*cheat_mem)(struct emu_mem *out, int max);
} emu_shell_t;

/* A RAM region for cheats */
typedef struct emu_mem {
    uint8_t *p;
    uint32_t base, size;                   /* CPU address of p[0], bytes */
    uint8_t flags;                         /* EMU_MEM_* */
    int8_t bank;                           /* Game Boy Color WRAM bank of this region at D000, -1 = any */
} emu_mem_t;
#define EMU_MEM_SWAP16 1                   /* kept as host-order 16-bit words of a big-endian bus (68000 cores):
                                            * byte a lives at p[a ^ 1] */
#define EMU_MEM_BE     2                   /* multi-byte cheat values are big-endian (68000) */

/* argv[1] if given, else the browser (a system menu first when more than one folder exists).
 * Returns the system index, -1 = cancelled. */
int  shell_pick(int argc, char **argv, const char *name, const emu_system_t *sys, int n,
                const char *exts, char *rom, size_t rom_n);
/* Save folder /sd/SAVES/<sys> (created) and the ROM's base name for shell_path. */
void shell_saves(const char *sys, const char *rom);
/* /sd/SAVES/<sys>/<rom name without extension><ext> */
void shell_path(char *out, size_t n, const char *ext);

uint8_t *shell_read_file(const char *path, long *n);        /* whole file in PSRAM (papp_free), NULL = failed */
int  shell_write_safe(const char *path, const void *data, size_t n);   /* temp file, then rename */

void shell_audio(const short *samples, int frames);         /* blocks when full: paces the game */
int  shell_audio_queued_ms(void);                           /* -1 = no stream */
uint8_t shell_pad8(uint32_t buttons);                       /* GB/NES order: R L U D A B Select Start */

int  shell_message(const char *msg);                        /* message box titled with the app name; returns 1 */
int  shell_run(const emu_shell_t *app);                     /* until Exit game / Home; returns 0 */
/* The surface the frame hook draws into (NULL outside shell_run): for papp_disp_blit, e.g. the PPA cropping
 * a core frame with margins into it; return px from the hook afterwards. */
papp_surface_t *shell_surface(void);
