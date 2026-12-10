/*
 * Beetle VB (Mednafen VB) for the P4: the core half of the upstream libretro.cpp (memory map, events, Load,
 * Emulate, StateAction; beetle-vb-libretro b4d9fcf), without libretro, VR and core options. The front end
 * (apps/hn_vb) drives it through vb_p4.h. P4 changes are marked "P4"; VIP mono output is VB3DMODE_P4_MONO.
 */
#include <stdarg.h>
#include <assert.h>
#include <stdlib.h>
#include <stdio.h>

#include "mednafen/mempatcher.h"
#include "mednafen/git.h"
#include "mednafen/state_helpers.h"
#include "mednafen/masmem.h"
#include "mednafen/settings.h"
#include "vb_p4.h"
#include "mednafen/hw_cpu/v810/v810_jit.h"

/* the recompiler keeps compiled work-RAM code only while that RAM is unchanged */
static void jit_drop(void)
{
#ifdef V810_JIT_ACTIVE
   if(v810_jit_enter) v810_jit_wram_written();
#endif
}
#ifdef V810_JIT_ACTIVE
#define JIT_WRAM_WRITE(A) do { if(v810_jit_tab.codepage[((A) & 0xFFFF) >> 8]) v810_jit_wram_written(); } while(0)
#else
#define JIT_WRAM_WRITE(A) do { } while(0)
#endif
#ifdef VB_JIT_CHECK
extern "C" uint32 VIP_FBHash(void);
#endif
#ifdef VB_PROF
extern "C" int64_t papp_time_us(void);
uint32 vb_prof_insn, vb_prof_fpu, vb_prof_bstr, vb_prof_rdblk[32], vb_prof_rdn[32]; extern int64_t vb_prof_jit_us; extern uint32 vb_prof_jit_cyc;
extern "C" int64_t vip_prof_draw, vip_prof_copy, vip_prof_mode[4]; extern "C" uint32 vip_prof_cnt[4];
static uint32_t prof_vpage[128]; static int64_t prof_ev, prof_vip, prof_vsu, prof_tot; static uint32_t prof_n, prof_vr, prof_vw, prof_ev_n;
#define PROF_T() papp_time_us()
#else
#define PROF_T() 0
#endif
/* Mednafen - Multi-system Emulator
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
 * Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
 */

#include "mednafen/vb/vb.h"
#include "mednafen/vb/timer.h"
#include "mednafen/vb/vsu.h"
#include "mednafen/vb/vip.h"
#include "mednafen/vb/input.h"
#include "mednafen/mempatcher.h"
#include "mednafen/hw_cpu/v810/v810_cpu.h"


enum
{
 ANAGLYPH_PRESET_DISABLED = 0,
 ANAGLYPH_PRESET_RED_BLUE,
 ANAGLYPH_PRESET_RED_CYAN,
 ANAGLYPH_PRESET_RED_ELECTRICCYAN,
 ANAGLYPH_PRESET_RED_GREEN,
 ANAGLYPH_PRESET_GREEN_MAGENTA,
 ANAGLYPH_PRESET_YELLOW_BLUE
};

static const uint32 AnaglyphPreset_Colors[][2] =
{
 { 0, 0 },
 { 0xFF0000, 0x0000FF },
 { 0xFF0000, 0x00B7EB },
 { 0xFF0000, 0x00FFFF },
 { 0xFF0000, 0x00FF00 },
 { 0x00FF00, 0xFF00FF },
 { 0xFFFF00, 0x0000FF },
};

#define STICK_DEADZONE 0x4000
#define LEFT_DPAD_LEFT 0x0080
#define LEFT_DPAD_RIGHT 0x0040
#define LEFT_DPAD_UP 0x0200
#define LEFT_DPAD_DOWN 0x0100
#define RIGHT_DPAD_LEFT 0x1000
#define RIGHT_DPAD_RIGHT 0x0020
#define RIGHT_DPAD_UP 0x0010
#define RIGHT_DPAD_DOWN 0x2000

// D-Pads opposite directions
#define LEFT_DPAD_LEFT_RIGHT (LEFT_DPAD_LEFT | LEFT_DPAD_RIGHT)
#define LEFT_DPAD_UP_DOWN (LEFT_DPAD_UP | LEFT_DPAD_DOWN)
#define RIGHT_DPAD_LEFT_RIGHT (RIGHT_DPAD_LEFT | RIGHT_DPAD_RIGHT)
#define RIGHT_DPAD_UP_DOWN (RIGHT_DPAD_UP | RIGHT_DPAD_DOWN)

static bool opposite_directions = false;

static uint32 VB3DMode;

static Blip_Buffer sbuf[2];

static uint8 *WRAM = NULL;

static uint8 *GPRAM = NULL;
static uint32 GPRAM_Mask;

static uint8 *GPROM = NULL;
static uint32 GPROM_Mask;

V810 *VB_V810 = NULL;

static uint32 VSU_CycleFix;

static uint8 WCR;

static int32 next_vip_ts, next_timer_ts, next_input_ts;

static uint32 IRQ_Asserted;

