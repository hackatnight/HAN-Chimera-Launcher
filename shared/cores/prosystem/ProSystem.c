/* ----------------------------------------------------------------------------
 *   ___  ___  ___  ___       ___  ____  ___  _  _
 *  /__/ /__/ /  / /__  /__/ /__    /   /_   / |/ /
 * /    / \  /__/ ___/ ___/ ___/   /   /__  /    /  emulator
 *
 * ----------------------------------------------------------------------------
 * Copyright 2003,2004 Greg Stanton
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
 * Palette.c
 * ----------------------------------------------------------------------------
 */
#include "ProSystem.h"
#include <string.h>
#include "Equates.h"
#include "Bios.h"
#include "Cartridge.h"
#include "Maria.h"
#include "Memory.h"
#include "Region.h"
#include "Riot.h"
#include "Sally.h"
#include "Tia.h"
#include "Pokey.h"
#include <esp_attr.h>
#define PRO_SYSTEM_STATE_HEADER "PRO-SYSTEM STATE"

static uint32_t prosystem_cycles = 0;
uint16_t prosystem_frequency     = 60;
uint16_t prosystem_scanlines     = 262;

void prosystem_Reset(void)
{
   if(!cartridge_IsLoaded())
      return;

   sally_Reset();
   region_Reset();
   tia_Clear();
   tia_Reset();
   pokey_Clear();
   pokey_Reset();
   memory_Reset();
   maria_Clear();
   maria_Reset();
   riot_Reset ();

   if(bios_enabled)
      bios_Store();
   else
      cartridge_Store();

   prosystem_cycles = sally_ExecuteRES();
}

IRAM_ATTR void prosystem_ExecuteFrame(const uint8_t* input)
{
   riot_SetInput(input);

   for(maria_scanline = 1; maria_scanline <= prosystem_scanlines; maria_scanline++)
   {
      uint32_t cycles;
      if(maria_scanline == maria_displayArea.top)
         memory_ram[MSTAT] = 0;
      if(maria_scanline == maria_displayArea.bottom)
         memory_ram[MSTAT] = 128;

      prosystem_cycles %= 456;
      while(prosystem_cycles < 28)
      {
         cycles = sally_ExecuteInstruction();
         prosystem_cycles += (cycles << 2);

         if(riot_timing)
            riot_UpdateTimer(cycles);

         if(memory_ram[WSYNC] && !(cartridge_flags & CARTRIDGE_WSYNC_MASK))
         {
            prosystem_cycles  = 456;
            memory_ram[WSYNC] = false;
            break;
         }
      }

      cycles = maria_RenderScanline();
      if(cartridge_flags & CARTRIDGE_CYCLE_STEALING_MASK)
         prosystem_cycles += cycles;

      while(prosystem_cycles < 456)
      {
         cycles = sally_ExecuteInstruction();
         prosystem_cycles += (cycles << 2);
         if(riot_timing)
            riot_UpdateTimer(cycles);

         if(memory_ram[WSYNC] && !(cartridge_flags & CARTRIDGE_WSYNC_MASK))
         {
            prosystem_cycles = 456;
            memory_ram[WSYNC] = false;
            break;
         }
      }
      tia_Process(2);
      if(cartridge_pokey_address)
         pokey_Process(2);

   }
}

