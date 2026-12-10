#include "vb.h"

#define BGM_AFFINE	0x2
#define BGM_OBJ		0x3


/* 8 pixels of one tile row (2 bits each, first pixel in the low bits; hflip: first in the high bits) */
static INLINE void DrawBGTile(uint8 *t, uint32 pixels, const uint8 *pl, uint32 hflip)
{
 if((((pixels >> 1) | pixels) & 0x5555) == 0x5555)   /* all opaque: no tests */
 {
  if(hflip)
  {
   t[0] = pl[(pixels >> 14) & 3]; t[1] = pl[(pixels >> 12) & 3]; t[2] = pl[(pixels >> 10) & 3]; t[3] = pl[(pixels >> 8) & 3];
   t[4] = pl[(pixels >> 6) & 3];  t[5] = pl[(pixels >> 4) & 3];  t[6] = pl[(pixels >> 2) & 3];  t[7] = pl[pixels & 3];
  }
  else
  {
   t[0] = pl[pixels & 3];         t[1] = pl[(pixels >> 2) & 3];  t[2] = pl[(pixels >> 4) & 3];  t[3] = pl[(pixels >> 6) & 3];
   t[4] = pl[(pixels >> 8) & 3];  t[5] = pl[(pixels >> 10) & 3]; t[6] = pl[(pixels >> 12) & 3]; t[7] = pl[(pixels >> 14) & 3];
  }
  return;
 }
 if(hflip)
 {
  for(int i = 7; i >= 0; i--, pixels >>= 2) if(pixels & 3) t[i] = pl[pixels & 3];
 }
 else
 {
  for(int i = 0; i < 8; i++, pixels >>= 2) if(pixels & 3) t[i] = pl[pixels & 3];
 }
}

#ifdef P4_PLATFORM
#define VIP_FAST_TEXT __attribute__((section(".fast.text"), noinline))
#else
#define VIP_FAST_TEXT
#endif
static uint32 BGRow_Key[8], BGRow_Gen, BGRow_XEnd, BGRow_SXEnd;   /* BGRow_Gen: bumped at each block */
static int BGRow_N;
static uint16 BGRow_X[64], BGRow_B[64];

