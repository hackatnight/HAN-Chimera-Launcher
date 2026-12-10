/* P4: Fuse draws 8-pixel chunks straight into the app's RGB565 surface (image_buffer, stride hard_width),
   320 x 240 with the border. No frame buffer of our own, no copies. Timex hi-res (640 wide) is not built:
   those machines are not offered. */
#include <externs.h>
#include <machine.h>
#include "esp_attr.h"

int uidisplay_init(int width, int height)
{
   (void)width;
   (void)height;
   return 0;
}

void uidisplay_area(int x, int y, int w, int h)
{
   (void)x; (void)y; (void)w; (void)h;
}

void uidisplay_frame_end(void)
{
   show_frame = 1;
}

int uidisplay_hotswap_gfx_mode(void) { return 0; }
int uidisplay_end(void) { return 0; }

/* Fuse's frame is 320 x 288 (48 border lines above and below the 192); the surface shows 24 of each */
#define CROP_TOP 24

IRAM_ATTR void uidisplay_putpixel(int x, int y, int color)
{
   y -= CROP_TOP;
   if (!image_buffer || (unsigned)y >= 240 || machine_current->timex) return;
   image_buffer[y * hard_width + x] = palette[color];
}

IRAM_ATTR void uidisplay_plot8(int x, int y, libspectrum_byte data, libspectrum_byte ink, libspectrum_byte paper)
{
   y -= CROP_TOP;
   if (!image_buffer || (unsigned)y >= 240 || machine_current->timex) return;
   uint32_t i = palette[ink], p = palette[paper];
   uint32_t *o = (uint32_t *)(image_buffer + y * hard_width + (x << 3));   /* x * 8: always 4-byte aligned */
   /* two pixels per 32-bit write, first pixel in the low half */
   o[0] = (data & 0x80 ? i : p) | (data & 0x40 ? i : p) << 16;
   o[1] = (data & 0x20 ? i : p) | (data & 0x10 ? i : p) << 16;
   o[2] = (data & 0x08 ? i : p) | (data & 0x04 ? i : p) << 16;
   o[3] = (data & 0x02 ? i : p) | (data & 0x01 ? i : p) << 16;
}

void uidisplay_plot16(int x, int y, libspectrum_word data, libspectrum_byte ink, libspectrum_byte paper)
{
   (void)x; (void)y; (void)data; (void)ink; (void)paper;   /* Timex hi-res only */
}

void uidisplay_frame_save(void) {}
void uidisplay_frame_restore(void) {}
