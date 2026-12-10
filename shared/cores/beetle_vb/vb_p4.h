/* Beetle VB on the P4: the API apps/hn_vb uses (vb_p4.cpp) */
#pragma once
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define VBP4_AUDIO_RATE 44100
#define VBP4_W 384
#define VBP4_H 224
int      vbp4_load(const uint8_t *rom, size_t size);     /* 1 = ok; the ROM is copied */
/* one frame (50.27 Hz): left eye as RGB565 into px; keys = VB pad bits (VBP4_*); returns stereo frames in audio */
int      vbp4_run(uint16_t *px, int stride, uint16_t keys, int16_t *audio, int audio_max);
void     vbp4_set_color(uint32_t rgb);                   /* 0xRRGGBB of the brightest shade */
void     vbp4_reset(void);
void     vbp4_unload(void);
uint8_t *vbp4_wram(void);                                /* 64 KB at 0x05000000 */
uint8_t *vbp4_sram(size_t *size);                        /* cart RAM at 0x06000000 */
uint8_t *vbp4_state_save(size_t *size);                  /* malloc'd, free() */
int      vbp4_state_load(const uint8_t *data, size_t size);
/* pad bits (Mednafen VB order) */
#define VBP4_A       0x0001
#define VBP4_B       0x0002
#define VBP4_R       0x0004
#define VBP4_L       0x0008
#define VBP4_RU      0x0010
#define VBP4_RR      0x0020
#define VBP4_LR      0x0040
#define VBP4_LL      0x0080
#define VBP4_LD      0x0100
#define VBP4_LU      0x0200
#define VBP4_START   0x0400
#define VBP4_SELECT  0x0800
#define VBP4_RL      0x1000
#define VBP4_RD      0x2000
#ifdef __cplusplus
}
#endif