static INLINE void RecalcIntLevel(void)
{
   int i, ilevel = -1;

   for(i = 4; i >= 0; i--)
   {
      if(IRQ_Asserted & (1 << i))
      {
         ilevel = i;
         break;
      }
   }

   VB_V810->SetInt(ilevel);
}

extern "C" void VBIRQ_Assert(int source, bool assert)
{
   assert(source >= 0 && source <= 4);

   IRQ_Asserted &= ~(1 << source);

   if(assert)
      IRQ_Asserted |= 1 << source;

   RecalcIntLevel();
}

static uint8 HWCTRL_Read(v810_timestamp_t &timestamp, uint32 A)
{
   /* HWCtrl Bogus Read? */
   if(A & 0x3)
      return 0;

   switch(A & 0xFF)
   {
      case 0x18:
      case 0x1C:
      case 0x20:
         return TIMER_Read(timestamp, A);
      case 0x24:
         return WCR | 0xFC;
      case 0x10:
      case 0x14:
      case 0x28:
         return VBINPUT_Read(timestamp, A);
   }

   return 0;
}

static void HWCTRL_Write(v810_timestamp_t &timestamp, uint32 A, uint8 V)
{
   /* HWCtrl Bogus Write? */
   if(A & 0x3)
      return;

   switch(A & 0xFF)
   {
      case 0x18:
      case 0x1C:
      case 0x20:
         TIMER_Write(timestamp, A, V);
         break;
      case 0x24:
         WCR = V & 0x3;
         break;
      case 0x10:
      case 0x14:
      case 0x28:
         VBINPUT_Write(timestamp, A, V);
         break;
   }
}

uint8 MDFN_FASTCALL MemRead8(v810_timestamp_t &timestamp, uint32 A)
{
   A &= (1 << 27) - 1;

   switch(A >> 24)
   {
      case 0:
         return VIP_Read8(timestamp, A);
      case 2:
         return HWCTRL_Read(timestamp, A);
      case 1:
      case 3:
      case 4:
         break;
      case 5:
         return WRAM[A & 0xFFFF];
      case 6:
         if(GPRAM)
            return GPRAM[A & GPRAM_Mask];
         break;
      case 7:
         return GPROM[A & GPROM_Mask];
   }
   return 0;
}

uint16 MDFN_FASTCALL MemRead16(v810_timestamp_t &timestamp, uint32 A)
{
   A &= (1 << 27) - 1;

   switch(A >> 24)
   {
      case 0:
#ifdef VB_PROF
         prof_vr++; prof_vpage[(A >> 12) & 127]++;
#endif
         return VIP_Read16(timestamp, A);
      case 2:
         return HWCTRL_Read(timestamp, A);
      case 1:
      case 3:
      case 4:
         break;
      case 5:
         return LoadU16_LE((uint16 *)&WRAM[A & 0xFFFF]);
      case 6:
         if(GPRAM)
            return LoadU16_LE((uint16 *)&GPRAM[A & GPRAM_Mask]);
         break;

      case 7:
         return LoadU16_LE((uint16 *)&GPROM[A & GPROM_Mask]);
   }

   return 0;
}

void MDFN_FASTCALL MemWrite8(v810_timestamp_t &timestamp, uint32 A, uint8 V)
{
   A &= (1 << 27) - 1;

   switch(A >> 24)
   {
      case 0:
#ifdef VB_PROF
         prof_vw++;
#endif
         VIP_Write8(timestamp, A, V);
         break;
      case 1:
         VSU_Write((timestamp + VSU_CycleFix) >> 2, A, V);
         break;
      case 2:
         HWCTRL_Write(timestamp, A, V);
         break;
      case 5:
         WRAM[A & 0xFFFF] = V;
         JIT_WRAM_WRITE(A);
         break;
      case 6:
         if(GPRAM)
            GPRAM[A & GPRAM_Mask] = V;
         break;

      case 7:
         // ROM, no writing allowed!
      case 3:
      case 4:
         break;
   }
}

void MDFN_FASTCALL MemWrite16(v810_timestamp_t &timestamp, uint32 A, uint16 V)
{
   A &= (1 << 27) - 1;

   switch(A >> 24)
   {
      case 0:
         VIP_Write16(timestamp, A, V);
         break;
      case 1:
         VSU_Write((timestamp + VSU_CycleFix) >> 2, A, V);
         break;
      case 2:
         HWCTRL_Write(timestamp, A, V);
         break;
      case 5:
         StoreU16_LE((uint16 *)&WRAM[A & 0xFFFF], V);
         JIT_WRAM_WRITE(A);
         break;
      case 6:
         if(GPRAM)
            StoreU16_LE((uint16 *)&GPRAM[A & GPRAM_Mask], V);
         break;
      case 3:
      case 4:
      case 7:
         /* ROM, no writing allowed! */
         break;
   }
}

static void FixNonEvents(void)
{
   if(next_vip_ts & 0x40000000)
      next_vip_ts   = VB_EVENT_NONONO;

   if(next_timer_ts & 0x40000000)
      next_timer_ts = VB_EVENT_NONONO;

   if(next_input_ts & 0x40000000)
      next_input_ts = VB_EVENT_NONONO;
}