VIP_FAST_TEXT static void DrawBG(uint8 *target, uint16 RealY, bool lr, uint8 bgmap_base_raw, bool overplane, uint16 overplane_char, uint32 SourceX, uint32 SourceY, uint32 scx, uint32 scy, uint16 DestX, uint16 DestY, uint16 DestWidth, uint16 DestHeight)
{
 int x;
 const uint16 *CHR16 = CHR_RAM;
 const uint16 *BGMap = DRAM;
 uint32 BGMap_Base = bgmap_base_raw << 12;
 int32 start_x, final_x;
 const uint32 bgsc_overplane = DRAM[overplane_char];
 const uint32 BGMap_XCount = 1 << scx;
 const uint32 BGMap_YCount = 1 << scy;
 const uint32 SourceX_Size = 512 * BGMap_XCount;
 const uint32 SourceY_Size = 512 * BGMap_YCount;
 const uint32 SourceX_Mask = overplane ? 0x1FFF : (SourceX_Size - 1);
 const uint32 SourceY_Mask = overplane ? 0x1FFF : (SourceY_Size - 1);

 if((uint16)(RealY - DestY) > DestHeight)
  return;

 DestX = sign_10_to_s16(DestX);

 if(DestX & 0x8000)
  SourceX -= DestX;

 start_x = (int16)DestX;
 final_x = (int16)DestX + DestWidth;

 if(start_x < 0)
  start_x = 0;

 if(final_x > 383)
  final_x = 383;

 if(start_x > final_x)
  return;

 /* Optimization: */
 SourceY &= SourceY_Mask;
 BGMap_Base |= (((SourceY >> 3) & 0x3F) * 0x40) | (((SourceY << 3) & ~0xFFF) << scx);

 for(x = start_x; x <= final_x; x++)
 {
  unsigned int char_sub_y;
  uint32 bgsc;
  uint32 char_no;
  uint32 palette_selector;
  uint32 hflip_xor;
  uint32 vflip_xor;

  SourceX &= SourceX_Mask;

  bgsc = bgsc_overplane;

  if(SourceX < SourceX_Size && SourceY < SourceY_Size)
   bgsc = BGMap[(BGMap_Base | ((SourceX << 3) & ~0xFFF) | ((SourceX >> 3) & 0x3F)) & 0xFFFF];

  char_no = bgsc & 0x7FF;
  palette_selector = bgsc >> 14;
  hflip_xor = (bgsc & 0x2000) ? 7 : 0;
  vflip_xor = (bgsc & 0x1000) ? 7 : 0;

  char_sub_y = vflip_xor ^ (SourceY & 0x7);

  if(!(SourceX & 7) && (x + 7) <= final_x)
  {
   /* aligned: whole tile rows until the last full one (most of a line). The tiles with any pixel are
    * listed once per tile row and block (the next lines of the block reuse the list: same map row) */
   const uint32 suby = SourceY & 7;
   const uint32 key[8] = { BGMap_Base, SourceX, (uint32)x, (uint32)final_x, SourceX_Mask, bgsc_overplane,
                           (uint32)overplane | (SourceY < SourceY_Size ? 2u : 0u), BGRow_Gen };
   if(memcmp(key, BGRow_Key, sizeof(key)))
   {
    memcpy(BGRow_Key, key, sizeof(key));
    BGRow_N = 0;
    do
    {
     const uint32 sx = SourceX & SourceX_Mask;
     uint32 b = bgsc_overplane;
     if(!overplane || (sx < SourceX_Size && SourceY < SourceY_Size))
      b = BGMap[(BGMap_Base | ((sx << 3) & ~0xFFF) | ((sx >> 3) & 0x3F)) & 0xFFFF];
     if(CHR_Used[b & 0x7FF]) { BGRow_X[BGRow_N] = x; BGRow_B[BGRow_N] = b; BGRow_N++; }
     x += 8;
     SourceX = sx + 8;
    } while(x + 7 <= final_x);
    BGRow_XEnd = x; BGRow_SXEnd = SourceX;
   }
   for(int t = 0; t < BGRow_N; t++)
   {
    const uint32 b = BGRow_B[t];
    const uint32 pixels = CHR16[(b & 0x7FF) * 8 + (((b & 0x1000) ? 7 : 0) ^ suby)];
    if(pixels)
     DrawBGTile(target + BGRow_X[t], pixels, GPLT_Cache[b >> 14], b & 0x2000);
   }
   x = BGRow_XEnd; SourceX = BGRow_SXEnd;
   x--;   /* the for loop adds one */
  }
  else
  {
#ifdef VB_PROF
   vip_prof_cnt[3]++;
#endif
   unsigned int char_sub_x = hflip_xor ^ (SourceX & 0x7);
   uint8 pixel = (CHR16[char_no * 8 + char_sub_y] >> (char_sub_x * 2)) & 0x3;

   if(pixel)
    target[x] = GPLT_Cache[palette_selector][pixel];
   SourceX++;
  }
 }
}