/* P4: returns the state size (0 = failed) */
uint32_t prosystem_Save(char *buffer, bool fast_saves)
{
   uint32_t size = 0;
   uint32_t index;

   for(index = 0; index < 16; index++)
      buffer[size + index] = PRO_SYSTEM_STATE_HEADER[index];
   size += 16;

   buffer[size++] = 1;
   for(index = 0; index < 4; index++)
      buffer[size + index] = 0;
   size += 4;

   for(index = 0; index < 32; index++)
      buffer[size + index] = cartridge_digest[index];
   size += 32;

   buffer[size++] = sally_a;
   buffer[size++] = sally_x;
   buffer[size++] = sally_y;
   buffer[size++] = sally_p;
   buffer[size++] = sally_s;
   buffer[size++] = sally_pc.b.l;
   buffer[size++] = sally_pc.b.h;
   buffer[size++] = cartridge_bank;

   for(index = 0; index < 16384; index++)
      buffer[size + index] = memory_ram[index];
   size += 16384;

   if (fast_saves)
   {
      if (bios_enabled)
      {
         save_uint32_to_buffer(buffer, &size, bios_size);
         /* P4: libretro wrote buffer[size + 64K - bios_size ...], far past the state */
         for(index = 0; index < bios_size; index++)
            buffer[size + index] = MEMORY_PEEK(MEMORY_SIZE - bios_size + index);
         size += bios_size;
      }
 
      for(index = 0; index < TIA_BUFFER_SIZE; index++)
         buffer[size + index] = tia_buffer[index];
      size += TIA_BUFFER_SIZE;

      for(index = 0; index < 2; index++)
      {
         buffer[size++] = tia_volume[index];
         buffer[size++] = tia_counterMax[index];
         buffer[size++] = tia_counter[index];
         buffer[size++] = tia_audc[index];
         buffer[size++] = tia_audf[index];
         buffer[size++] = tia_audv[index];

         save_uint32_to_buffer(buffer, &size, tia_poly4Cntr[index]);
         save_uint32_to_buffer(buffer, &size, tia_poly5Cntr[index]);
         save_uint32_to_buffer(buffer, &size, tia_poly9Cntr[index]);
      }
      buffer[size++] = tia_soundCntr;

      save_uint32_to_buffer(buffer, &size, pokey_soundCntr);

      for(index = 0; index < 4; index++)
      {
         buffer[size++] = pokey_audf[index];
         buffer[size++] = pokey_audc[index];
         buffer[size++] = pokey_output[index];
         buffer[size++] = pokey_outVol[index];
      }
      buffer[size++] = pokey_audctl;

      save_uint32_to_buffer(buffer, &size, pokey_poly17Size);
      save_uint32_to_buffer(buffer, &size, pokey_polyAdjust);
      save_uint32_to_buffer(buffer, &size, pokey_poly04Cntr);
      save_uint32_to_buffer(buffer, &size, pokey_poly05Cntr);
      save_uint32_to_buffer(buffer, &size, pokey_poly17Cntr);

      for(index = 0; index < 4; index++)
      {
         save_uint32_to_buffer(buffer, &size, pokey_divideMax[index]);
         save_uint32_to_buffer(buffer, &size, pokey_divideCount[index]);
      }

      save_uint32_to_buffer(buffer, &size, pokey_sampleMax);

      for(index = 0; index < 2; index++)
      {
         save_uint32_to_buffer(buffer, &size, pokey_sampleCount[index]);
      }

      save_uint32_to_buffer(buffer, &size, pokey_baseMultiplier);

      buffer[size++] = pokey_skctl;
      buffer[size++] = pokey_filterSample[0];
      buffer[size++] = pokey_filterSample[1];
   }

   if(cartridge_type == CARTRIDGE_TYPE_SUPERCART_RAM)
   {
      for(index = 0; index < 16384; index++)
         buffer[size + index] = memory_ram[16384 + index];
      size += 16384;
   }
   else if(cartridge_type == CARTRIDGE_TYPE_SOUPER)
   {
      buffer[size++] = cartridge_souper_chr_bank[0];
      buffer[size++] = cartridge_souper_chr_bank[1];
      buffer[size++] = cartridge_souper_mode;
      buffer[size++] = cartridge_souper_ram_page_bank[0];
      buffer[size++] = cartridge_souper_ram_page_bank[1];
      for(index = 0; index < MEMORY_SOUPER_EXRAM_SIZE; index++)
         buffer[size + index] = memory_souper_ram[index];
      size += MEMORY_SOUPER_EXRAM_SIZE;
      buffer[size++] = 0;   /* BupChip flags, volume, song (no BupChip on the P4) */
      buffer[size++] = 0;
      buffer[size++] = 0;
   }

   return size;
}