static void EventReset(void)
{
   next_vip_ts   = VB_EVENT_NONONO;
   next_timer_ts = VB_EVENT_NONONO;
   next_input_ts = VB_EVENT_NONONO;
}

static INLINE int32 CalcNextTS(void)
{
   int32 next_timestamp = next_vip_ts;

   if(next_timestamp > next_timer_ts)
      next_timestamp  = next_timer_ts;

   if(next_timestamp > next_input_ts)
      next_timestamp  = next_input_ts;

   return next_timestamp;
}

static void RebaseTS(const v810_timestamp_t timestamp)
{
   assert(next_vip_ts   > timestamp);
   assert(next_timer_ts > timestamp);
   assert(next_input_ts > timestamp);

   next_vip_ts   -= timestamp;
   next_timer_ts -= timestamp;
   next_input_ts -= timestamp;
}

extern "C" void VB_SetEvent(const int type,
      const v810_timestamp_t next_timestamp)
{
   if      (type == VB_EVENT_VIP)
      next_vip_ts = next_timestamp;
   else if (type == VB_EVENT_TIMER)
      next_timer_ts = next_timestamp;
   else if (type == VB_EVENT_INPUT)
      next_input_ts = next_timestamp;

   if(next_timestamp < VB_V810->GetEventNT())
      VB_V810->SetEventNT(next_timestamp);
}

static int32 MDFN_FASTCALL EventHandler(const v810_timestamp_t timestamp)
{
#ifdef VB_PROF
   int64_t t0 = PROF_T(); prof_ev_n++;
   if (timestamp >= next_vip_ts) { next_vip_ts = VIP_Update(timestamp); prof_vip += PROF_T() - t0; }
   if (timestamp >= next_timer_ts) next_timer_ts = TIMER_Update(timestamp);
   if (timestamp >= next_input_ts) next_input_ts = VBINPUT_Update(timestamp);
   prof_ev += PROF_T() - t0;
   return CalcNextTS();
#endif
   if (timestamp >= next_vip_ts)
      next_vip_ts = VIP_Update(timestamp);
   if (timestamp >= next_timer_ts)
      next_timer_ts = TIMER_Update(timestamp);
   if (timestamp >= next_input_ts)
      next_input_ts = VBINPUT_Update(timestamp);

   return CalcNextTS();
}

/* Called externally from debug.cpp in some cases. */
static void ForceEventUpdates(const v810_timestamp_t timestamp)
{
   next_vip_ts   = VIP_Update(timestamp);
   next_timer_ts = TIMER_Update(timestamp);
   next_input_ts = VBINPUT_Update(timestamp);

   VB_V810->SetEventNT(CalcNextTS());
}

static void VB_Power(void)
{
   memset(WRAM, 0, 65536);
   jit_drop();

   VIP_Power();
   VSU_Power();
   TIMER_Power();
   VBINPUT_Power();

   /* VSU_Power() clears the synth's per-channel last_output tracking, but the
    * resampler buffers live out here and keep their fractional offset and
    * integrator state, so without this a reset carries audio state over from
    * before it. Safe on the initial Load() path too, where the buffers have
    * not been configured yet and this is a no-op. */
   {
      int y;
      for(y = 0; y < 2; y++)
         Blip_Buffer_clear(&sbuf[y], 1);
   }

   EventReset();
   IRQ_Asserted = 0;
   RecalcIntLevel();
   VB_V810->Reset();

   VSU_CycleFix = 0;
   WCR = 0;

   ForceEventUpdates(0);
}

static void SettingChanged(const char *name)
{
   if(!strcmp(name, "vb.3dmode"))
   {
      /* The stereo screen needs both eyes side by side, whatever 3D mode
       * is chosen. */
      uint32 prescale       = MDFN_GetSettingUI("vb.liprescale");
      uint32 sbs_separation = MDFN_GetSettingUI("vb.sidebyside.separation");

      VB3DMode = MDFN_GetSettingUI("vb.3dmode");
      VIP_Set3DMode(VB3DMode, MDFN_GetSettingUI("vb.3dreverse"), prescale, sbs_separation);
   }
   else if(!strcmp(name, "vb.disable_parallax"))
   {
      VIP_SetParallaxDisable(MDFN_GetSettingB("vb.disable_parallax"));
   }
   else if(!strcmp(name, "vb.anaglyph.lcolor") || !strcmp(name, "vb.anaglyph.rcolor") ||
         !strcmp(name, "vb.anaglyph.preset") || !strcmp(name, "vb.default_color"))
   {
      uint32 lcolor = MDFN_GetSettingUI("vb.anaglyph.lcolor"), rcolor = MDFN_GetSettingUI("vb.anaglyph.rcolor");
      int preset    = MDFN_GetSettingI("vb.anaglyph.preset");

      if(preset != ANAGLYPH_PRESET_DISABLED)
      {
         lcolor = AnaglyphPreset_Colors[preset][0];
         rcolor = AnaglyphPreset_Colors[preset][1];
      }
      VIP_SetAnaglyphColors(lcolor, rcolor);
      VIP_SetDefaultColor(MDFN_GetSettingUI("vb.default_color"));
   }
   else if(!strcmp(name, "vb.input.instant_read_hack"))
      VBINPUT_SetInstantReadHack(MDFN_GetSettingB("vb.input.instant_read_hack"));
   else if(!strcmp(name, "vb.instant_display_hack"))
      VIP_SetInstantDisplayHack(MDFN_GetSettingB("vb.instant_display_hack"));
   else if(!strcmp(name, "vb.allow_draw_skip"))
      VIP_SetAllowDrawSkip(MDFN_GetSettingB("vb.allow_draw_skip"));
}