VIP_FAST_TEXT static void DrawAffine(uint8 *target, uint16 RealY, bool lr, uint32 ParamBase, uint32 BGMap_Base, bool OverplaneMode, uint16 OverplaneChar, uint32 scx, uint32 scy,
			uint16 DestX, uint16 DestY, uint16 DestWidth, uint16 DestHeight)
{
 const uint16 *CHR16 = CHR_RAM;
 const uint16 *BGMap = DRAM;

 const uint32 BGMap_XCount = 1 << scx;
 const uint32 BGMap_YCount = 1 << scy;
 const uint32 SourceX_Size = 512 * BGMap_XCount;
 const uint32 SourceY_Size = 512 * BGMap_YCount;

 const uint16 *param_ptr = &DRAM[(ParamBase + 8 * (RealY - DestY)) & 0xFFFF];
 int16 mx = param_ptr[0], mp = (ParallaxDisabled ? 0 : param_ptr[1]), my = param_ptr[2], dx = param_ptr[3], dy = param_ptr[4];

 uint32 SourceX, SourceY;
 uint32 SourceX_Mask, SourceY_Mask;

 int32 start_x, final_x;
 const uint32 bgsc_overplane = DRAM[OverplaneChar];


 DestX = sign_10_to_s16(DestX);

 if((uint16)(RealY - DestY) > DestHeight)
  return;

 SourceX = (int32)mx << 6;
 SourceY = (int32)my << 6;

 if(DestX & 0x8000)
 {
  SourceX += dx * (65536 - DestX);
  SourceY += dy * (65536 - DestX);
 }

 if(mp >= 0 && lr)
 {
  SourceX += dx * mp;
  SourceY += dy * mp;
 }
 else if(mp < 0 && !lr)
 {
  SourceX += dx * -mp;
  SourceY += dy * -mp;
 }

 if(OverplaneMode)
 {
  SourceX_Mask = 0x3FFFFFF;
  SourceY_Mask = 0x3FFFFFF;
 }
 else
 {
  SourceX_Mask = ((uint32)SourceX_Size << 9) - 1;
  SourceY_Mask = ((uint32)SourceY_Size << 9) - 1;
 }

 start_x = (int16)DestX;
 final_x = (int16)DestX + DestWidth;

 if(start_x < 0)
  start_x = 0;

 if(final_x > 383)
  final_x = 383;

if(dy == 0)	/* Optimization for no rotation. */
{
 int x;
 SourceY &= SourceY_Mask;

 if(SourceY >= (SourceY_Size << 9))
  return;

 BGMap_Base |= (((SourceY >> 6) & ~0xFFF) << scx) | (((SourceY >> 12) & 0x3F) * 0x40);
 uint32 last_mi = 0xFFFFFFFF, last_bgsc = 0;
 for(x = start_x; x <= final_x; x++)
 {
  unsigned int char_sub_y;
  unsigned int char_sub_x;
  uint32 bgsc;
  uint32 hflip_xor;
  uint32 vflip_xor;
  uint32 pixel = 0;

  SourceX &= SourceX_Mask;

  bgsc = bgsc_overplane;

  if(SourceX < (SourceX_Size << 9))
  {
   const uint32 mi = (BGMap_Base | ((SourceX >> 6) & ~0xFFF) | ((SourceX >> 12) & 0x3F)) & 0xFFFF;
   if(mi != last_mi) { last_mi = mi; last_bgsc = BGMap[mi]; }
   bgsc = last_bgsc;
  }
  if(!CHR_Used[bgsc & 0x7FF]) { SourceX += dx; continue; }

  hflip_xor = ((int32)(bgsc << 18) >> 30) & 0xE;
  vflip_xor = ((int32)(bgsc << 19) >> 31) & 0x7;

  char_sub_y = vflip_xor ^ ((SourceY >> 9) & 0x7);
  char_sub_x = hflip_xor ^ ((SourceX >> 8) & 0xE);

  pixel = (CHR16[((bgsc & 0x7FF) * 8) | char_sub_y] >> char_sub_x) & 0x3;

  if(pixel)
   target[x] = GPLT_Cache[bgsc >> 14][pixel];

  SourceX += dx;
 }
}
else
{
 int x;
 uint32 last_mi = 0xFFFFFFFF, last_bgsc = 0;
 for(x = start_x; x <= final_x; x++)
 {
  uint32 bgsc;
  uint32 char_no;
  uint32 palette_selector;
  uint32 hflip_xor;
  uint32 vflip_xor;
  uint8 pixel = 0;
  unsigned int char_sub_y;
  unsigned int char_sub_x;

  SourceX &= SourceX_Mask;
  SourceY &= SourceY_Mask;

  bgsc = bgsc_overplane;

  if(SourceX < (SourceX_Size << 9) && SourceY < (SourceY_Size << 9))
  {
   uint32 m_index = ((SourceX >> 6) & ~0xFFF) + (((SourceY >> 6) & ~0xFFF) << scx);
   uint32 sub_index = ((SourceX >> 12) & 0x3F) + (((SourceY >> 12) & 0x3F) * 0x40);
   const uint32 mi = (BGMap_Base | m_index | sub_index) & 0xFFFF;
   if(mi != last_mi) { last_mi = mi; last_bgsc = BGMap[mi]; }
   bgsc = last_bgsc;
  }
  if(!CHR_Used[bgsc & 0x7FF]) { SourceX += dx; SourceY += dy; continue; }
  char_no = bgsc & 0x7FF;
  palette_selector = bgsc >> 14;
  hflip_xor = bgsc & 0x2000 ? 7 : 0;
  vflip_xor = bgsc & 0x1000 ? 7 : 0;

  char_sub_y = vflip_xor ^ ((SourceY >> 9) & 0x7);
  char_sub_x = hflip_xor ^ ((SourceX >> 9) & 0x7);

  pixel = (CHR16[char_no * 8 + char_sub_y] >> (char_sub_x * 2)) & 0x3;

  if(pixel)
   target[x] = GPLT_Cache[palette_selector][pixel];

  SourceX += dx;
  SourceY += dy;
 }
}
}

