/* ----------------------------------------------------------------------------
 *   ___  ___  ___  ___       ___  ____  ___  _  _
 *  /__/ /__/ /  / /__  /__/ /__    /   /_   / |/ /
 * /    / \  /__/ ___/ ___/ ___/   /   /__  /    /  emulator
 *
 * ----------------------------------------------------------------------------
 * Copyright 2005 Greg Stanton
 * 
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 * ----------------------------------------------------------------------------
 * Maria.h
 * ----------------------------------------------------------------------------
 */
#ifndef MARIA_H
#define MARIA_H


#include <stdint.h>
#include "Rect.h"

#ifdef __cplusplus
extern "C" {
#endif

extern void maria_Reset(void);
extern uint32_t maria_RenderScanline(void);
extern void maria_Clear(void);

extern rect maria_displayArea;
extern rect maria_visibleArea;
/* P4: the frame the visible lines go to (NULL = none), its stride in pixels, RGB565 of the 256 colours */
extern uint16_t *maria_out;
extern int maria_out_stride;
extern uint16_t maria_pal16[256];
extern uint16_t maria_scanline;

#ifdef __cplusplus
}
#endif

#endif
