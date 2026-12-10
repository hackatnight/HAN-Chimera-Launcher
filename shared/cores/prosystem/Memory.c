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
 * Memory.c
 * ----------------------------------------------------------------------------
 */
#include <stdlib.h>
#include <string.h>
#include <esp_attr.h>
#include <esp_heap_caps.h>
#include "Memory.h"
#include "Equates.h"
#include "Bios.h"
#include "Cartridge.h"
#include "Pokey.h"
#include "Tia.h"
#include "Riot.h"

uint8_t *memory_ram = NULL;
uint8_t *memory_page[16];
uint8_t memory_page_rom[16];
uint16_t memory_slow_pages = 0;
uint8_t *memory_souper_ram = NULL;   /* P4: allocated for SOUPER carts only (was 32 KB of bss) */

/* P4: 64 KB, in FAST memory when it fits (shared/platform heap_caps: else PSRAM) */
int memory_Init(void)
{
   if(!memory_ram)
      memory_ram = (uint8_t *)heap_caps_malloc(MEMORY_SIZE, MALLOC_CAP_INTERNAL);
   return memory_ram != NULL;
}

void memory_Release(void)
{
   if(memory_ram)
      heap_caps_free(memory_ram);
   memory_ram = NULL;
   free(memory_souper_ram);
   memory_souper_ram = NULL;
}

/* as libretro: RAM below $4000; above it unmapped pages read 0 and their writes go to the cartridge */
void memory_Reset(void)
{
   uint32_t index;
   memset(memory_ram, 0, MEMORY_SIZE);
   for(index = 0; index < 16; index++)
   {
      memory_page[index]     = memory_ram + (index << 12);
      memory_page_rom[index] = index >= 4;
   }
   memory_slow_pages = cartridge_type == CARTRIDGE_TYPE_SOUPER ? 0x00f0 : 0;
   if(cartridge_type == CARTRIDGE_TYPE_SOUPER && !memory_souper_ram)
      memory_souper_ram = (uint8_t *)malloc(MEMORY_SOUPER_EXRAM_SIZE);
   if(memory_souper_ram)
      memset(memory_souper_ram, 0, MEMORY_SOUPER_EXRAM_SIZE);
}

uint16_t memory_souper_GetRamAddress(uint16_t address)
{
  uint8_t page = (address - 0x4000) >> 12;
  if((cartridge_souper_mode & CARTRIDGE_SOUPER_MODE_EXS) != 0)
  {
    if(address >= 0x6000 && address < 0x7000)
      page = cartridge_souper_ram_page_bank[0];
    else if(address >= 0x7000 && address < 0x8000)
      page = cartridge_souper_ram_page_bank[1];
  }
  return (address & 0x0fff) | ((uint16_t)page << 12);
}

IRAM_ATTR uint8_t memory_ReadSlow(uint16_t address)
{
   switch ( address )
   {
      case INTIM:
      case INTIM | 0x2:
         memory_ram[INTFLG] &= 0x7f;
         return memory_ram[INTIM];
      case INTFLG:
      case INTFLG | 0x2:
         memory_ram[INTFLG] &= 0x7f;
         return memory_ram[INTFLG];
      default:
         if(cartridge_type == CARTRIDGE_TYPE_SOUPER && address >= 0x4000 && address < 0x8000)
            return memory_souper_ram[memory_souper_GetRamAddress(address)];
         break;
   }

   return MEMORY_PEEK(address);
}

