/* HN: streamed cartridge ROM, see hn_rom.h. Direct-mapped page table (page -> slot), slots reused round-robin. */
#include "hn_rom.h"
#include <stdlib.h>
#include <string.h>

namespace melonDS::HnRom
{
u8* Head = nullptr;
u32 HeadLen = 0;
u32 Length = 0;

static FILE* File = nullptr;
static u8* Cache = nullptr;                 /* nslots * PageSize */
static u32 NSlots = 0, Next = 0;
static s16* PageSlot = nullptr;             /* page -> slot or -1 */
static u32* SlotPage = nullptr;             /* slot -> page or ~0 */
static u32 NPages = 0;
static u32 LastPage = ~0u;
static const u8* LastPtr = nullptr;
static u8 Blank[4096];
static Stats St;

bool Open(FILE* file, u32 len, u8* head, u32 headlen, u32 cache_bytes)
{
    Close();
    File = file; Length = len; Head = head; HeadLen = headlen;
    memset(Blank, 0xFF, sizeof Blank);
    if (headlen >= len) return true;
    NPages = (u32)(((u64)len + PageSize - 1) >> PageBits);
    NSlots = cache_bytes >> PageBits;
    if (NSlots < 4) NSlots = 4;
    if (NSlots > 32767) NSlots = 32767;
    Cache = (u8*)malloc((size_t)NSlots * PageSize);
    PageSlot = (s16*)malloc(NPages * sizeof(s16));
    SlotPage = (u32*)malloc(NSlots * sizeof(u32));
    if (!Cache || !PageSlot || !SlotPage) { Close(); return false; }
    for (u32 i = 0; i < NPages; i++) PageSlot[i] = -1;
    for (u32 i = 0; i < NSlots; i++) SlotPage[i] = ~0u;
    return true;
}

void Close()
{
    free(Cache); free(PageSlot); free(SlotPage);
    Cache = nullptr; PageSlot = nullptr; SlotPage = nullptr;
    NSlots = NPages = Next = 0; LastPage = ~0u; LastPtr = nullptr;
    File = nullptr; Head = nullptr; HeadLen = Length = 0;
}

const u8* AtSlow(u32 addr)
{
    if (addr >= Length || !Cache) return Blank + (addr & 0xFFF);
    u32 page = addr >> PageBits;
    St.reads++;
    if (page == LastPage) { St.hits++; return LastPtr + (addr & (PageSize - 1)); }
    s16 slot = PageSlot[page];
    if (slot >= 0) St.hits++;
    else
    {
        St.misses++;
        slot = (s16)Next;
        Next = (Next + 1) % NSlots;
        if (SlotPage[slot] != ~0u) PageSlot[SlotPage[slot]] = -1;
        u8* dst = Cache + (size_t)slot * PageSize;
        u32 off = page << PageBits;
        u32 n = Length - off < PageSize ? Length - off : PageSize;
        size_t got = 0;
        if (fseek(File, (long)off, SEEK_SET) == 0) got = fread(dst, 1, n, File);
        if (got < PageSize) memset(dst + got, 0xFF, PageSize - got);
        SlotPage[slot] = page;
        PageSlot[page] = slot;
    }
    LastPage = page;
    LastPtr = Cache + (size_t)slot * PageSize;
    return LastPtr + (addr & (PageSize - 1));
}

void Read(void* dst, u32 off, u32 len)
{
    u8* d = (u8*)dst;
    while (len)
    {
        u32 n = 4096 - (off & 0xFFF);
        if (n > len) n = len;
        memcpy(d, At(off), n);
        d += n; off += n; len -= n;
    }
}

Stats GetStats(bool reset)
{
    Stats s = St;
    if (reset) St = Stats{};
    return s;
}
}