struct VB_HeaderInfo
{
   char game_title[256];
   uint32 game_code;
   uint16 manf_code;
   uint8 version;
};

// Source: http://graphics.stanford.edu/~seander/bithacks.html#RoundUpPowerOf2
// Rounds up to the nearest power of 2.
static INLINE uint32 round_up_pow2(uint32 v)
{
   v--;
   v |= v >> 1;
   v |= v >> 2;
   v |= v >> 4;
   v |= v >> 8;
   v |= v >> 16;
   v++;

   v += (v == 0);

   return(v);
}

static int Load(const uint8_t *data, size_t size)
{
   uint32_t* Map_Addresses;
   uint32_t map_size = 0;
   int i;
   uint64 A, sub_A;
   V810_Emu_Mode cpu_mode = (V810_Emu_Mode)MDFN_GetSettingI("vb.cpu_emulation");

   /* VB ROM image size is not a power of 2??? */
   if(size != round_up_pow2(size))
      return 0;

   /* VB ROM image size is too small?? */
   if(size < 256)
      return 0;

   /* VB ROM image size is too large?? */
   if(size > (1 << 24))
      return 0;

   VB_V810 = new V810();
   VB_V810->Init(cpu_mode, true);

   VB_V810->SetMemReadHandlers(MemRead8, MemRead16, NULL);
   VB_V810->SetMemWriteHandlers(MemWrite8, MemWrite16, NULL);

   VB_V810->SetIOReadHandlers(MemRead8, MemRead16, NULL);
   VB_V810->SetIOWriteHandlers(MemWrite8, MemWrite16, NULL);

   for(i = 0; i < 256; i++)
   {
      VB_V810->SetMemReadBus32(i, false);
      VB_V810->SetMemWriteBus32(i, false);
   }

   Map_Addresses = (uint32_t*)malloc(8192 * 4);

   for(uint64 A = 0; A < 1ULL << 32; A += (1 << 27))
   {
      for(uint64 sub_A = 5 << 24; sub_A < (6 << 24); sub_A += 65536)
         Map_Addresses[map_size++] = A + sub_A;
   }
   WRAM = VB_V810->SetFastMap(Map_Addresses, 65536, map_size, "WRAM");

   // Round up the ROM size to 65536(we mirror it a little later)
   GPROM_Mask = (size < 65536) ? (65536 - 1) : (size - 1);

   map_size = 0;
   for(uint64 A = 0; A < 1ULL << 32; A += (1 << 27))
   {
      for(uint64 sub_A = 7 << 24; sub_A < (8 << 24); sub_A += GPROM_Mask + 1)
         Map_Addresses[map_size++] = A + sub_A;
   }

   GPROM = VB_V810->SetFastMap(Map_Addresses, GPROM_Mask + 1, map_size, "Cart ROM");
   map_size = 0;

   // Mirror ROM images < 64KiB to 64KiB
   for(uint64 i = 0; i < 65536; i += size)
      memcpy(GPROM + i, data, size);

   GPRAM_Mask = 0xFFFF;

   for(uint64 A = 0; A < 1ULL << 32; A += (1 << 27))
   {
      for(uint64 sub_A = 6 << 24; sub_A < (7 << 24); sub_A += GPRAM_Mask + 1)
         Map_Addresses[map_size++] = A + sub_A;
   }
   GPRAM = VB_V810->SetFastMap(Map_Addresses, GPRAM_Mask + 1, map_size, "Cart RAM");

   if (Map_Addresses)
   {
      free(Map_Addresses);
      Map_Addresses = NULL;
   }

   memset(GPRAM, 0, GPRAM_Mask + 1);

   VIP_Init();
   VSU_Init(&sbuf[0], &sbuf[1]);
   VBINPUT_Init();

   VB3DMode = MDFN_GetSettingUI("vb.3dmode");
   uint32 prescale = MDFN_GetSettingUI("vb.liprescale");
   uint32 sbs_separation = MDFN_GetSettingUI("vb.sidebyside.separation");

   VIP_Set3DMode(VB3DMode, MDFN_GetSettingUI("vb.3dreverse"), prescale, sbs_separation);

   SettingChanged("vb.3dmode");
   SettingChanged("vb.disable_parallax");
   SettingChanged("vb.anaglyph.lcolor");
   SettingChanged("vb.anaglyph.rcolor");
   SettingChanged("vb.anaglyph.preset");
   SettingChanged("vb.default_color");

   SettingChanged("vb.instant_display_hack");
   SettingChanged("vb.allow_draw_skip");

   SettingChanged("vb.input.instant_read_hack");

   VB_Power();

   MDFNMP_Init(32768, ((uint64)1 << 27) / 32768);
   MDFNMP_AddRAM(65536, 5 << 24, WRAM);
   if((GPRAM_Mask + 1) >= 32768)
      MDFNMP_AddRAM(GPRAM_Mask + 1, 6 << 24, GPRAM);
   return 1;
}

