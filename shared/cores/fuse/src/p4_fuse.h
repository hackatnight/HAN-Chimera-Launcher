/* P4 glue for Fuse (replaces the libretro core's libretro.c): what the app calls. */
#pragma once
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define P4_FUSE_RATE   31250           /* Hz, mono 16-bit: 624 samples per 50.08 Hz frame */
#define P4_FUSE_W      320             /* the picture with its border */
#define P4_FUSE_H      240

typedef struct {
    uint32_t joy;                      /* 1 up, 2 down, 4 left, 8 right, 16 fire */
    int nkeys;
    uint16_t keys[8];                  /* Fuse input_key values held this frame */
} p4_input_t;
extern p4_input_t p4_input;           /* set before each p4_fuse_frame */

extern const char *p4_fuse_start_machine;   /* chosen by p4_fuse_load */
extern int p4_fuse_joystick;                /* JOYSTICK_TYPE_* (Kempston default) */
extern int p4_fuse_beta128;

/* Start Fuse with this content (whole file in memory, kept; name = its path, for the type and 128K hints).
   sys_dir = where trdos.rom and other ROMs not built in are looked for. 0 = ok. */
int  p4_fuse_load(const char *name, void *data, size_t size, const char *sys_dir, char *err, size_t errn);
/* One 50 Hz frame drawn into px (320 x 240, stride in pixels); buffer = which surface buffer (0/1).
   Sound goes to sound_out. Returns 1 while a tape is loading flat out (sound off): the app may run
   more frames and show only the last. */
int  p4_fuse_frame(uint16_t *px, int stride, int buffer);
/* the next tape side / disk of the game (data stays the caller's until another is inserted); 0 = ok */
int p4_fuse_insert(const char *name, void *data, size_t size);
void p4_fuse_redraw(void);                  /* next frames redraw everything (an overlay was drawn) */
void p4_fuse_reset(void);                   /* reboot and load the content again */
void p4_fuse_set_joystick(int type);
const char *p4_fuse_machine_name(void);
int  p4_fuse_state_save(const uint8_t **data, size_t *n);   /* SZX, valid until the next call */
int  p4_fuse_state_load(const uint8_t *data, size_t n);
extern void (*p4_fuse_sound)(const int16_t *s, int n);      /* the app's sound sink */
void p4_input_forget(void);

#ifdef __cplusplus
}
#endif
