/* Stats overlay for the emulator apps: fps, emulation time per frame, chip temperature, drawn into the
 * top-left of the app's own RGB565 frame (so it scales with the picture). Header-only.
 *   p4_stats_frame(emu_us)          once per frame with that frame's emulation time
 *   p4_stats_draw(px, stride, w)    after the frame is drawn, when the overlay is on */
#pragma once
#include <stdio.h>
#include <stdint.h>
#include "papp/papp.h"
#include "font8x16.h"                    /* launcher lx_gfx font, ASCII 32-126 */

typedef struct { int frames; int64_t emu_us, t0; char line[40]; } p4_stats_t;
static p4_stats_t g_p4_stats;

static inline void p4_stats_frame(int64_t emu_us)
{
    p4_stats_t *s = &g_p4_stats;
    int64_t now = papp_time_us();
    if (!s->t0) s->t0 = now;
    s->frames++;
    s->emu_us += emu_us;
    if (now - s->t0 < 1000000) return;
    int t = papp_chip_temp();
    float fps = s->frames * 1e6f / (float)(now - s->t0), ms = s->emu_us / 1000.0f / s->frames;
    if (t == PAPP_TEMP_NONE) snprintf(s->line, sizeof s->line, "%.0f fps %.2f ms", fps, ms);
    else snprintf(s->line, sizeof s->line, "%.0f fps %.2f ms %d.%dC", fps, ms, t / 10, (t < 0 ? -t : t) % 10);
    s->frames = 0;
    s->emu_us = 0;
    s->t0 = now;
}

static inline void p4_stats_draw(uint16_t *px, int stride, int w)
{
    const char *str = g_p4_stats.line;
    int n = 0;
    while (str[n] && (n + 1) * 8 + 4 <= w) n++;
    if (!px || !n) return;
    for (int y = 0; y < 18; y++)                               /* dark box, then white text */
        for (int x = 0; x < n * 8 + 4; x++) px[y * stride + x] = 0x0000;
    for (int i = 0; i < n; i++) {
        unsigned char ch = (unsigned char)str[i];
        if (ch < 32 || ch > 126) continue;
        const uint8_t *g = FONT_8x16[ch - 32];
        for (int r = 0; r < 16; r++)
            for (int b = 0; b < 8; b++)
                if (g[r] & (0x80 >> b)) px[(r + 1) * stride + 2 + i * 8 + b] = 0xFFFF;
    }
}