static void CloseGame(void)
{
#if 0
   VIP_Kill();
#endif

#if 0
   if(GPRAM)
   {
      MDFN_free(GPRAM);
      GPRAM = NULL;
   }

   if(GPROM)
   {
      MDFN_free(GPROM);
      GPROM = NULL;
   }
#endif

   if(VB_V810)
   {
      VB_V810->Kill();
      delete VB_V810;
      VB_V810 = NULL;
   }
}

extern "C" void VB_ExitLoop(void)
{
   VB_V810->Exit();
}

static void Emulate(EmulateSpecStruct *espec, int16_t *sound_buf)
{
   v810_timestamp_t v810_timestamp;

   MDFNMP_ApplyPeriodicCheats();

   VBINPUT_Frame();

   VIP_StartFrame(espec);

   v810_timestamp = VB_V810->Run(EventHandler);

   FixNonEvents();
   ForceEventUpdates(v810_timestamp);
#ifdef VB_PROF
   int64_t tv = PROF_T();
#endif

   VSU_EndFrame((v810_timestamp + VSU_CycleFix) >> 2);

   if(sound_buf)
   {
      int y;
      for(y = 0; y < 2; y++)
      {
         Blip_Buffer_end_frame(&sbuf[y], (v810_timestamp + VSU_CycleFix) >> 2);
         /* Both channels are clocked identically and so always yield the same
          * count; take it from the last one rather than letting each pass
          * overwrite the previous. */
         espec->SoundBufSize = Blip_Buffer_read_samples(&sbuf[y], sound_buf + y, espec->SoundBufMaxSize);
      }
   }

   VSU_CycleFix = (v810_timestamp + VSU_CycleFix) & 3;
#ifdef VB_PROF
   prof_vsu += PROF_T() - tv;
#endif

   TIMER_ResetTS();
   VBINPUT_ResetTS();
   VIP_ResetTS();

   RebaseTS(v810_timestamp);

   VB_V810->ResetTS(0);
}

extern "C" int StateAction(StateMem *sm, int load, int data_only)
{
   const v810_timestamp_t timestamp = VB_V810->v810_timestamp;
   int ret = 1;

   SFORMAT StateRegs[] =
   {
      SFARRAY(WRAM, 65536),
      SFARRAY(GPRAM, GPRAM_Mask ? (GPRAM_Mask + 1) : 0),
      SFVARN(WCR, "WCR"),
      SFVARN(IRQ_Asserted, "IRQ_Asserted"),
      SFVARN(VSU_CycleFix, "VSU_CycleFix"),
      SFEND
   };

   ret &= MDFNSS_StateAction(sm, load, data_only, StateRegs, "MAIN", false);

   ret &= VB_V810->StateAction(sm, load, data_only);

   ret &= VSU_StateAction(sm, load, data_only);
   ret &= TIMER_StateAction(sm, load, data_only);
   ret &= VBINPUT_StateAction(sm, load, data_only);
   ret &= VIP_StateAction(sm, load, data_only);

   // Needed to recalculate next_*_ts since we don't bother storing their deltas in save states.
   if(load)
   {
      /* VSU_CycleFix is a sub-4-cycle remainder: the emulation loop always
       * leaves it as (timestamp + VSU_CycleFix) & 3, so only 0..3 is valid.
       * A corrupt savestate could otherwise push
       * (v810_timestamp + VSU_CycleFix) >> 2 far past the end of the Blip
       * buffer, producing an out-of-bounds read when the frame is flushed. */
      VSU_CycleFix &= 3;

      ForceEventUpdates(timestamp);
      jit_drop();
   }
   return ret;
}


/* ── P4: cheats are the shell's (emu_cheats.inc), so the Mednafen patcher is not built ── */
bool MDFNMP_Init(uint32 ps, uint32 numpages) { (void)ps; (void)numpages; return true; }
void MDFNMP_AddRAM(uint32 size, uint32 address, uint8 *RAM) { (void)size; (void)address; (void)RAM; }
void MDFNMP_Kill(void) { }
void MDFNMP_ApplyPeriodicCheats(void) { }

/* ── P4 API (vb_p4.h) ── */
static struct MDFN_Surface s_surf;
static uint16 s_input;
static uint16 s_low_battery;

/* -- P4: frame scan-out (frame buffer -> RGB565) off the emulation path, see vip.c ScanTake.
 * VB_SCAN_THREAD 1 (default) = on core 1 while core 0 emulates the next frame; 2 = row by row on the main core;
 * 0 = Mednafen's column copy at the end of the frame (no extra latency). */