static int obj_search_which;

/* The OBJ entries of this world that touch the 8 lines of the block being drawn, in drawing order: each
 * line then walks only these instead of the whole SPT range (up to 1024 entries a line). */
static uint16 obj_list[1024];
static int obj_count;

static void ListOBJ(uint16 Y0)
{
 int32 oam = SPT[obj_search_which];
 int32 end_oam = obj_search_which ? SPT[obj_search_which - 1] : 1023;
 obj_count = 0;
 do
 {
  const uint32 jy = DRAM[(0x1E000 + (oam * 8) + 4) >> 1];
  if(((Y0 + 7 - jy) & 0xFF) < 15)
   obj_list[obj_count++] = oam;
 } while((oam = (oam - 1) & 1023) != end_oam);
}

static void DrawOBJ(uint8 *fb[2], uint16 Y, bool lron[2])
{
 int32 oam;
 const uint16 *CHR16 = CHR_RAM;

 for(int oi = 0; oi < obj_count; oi++)
 {
  oam = obj_list[oi];
  int lr;
  uint32 pixels_save;
  uint32 char_no;
  uint32 jx, jp;
  uint32 palette_selector;
  uint32 vflip_xor;
  uint32 char_sub_y;
  bool jlron[2];
  const uint16 *oam_ptr = &DRAM[(0x1E000 + (oam * 8)) >> 1];
  const uint32 jy = oam_ptr[2];
  const uint32 tile_y = (Y - jy) & 0xFF;

  if(tile_y >= 8)
   continue;

  jx = oam_ptr[0];
  jp = ParallaxDisabled ? 0 : (oam_ptr[1] & 0x3FFF);
  palette_selector = oam_ptr[3] >> 14;
  vflip_xor = (oam_ptr[3] & 0x1000) ? 7 : 0;
  char_sub_y = vflip_xor ^ tile_y;
  jlron[0] = (bool)(oam_ptr[1] & 0x8000);
  jlron[1] = (bool)(oam_ptr[1] & 0x4000);
  char_no = oam_ptr[3] & 0x7FF;
  pixels_save = CHR16[char_no * 8 + char_sub_y];

  for(lr = 0; lr < 2; lr++)
  {
   uint32 pixels;
   int32 x;
   if(!(jlron[lr] & lron[lr]))
    continue;

   pixels = pixels_save;
   x = sign_x_to_s32(10, (jx + (lr ? jp : -jp))); /* It may actually be 9, TODO? */

   if(x >= -7 && x < 384)	/* Make sure we always keep the pitch of our 384x8 buffer large enough(with padding before and after the visible space) */
   {
    uint8 *target = &fb[lr][x];

    if(oam_ptr[3] & 0x2000)
    {
     int meow;
     target += 7;

     for(meow = 8; meow; meow--)
     {
      if(pixels & 3)
       *target = JPLT_Cache[palette_selector][pixels & 3];
      target--;
      pixels >>= 2;
     }
    }
    else
    {
     int meow;
     for(meow = 8; meow; meow--)
     {
      if(pixels & 3)
       *target = JPLT_Cache[palette_selector][pixels & 3];
      target++;
      pixels >>= 2;
     }
    }

   }

  }
 }

}