IRAM_ATTR void memory_Write(uint16_t address, uint8_t data)
{
   if(!memory_page_rom[address >> 12])
   {
      switch(address)
      {
         case WSYNC:
            if(!(cartridge_flags & 128))
               memory_ram[WSYNC] = true;
            break;
         case INPTCTRL:
            if(data == 22 && cartridge_IsLoaded()) 
               cartridge_Store(); 
            else if(data == 2 && bios_enabled)
               bios_Store();
            break;
         case INPT0:
         case INPT1:
         case INPT2:
         case INPT3:
         case INPT4:
         case INPT5:
            break;
         case AUDC0:
            tia_SetRegister(AUDC0, data);
            break;
         case AUDC1:
            tia_SetRegister(AUDC1, data);
            break;
         case AUDF0:
            tia_SetRegister(AUDF0, data);
            break;
         case AUDF1:
            tia_SetRegister(AUDF1, data);
            break;
         case AUDV0:
            tia_SetRegister(AUDV0, data);
            break;
         case AUDV1:
            tia_SetRegister(AUDV1, data);
            break;
         case SWCHA:	/*gdement:  Writing here actually writes to DRA inside the RIOT chip.
                       This value only indirectly affects output of SWCHA.  Ditto for SWCHB.*/
            riot_SetDRA(data);
            break;
         case SWCHB:
            riot_SetDRB(data);
            break;
         case TIM1T:
         case TIM1T | 0x8:
            riot_SetTimer(TIM1T, data);
            break;
         case TIM8T:
         case TIM8T | 0x8:
            riot_SetTimer(TIM8T, data);
            break;
         case TIM64T:
         case TIM64T | 0x8:
            riot_SetTimer(TIM64T, data);
            break;
         case T1024T:
         case T1024T | 0x8:
            riot_SetTimer(T1024T, data);
            break;
         default:
            if(cartridge_type == CARTRIDGE_TYPE_SOUPER && address >= 0x4000 && address < 0x8000)
            {
               memory_souper_ram[memory_souper_GetRamAddress(address)] = data;
               break;
            }
            /* Route writes to POKEY mapped below $4000 ($0440, $0450, $0800).
             * Writes to POKEY at $4000 are handled in cartridge_Write (ROM space). */
            if(cartridge_pokey_address && cartridge_pokey_address < 0x4000 &&
               address >= cartridge_pokey_address &&
               address < (uint16_t)(cartridge_pokey_address + 10))
            {
               pokey_SetRegister((uint16_t)(POKEY_AUDF1 + (address - cartridge_pokey_address)), data);
               break;
            }
            memory_ram[address] = data;
            if(address >= 8256 && address <= 8447)
               memory_ram[address - 8192] = data;
            else if(address >= 8512 && address <= 8702)
               memory_ram[address - 8192] = data;
            else if(address >= 64 && address <= 255)
               memory_ram[address + 8192] = data;
            else if(address >= 320 && address <= 511)
               memory_ram[address + 8192] = data;
            break;
            /*TODO: gdement:  test here for debug port.  Don't put it in the switch because that will change behavior.*/
      }
   }
   else
      cartridge_Write(address, data);
}

/* P4: whole 4 KB pages point into the data; a page only partly covered is copied into memory_ram */
void memory_WriteROM(uint16_t address, uint32_t size, const uint8_t* data)
{
   uint32_t a = address, end = (uint32_t)address + size;
   if(end > MEMORY_SIZE || data == NULL)
      return;
   while(a < end)
   {
      uint32_t page = a >> 12, page_end = (page + 1) << 12;
      uint32_t n = (end < page_end ? end : page_end) - a;
      if((a & 0x0fff) == 0 && n == 0x1000)
         memory_page[page] = (uint8_t *)data + (a - address);
      else
      {
         memcpy(memory_ram + a, data + (a - address), n);
         memory_page[page] = memory_ram + (page << 12);
      }
      memory_page_rom[page] = 1;
      a += n;
   }
}

void memory_ClearROM(uint16_t address, uint32_t size)
{
   uint32_t a, end = (uint32_t)address + size;
   if(end > MEMORY_SIZE)
      return;
   memset(memory_ram + address, 0, size);
   for(a = address & ~0x0fffu; a < end; a += 0x1000)
   {
      memory_page[a >> 12]     = memory_ram + a;
      memory_page_rom[a >> 12] = 0;
   }
}
