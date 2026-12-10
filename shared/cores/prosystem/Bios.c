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
 * Bios.c
 * ----------------------------------------------------------------------------
 */
#include <stdlib.h>

#include <string.h>
#include "Bios.h"
#include "Memory.h"

#define BIOS_SOURCE "Bios.cpp"

bool bios_enabled = false;

static uint8_t* bios_data = NULL;
uint16_t bios_size = 0;

/* P4: the app reads the file; the BIOS keeps a copy */
bool bios_Load(const uint8_t *data, uint32_t size)
{
   bios_Release();
   if(!data || size == 0 || size > 0xc000)
      return false;
   bios_data = (uint8_t*)malloc(size);
   if(!bios_data)
      return false;
   memcpy(bios_data, data, size);
   bios_size = (uint16_t)size;
   return true;
}

bool bios_IsLoaded(void)
{
  return (bios_data != NULL)? true: false;
}

void bios_Release(void)
{
   if (bios_data)
      free(bios_data);
   bios_data = NULL;
   bios_size = 0;
}

void bios_Store(void)
{
   if(bios_data != NULL && bios_enabled)
      memory_WriteROM(65536 - bios_size, bios_size, bios_data);
}