#ifndef VB_SCAN_THREAD
#define VB_SCAN_THREAD 1
#endif
extern "C" {
void VIP_SetScanSnapshot(int on);
const void *VIP_ScanTakeLatest(void);
void VIP_ScanRender(const void *snap, uint16 *t, int pitch);
}
#if VB_SCAN_THREAD == 1
#include "papp/papp.h"
static papp_thread_t *s_scan_thr;
static papp_sem_t *s_scan_go, *s_scan_done;
static volatile bool s_scan_quit;
static const void *s_scan_job;
static uint16_t *s_scan_px;
static int s_scan_pitch;

#ifdef VB_SCAN_PPA
/* VB_SCAN_PPA=1: convert into a cached buffer, then the PPA copies it into the surface (no CPU stores to the
 * surface memory, which slowed both cores) */
extern "C" papp_surface_t *shell_surface(void);
static uint16_t *s_scan_cache;
static bool s_scan_ppa_off;
static void scan_out(void)
{
   if (!s_scan_ppa_off && !s_scan_cache)
      s_scan_cache = (uint16_t *)papp_alloc(384 * 224 * 2, PAPP_MEM_ANY, 64);
   papp_surface_t *sf = shell_surface();
   if (!s_scan_ppa_off && s_scan_cache && sf)
   {
      VIP_ScanRender(s_scan_job, s_scan_cache, 384);
      papp_blit_t b;
      memset(&b, 0, sizeof b);
      b.pixels = s_scan_cache;
      b.w = 384; b.h = 224; b.stride = 384;
      b.format = PAPP_BLIT_RGB565;
      if (papp_disp_blit(sf, &b) >= 0)
         return;
      s_scan_ppa_off = true;
      printf("Virtual Boy: PPA blit refused, converting into the surface\n");
   }
   VIP_ScanRender(s_scan_job, s_scan_px, s_scan_pitch);
}
#else
static void scan_out(void) { VIP_ScanRender(s_scan_job, s_scan_px, s_scan_pitch); }
#endif

static int scan_worker(void *arg)
{
   (void)arg;
   while (!s_scan_quit)
   {
      if (!papp_sem_take(s_scan_go, 100))
         continue;
      if (s_scan_quit)
         break;
      scan_out();
      papp_sem_give(s_scan_done);
   }
   return 0;
}

static void scan_start(void)
{
   if (s_scan_thr) return;
   s_scan_quit = false;
   s_scan_go = papp_sem_create(0, 1);
   s_scan_done = papp_sem_create(0, 1);
   if (s_scan_go && s_scan_done)
   {
      papp_thread_cfg_t cfg = { .name = "vb_scan", .stack_size = 4096, .prio = PAPP_PRIO_HIGH, .core = 1 };
      s_scan_thr = papp_thread_create(scan_worker, NULL, &cfg);
   }
   if (!s_scan_thr)
   {
      if (s_scan_go) papp_sem_destroy(s_scan_go);
      if (s_scan_done) papp_sem_destroy(s_scan_done);
      s_scan_go = s_scan_done = NULL;
      printf("Virtual Boy: no scan-out thread, converting on the main core\n");
   }
   else
      printf("Virtual Boy: frame scan-out on core 1\n");
}

static void scan_stop(void)
{
   if (!s_scan_thr) return;
   s_scan_quit = true;
   papp_sem_give(s_scan_go);
   papp_thread_join(s_scan_thr, PAPP_WAIT_FOREVER, NULL);
   papp_sem_destroy(s_scan_go);
   papp_sem_destroy(s_scan_done);
   s_scan_thr = NULL;
   s_scan_go = s_scan_done = NULL;
}
#endif

int vbp4_load(const uint8_t *data, size_t size)
{
   int y;
   setting_vb_3dmode        = VB3DMODE_P4_MONO;
   setting_vb_cpu_emulation = V810_EMU_MODE_FAST;
   if(!setting_vb_default_color) setting_vb_default_color = 0xFF0000;
   if(Load(data, size) <= 0)
      return 0;
   VIP_DrawRight = 0;                           /* mono: the right eye is never shown, so never drawn */
#ifdef V810_JIT_ACTIVE
   v810_jit_init(VB_V810, WRAM, GPRAM, GPRAM_Mask, GPROM, GPROM_Mask);
#endif
   memset(&s_surf, 0, sizeof s_surf);
   s_surf.format.bpp        = 16;
   s_surf.format.colorspace = MDFN_COLORSPACE_RGB;
   s_surf.w = 384;
   s_surf.h = 224;
   VBINPUT_SetInput(0, "gamepad", &s_input);
   VBINPUT_SetInput(1, "gamepad", &s_low_battery);
   for(y = 0; y < 2; y++)
   {
      Blip_Buffer_set_sample_rate(&sbuf[y], VBP4_AUDIO_RATE, 50);
      Blip_Buffer_set_clock_rate(&sbuf[y], (long)(VB_MASTER_CLOCK / 4));
      Blip_Buffer_bass_freq(&sbuf[y], 20);
   }
#if VB_SCAN_THREAD
   VIP_SetScanSnapshot(1);
#endif
#if VB_SCAN_THREAD == 1
   scan_start();
#endif
   return 1;
}

