/* HN: cartridge ROM streamed from the SD card (DS ROMs are 8-512 MB, the board has 32 MB PSRAM).
   The first HeadLen bytes stay resident and writable (header + secure area: melonDS re-encrypts it in place);
   the rest is read in 64 KB pages through a small cache. A ROM that fits is resident whole (HeadLen = length).
   Built only with HN_ROM_STREAM; the cart code calls ROMBlock()/HnRom::Read() instead of indexing ROM[]. */
#ifndef HN_ROM_H
#define HN_ROM_H

#include "types.h"
#include <stdio.h>

namespace melonDS::HnRom
{
static constexpr u32 PageBits = 16;                 /* 64 KB pages; a cart read never crosses a 4 KB block */
static constexpr u32 PageSize = 1u << PageBits;

/* file: open ROM file (kept open); len: its real length; head: resident buffer of headlen bytes already read;
   cache_bytes: page cache size (0 = no cache needed, the head holds it all). Returns false if out of memory. */
bool Open(FILE* file, u32 len, u8* head, u32 headlen, u32 cache_bytes);
void Close();

extern u8* Head;
extern u32 HeadLen;
extern u32 Length;                                  /* real file length; reads past it give 0xFF */

const u8* AtSlow(u32 addr);
/* pointer to the byte at addr, valid to the end of its 4 KB block (until the next At/Read) */
inline const u8* At(u32 addr) { return addr < HeadLen ? Head + addr : AtSlow(addr); }
void Read(void* dst, u32 off, u32 len);
inline u32 Read32(u32 off) { u32 v; Read(&v, off, 4); return v; }

struct Stats { u32 reads, hits, misses; };
Stats GetStats(bool reset);
}

#endif