bool prosystem_Load(const char *buffer, bool fast_saves)
{
   uint32_t index;
   char digest[33] = {0};
   uint32_t offset = 0;

   for(index = 0; index < 16; index++)
   {
      /* File is not a valid ProSystem save state. */
      if(buffer[offset + index] != PRO_SYSTEM_STATE_HEADER[index])
         return false;
   }
   offset += 16;
   buffer[offset++];

   for(index = 0; index < 4; index++);
   offset += 4;

   for(index = 0; index < 32; index++)
      digest[index] = buffer[offset + index];

   offset += 32;

   /* Does not match loaded cartridge digest? */
   if(strcmp(cartridge_digest, digest) != 0)
      return false;

   sally_a      = buffer[offset++];
   sally_x      = buffer[offset++];
   sally_y      = buffer[offset++];
   sally_p      = buffer[offset++];
   sally_s      = buffer[offset++];
   sally_pc.b.l = buffer[offset++];
   sally_pc.b.h = buffer[offset++];

   cartridge_StoreBank(buffer[offset++]);

   for(index = 0; index < 16384; index++)
      memory_ram[index] = buffer[offset + index];
   offset += 16384;

   if (fast_saves)
   {
      if (bios_enabled)
      {
         bios_size = read_uint32_from_buffer(buffer, &offset);
         /* P4: the BIOS is ROM: nothing to restore (libretro wrote past memory_ram) */
         offset += bios_size;
      }

      for(index = 0; index < TIA_BUFFER_SIZE; index++)
         tia_buffer[index] = buffer[offset + index];
      offset += TIA_BUFFER_SIZE;

      for(index = 0; index < 2; index++)
      {
         tia_volume[index] = buffer[offset++];
         tia_counterMax[index] = buffer[offset++];
         tia_counter[index] = buffer[offset++];
         tia_audc[index] = buffer[offset++];
         tia_audf[index] = buffer[offset++];
         tia_audv[index] = buffer[offset++];
         tia_poly4Cntr[index] = read_uint32_from_buffer(buffer, &offset);
         tia_poly5Cntr[index] = read_uint32_from_buffer(buffer, &offset);
         tia_poly9Cntr[index] = read_uint32_from_buffer(buffer, &offset);
      }
      tia_soundCntr = buffer[offset++];

      pokey_soundCntr = read_uint32_from_buffer(buffer, &offset);

      for(index = 0; index < 4; index++)
      {
         pokey_audf[index] = buffer[offset++];
         pokey_audc[index] = buffer[offset++];
         pokey_output[index] = buffer[offset++];
         pokey_outVol[index] = buffer[offset++];
      }
      pokey_audctl = buffer[offset++];

      pokey_poly17Size = read_uint32_from_buffer(buffer, &offset);
      pokey_polyAdjust = read_uint32_from_buffer(buffer, &offset);
      pokey_poly04Cntr = read_uint32_from_buffer(buffer, &offset);
      pokey_poly05Cntr = read_uint32_from_buffer(buffer, &offset);
      pokey_poly17Cntr = read_uint32_from_buffer(buffer, &offset);

      for(index = 0; index < 4; index++)
      {
         pokey_divideMax[index] = read_uint32_from_buffer(buffer, &offset);
         pokey_divideCount[index] = read_uint32_from_buffer(buffer, &offset);
      }

      pokey_sampleMax = read_uint32_from_buffer(buffer, &offset);

      for(index = 0; index < 2; index++)
      {
         pokey_sampleCount[index] = read_uint32_from_buffer(buffer, &offset);
      }

      pokey_baseMultiplier = read_uint32_from_buffer(buffer, &offset);

      pokey_skctl = buffer[offset++];
      pokey_filterSample[0] = buffer[offset++];
      pokey_filterSample[1] = buffer[offset++];
   }

   if(cartridge_type == CARTRIDGE_TYPE_SUPERCART_RAM)
   {
      for(index = 0; index < 16384; index++)
         memory_ram[16384 + index] = buffer[offset + index];
      offset += 16384; 
   }
   else if(cartridge_type == CARTRIDGE_TYPE_SOUPER)
   {
      cartridge_souper_chr_bank[0] = buffer[offset++];
      cartridge_souper_chr_bank[1] = buffer[offset++];
      cartridge_souper_mode = buffer[offset++];
      cartridge_souper_ram_page_bank[0] = buffer[offset++];
      cartridge_souper_ram_page_bank[1] = buffer[offset++];
      for(index = 0; index < MEMORY_SOUPER_EXRAM_SIZE; index++)
         memory_souper_ram[index] = buffer[offset++];
      offset += 3;          /* BupChip */
   }

   return true;
}

void prosystem_Close(bool persistent_data)
{
   cartridge_Release(persistent_data);
   maria_Reset();
   maria_Clear();
   memory_Reset();
   tia_Reset();
   tia_Clear();
}

uint32_t read_uint32_from_buffer(const char* buffer, uint32_t* offset)
{
    uint32_t index = *offset;
    *offset += 8;
    return (uint32_t)buffer[index]     << 28 |
           (uint32_t)buffer[index + 1] << 24 |
           (uint32_t)buffer[index + 2] << 20 |
           (uint32_t)buffer[index + 3] << 16 |
           (uint32_t)buffer[index + 4] << 12 |
           (uint32_t)buffer[index + 5] << 8  |
           (uint32_t)buffer[index + 6] << 4  |
           (uint32_t)buffer[index + 7];
}

void save_uint32_to_buffer(char* buffer, uint32_t* size, uint32_t data)
{
   int i;
   uint8_t shiftby = 32;
   uint32_t index = *size;
   *size += 8;
   for (i = 0; i < 8; i++)
      buffer[index++] = (data >> (shiftby -= 4)) & 0xF;
}