void VIP_DrawBlock(uint8 block_no, uint8 *fb_l, uint8 *fb_r)
{
 int y, world, lr;
 for( y = 0; y < 8; y++)
 {
  memset(fb_l + y * 512, BKCOL, 384);
#ifdef P4_PLATFORM
  if(VIP_DrawRight)
#endif
  memset(fb_r + y * 512, BKCOL, 384);
 }

 obj_search_which = 3;
 BGRow_Gen++;   /* the CPU may have changed the maps since the last block */

 for(world = 31; world >= 0; world--)
 {
  const uint16 *world_ptr = &DRAM[(0x1D800 + world * 0x20) >> 1];

  uint32 bgmap_base = world_ptr[0] & 0xF;
  bool end = world_ptr[0] & 0x40;
  bool over = world_ptr[0] & 0x80;
  uint32 scy = (world_ptr[0] >> 8) & 3;
  uint32 scx = (world_ptr[0] >> 10) & 3;
  uint32 bgm = (world_ptr[0] >> 12) & 3;
  bool lron[2] =  { (bool)(world_ptr[0] & 0x8000), (bool)(world_ptr[0] & 0x4000) };
#ifdef P4_PLATFORM
  if(!VIP_DrawRight) lron[1] = false;
#endif

  uint16 gx = sign_11_to_s16(world_ptr[1]);
  uint16 gp = ParallaxDisabled ? 0 : sign_9_to_s16(world_ptr[2]);
  uint16 gy = sign_11_to_s16(world_ptr[3]);
  uint16 mx = world_ptr[4];
  uint16 mp = ParallaxDisabled ? 0 : sign_9_to_s16(world_ptr[5]);
  uint16 my = world_ptr[6];
  uint16 window_width = sign_11_to_s16(world_ptr[7]);
  uint16 window_height = (world_ptr[8] & 0x3FF);
  /* PARAM_BASE is a halfword address into DRAM. Affine parameter elements are
   * 8 halfwords (16 bytes) each and HBias elements are 2 halfwords (4 bytes),
   * so only the low 3 bits are insignificant for affine and none are for HBias.
   * Masking off 4 bits forced a 32-byte alignment the hardware does not impose,
   * which collapsed every odd-numbered 16-byte parameter slot onto its even
   * neighbour and rendered such worlds one row out of step. Dragon Hopper
   * double-buffers and animates its affine parameter tables across bases like
   * 0x93a0/0x93a8, so the tower layer snapped back and forth by a row between
   * frames while the camera moved. */
  uint32 param_base = world_ptr[9];
  uint16 overplane_char = world_ptr[10];

  if(end)
   break;

  if(bgm == BGM_OBJ)
   ListOBJ(block_no * 8);
#ifdef VB_PROF
  int64_t wt0 = papp_time_us();
#endif

  for(y = 0; y < 8; y++)
  {
   uint8 *fb[2] = { &fb_l[y * 512], &fb_r[y * 512] };

   if(bgm == BGM_OBJ)
    DrawOBJ(fb, (block_no * 8) + y, lron);
   else if(bgm == BGM_AFFINE)
   {
    for(lr = 0; lr < 2; lr++)
    {
     if(lron[lr])
     {
      DrawAffine(fb[lr], (block_no * 8) + y, lr, param_base, bgmap_base * 4096, over, overplane_char, scx, scy,
                        gx + (lr ? gp : -gp), gy, window_width, window_height);
     }
    }
   }
   else
   for(lr = 0; lr < 2; lr++)
   {
    uint16 srcX, srcY;
    uint16 RealY = (block_no * 8) + y;
    uint16 DestX;
    uint16 DestY;

    srcX = mx + (lr ? mp : -mp);
    srcY = my + (RealY - gy);

    DestX = gx + (lr ? gp : -gp);
    DestY = gy;

    if(lron[lr])
    {
     if(bgm == 1)	/* HBias */
      /* The VIP forms HOFSTR's address by OR-ing HOFSTL's with 2, so an odd
       * PARAM_BASE (byte address not divisible by 4) feeds HOFSTL to both eyes.
       * Now that param_base is no longer forced even, OR rather than add.
       * Identical to the previous expression for every even base. */
      srcX += (int16)DRAM[((param_base + ((RealY - DestY) * 2)) | lr) & 0xFFFF];

     DrawBG(fb[lr], RealY, lr, bgmap_base, over, overplane_char, (int32)(int16)srcX, (int32)(int16)srcY, scx, scy, DestX, DestY, window_width, window_height);
    }
   }
  }

#ifdef VB_PROF
  vip_prof_mode[bgm] += papp_time_us() - wt0;
#endif
  if(bgm == BGM_OBJ)
   if(obj_search_which)
    obj_search_which--;

 }


}
