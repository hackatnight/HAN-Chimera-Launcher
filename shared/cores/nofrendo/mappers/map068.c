/*
** Mapper 68: Sunsoft-4 (After Burner, After Burner II, Maharaja, Nantettatte!! Baseball)
** Added for the H@N P4 port.
**   $8000/$9000/$A000/$B000  2 KB CHR banks at PPU $0000/$0800/$1000/$1800
**   $C000/$D000              1 KB CHR-ROM banks (value | $80) used as nametables
**   $E000                    bits 0-1 mirroring (V, H, 1-screen A, B), bit 4 = nametables from CHR-ROM
**   $F000                    16 KB PRG bank at $8000; $C000 is the last bank
*/
#include "../nes/nes.h"

static rom_t *cart;
static uint8 nt_reg[2], ctrl;

static void sync_nametables(void)
{
    static const ppu_mirror_t mirror[4] = { PPU_MIRROR_VERT, PPU_MIRROR_HORI, PPU_MIRROR_SCR0, PPU_MIRROR_SCR1 };
    static const uint8 sel[4][4] = { { 0, 1, 0, 1 }, { 0, 0, 1, 1 }, { 0, 0, 0, 0 }, { 1, 1, 1, 1 } };
    int m = ctrl & 3;
    if (!(ctrl & 0x10) || !cart->chr_rom || cart->chr_rom_banks < 1) {
        ppu_setmirroring(mirror[m]);
        return;
    }
    int kb = cart->chr_rom_banks * 8;                     /* CHR-ROM size in 1 KB banks */
    for (int i = 0; i < 4; i++) {
        int bank = (nt_reg[sel[m][i]] | 0x80) % kb;
        ppu_setpage(8 + i, cart->chr_rom + bank * 0x400);
    }
}

static void map_write(uint32 address, uint8 value)
{
    switch (address & 0xF000) {
    case 0x8000: mmc_bankvrom(2, 0x0000, value); break;
    case 0x9000: mmc_bankvrom(2, 0x0800, value); break;
    case 0xA000: mmc_bankvrom(2, 0x1000, value); break;
    case 0xB000: mmc_bankvrom(2, 0x1800, value); break;
    case 0xC000: nt_reg[0] = value; sync_nametables(); break;
    case 0xD000: nt_reg[1] = value; sync_nametables(); break;
    case 0xE000: ctrl = value; sync_nametables(); break;
    case 0xF000: mmc_bankrom(16, 0x8000, value & 0x0F); break;
    }
}

/* CHR and PRG banks are restored by the core's state code; the nametable setup lives here */
static void map_getstate(uint8 *state)
{
    state[0] = nt_reg[0];
    state[1] = nt_reg[1];
    state[2] = ctrl;
}

static void map_setstate(uint8 *state)
{
    nt_reg[0] = state[0];
    nt_reg[1] = state[1];
    ctrl = state[2];
    sync_nametables();
}

static void map_init(rom_t *_cart)
{
    cart = _cart;
    nt_reg[0] = nt_reg[1] = 0;
    ctrl = 0;
    mmc_bankrom(16, 0x8000, 0);
    mmc_bankrom(16, 0xC000, MMC_LASTBANK);
    sync_nametables();
}

mapintf_t map68_intf =
{
    .number     = 68,
    .name       = "Sunsoft-4",
    .init       = map_init,
    .vblank     = NULL,
    .hblank     = NULL,
    .get_state  = map_getstate,
    .set_state  = map_setstate,
    .mem_read   = {},
    .mem_write  = {
        { 0x8000, 0xFFFF, map_write }
    },
};