int vbp4_run(uint16_t *px, int stride, uint16_t keys, int16_t *audio, int audio_max)
{
   static int first = 1;
   EmulateSpecStruct spec;
   memset(&spec, 0, sizeof spec);
   s_surf.pixels16   = px;
   s_surf.pitch32    = stride;
   s_surf.pitchinpix = stride;
   spec.surface            = &s_surf;
   spec.VideoFormatChanged = first;
   spec.SoundBufMaxSize    = audio_max;
   first = 0;
   s_input = keys;
#ifdef VB_JIT_CHECK
   {   /* fixed input: START at frames 200, 400, ..; A at 300, 500, ..; a state hash every 50 frames */
      static uint32 f;
      const uint32 m = f % 200;
      s_input = (f >= 200 && m < 6) ? VBP4_START : (f >= 300 && m >= 100 && m < 106) ? VBP4_A : 0;
      if(f % 50 == 0)
      {
         uint32 h = 2166136261u;
         for(int i = 0; i < 65536; i++) h = (h ^ WRAM[i]) * 16777619u;
         for(int r = 0; r < 32; r++) h = (h ^ VB_V810->GetPR(r)) * 16777619u;
         h = (h ^ VB_V810->GetPC()) * 16777619u;
         { printf("fbchk f=%u h=%08x\n", (unsigned)f, (unsigned)VIP_FBHash()); }
         printf("jitchk f=%u h=%08x\n", (unsigned)f, (unsigned)h);
      }
#ifdef VB_JIT_VERIFY
      {
         extern uint32 vb_jit_verify_on;
         static bool failed;
         if(f > 0 && !vb_jit_verify_on) failed = true;
         if(!failed) vb_jit_verify_on = (f + 6 >= VB_JIT_CHECK_FROM && f <= VB_JIT_CHECK_FROM + 2) ? 2 : 1;
         if(f % 100 == 0) printf("jitverify: frame %u %s\n", (unsigned)f, failed ? "stopped" : "ok");
      }
#endif
#ifdef VB_JIT_CHECK_FROM
      if(f >= VB_JIT_CHECK_FROM && f < VB_JIT_CHECK_FROM + 60)   /* every frame: registers, PSW, work RAM per 4 KB */
      {
         uint32 hr = 2166136261u, hw[16];
         for(int r = 0; r < 32; r++) hr = (hr ^ VB_V810->GetPR(r)) * 16777619u;
         hr = (hr ^ VB_V810->GetSR(5)) * 16777619u;
         for(int c = 0; c < 16; c++) { hw[c] = 2166136261u; for(int i = 0; i < 4096; i++) hw[c] = (hw[c] ^ WRAM[c * 4096 + i]) * 16777619u; }
         printf("jitdet f=%u pc=%08x r=%08x ts=%d\n", (unsigned)f, (unsigned)VB_V810->GetPC(), (unsigned)hr, (int)VB_V810->v810_timestamp);
         printf("jitdw f=%u %08x %08x %08x %08x %08x %08x %08x %08x\n", (unsigned)f, hw[0], hw[1], hw[2], hw[3], hw[4], hw[5], hw[6], hw[7]);
         printf("jitdw2 f=%u %08x %08x %08x %08x %08x %08x %08x %08x\n", (unsigned)f, hw[8], hw[9], hw[10], hw[11], hw[12], hw[13], hw[14], hw[15]);
      }
#endif
      f++;
   }
#endif
#if VB_SCAN_THREAD
   /* last frame's picture into px: on core 1 while this frame is emulated, or here */
   const void *scan_job = VIP_ScanTakeLatest();
   bool scan_kicked = false;
   if (scan_job && px)
   {
#if VB_SCAN_THREAD == 1
      if (s_scan_thr) { s_scan_job = scan_job; s_scan_px = px; s_scan_pitch = stride; papp_sem_give(s_scan_go); scan_kicked = true; }
      else
#endif
#ifdef VB_PROF
      {   /* VB_PROF: time the conversion into the surface and into a cached buffer */
         static uint16_t *cached; static int64_t t_px, t_c; static int n;
         if (!cached) cached = (uint16_t *)malloc(384 * 224 * 2);
         int64_t a0 = PROF_T(); VIP_ScanRender(scan_job, px, stride); int64_t a1 = PROF_T();
         if (cached) VIP_ScanRender(scan_job, cached, 384);
         t_px += a1 - a0; t_c += PROF_T() - a1;
         if (++n == 250) { printf("vbprof: scan-out into surface %.2f ms, into cached buffer %.2f ms (px %p)\n", t_px / 250e3, t_c / 250e3, (void *)px); n = 0; t_px = t_c = 0; }
      }
#else
      VIP_ScanRender(scan_job, px, stride);
#endif
   }
#endif
#ifdef VB_PROF
   int64_t t0 = PROF_T();
   Emulate(&spec, audio);
#if VB_SCAN_THREAD == 1
   if (scan_kicked) papp_sem_take(s_scan_done, PAPP_WAIT_FOREVER);
#endif
   prof_tot += PROF_T() - t0;
   if (++prof_n == 250) {
      printf("vbprof: frame %.2f ms = cpu %.2f + vip %.2f + other ev %.2f + vsu %.2f; ev/f %u, vip rd/f %u wr8/f %u; insn/f %u\n",
             prof_tot / 250e3, (prof_tot - prof_ev - prof_vsu) / 250e3, prof_vip / 250e3, (prof_ev - prof_vip) / 250e3,
             prof_vsu / 250e3, (unsigned)(prof_ev_n / 250), (unsigned)(prof_vr / 250), (unsigned)(prof_vw / 250), (unsigned)(vb_prof_insn / 250)); printf("vbprof: jit %.2f ms for %u cyc/f; fpu/f %u bstr/f %u; vip draw %.2f ms, scan-out %.2f ms\n", vb_prof_jit_us / 250e3, (unsigned)(vb_prof_jit_cyc / 250), (unsigned)(vb_prof_fpu / 250), (unsigned)(vb_prof_bstr / 250), vip_prof_draw / 250e3, vip_prof_copy / 250e3); printf("vbprof: vip modes ms: bg %.2f hbias %.2f affine %.2f obj %.2f\n", vip_prof_mode[0] / 250e3, vip_prof_mode[1] / 250e3, vip_prof_mode[2] / 250e3, vip_prof_mode[3] / 250e3); printf("vbprof: tiles/f empty %u full %u mixed %u, single pixels %u\n", (unsigned)(vip_prof_cnt[0] / 250), (unsigned)(vip_prof_cnt[1] / 250), (unsigned)(vip_prof_cnt[2] / 250), (unsigned)(vip_prof_cnt[3] / 250)); memset(vip_prof_cnt, 0, 16); vip_prof_mode[0] = vip_prof_mode[1] = vip_prof_mode[2] = vip_prof_mode[3] = 0; vip_prof_draw = vip_prof_copy = 0; vb_prof_jit_us = 0; vb_prof_jit_cyc = 0; vb_prof_insn = vb_prof_fpu = vb_prof_bstr = 0;
      for(int t = 0; t < 3; t++) { int bi = 0; for(int i = 1; i < 128; i++) if(prof_vpage[i] > prof_vpage[bi]) bi = i; printf("vbprof: vip reads page %05x: %u/f%c", bi << 12, (unsigned)(prof_vpage[bi] / 250), t == 2 ? 10 : 32); prof_vpage[bi] = 0; }
      memset(prof_vpage, 0, sizeof(prof_vpage));
      { extern uint32 vb_prof_rdblk[32], vb_prof_rdn[32]; for(int i = 0; i < 32 && vb_prof_rdn[i]; i++) if(vb_prof_rdn[i] > 25000) printf("vbprof: vip reg reads in block %08x: %u/f\n", (unsigned)vb_prof_rdblk[i], (unsigned)(vb_prof_rdn[i] / 250)); memset(vb_prof_rdn, 0, 128); }
      prof_n = 0; prof_tot = prof_ev = prof_vip = prof_vsu = 0; prof_vr = prof_vw = prof_ev_n = 0;
   }
#else
   Emulate(&spec, audio);
#if VB_SCAN_THREAD == 1
   if (scan_kicked) papp_sem_take(s_scan_done, PAPP_WAIT_FOREVER);
#endif
#endif
#ifdef V810_JIT_ACTIVE
   {
      static int jn;
      if(v810_jit_enter && ++jn == 500) { char b[200]; v810_jit_stats(b, sizeof b); printf("%s\n", b); v810_jit_hot(b, sizeof b); printf("%s\n", b); jn = 0; }
   }
#endif
   return spec.SoundBufSize;
}

void vbp4_set_color(uint32_t rgb)
{
   setting_vb_default_color = rgb;
   SettingChanged("vb.default_color");         /* VIP rebuilds its LUT at the next frame start */
}

void vbp4_reset(void) { VB_Power(); }
void vbp4_unload(void)
{
#if VB_SCAN_THREAD == 1
   scan_stop();
#endif
   CloseGame();
}
uint8_t *vbp4_wram(void) { return WRAM; }
uint8_t *vbp4_sram(size_t *size) { *size = GPRAM_Mask + 1; return GPRAM; }

uint8_t *vbp4_state_save(size_t *size)
{
   StateMem st;
   memset(&st, 0, sizeof st);
   if(!MDFNSS_SaveSM(&st, 0, 0, NULL, NULL, NULL)) { free(st.data); return NULL; }
   *size = st.len;
   return st.data;                              /* malloc'd: free() */
}

int vbp4_state_load(const uint8_t *data, size_t size)
{
   StateMem st;
   st.data = (uint8_t *)data;
   st.loc = 0;
   st.len = size;
   st.malloced = 0;
   return MDFNSS_LoadSM(&st, 0, 0);
}
