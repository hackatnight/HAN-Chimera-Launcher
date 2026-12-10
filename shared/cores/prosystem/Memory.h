/* ----------------------------------------------------------------------------
 * Memory.h  (ProSystem, Greg Stanton; libretro prosystem-libretro, GPL v2)
 * P4: the 64 KB address space is 16 pages of 4 KB (the launcher's prosystem fork): a ROM page points into the
 * cartridge, so a bank switch moves pointers instead of copying 16 KB; RAM pages point into memory_ram at the
 * same offset. memory_rom[64 KB] became memory_page_rom[16].
 * ----------------------------------------------------------------------------
 */
#ifndef MEMORY_H
#define MEMORY_H

#define MEMORY_SIZE 65536
#define MEMORY_SOUPER_EXRAM_SIZE 32768

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

extern uint8_t *memory_ram;              /* 64 KB: RAM and unmapped pages (FAST when it fits) */
extern uint8_t *memory_page[16];         /* what each 4 KB page reads from */
extern uint8_t memory_page_rom[16];      /* writes go to the cartridge */
extern uint16_t memory_slow_pages;       /* pages with side effects on read (SOUPER RAM) */
extern uint8_t *memory_souper_ram;      /* SOUPER carts only (NULL otherwise) */

extern int memory_Init(void);            /* allocates memory_ram; 0 = out of memory */
extern void memory_Release(void);
extern void memory_Reset(void);
extern uint8_t memory_ReadSlow(uint16_t address);
extern void memory_Write(uint16_t address, uint8_t data);
extern void memory_WriteROM(uint16_t address, uint32_t size, const uint8_t* data);
extern void memory_ClearROM(uint16_t address, uint32_t size);
extern uint16_t memory_souper_GetRamAddress(uint16_t address);

/* a read without side effects (MARIA DMA, vectors) */
#define MEMORY_PEEK(a) (memory_page[((a) & 0xffff) >> 12][(a) & 0x0fff])

static inline uint8_t memory_Read(uint16_t address)
{
   /* INTIM / INTFLG (and their mirrors) clear the timer flag */
   if(((address & 0xfffc) == 0x0284) | ((memory_slow_pages >> (address >> 12)) & 1))
      return memory_ReadSlow(address);
   return MEMORY_PEEK(address);
}

#ifdef __cplusplus
}
#endif

#endif
