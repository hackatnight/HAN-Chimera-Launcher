/* P4: what the compat layer shares with the glue (src/p4_fuse.c, which replaces libretro.c). No libretro API. */
#ifndef EXTERNS_H
#define EXTERNS_H

#include <libspectrum.h>
#include <stdint.h>
#include <stddef.h>

#include <settings.h>
#include <input.h>
#include <keyboard.h>
#include <ui/ui.h>

extern double total_time_ms;            /* emulated time, advanced one frame per p4_fuse_frame() */
extern uint16_t *image_buffer;          /* the surface this frame draws into (NULL = draw nothing) */
extern unsigned hard_width;             /* its stride in pixels */
extern int show_frame, some_audio;      /* set by uidisplay_frame_end() / sound_lowlevel_frame() */
extern uint16_t *palette;               /* 16 Spectrum colours as RGB565 */
extern void *snapshot_buffer;           /* the last snapshot written (states) */
extern size_t snapshot_size;
extern void *tape_data;                 /* the loaded content, opened by Fuse as tape_wildcard ("*.tzx") */
extern size_t tape_size;
extern char tape_wildcard[32];
extern char system_dir[256];            /* where extra ROMs are looked for (trdos.rom ...) */

void p4_log(const char *fmt, ...);
void p4_sound_out(const libspectrum_signed_word *data, int len);

/* From Fuse */
extern settings_info settings_current;

int fuse_init(int argc, char **argv);
int fuse_end(void);
int tape_is_playing(void);
void z80_do_opcodes(void);
int event_do_events(void);
int fuse_emulation_pause(void);
int fuse_emulation_unpause(void);
int snapshot_update(void);
int snapshot_write(const char *filename);
int snapshot_read_buffer(const unsigned char *buffer, size_t length, libspectrum_id_t type);

#endif /* EXTERNS_H */
