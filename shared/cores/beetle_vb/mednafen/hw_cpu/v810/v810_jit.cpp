/* V810 -> RV32IM recompiler for the P4 (VB_JIT board builds).
 *
 * A block = straight V810 code from one PC up to a branch/jump, an instruction the recompiler leaves to the
 * interpreter (DIV, FPU, bit strings, system registers, ...) or 32 instructions. Blocks run from
 * V810::Run_Jit (RB_CPUHOOK) only when their result is the interpreter's: no interrupt pending and every
 * instruction starting before the next event; memory handlers that may change that (I/O, VIP) are followed
 * by a check that leaves the block. Cycle counts are the interpreter's, including its load/store pairing.
 *
 * Host registers in a block:
 *   s0 = V810 object (P_REG at 0, S_REG, lastop, ...)   s1 = timestamp (minus the block's not yet added cycles)
 *   s2 = last result for Z/S (Z = s2 == 0, S = s2 < 0)  s3 = CY (0/1)   s4 = OV (0/1)
 *   s5 = V810JitTables                                  s6..s11 = up to 6 V810 registers of the block
 * Flags and cached registers go back to S_REG[PSW] / P_REG at every exit. Code memory: launcher code memory
 * (papp_code_alloc, executable PSRAM); the whole cache is dropped when full or when work RAM holding compiled
 * code is written. */
#include "v810_jit.h"

#ifdef V810_JIT_ACTIVE

#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#include <stdio.h>
#include <boolean.h>
#include "../../math_ops.h"
#define sign_5(n)  ((uint32)sign_x_to_s32(5, n))
#define sign_9(n)  ((uint32)sign_x_to_s32(9, n))
#define sign_16(n) ((uint32)(int16)(n))
#define sign_26(n) ((uint32)sign_x_to_s32(26, n))
#include "v810_cpu.h"
enum { CMPF_S = 0, CVT_WS = 2, CVT_SW = 3, ADDF_S = 4, SUBF_S = 5, MULF_S = 6, DIVF_S = 7, XB = 8, XH = 9, REV = 10, TRNC_SW = 11, MPYHW = 12 };   /* FPP sub-ops (v810_opt.h) */
#include "papp/papp.h"

extern "C" int32 VIP_ReadStableUntil(int32 timestamp, uint32 A);
static int32 jit_stable = 0x7FFFFFFF;   /* reads since the last idle check return the same until then */
static uint32 st_idle;

V810JitEntry *v810_jit_hash;
V810JitTables v810_jit_tab;
v810_jit_enter_t v810_jit_enter;

#define CODE_SIZE   (12 * 1024 * 1024)
#define MAX_INS     32
#define HASH_LIMIT  (V810_JIT_HSIZE * 3 / 4)

static uint32 *code_base, *code_blocks, *code_ptr, *code_end;
static uint32 *exit_stub[8];   /* per set of flags to pack: a0 = next PC, a1 = lastop */
static uint8 hot[4096];        /* executions before a PC is compiled (untagged) */
static uint32 hash_used;
static uint32 st_blocks, st_flush_full, st_flush_wram, st_bytes;
#ifndef VB_JIT_SB
#define VB_JIT_SB 1   /* superblocks: conditional branches go on inside the block, BR/JR/JAL are followed */
#endif
int32 MDFN_FASTCALL (*v810_jit_evh)(const v810_timestamp_t timestamp);
static uint32 st_bytes2;
static bool g_checked;           /* compiling a checked copy (code2) of g_entry */
static V810JitEntry *g_entry;
uint32 v810_jit_runs, v810_jit_noblk, v810_jit_nobound, v810_jit_last = 1, v810_jit_ophist[128];

/* ---- RV32 encoder ------------------------------------------------------------------------------------- */
enum { X0 = 0, RA = 1, SP = 2, T0 = 5, T1 = 6, T2 = 7, S0 = 8, S1 = 9, A0 = 10, A1 = 11, A2 = 12, A3 = 13, A4 = 14, A5 = 15,
       S2 = 18, S3 = 19, S4 = 20, S5 = 21, S6 = 22, S7 = 23, S8 = 24, S9 = 25, S10 = 26, S11 = 27,
       T3 = 28, T4 = 29, T5 = 30, T6 = 31 };
#define R_CPU S0
#define R_TS  S1
#define R_RES S2
#define R_CY  S3
#define R_OV  S4
#define R_TAB S5

static uint32 *ep, *eend;
static bool eover;

static inline void emit(uint32 x) { if(ep < eend) *ep++ = x; else eover = true; }
static inline void rtype(int f7, int rd, int a, int b, int f3) { emit(((uint32)f7 << 25) | (b << 20) | (a << 15) | (f3 << 12) | (rd << 7) | 0x33); }
static inline void itype(int imm, int rd, int a, int f3, int op) { emit(((uint32)(imm & 0xFFF) << 20) | (a << 15) | (f3 << 12) | (rd << 7) | op); }
static inline void stype(int imm, int v, int base, int f3) { emit(((uint32)((imm >> 5) & 0x7F) << 25) | (v << 20) | (base << 15) | (f3 << 12) | ((imm & 0x1F) << 7) | 0x23); }

#define ADD(d,a,b)  rtype(0x00, d, a, b, 0)
#define SUB(d,a,b)  rtype(0x20, d, a, b, 0)
#define SLL(d,a,b)  rtype(0x00, d, a, b, 1)
#define SLT(d,a,b)  rtype(0x00, d, a, b, 2)
#define SLTU(d,a,b) rtype(0x00, d, a, b, 3)
#define XOR(d,a,b)  rtype(0x00, d, a, b, 4)
#define SRL(d,a,b)  rtype(0x00, d, a, b, 5)
#define SRA(d,a,b)  rtype(0x20, d, a, b, 5)
#define OR(d,a,b)   rtype(0x00, d, a, b, 6)
#define AND(d,a,b)  rtype(0x00, d, a, b, 7)
#define MUL(d,a,b)  rtype(0x01, d, a, b, 0)
#define MULH(d,a,b) rtype(0x01, d, a, b, 1)
#define MULHU(d,a,b) rtype(0x01, d, a, b, 3)
#define ADDI(d,a,i) itype(i, d, a, 0, 0x13)
#define SLTI(d,a,i) itype(i, d, a, 2, 0x13)
#define SLTIU(d,a,i) itype(i, d, a, 3, 0x13)
#define XORI(d,a,i) itype(i, d, a, 4, 0x13)
#define ORI(d,a,i)  itype(i, d, a, 6, 0x13)
#define ANDI(d,a,i) itype(i, d, a, 7, 0x13)
#define SLLI(d,a,s) itype((s) & 31, d, a, 1, 0x13)
#define SRLI(d,a,s) itype((s) & 31, d, a, 5, 0x13)
#define SRAI(d,a,s) itype(0x400 | ((s) & 31), d, a, 5, 0x13)
#define LB(d,o,b)   itype(o, d, b, 0, 0x03)
#define LH(d,o,b)   itype(o, d, b, 1, 0x03)
#define LW(d,o,b)   itype(o, d, b, 2, 0x03)
#define LBU(d,o,b)  itype(o, d, b, 4, 0x03)
#define LHU(d,o,b)  itype(o, d, b, 5, 0x03)
#define SB(v,o,b)   stype(o, v, b, 0)
#define SH(v,o,b)   stype(o, v, b, 1)
#define SW(v,o,b)   stype(o, v, b, 2)
#define JALR(d,a,o) itype(o, d, a, 0, 0x67)
#define LUI(d,u)    emit(((uint32)(u) << 12) | ((d) << 7) | 0x37)
#define MV(d,a)     do { if((d) != (a)) ADDI(d, a, 0); } while(0)

static inline uint32 enc_b(int f3, int a, int b, int off)
{
   return ((uint32)((off >> 12) & 1) << 31) | ((uint32)((off >> 5) & 0x3F) << 25) | (b << 20) | (a << 15) | (f3 << 12) |
          (((off >> 1) & 0xF) << 8) | (((off >> 11) & 1) << 7) | 0x63;
}
static inline uint32 enc_j(int rd, int off)
{
   return ((uint32)((off >> 20) & 1) << 31) | ((uint32)((off >> 1) & 0x3FF) << 21) | ((uint32)((off >> 11) & 1) << 20) |
          ((uint32)((off >> 12) & 0xFF) << 12) | (rd << 7) | 0x6F;
}
enum { BEQ = 0, BNE = 1, BLT = 4, BGE = 5, BLTU = 6, BGEU = 7 };

static void li(int rd, uint32 v)
{
   int32 s = (int32)v;
   if(s >= -2048 && s < 2048) { ADDI(rd, X0, s); return; }
   uint32 hi = (v + 0x800) >> 12;
   int32 lo = (int32)(v - (hi << 12));
   LUI(rd, hi & 0xFFFFF);
   if(lo) ADDI(rd, rd, lo);
}
static void addk(int rd, int a, int32 k)   /* rd = a + k, any k */
{
   if(k >= -2048 && k < 2048) { if(k || rd != a) ADDI(rd, a, k); return; }
   li(T6, (uint32)k);
   ADD(rd, a, T6);
}

/* forward branch: emit a placeholder, patch when the target is known (B range +-4 KB) */
struct Fix { uint32 *at; int f3, a, b; bool jal; };
static Fix fixes[256];
static int nfix;
static int fwd_branch(int f3, int a, int b)
{
   if(nfix >= 256) { eover = true; return 0; }
   fixes[nfix].at = ep; fixes[nfix].f3 = f3; fixes[nfix].a = a; fixes[nfix].b = b; fixes[nfix].jal = false;
   emit(0);
   return nfix++;
}
static int fwd_jump(void)
{
   if(nfix >= 256) { eover = true; return 0; }
   fixes[nfix].at = ep; fixes[nfix].jal = true;
   emit(0);
   return nfix++;
}
static void land(int f)   /* the branch f goes here */
{
   if(eover) return;
   Fix *x = &fixes[f];
   int off = (int)((uint8 *)ep - (uint8 *)x->at);
   if(x->jal)
      *x->at = enc_j(X0, off);
   else if(off >= 4096)
      eover = true;
   else
      *x->at = enc_b(x->f3, x->a, x->b, off);
}
static void jump_to(uint32 *target)
{
   int off = (int)((uint8 *)target - (uint8 *)ep);
   if(off >= -1048576 && off < 1048576) { emit(enc_j(X0, off)); return; }
   const int32 hi = (off + 0x800) >> 12, lo = off - (hi << 12);   /* auipc t6 + jalr: any distance */
   emit(((uint32)hi << 12) | (T6 << 7) | 0x17);
   JALR(X0, T6, lo);
}
static void call(const void *fn)
{
   li(T6, (uint32)(uintptr_t)fn);
   JALR(RA, T6, 0);
}

/* ---- V810 access ---------------------------------------------------------------------------------------- */
enum { LO_LD = 0x100, LO_ST = 0x200, LO_IN = 0x400, LO_OUT = 0x800, LO_RUNTIME = 0x7FFF };
enum { F_ZS = 1, F_OV = 2, F_CY = 4, F_ALL = 7 };

struct V810Jit
{
   static int off_preg, off_sreg_psw, off_ts, off_next, off_ipend, off_lastop;

   static void offsets(void)
   {
      off_preg     = offsetof(V810, P_REG);
      off_sreg_psw = offsetof(V810, S_REG) + PSW * 4;
      off_ts       = offsetof(V810, v810_timestamp);
      off_next     = offsetof(V810, next_event_ts);
      off_ipend    = offsetof(V810, IPendingCache);
      off_lastop   = offsetof(V810, lastop);
   }
   static uint16 rd16(V810 *c, uint32 a) { return *(uint16 *)&c->FastMap[a >> V810_FAST_MAP_SHIFT][a]; }

   /* memory handlers, as the interpreter calls them (A is already aligned). Result: value in the low word,
    * "leave the block" in the high word: an interrupt is pending, the code cache was dropped, or an event
    * comes before the block's last instruction starts (k = cycles from now to that start). */
   static inline uint64 res(V810 *c, uint32 v, int32 k)
   {
#ifdef VB_JIT_VERIFY
      { extern uint32 v810_jit_slow; v810_jit_slow = 1; }
#endif
      const uint32 leave = c->IPendingCache | v810_jit_tab.flushed | (uint32)(c->v810_timestamp + k >= c->next_event_ts);
      return v | ((uint64)leave << 32);
   }
   static inline void seen(V810 *c, uint32 A)   /* a read through a handler: how long does its value hold? */
   {
#ifdef VB_PROF
      if((A & 0x07FFF000) == 0x0005F000) { extern uint32 vb_prof_rdblk[32], vb_prof_rdn[32]; int i;
         for(i = 0; i < 32 && vb_prof_rdblk[i] != v810_jit_tab.curblk && vb_prof_rdn[i]; i++) ;
         if(i < 32) { vb_prof_rdblk[i] = v810_jit_tab.curblk; vb_prof_rdn[i]++; } }
#endif
      const uint32 r = (A >> 24) & 7;
      int32 u = 0x7FFFFFFF;
      if(r == 0) u = VIP_ReadStableUntil(c->v810_timestamp, A & 0x7FFFFFF);
      else if(r == 2) u = 0;   /* timer and pad: change with time, reading updates them */
      if(u < jit_stable) jit_stable = u;
   }
   /* end of an idle loop iteration (a self-loop without stores whose registers and flags come out the same
    * every time): skip the iterations the dispatcher would run before the next event or before a value it
    * read may change. ts = start of the next iteration, C = cycles of one, bound = its event bound. */
   /* checked copy: the next event is due before this instruction; run the handler as the interpreter loop
    * would (again while it returns a time already reached); leave if an interrupt is pending, the cache was
    * dropped or the frame ended */
   /* FPP (opcode 0x3E) as fpu_subop does it, p = sub | arg1 << 8 | arg2 << 16. Returns 1 without changing
    * anything when the interpreter would raise an exception (the block leaves before the instruction and the
    * interpreter runs it); cycles are added by the block. */
   static inline bool fp_bad(uint32 v) { const uint32 e = (v >> 23) & 0xFF; return (v & 0x7FFFFFFF) && (e == 0 || e == 0xFF); }
   static void fp_flags(V810 *c, uint32 result)   /* SetFPUOPNonFPUFlags */
   {
      uint32 psw = c->S_REG[PSW] & ~(PSW_OV | PSW_Z | PSW_S | PSW_CY);
      if(!(result & 0x7FFFFFFF)) psw |= PSW_Z;
      else if(result & 0x80000000) psw |= PSW_S | PSW_CY;
      c->S_REG[PSW] = psw;
   }
   static void fp_sticky(V810 *c)
   {
      if(float_exception_flags & float_flag_underflow) c->S_REG[PSW] |= PSW_FUD;
      if(float_exception_flags & float_flag_inexact) c->S_REG[PSW] |= PSW_FPR;
   }
   static uint32 fpp(V810 *c, uint32 p)
   {
      const int sub = p & 63, a1 = (p >> 8) & 31, a2 = (p >> 16) & 31;
      const uint32 x1 = c->P_REG[a1], x2 = c->P_REG[a2];
      const int kill = float_flag_invalid | float_flag_divbyzero | float_flag_overflow;
      switch(sub)
      {
         case REV:
         {
            uint32 v = x2;
            v = ((v >> 1) & 0x55555555) | ((v & 0x55555555) << 1);
            v = ((v >> 2) & 0x33333333) | ((v & 0x33333333) << 2);
            v = ((v >> 4) & 0x0F0F0F0F) | ((v & 0x0F0F0F0F) << 4);
            v = ((v >> 8) & 0x00FF00FF) | ((v & 0x00FF00FF) << 8);
            c->P_REG[a1] = (v >> 16) | (v << 16);
            return 0;
         }
         case CVT_WS:
         {
            float_exception_flags = 0;
            const uint32 r = int32_to_float32((int32)x2);
            if(float_exception_flags & kill) return 1;
            c->P_REG[a1] = r; fp_flags(c, r); fp_sticky(c);
            return 0;
         }
         case CVT_SW: case TRNC_SW:
         {
            if(fp_bad(x2)) return 1;
            float_exception_flags = 0;
            const int32 r = sub == CVT_SW ? float32_to_int32(x2) : float32_to_int32_round_to_zero(x2);
            if(float_exception_flags & kill) return 1;
            c->P_REG[a1] = r;
            uint32 psw = c->S_REG[PSW] & ~(PSW_OV | PSW_Z | PSW_S);
            if(!r) psw |= PSW_Z;
            if(r & 0x80000000) psw |= PSW_S;
            c->S_REG[PSW] = psw;
            fp_sticky(c);
            return 0;
         }
         case CMPF_S:
         {
            if(fp_bad(x1) || fp_bad(x2)) return 1;
            uint32 psw = c->S_REG[PSW] & ~(PSW_OV | PSW_Z | PSW_S | PSW_CY);
            if(float32_eq(x1, x2)) psw |= PSW_Z;
            else if(float32_lt(x1, x2)) psw |= PSW_S | PSW_CY;
            c->S_REG[PSW] = psw;
            return 0;
         }
         case ADDF_S: case SUBF_S: case MULF_S: case DIVF_S:
         {
            if(fp_bad(x1) || fp_bad(x2)) return 1;
            float_exception_flags = 0;
            uint32 r = sub == ADDF_S ? float32_add(x1, x2) : sub == SUBF_S ? float32_sub(x1, x2) :
                       sub == MULF_S ? float32_mul(x1, x2) : float32_div(x1, x2);
            if(((r >> 23) & 0xFF) == 0 && (r & 0x7FFFFF)) float_exception_flags |= float_flag_underflow | float_flag_inexact;
            if(float_exception_flags & kill) return 1;
            if(float_exception_flags & float_flag_underflow) r &= 0x80000000;
            fp_flags(c, r); c->P_REG[a1] = r; fp_sticky(c);
            return 0;
         }
      }
      return 1;
   }

   static uint32 ev(V810 *c)
   {
#ifdef VB_JIT_VERIFY
      { extern uint32 v810_jit_slow; v810_jit_slow = 1; }
#endif
      const int32 ts = c->v810_timestamp;
      jit_stable = 0;   /* this loop pass read values from before the event: no idle skip after it */
      do c->next_event_ts = v810_jit_evh(ts); while(c->Running && ts >= c->next_event_ts);
      if(!c->Running) v810_jit_tab.flushed = 1;   /* frame over: the dispatcher must not chain */
      return c->IPendingCache | v810_jit_tab.flushed;
   }
   /* counting wait loop: like idle(), and the work RAM word at A (also guest register rx) grows by inc per
    * iteration; skipped only while it does not overflow (the add's carry stays 0) and no code is there */
   static int32 idle_ctr(V810 *c, int32 ts, int32 C, int32 bound, uint32 A, uint32 inc_rx)
   {
      const uint32 inc = inc_rx & 0xFFFF, rx = inc_rx >> 16;
      if(((A >> 24) & 7) != 5 || (A & 3) || v810_jit_tab.codepage[(A & 0xFFFF) >> 8]) { jit_stable = 0x7FFFFFFF; return ts; }
      int32 limit = c->next_event_ts;
      if(jit_stable < limit) limit = jit_stable;
      jit_stable = 0x7FFFFFFF;
      if(c->IPendingCache || v810_jit_tab.flushed || (c->S_REG[PSW] & 3) == 3) return ts;
      const int32 room = limit - ts - bound;
      if(room <= 0) return ts;
      int32 k = (room - 1) / C + 1;
      uint32 *w = (uint32 *)(v810_jit_tab.wram + (A & 0xFFFF));
      const uint32 v = *w;
      if((uint64)v + (uint64)k * inc > 0xFFFFFFFFull) return ts;
      *w = v + (uint32)k * inc;
      if(rx) c->P_REG[rx] = *w;
      st_idle += (uint32)(k * C);
      return ts + k * C;
   }
   static void ldsr(V810 *c, uint32 which, uint32 v)
   {
      v810_timestamp_t ts = c->v810_timestamp;
      c->SetSREG_Ext(ts, which, v);
      c->v810_timestamp = ts;
   }
   static int32 idle(V810 *c, int32 ts, int32 C, int32 bound)
   {
      int32 limit = c->next_event_ts;
      if(jit_stable < limit) limit = jit_stable;
      jit_stable = 0x7FFFFFFF;
      if(c->IPendingCache || v810_jit_tab.flushed || (c->S_REG[PSW] & 3) == 3) return ts;
      const int32 room = limit - ts - bound;
      if(room <= 0) return ts;
      const int32 k = (room - 1) / C + 1;
      st_idle += (uint32)(k * C);
      return ts + k * C;
   }
   static uint64 ld_b(V810 *c, uint32 A, uint32 V, int32 k) { const uint32 v = (uint32)(int32)(int8)c->MemRead8(c->v810_timestamp, A); seen(c, A); return res(c, v, k); }
   static uint64 ld_h(V810 *c, uint32 A, uint32 V, int32 k) { const uint32 v = (uint32)(int32)(int16)c->MemRead16(c->v810_timestamp, A); seen(c, A); return res(c, v, k); }
   static uint64 ld_w(V810 *c, uint32 A, uint32 V, int32 k) { uint32 lo = c->MemRead16(c->v810_timestamp, A); const uint32 v = lo | ((uint32)c->MemRead16(c->v810_timestamp, A | 2) << 16); seen(c, A); return res(c, v, k); }
   static uint64 in_b(V810 *c, uint32 A, uint32 V, int32 k) { const uint32 v = c->IORead8(c->v810_timestamp, A); seen(c, A); return res(c, v, k); }
   static uint64 in_h(V810 *c, uint32 A, uint32 V, int32 k) { const uint32 v = c->IORead16(c->v810_timestamp, A); seen(c, A); return res(c, v, k); }
   static uint64 in_w(V810 *c, uint32 A, uint32 V, int32 k) { uint32 lo = c->IORead16(c->v810_timestamp, A); const uint32 v = lo | ((uint32)c->IORead16(c->v810_timestamp, A | 2) << 16); seen(c, A); return res(c, v, k); }
   static uint64 st_b(V810 *c, uint32 A, uint32 V, int32 k) { c->MemWrite8(c->v810_timestamp, A, V & 0xFF); return res(c, 0, k); }
   static uint64 st_h(V810 *c, uint32 A, uint32 V, int32 k) { c->MemWrite16(c->v810_timestamp, A, V & 0xFFFF); return res(c, 0, k); }
   static uint64 st_w(V810 *c, uint32 A, uint32 V, int32 k) { c->MemWrite16(c->v810_timestamp, A, V & 0xFFFF); c->MemWrite16(c->v810_timestamp, A | 2, V >> 16); return res(c, 0, k); }
   static uint64 out_b(V810 *c, uint32 A, uint32 V, int32 k) { c->IOWrite8(c->v810_timestamp, A, V & 0xFF); return res(c, 0, k); }
   static uint64 out_h(V810 *c, uint32 A, uint32 V, int32 k) { c->IOWrite16(c->v810_timestamp, A, V & 0xFFFF); return res(c, 0, k); }
   static uint64 out_w(V810 *c, uint32 A, uint32 V, int32 k) { c->IOWrite16(c->v810_timestamp, A, V & 0xFFFF); c->IOWrite16(c->v810_timestamp, A | 2, V >> 16); return res(c, 0, k); }

   static V810JitEntry *compile(V810 *c, uint32 pc, bool boundary);
};
int V810Jit::off_preg, V810Jit::off_sreg_psw, V810Jit::off_ts, V810Jit::off_next, V810Jit::off_ipend, V810Jit::off_lastop;

/* ---- block description ---------------------------------------------------------------------------------- */
enum { K_ALU, K_LOAD, K_STORE, K_END };   /* K_END: JMP / Bcond / JR / JAL (last of the block) */

struct JIns
{
   uint32 pc;
   uint16 hw, hw2;
   uint8 idx, len, kind;
   uint8 fread, fwrite, fneed;
   int32 lastop_val;
   int pre;          /* cycles before the memory access (all of them for other instructions) */
   int post;         /* static load/store pairing cycles after the access */
   int rt;           /* first instruction: pairing decided at run time (1 = LD, 2 = ST, 3 = OUT) */
   int cyc_max;      /* worst case of pre + post */
   uint8 brk;        /* branches: 0 = ends the block, 1 = conditional: taken = exit, else go on, 2 = followed (BR JR JAL) */
   uint32 target;    /* branch target */
   uint8 rd[2], wr[2];   /* V810 registers read / written */
};

static JIns ins[MAX_INS];
static int map_of[32];        /* V810 register -> host register (0 = in memory) */
static uint32 dirty;          /* cached registers written so far */

static bool supported(int idx)
{
   if(idx < 64)
   {
      switch(idx >> 1)
      {
         case 22:                              /* EI */
         case 24: case 25: case 26: case 27:   /* TRAP RETI HALT INVALID */
         case 30: case 31:                     /* DI BSTR */
            return false;
      }
      return true;
   }
   if(idx < 80)
      return true;                             /* Bcond, NOP */
   switch(idx >> 1)
   {
      case 50: case 54: case 58:               /* INVALID, INVALID, CAXI (FPP: by sub-op, fpp_kind) */
         return false;
   }
   return true;
}

/* FPP sub-ops: 0 = interpreter, 1 = may raise an exception (never a block's first instruction), 2 = never raises */
static int fpp_kind(bool vb, int sub);
static const uint8 fpp_cycles[13] = { 7, 0, 6, 9, 9, 12, 8, 44, 2, 2, 2, 8, 9 };   /* ADDCLOCK(1) + fpu_subop's */

static bool ends_block(int idx)
{
   return (idx >> 1) == 6 || (idx >= 64 && idx < 80 && idx != 77) || (idx >> 1) == 42 || (idx >> 1) == 43 || (idx >> 1) == 28;   /* + LDSR */
}

static uint8 cond_reads(int cond)
{
   static const uint8 r[8] = { F_OV, F_CY, F_ZS, F_ZS | F_CY, F_ZS, 0, F_ZS | F_OV, F_ZS | F_OV };
   return r[cond & 7];
}

/* ---- register helpers ----------------------------------------------------------------------------------- */
static int get(int g, int tmp)
{
   if(!g) return X0;
   if(map_of[g]) return map_of[g];
   LW(tmp, V810Jit::off_preg + g * 4, R_CPU);
   return tmp;
}
static void commit(int g, int hr)
{
   if(!g) return;
   if(map_of[g]) { MV(map_of[g], hr); dirty |= 1u << g; }
   else SW(hr, V810Jit::off_preg + g * 4, R_CPU);
}

static int cond_reg(int base, int tmp)   /* 0/1 for V810 condition base (0..7) */
{
   switch(base)
   {
      case 0: return R_OV;
      case 1: return R_CY;
      case 2: SLTIU(tmp, R_RES, 1); return tmp;
      case 3: SLTIU(tmp, R_RES, 1); OR(tmp, tmp, R_CY); return tmp;
      case 4: SLT(tmp, R_RES, X0); return tmp;
      case 5: ADDI(tmp, X0, 1); return tmp;
      case 6: SLT(tmp, R_RES, X0); XOR(tmp, tmp, R_OV); return tmp;
      default: SLT(tmp, R_RES, X0); XOR(tmp, tmp, R_OV); SLTIU(T6, R_RES, 1); OR(tmp, tmp, T6); return tmp;
   }
}

static void pack_flags(uint8 w)
{
   if(!w) return;
   uint32 mask = ((w & F_ZS) ? 3 : 0) | ((w & F_OV) ? 4 : 0) | ((w & F_CY) ? 8 : 0);
   LW(T0, V810Jit::off_sreg_psw, R_CPU);
   ANDI(T0, T0, ~mask);
   if(w & F_ZS) { SLTIU(T1, R_RES, 1); OR(T0, T0, T1); SRLI(T1, R_RES, 31); SLLI(T1, T1, 1); OR(T0, T0, T1); }
   if(w & F_OV) { SLLI(T1, R_OV, 2); OR(T0, T0, T1); }
   if(w & F_CY) { SLLI(T1, R_CY, 3); OR(T0, T0, T1); }
   SW(T0, V810Jit::off_sreg_psw, R_CPU);
}

/* leave the block: registers and flags back, lastop, timestamp, next PC (pc_reg != 0: from that register) */
static void emit_exit(uint32 dirty_set, uint8 wflags, int32 lastop_val, int pend, int pc_reg, uint32 pc)
{
   if(pc_reg) ANDI(A0, pc_reg, -2);
   for(int g = 1; g < 32; g++)
      if(dirty_set & (1u << g))
         SW(map_of[g], V810Jit::off_preg + g * 4, R_CPU);
   li(A1, (uint32)lastop_val);
   addk(R_TS, R_TS, pend);
   if(!pc_reg) li(A0, pc);
   jump_to(exit_stub[wflags & 7]);
}

static int get(int g, int tmp);
/* end of an idle loop iteration: skip iterations (and a counting loop's counter) */
static void emit_idle(int pend, int idle_c, int bound, int ctr_rb, int ctr_rx, int ctr_inc, int ctr_disp)
{
   if(ctr_rb >= 0)
   {
      int b = get(ctr_rb, T0);
      addk(A4, b, ctr_disp);
      li(A5, (uint32)ctr_inc | ((uint32)ctr_rx << 16));
   }
   addk(A1, R_TS, pend + 3); MV(A0, R_CPU); li(A2, idle_c); li(A3, bound);
   call(ctr_rb >= 0 ? (const void *)V810Jit::idle_ctr : (const void *)V810Jit::idle);
   addk(R_TS, A0, -(pend + 3));
   if(ctr_rb >= 0 && ctr_rx && map_of[ctr_rx]) LW(map_of[ctr_rx], V810Jit::off_preg + ctr_rx * 4, R_CPU);
}

/* first instruction's load/store pairing cycles, from the lastop left by the code before the block */
static void emit_runtime_pairing(const JIns &in)
{
   LW(T0, V810Jit::off_lastop, R_CPU);
   bool w = (in.idx >> 1) == 51 || (in.idx >> 1) == 55 || (in.idx >> 1) == 63;   /* LD.W ST.W OUT.W */
   if(in.rt == 1)
   {
      ADDI(T5, X0, w ? 4 : 2);
      XORI(T6, T0, LO_LD); SLTIU(T6, T6, 1); SUB(T5, T5, T6);   /* after a load: one less */
      SLTI(T6, T0, 0); ADDI(T6, T6, -1); AND(T5, T5, T6);       /* after MUL/DIV/FPU (lastop < 0): none */
      ADD(R_TS, R_TS, T5);
   }
   else
   {
      li(T5, in.rt == 2 ? LO_ST : LO_OUT);
      XOR(T6, T0, T5); SLTIU(T6, T6, 1);
      if(w) { SLLI(T5, T6, 1); ADD(T6, T6, T5); }
      ADD(R_TS, R_TS, T6);
   }
}

struct Cold
{
   int ins_i;
   int fix[2], nfx;
   uint32 *join;
   int dest_g;        /* loads */
   int val_reg;       /* stores */
   const void *fn;
   int pend_pre, pend_after, rem;
   bool check;
   uint32 dirty_after;
   uint8 w_after;
};
static Cold colds[MAX_INS];

static int fpp_kind(bool vb, int sub)
{
   if(!vb && (sub == XB || sub == XH || sub == REV || sub == MPYHW)) return 0;
   switch(sub)
   {
      case XB: case XH: case REV: case MPYHW: return 2;
      case CMPF_S: case CVT_WS: case CVT_SW: case ADDF_S: case SUBF_S: case MULF_S: case DIVF_S: case TRNC_SW: return 1;
   }
   return 0;
}

V810JitEntry *V810Jit::compile(V810 *c, uint32 pc, bool boundary)
{
   V810JitEntry *e;
   if(g_checked)
   {
      e = g_entry;
      if((uint8 *)code_end - (uint8 *)code_ptr < 16384) return e;   /* no room: no copy (a flush would drop e) */
      goto decode;
   }
   {
   if(!boundary) return NULL;
   uint8 &h = hot[(pc >> 1) & 4095];
   if(h < 3) { h++; return NULL; }
   h = 0;

   if(hash_used >= HASH_LIMIT || (uint8 *)code_end - (uint8 *)code_ptr < 16384)
   {
      st_flush_full++;
      v810_jit_wram_written();
      st_flush_wram--;
      v810_jit_tab.flushed = 0;   /* not inside a block */
   }

   uint32 i = (pc >> 1) & (V810_JIT_HSIZE - 1);
   while(v810_jit_hash[i].pc != 1)
      i = (i + 1) & (V810_JIT_HSIZE - 1);
   e = &v810_jit_hash[i];
   e->pc = pc; e->bound = 0; e->code = NULL; e->code2 = NULL;
   hash_used++;
   }
decode:
   const uint32 region = (pc >> 24) & 7;
   if(region != 5 && region != 7)
      return e;

   /* decode */
   int n = 0;
   uint32 a = pc;
   uint32 ret31 = 0;   /* r31 as set by a JAL followed in this block (0 = unknown): a JMP [r31] goes on there */
   while(n < MAX_INS)
   {
      uint16 hw = rd16(c, a);
      int idx = hw >> 9;
      if(!supported(idx) || (n == 0 && ((idx >> 1) == 9 || (idx >> 1) == 11)))   /* no block starts with DIV (its divide-by-zero exit) */
         break;
      if((idx >> 1) == 62)
      {
         const int fk = fpp_kind(c->VBMode, (rd16(c, a + 2) >> 10) & 63);
         if(!fk || (n == 0 && fk == 1)) break;   /* no block starts with an FPU op that may leave before itself */
      }
      JIns &in = ins[n];
      memset(&in, 0, sizeof(in));
      in.pc = a; in.hw = hw; in.idx = idx;
      in.len = idx >= 80 ? 4 : 2;
      in.hw2 = in.len == 4 ? rd16(c, a + 2) : 0;
      n++;
      a += in.len;
      {
         const int op = idx >> 1;
         const bool st = op == 52 || op == 53 || op == 55 || op == 60 || op == 61 || op == 63;
         if(!ends_block(idx) && ((hw >> 5) & 31) == 31 && !st && op != 3 && op != 19) ret31 = 0;
      }
      if(ends_block(idx))
      {
         const int op = idx >> 1;
         if(VB_JIT_SB && op == 6 && (hw & 31) == 31 && ret31) in.target = ret31;
         if(idx >= 64 && idx < 80)
            in.target = in.pc + (sign_9(hw & 0x1FE) & 0xFFFFFFFE);
         else if(op == 42 || op == 43)
            in.target = in.pc + (sign_26(((uint32)(hw & 0x3FF) << 16) | in.hw2) & 0xFFFFFFFE);
         if(VB_JIT_SB && idx >= 64 && idx < 80 && idx != 69) { in.brk = 1; continue; }   /* conditional: the block goes on */
         if(idx == 69 || op == 42 || op == 43 || (op == 6 && in.target))  /* BR JR JAL, return: follow, unless a loop */
         {
            const uint32 tr = (in.target >> 24) & 7;
            bool seen = false;
            for(int k = 0; k < n; k++) if(ins[k].pc == in.target) seen = true;
            if(VB_JIT_SB && !seen && (tr == 5 || tr == 7) && n < MAX_INS - 1)
            {
               in.brk = 2; a = in.target;
               ret31 = op == 43 ? in.pc + 4 : op == 6 ? 0 : ret31;
               continue;
            }
         }
         break;
      }
   }

   int max_n = n;
retry:
   n = max_n;
   if(n == 0)
      return e;

   /* classify, flags, cycles */
   int32 prev = LO_RUNTIME;
   for(int k = 0; k < n; k++)
   {
      JIns &in = ins[k];
      const int op = in.idx >> 1;
      in.kind = K_ALU; in.fread = in.fwrite = 0; in.pre = 1; in.post = 0; in.rt = 0; in.lastop_val = in.idx;
      int postmax = 0;
      if(in.idx >= 64 && in.idx < 80)
      {
         if(in.idx != 77) { in.kind = K_END; in.fread = cond_reads(in.idx & 15); if(in.idx == 69) in.pre = 3; }
      }
      else switch(op)
      {
         case 1: case 2: case 3: case 4: case 5: case 7:   /* ADD SUB CMP SHL SHR SAR */
         case 17: case 19: case 20: case 21: case 23:      /* ADD_I CMP_I SHL_I SHR_I SAR_I */
         case 41:                                          /* ADDI */
            in.fwrite = F_ALL; break;
         case 12: case 13: case 14: case 15:               /* OR AND XOR NOT */
         case 44: case 45: case 46:                        /* ORI ANDI XORI */
            in.fwrite = F_ZS | F_OV; break;
         case 8: case 10:                                  /* MUL MULU */
            in.fwrite = F_ZS | F_OV; in.pre = 13; in.lastop_val = -1; break;
         case 9: case 11:                                  /* DIV DIVU (exit before them on a zero divisor) */
            in.fwrite = F_ZS | F_OV; in.pre = op == 9 ? 38 : 36; in.lastop_val = -1; break;
         case 18:                                          /* SETF */
            in.fread = cond_reads(in.hw & 15); break;
         case 62:                                          /* FPP: float ops read and write PSW in the helper */
         {
            const int sub = (in.hw2 >> 10) & 63;
            in.pre = fpp_cycles[sub]; in.lastop_val = -1;
            if(sub != XB && sub != XH && sub != REV && sub != MPYHW) { in.fread = F_ALL; in.fwrite = F_ALL; }
            break;
         }
         case 29:                                          /* STSR: PSW needs the current flags */
            if((in.hw & 31) == PSW) in.fread = F_ALL;
            break;
         case 28:                                          /* LDSR: ends the block (PSW, interrupts) */
            in.kind = K_END; break;
         case 6:                                           /* JMP */
         case 42: case 43:                                 /* JR JAL */
            in.kind = K_END; in.pre = 3; break;
         case 48: case 49: case 51:                        /* LD.B LD.H LD.W */
         {
            in.kind = K_LOAD; in.lastop_val = LO_LD;
            const bool w = op == 51;
            if(prev == LO_RUNTIME) { in.rt = 1; postmax = w ? 4 : 2; }
            else if(prev >= 0) in.post = prev == LO_LD ? (w ? 3 : 1) : (w ? 4 : 2);
            break;
         }
         case 52: case 53: case 55:                        /* ST.B ST.H ST.W */
         {
            in.kind = K_STORE; in.lastop_val = LO_ST;
            const int k2 = op == 55 ? 3 : 1;
            if(prev == LO_RUNTIME) { in.rt = 2; postmax = k2; }
            else if(prev == LO_ST) in.post = k2;
            break;
         }
         case 56: case 57: case 59:                        /* IN.B IN.H IN.W */
            in.kind = K_LOAD; in.lastop_val = LO_IN; in.pre = op == 59 ? 5 : 3; break;
         case 60: case 61: case 63:                        /* OUT.B OUT.H OUT.W */
         {
            in.kind = K_STORE; in.lastop_val = LO_OUT;
            const int k2 = op == 63 ? 3 : 1;
            if(prev == LO_RUNTIME) { in.rt = 3; postmax = k2; }
            else if(prev == LO_OUT) in.post = k2;
            break;
         }
         default: break;   /* MOV NOT-less moves: MOV MOV_I MOVEA MOVHI: 1 cycle, no flags */
      }
      in.cyc_max = in.pre + (in.rt ? postmax : in.post);
      prev = in.lastop_val;
   }

   /* flag liveness: an exit (the block's end, after every load/store) writes back the flags written so far */
   uint8 wpre[MAX_INS];
   for(int k = 0; k < n; k++) wpre[k] = (k ? wpre[k - 1] : 0) | ins[k].fwrite;
   uint8 live = wpre[n - 1];
   for(int k = n - 1; k >= 0; k--)
   {
      if(g_checked || ins[k].kind == K_LOAD || ins[k].kind == K_STORE || (ins[k].kind == K_END && ins[k].brk == 1))
         live |= wpre[k];
      if(k && ((ins[k].idx >> 1) == 9 || (ins[k].idx >> 1) == 11) && ins[k].idx < 64)   /* zero-divisor exit before it */
         live |= wpre[k - 1];
      ins[k].fneed = ins[k].fwrite & live;
      live = (live & ~ins[k].fwrite) | ins[k].fread;
   }
   const uint8 live_in = live;

   /* registers: the 6 most used (2+ uses) stay in s6..s11 */
   int uses[32]; uint32 rd_first = 0, written = 0;
   memset(uses, 0, sizeof(uses));
   for(int k = 0; k < n; k++)
   {
      const JIns &in = ins[k];
      const int r1 = in.hw & 31, r2 = (in.hw >> 5) & 31, op = in.idx >> 1;
      int rds[2] = { 0, 0 }, wrs[2] = { 0, 0 };
      if(in.kind == K_END)
      {
         if(op == 6) rds[0] = r1;
         if(op == 43) wrs[0] = 31;
         if(op == 28) rds[0] = r2;
      }
      else if(in.idx >= 64) switch(op)
      {
         case 40: case 41: case 44: case 45: case 46: case 47:   /* MOVEA ADDI ORI ANDI XORI MOVHI */
         case 48: case 49: case 51: case 56: case 57: case 59:   /* loads: base r1 -> r2 */
            rds[0] = r1; wrs[0] = r2; break;
         case 52: case 53: case 55: case 60: case 61: case 63:   /* stores: value r2, base r1 */
            rds[0] = r1; rds[1] = r2; break;
         case 62: rds[0] = r1; rds[1] = r2; wrs[0] = r2; break;  /* FPP: arg2 = r1 field, arg1 = r2 field */
         default: break;                                         /* NOP */
      }
      else switch(op)
      {
         case 0: case 15: rds[0] = r1; wrs[0] = r2; break;        /* MOV NOT */
         case 3: rds[0] = r1; rds[1] = r2; break;                 /* CMP */
         case 8: case 9: case 10: case 11: rds[0] = r1; rds[1] = r2; wrs[0] = r2; wrs[1] = 30; break;   /* MUL DIV MULU DIVU */
         case 16: case 18: case 29: wrs[0] = r2; break;           /* MOV_I SETF STSR */
         case 19: rds[0] = r2; break;                             /* CMP_I */
         case 17: case 20: case 21: case 23: rds[0] = r2; wrs[0] = r2; break;
         default: rds[0] = r1; rds[1] = r2; wrs[0] = r2; break;   /* ADD SUB SHL SHR SAR OR AND XOR */
      }
      ins[k].rd[0] = rds[0]; ins[k].rd[1] = rds[1]; ins[k].wr[0] = wrs[0]; ins[k].wr[1] = wrs[1];
      for(int q = 0; q < 2; q++)
      {
         if(rds[q]) { uses[rds[q]]++; if(!(written & (1u << rds[q]))) rd_first |= 1u << rds[q]; }
      }
      for(int q = 0; q < 2; q++)
         if(wrs[q]) { uses[wrs[q]]++; written |= 1u << wrs[q]; }
   }
   memset(map_of, 0, sizeof(map_of));
   for(int h = 0; h < 6; h++)
   {
      int best = 0;
      for(int g = 1; g < 32; g++)
         if(!map_of[g] && uses[g] >= 2 && (!best || uses[g] > uses[best]))
            best = g;
      if(!best) break;
      map_of[best] = S6 + h;
   }

   /* cycle bound: worst case start of the last instruction */
   int start_max[MAX_INS + 1];
   start_max[0] = 0;
   for(int k = 0; k < n; k++)
      start_max[k + 1] = start_max[k] + ins[k].cyc_max;
   const int bound = start_max[n - 1];

   /* idle loop: ends with a branch back to its start, no stores, every register it reads before writing is
    * one it never writes, no flag it reads before writing is written: each iteration leaves the same state */
   int idle_c = 0, idle_k = -1;
   int ctr_rb = -1, ctr_rx = 0, ctr_inc = 0, ctr_disp = 0;   /* counting loop: word at [rb + disp] (= rx) += inc */
   for(int k = 0; k < n; k++)
   {
      const JIns &l = ins[k];
      if(l.kind != K_END || l.brk == 2) continue;
      if((l.idx >> 1) == 6 || (l.idx >> 1) == 43 || l.target != pc) break;   /* JMP / JAL / another branch: none */
      uint32 w = 0, rf = 0;
      uint8 fwb = 0, frb = 0;
      bool stores = false;
      for(int j = 0; j <= k; j++)
      {
         for(int q = 0; q < 2; q++) if(ins[j].rd[q] && !(w & (1u << ins[j].rd[q]))) rf |= 1u << ins[j].rd[q];
         for(int q = 0; q < 2; q++) if(ins[j].wr[q]) w |= 1u << ins[j].wr[q];
         frb |= ins[j].fread & ~fwb;
         fwb |= ins[j].fwrite;
         if(ins[j].kind == K_STORE) stores = true;
      }
      bool ok = !stores;
      if(stores)   /* the one store may be a counter: ld.w [A] -> rx; add +inc, rx; st.w rx, [A] */
      {
         /* addresses: a base register not written in the loop + disp, or a constant built in the loop
          * (movhi/movea from r0) + disp */
         uint32 kc = 1;              /* registers holding a known constant (bit 0 = r0) */
         uint32 cv[32]; cv[0] = 0;
         int js = -1, nst = 0, jl = -1, ja = -1, rx = 0, inc = 0;
         bool bad = false;
         struct { int kind; uint32 v; } addr_ld = { 0, 0 }, addr_st = { 0, 0 };   /* kind 1 = const, 2 = reg + disp */
         for(int j = 0; j <= k; j++)
         {
            const JIns &x = ins[j];
            const int op = x.idx >> 1, r1 = x.hw & 31, r2 = (x.hw >> 5) & 31;
            if(x.kind == K_STORE || x.kind == K_LOAD)
            {
               int ak = 0; uint32 av = 0;
               const uint32 d = sign_16(x.hw2);
               if(kc & (1u << r1)) { ak = 1; av = cv[r1] + d; }
               else if(!(w & (1u << r1))) { ak = 2; av = ((uint32)r1 << 16) ^ (d & 0xFFFF); }
               if(x.kind == K_STORE) { js = j; nst++; addr_st.kind = ak; addr_st.v = av; if(op != 55) bad = true; rx = r2; }
               else if(op == 51 && js < 0) { jl = j; addr_ld.kind = ak; addr_ld.v = av; }
            }
            if(js < 0 && jl >= 0 && j > jl && (op == 17 || op == 41))
            {
               if(op == 17 && r2 == ((ins[jl].hw >> 5) & 31)) { ja = j; inc = sign_5(r1); }
               if(op == 41 && r1 == ((ins[jl].hw >> 5) & 31) && r2 == r1) { ja = j; inc = (int32)sign_16(x.hw2); }
            }
            /* constants after this instruction */
            if(x.idx >= 80 && op == 47 && (kc & (1u << r1))) { kc |= 1u << r2; cv[r2] = cv[r1] + ((uint32)x.hw2 << 16); }
            else if(x.idx >= 80 && op == 40 && (kc & (1u << r1))) { kc |= 1u << r2; cv[r2] = cv[r1] + sign_16(x.hw2); }
            else for(int q = 0; q < 2; q++) if(x.wr[q]) kc &= ~(1u << x.wr[q]);
            kc |= 1;
         }
         if(nst == 1 && !bad && rx && jl >= 0 && ja > jl && js > ja && ((ins[jl].hw >> 5) & 31) == rx && inc > 0 && inc < 0x10000 &&
            addr_ld.kind && addr_ld.kind == addr_st.kind && addr_ld.v == addr_st.v)
         {
            /* rx: used by nothing else, except that after the store it may be overwritten (then read freely):
             * then it ends each iteration with that other value, the same every time */
            bool other = false, rewritten = false;
            for(int j = 0; j <= k; j++)
            {
               if(j == js || j == ja || j == jl) continue;
               const bool rd = ins[j].rd[0] == rx || ins[j].rd[1] == rx, wr = ins[j].wr[0] == rx || ins[j].wr[1] == rx;
               if(j < js) { if(rd || wr) other = true; }
               else if(!rewritten) { if(rd) other = true; else if(wr) rewritten = true; }
            }
            if(!other)
            {
               ok = true; ctr_rx = rewritten ? 0 : rx; ctr_inc = inc;
               if(addr_st.kind == 1) { ctr_rb = 0; ctr_disp = (int32)addr_st.v; }
               else { ctr_rb = ins[js].hw & 31; ctr_disp = (int32)sign_16(ins[js].hw2); }
            }
         }
      }
      if(ok && !(rf & w) && !(frb & fwb))
      {
         idle_k = k;
         idle_c = 3;   /* the taken branch */
         for(int j = 0; j < k; j++)
         {
            int cyc = ins[j].pre + ins[j].post;
            if(j == 0 && ins[j].rt == 1) cyc += ((ins[j].idx >> 1) == 51) ? 4 : 2;   /* after the branch (lastop >= 0) */
            idle_c += cyc;
         }
      }
      break;
   }

   /* ---- emit ---- */
   uint32 *const blk = code_ptr;
   ep = code_ptr; eend = code_end; eover = false; nfix = 0;
   int ncold = 0;
   dirty = 0;
   uint8 wf = 0;

   if(live_in)
   {
      LW(T0, off_sreg_psw, R_CPU);
      if(live_in & F_ZS) { ANDI(T1, T0, 1); XORI(T1, T1, 1); ANDI(T2, T0, 2); SLLI(T2, T2, 30); OR(R_RES, T1, T2); }
      if(live_in & F_OV) { SRLI(R_OV, T0, 2); ANDI(R_OV, R_OV, 1); }
      if(live_in & F_CY) { SRLI(R_CY, T0, 3); ANDI(R_CY, R_CY, 1); }
   }
   for(int g = 1; g < 32; g++)
      if(map_of[g] && (rd_first & (1u << g)))
         LW(map_of[g], off_preg + g * 4, R_CPU);

   int pend = 0;
   bool ended = false;
   struct EvCold { int fix; uint32 *join; int pend; uint32 dirty; uint8 wf; int32 lastop; uint32 pc; };
   EvCold evc[MAX_INS];
   int nevc = 0;
   struct ZCold { int fix; int pend; uint32 dirty; uint8 wf; int32 lastop; uint32 pc; };
   ZCold zc[MAX_INS];
   int nzc = 0;
   for(int k = 0; k < n && !eover; k++)
   {
      const JIns &in = ins[k];
      const int r1 = in.hw & 31, r2 = (in.hw >> 5) & 31, op = in.idx >> 1;
      const uint8 need = in.fneed;
      const uint32 next_pc = in.pc + in.len;
      if(g_checked && k > 0)   /* the interpreter's loop test before each instruction */
      {
         EvCold &x = evc[nevc++];
         LW(T0, off_next, R_CPU);
         addk(T1, R_TS, pend);
         x.fix = fwd_branch(BGE, T1, T0);
         x.join = ep; x.pend = pend; x.dirty = dirty; x.wf = wf; x.lastop = ins[k - 1].lastop_val; x.pc = in.pc;
      }

      if(in.kind == K_ALU)
      {
         if(in.idx >= 64 && in.idx < 80)   /* NOP */
            ;
         else if(in.idx >= 80) switch(op)
         {
            case 40:   /* MOVEA */
            case 47:   /* MOVHI */
            {
               int s = get(r1, T0);
               uint32 imm = op == 40 ? sign_16(in.hw2) : ((uint32)in.hw2 << 16);
               if(op == 40 && (int32)imm >= -2048 && (int32)imm < 2048) ADDI(T2, s, (int32)imm);
               else { li(T1, imm); ADD(T2, s, T1); }
               commit(r2, T2);
               break;
            }
            case 41:   /* ADDI */
            {
               int s = get(r1, T0);
               li(T1, sign_16(in.hw2));
               ADD(T2, s, T1);
               if(need & F_CY) SLTU(R_CY, T2, s);
               if(need & F_OV) { XOR(T3, s, T1); XORI(T3, T3, -1); XOR(T4, s, T2); AND(T3, T3, T4); SRLI(R_OV, T3, 31); }
               if(need & F_ZS) MV(R_RES, T2);
               commit(r2, T2);
               break;
            }
            case 62:   /* FPP */
            {
               const int sub = (in.hw2 >> 10) & 63;
               if(sub == XB || sub == XH || sub == MPYHW)
               {
                  int x = get(r2, T0);
                  if(sub == XB) { li(T1, 0xFFFF0000); AND(T2, x, T1); ANDI(T3, x, 0xFF); SLLI(T3, T3, 8); OR(T2, T2, T3); SRLI(T3, x, 8); ANDI(T3, T3, 0xFF); OR(T2, T2, T3); }
                  else if(sub == XH) { SLLI(T1, x, 16); SRLI(T2, x, 16); OR(T2, T2, T1); }
                  else { int y = get(r1, T1); SLLI(T3, y, 15); SRAI(T3, T3, 15); MUL(T2, x, T3); }
                  commit(r2, T2);
                  break;
               }
               if(map_of[r1]) SW(map_of[r1], V810Jit::off_preg + r1 * 4, R_CPU);
               if(map_of[r2]) SW(map_of[r2], V810Jit::off_preg + r2 * 4, R_CPU);
               const bool fl = sub != REV;
               if(fl) pack_flags(wf);
               MV(A0, R_CPU); li(A1, (uint32)sub | ((uint32)r2 << 8) | ((uint32)r1 << 16));
               call((const void *)V810Jit::fpp);
               if(fl)
               {
                  ZCold &z = zc[nzc++];   /* exception: leave before it, the interpreter raises it */
                  z.fix = fwd_branch(BNE, A0, X0);
                  z.pend = pend; z.dirty = dirty; z.wf = wf; z.lastop = ins[k - 1].lastop_val; z.pc = in.pc;
                  LW(T0, V810Jit::off_sreg_psw, R_CPU);
                  ANDI(T1, T0, 1); XORI(T1, T1, 1); ANDI(T2, T0, 2); SLLI(T2, T2, 30); OR(R_RES, T1, T2);
                  SRLI(R_OV, T0, 2); ANDI(R_OV, R_OV, 1);
                  SRLI(R_CY, T0, 3); ANDI(R_CY, R_CY, 1);
               }
               if(map_of[r2]) LW(map_of[r2], V810Jit::off_preg + r2 * 4, R_CPU);
               break;
            }
            default:   /* ORI ANDI XORI: zero-extended immediate */
            {
               int s = get(r1, T0);
               const uint32 imm = in.hw2;
               const int f3 = op == 44 ? 6 : op == 45 ? 7 : 4;
               if(imm < 2048) itype(imm, T2, s, f3, 0x13);
               else { li(T1, imm); rtype(0, T2, s, T1, f3); }
               if(need & F_OV) MV(R_OV, X0);
               if(need & F_ZS) MV(R_RES, T2);
               commit(r2, T2);
               break;
            }
         }
         else switch(op)
         {
            case 0:  { int s = get(r1, T0); commit(r2, s); break; }                         /* MOV */
            case 16: { li(T2, sign_5(r1)); commit(r2, T2); break; }                         /* MOV_I */
            case 29:                                                                      /* STSR */
            {
               if(r1 == PSW) pack_flags(wf);   /* the flags so far into PSW first */
               LW(T2, V810Jit::off_sreg_psw + (r1 - PSW) * 4, R_CPU);
               commit(r2, T2);
               break;
            }
            case 1: case 17:                                                              /* ADD, ADD_I */
            {
               int a2 = get(r2, T0), b;
               if(op == 1) b = get(r1, T1); else { li(T1, sign_5(r1)); b = T1; }
               ADD(T2, a2, b);
               if(need & F_CY) SLTU(R_CY, T2, a2);
               if(need & F_OV) { XOR(T3, a2, b); XORI(T3, T3, -1); XOR(T4, a2, T2); AND(T3, T3, T4); SRLI(R_OV, T3, 31); }
               if(need & F_ZS) MV(R_RES, T2);
               commit(r2, T2);
               break;
            }
            case 2: case 3: case 19:                                                      /* SUB, CMP, CMP_I */
            {
               int a2 = get(r2, T0), b;
               if(op != 19) b = get(r1, T1); else { li(T1, sign_5(r1)); b = T1; }
               SUB(T2, a2, b);
               if(need & F_CY) SLTU(R_CY, a2, b);
               if(need & F_OV) { XOR(T3, a2, b); XOR(T4, a2, T2); AND(T3, T3, T4); SRLI(R_OV, T3, 31); }
               if(need & F_ZS) MV(R_RES, T2);
               if(op == 2) commit(r2, T2);
               break;
            }
            case 4: case 5: case 7:                                                       /* SHL SHR SAR by register */
            {
               int a2 = get(r2, T0), b = get(r1, T1);
               ANDI(T3, b, 31);
               if(op == 4) SLL(T2, a2, T3); else if(op == 5) SRL(T2, a2, T3); else SRA(T2, a2, T3);
               if(need & F_CY)
               {
                  ADDI(T4, T3, -1);
                  if(op == 4) { SLL(T4, a2, T4); SRLI(T4, T4, 31); }
                  else { SRL(T4, a2, T4); ANDI(T4, T4, 1); }
                  SLTU(T5, X0, T3);
                  AND(R_CY, T4, T5);
               }
               if(need & F_OV) MV(R_OV, X0);
               if(need & F_ZS) MV(R_RES, T2);
               commit(r2, T2);
               break;
            }
            case 20: case 21: case 23:                                                    /* SHL_I SHR_I SAR_I */
            {
               int a2 = get(r2, T0);
               const int sh = r1;
               if(op == 20) SLLI(T2, a2, sh); else if(op == 21) SRLI(T2, a2, sh); else SRAI(T2, a2, sh);
               if(need & F_CY)
               {
                  if(!sh) MV(R_CY, X0);
                  else if(op == 20) { SRLI(R_CY, a2, 32 - sh); ANDI(R_CY, R_CY, 1); }
                  else { SRLI(R_CY, a2, sh - 1); ANDI(R_CY, R_CY, 1); }
               }
               if(need & F_OV) MV(R_OV, X0);
               if(need & F_ZS) MV(R_RES, T2);
               commit(r2, T2);
               break;
            }
            case 12: case 13: case 14: case 15:                                           /* OR AND XOR NOT */
            {
               int b = get(r1, T1);
               if(op == 15) XORI(T2, b, -1);
               else { int a2 = get(r2, T0); rtype(0, T2, a2, b, op == 12 ? 6 : op == 13 ? 7 : 4); }
               if(need & F_OV) MV(R_OV, X0);
               if(need & F_ZS) MV(R_RES, T2);
               commit(r2, T2);
               break;
            }
            case 8: case 10:                                                              /* MUL MULU */
            {
               int a1 = get(r1, T0), a2 = get(r2, T1);
               MUL(T2, a1, a2);
               if(op == 8) MULH(T3, a1, a2); else MULHU(T3, a1, a2);
               if(need & F_OV)
               {
                  if(op == 8) { SRAI(T4, T2, 31); XOR(T4, T4, T3); SLTU(R_OV, X0, T4); }
                  else SLTU(R_OV, X0, T3);
               }
               if(need & F_ZS) MV(R_RES, T2);
               commit(30, T3);
               commit(r2, T2);
               break;
            }
            case 9: case 11:                                                              /* DIV DIVU */
            {
               int a1 = get(r1, T0), a2 = get(r2, T1);
               ZCold &z = zc[nzc++];
               z.fix = fwd_branch(BEQ, a1, X0);
               z.pend = pend; z.dirty = dirty; z.wf = wf; z.lastop = ins[k - 1].lastop_val; z.pc = in.pc;
               rtype(0x01, T2, a2, a1, op == 9 ? 4 : 5);
               rtype(0x01, T3, a2, a1, op == 9 ? 6 : 7);
               if(need & F_OV)
               {
                  if(op == 9) { ADDI(T4, a1, 1); li(T5, 0x80000000); XOR(T5, T5, a2); OR(T4, T4, T5); SLTIU(R_OV, T4, 1); }
                  else MV(R_OV, X0);
               }
               if(need & F_ZS) MV(R_RES, T2);
               commit(30, T3);
               commit(r2, T2);
               break;
            }
            case 18:                                                                      /* SETF */
            {
               const int cnd = in.hw & 15;
               int r = cond_reg(cnd & 7, T2);
               if(cnd & 8) { XORI(T2, r, 1); r = T2; }
               commit(r2, r);
               break;
            }
         }
         wf |= in.fwrite;
         pend += in.pre;
      }
      else if(in.kind == K_LOAD || in.kind == K_STORE)
      {
         const bool load = in.kind == K_LOAD;
         const int sz = (op == 48 || op == 52 || op == 56 || op == 60) ? 1 : (op == 49 || op == 53 || op == 57 || op == 61) ? 2 : 4;
         const bool io = op >= 56;
         const int base_g = r1, data_g = r2;
         int val = X0;
         int b = get(base_g, T0);
         if(!load) { val = get(data_g, T1); }
         const int32 disp = (int32)sign_16(in.hw2);
         addk(A1, b, disp);
         if(sz == 2) ANDI(A1, A1, -2); else if(sz == 4) ANDI(A1, A1, -4);
         Cold &cd = colds[ncold++];
         cd.ins_i = k; cd.nfx = 0;
         if(load)
         {
            SRLI(T3, A1, 22); ANDI(T3, T3, 0x1C); ADD(T3, T3, R_TAB);
            LW(T4, 0, T3);
            cd.fix[cd.nfx++] = fwd_branch(BEQ, T4, X0);
            LW(T5, 32, T3); AND(T5, A1, T5); ADD(T5, T5, T4);
            if(sz == 1) { if(io) LBU(T2, 0, T5); else LB(T2, 0, T5); }
            else if(sz == 2) { if(io) LHU(T2, 0, T5); else LH(T2, 0, T5); }
            else LW(T2, 0, T5);
            cd.dest_g = data_g;
            cd.fn = sz == 1 ? (io ? (const void *)in_b : (const void *)ld_b) : sz == 2 ? (io ? (const void *)in_h : (const void *)ld_h)
                            : (io ? (const void *)in_w : (const void *)ld_w);
         }
         else
         {
            SRLI(T3, A1, 24); ANDI(T3, T3, 7); ADDI(T3, T3, -5);
            cd.fix[cd.nfx++] = fwd_branch(BNE, T3, X0);
            SLLI(T4, A1, 16); SRLI(T4, T4, 16);
            SRLI(T5, T4, 8); ADD(T5, T5, R_TAB); LBU(T5, 72, T5);
            cd.fix[cd.nfx++] = fwd_branch(BNE, T5, X0);
            LW(T5, 64, R_TAB); ADD(T4, T4, T5);
            if(sz == 1) SB(val, 0, T4); else if(sz == 2) SH(val, 0, T4); else SW(val, 0, T4);
            cd.val_reg = val; cd.dest_g = 0;
            cd.fn = sz == 1 ? (io ? (const void *)out_b : (const void *)st_b) : sz == 2 ? (io ? (const void *)out_h : (const void *)st_h)
                            : (io ? (const void *)out_w : (const void *)st_w);
         }
         if(in.rt) emit_runtime_pairing(in);
         if(load) commit(data_g, T2);
         cd.join = ep;
         cd.pend_pre = pend + in.pre;
         pend += in.pre + in.post;
         wf |= in.fwrite;
         cd.pend_after = pend;
         cd.check = k < n - 1;
         cd.rem = cd.check ? start_max[n - 1] - start_max[k + 1] : 0;
         cd.dirty_after = dirty;
         cd.w_after = wf;
      }
      else if(in.brk == 2)   /* BR / JR / JAL followed into the block */
      {
         if(op == 43) { li(T2, in.pc + 4); commit(31, T2); }
         pend += 3;
      }
      else if(in.brk == 1)   /* conditional branch inside the block: taken = exit */
      {
         const int cnd = in.idx & 15;
         int r = cond_reg(cnd & 7, T2);
         int f = fwd_branch((cnd & 8) ? BNE : BEQ, r, X0);   /* not taken: go on */
         if(k == idle_k) emit_idle(pend, idle_c, bound, ctr_rb, ctr_rx, ctr_inc, ctr_disp);
         emit_exit(dirty, wf, in.lastop_val, pend + 3, 0, in.target);
         land(f);
         pend += 1;
      }
      else   /* K_END */
      {
         ended = true;
         if(op == 28)   /* LDSR: flags to PSW, SetSREG, leave (PSW is then the flags' home) */
         {
            pack_flags(wf);
            addk(T0, R_TS, pend + in.pre);
            SW(T0, off_ts, R_CPU);
            int v = get(r2, T1);
            MV(A2, v); MV(A0, R_CPU); li(A1, r1);
            call((const void *)ldsr);
            LW(R_TS, off_ts, R_CPU);
            emit_exit(dirty, 0, in.lastop_val, 0, 0, next_pc);
         }
         else if(op == 6)   /* JMP [reg] */
         {
            int s = get(r1, T0);
            emit_exit(dirty, wf, in.lastop_val, pend + 3, s, 0);   /* s == x0: static PC 0 */
         }
         else if(op == 42 || op == 43)   /* JR / JAL */
         {
            const uint32 disp = ((uint32)(in.hw & 0x3FF) << 16) | in.hw2;
            const uint32 target = in.pc + (sign_26(disp) & 0xFFFFFFFE);
            if(op == 43) { li(T2, in.pc + 4); commit(31, T2); }
            if(k == idle_k) emit_idle(pend, idle_c, bound, ctr_rb, ctr_rx, ctr_inc, ctr_disp);
            emit_exit(dirty, wf, in.lastop_val, pend + 3, 0, target);
         }
         else   /* Bcond */
         {
            const int cnd = in.idx & 15;
            const uint32 target = in.pc + (sign_9(in.hw & 0x1FE) & 0xFFFFFFFE);
            if(cnd == 5)
            {
               if(k == idle_k) emit_idle(pend, idle_c, bound, ctr_rb, ctr_rx, ctr_inc, ctr_disp);
               emit_exit(dirty, wf, in.lastop_val, pend + 3, 0, target);
            }
            else
            {
               int r = cond_reg(cnd & 7, T2);
               int f = fwd_branch((cnd & 8) ? BEQ : BNE, r, X0);
               emit_exit(dirty, wf, in.lastop_val, pend + 1, 0, next_pc);
               land(f);
               if(k == idle_k) emit_idle(pend, idle_c, bound, ctr_rb, ctr_rx, ctr_inc, ctr_disp);
               emit_exit(dirty, wf, in.lastop_val, pend + 3, 0, target);
            }
         }
      }
   }
   if(!ended && !eover)
      emit_exit(dirty, wf, ins[n - 1].lastop_val, pend, 0, ins[n - 1].brk == 2 ? ins[n - 1].target : ins[n - 1].pc + ins[n - 1].len);

   /* slow paths: handler call, then leave if an interrupt or event may come before the next instruction */
   for(int q = 0; q < ncold && !eover; q++)
   {
      const Cold &cd = colds[q];
      const JIns &in = ins[cd.ins_i];
      for(int f = 0; f < cd.nfx; f++)
         land(cd.fix[f]);
      addk(T0, R_TS, cd.pend_pre);
      SW(T0, off_ts, R_CPU);
      MV(A0, R_CPU);
      if(in.kind == K_STORE) MV(A2, cd.val_reg);
      if(g_checked) li(A3, 0xC0000000);   /* events: the next instruction's check */
      else addk(A3, X0, cd.pend_after + (in.rt ? in.cyc_max - in.pre : 0) + cd.rem - cd.pend_pre);
      call(cd.fn);
      if(in.kind == K_LOAD) MV(T2, A0);
      LW(R_TS, off_ts, R_CPU);
      addk(R_TS, R_TS, -cd.pend_pre);
      if(in.rt) emit_runtime_pairing(in);
      if(in.kind == K_LOAD) commit(cd.dest_g, T2);
      if(!cd.check)
         jump_to(cd.join);
      else
      {
         int f1 = fwd_branch(BNE, A1, X0);
         jump_to(cd.join);
         land(f1);
         ADDI(T0, X0, 1); SW(T0, 328, R_TAB);   /* left mid-block: that PC is not a block start */
         emit_exit(cd.dirty_after, cd.w_after, in.lastop_val, cd.pend_after, 0, in.pc + in.len);
      }
   }

   for(int q = 0; q < nzc && !eover; q++)   /* zero divisor: leave before the DIV, the interpreter raises it */
   {
      const ZCold &z = zc[q];
      land(z.fix);
      ADDI(T0, X0, 1); SW(T0, 328, R_TAB);
      emit_exit(z.dirty, z.wf, z.lastop, z.pend, 0, z.pc);
   }

   for(int q = 0; q < nevc && !eover; q++)   /* checked copy: event handler, then on or leave */
   {
      const EvCold &x = evc[q];
      land(x.fix);
      addk(T0, R_TS, x.pend);
      SW(T0, off_ts, R_CPU);
      MV(A0, R_CPU);
      call((const void *)ev);
      int f1 = fwd_branch(BNE, A0, X0);
      jump_to(x.join);
      land(f1);
      ADDI(T0, X0, 1); SW(T0, 328, R_TAB);   /* left mid-block */
      emit_exit(x.dirty, x.wf, x.lastop, x.pend, 0, x.pc);
   }

   if(eover)
   {
      /* too long for a forward branch or out of space: try a shorter block */
      if(max_n > 1 && (uint8 *)code_end - (uint8 *)code_ptr >= 16384) { max_n /= 2; goto retry; }
      return e;
   }

   const size_t bytes = (uint8 *)ep - (uint8 *)blk;
   papp_code_sync(blk, bytes);
   code_ptr = ep;
   if(g_checked) { e->code2 = blk; st_bytes2 += bytes; }
   else { e->code = blk; e->bound = bound; }
   st_blocks++;
   st_bytes += bytes;
   for(int k = 0; k < n; k++)   /* work RAM code: a write to its pages drops the cache */
      if(((ins[k].pc >> 24) & 7) == 5)
      {
         v810_jit_tab.codepage[(ins[k].pc & 0xFFFF) >> 8] = 1;
         v810_jit_tab.codepage[((ins[k].pc + ins[k].len - 1) & 0xFFFF) >> 8] = 1;
      }
   return e;
}

V810JitEntry *v810_jit_compile(V810 *cpu, uint32 pc, bool boundary)
{
   return V810Jit::compile(cpu, pc, boundary);
}

void v810_jit_wram_written(void)
{
   for(uint32 i = 0; i < V810_JIT_HSIZE; i++)
      v810_jit_hash[i].pc = 1;
   hash_used = 0;
   code_ptr = code_blocks;
   memset(v810_jit_tab.codepage, 0, sizeof(v810_jit_tab.codepage));
   v810_jit_tab.flushed = 1;
   st_flush_wram++;
}

void v810_jit_stats(char *buf, int len)
{
   snprintf(buf, len, "jit: %u blocks %u KB, flush %u/%u; per frame: %u runs, %u no block, %u near event, %u idle cyc",
            (unsigned)st_blocks, (unsigned)(st_bytes >> 10), (unsigned)st_flush_full, (unsigned)st_flush_wram,
            (unsigned)(v810_jit_runs / 500), (unsigned)(v810_jit_noblk / 500), (unsigned)(v810_jit_nobound / 500), (unsigned)(st_idle / 500));
   st_idle = 0;
   v810_jit_runs = v810_jit_noblk = v810_jit_nobound = 0;
   for(int t = 0; t < 6; t++)   /* most interpreted opcodes (no block) */
   {
      int best = 0;
      for(int o = 1; o < 128; o++) if(v810_jit_ophist[o] > v810_jit_ophist[best]) best = o;
      if(!v810_jit_ophist[best]) break;
      int l = strlen(buf);
      snprintf(buf + l, len - l, "%s%d:%u", t ? " " : "; op ", best, (unsigned)(v810_jit_ophist[best] / 500));
      v810_jit_ophist[best] = 0;
   }
   memset(v810_jit_ophist, 0, sizeof(v810_jit_ophist));
}

void v810_jit_hot(char *buf, int len)   /* the most entered blocks (through the dispatcher) since the last call */
{
   uint32 n2 = 0;
   for(uint32 i = 0; i < V810_JIT_HSIZE; i++) if(v810_jit_hash[i].pc != 1 && v810_jit_hash[i].code2) n2++;
   snprintf(buf, len, "hot: %u checked copies, %u KB", (unsigned)n2, (unsigned)(st_bytes2 >> 10));
}

void *v810_jit_compile_checked(V810 *cpu, V810JitEntry *e)
{
   static uint8 miss[4096];   /* a checked copy only for blocks that often meet an event */
   uint8 &m = miss[(e->pc >> 1) & 4095];
   if(m < 7) { m++; return NULL; }
   m = 0;
   g_checked = true; g_entry = e;
   V810Jit::compile(cpu, e->pc, true);
   g_checked = false;
   return e->code2;
}

bool v810_jit_init(V810 *cpu, uint8 *wram, uint8 *gpram, uint32 gpram_mask, uint8 *gprom, uint32 gprom_mask)
{
   (void)cpu;
   V810Jit::offsets();
   if(V810Jit::off_lastop > 2000 || V810Jit::off_next > 2000 || V810Jit::off_ipend > 2000 || V810Jit::off_ts > 2000 ||
      offsetof(V810JitTables, wram) != 64 || offsetof(V810JitTables, flushed) != 68 || offsetof(V810JitTables, codepage) != 72 || offsetof(V810JitTables, midexit) != 328 || sizeof(V810JitEntry) != 16)
   {
      printf("jit: layout check failed, interpreter only\n");
      return false;
   }
   if(!code_base)
   {
      code_base = (uint32 *)papp_code_alloc(CODE_SIZE);
      if(!code_base) { printf("jit: no code memory, interpreter only\n"); return false; }
      v810_jit_hash = (V810JitEntry *)malloc(sizeof(V810JitEntry) * V810_JIT_HSIZE);
      if(!v810_jit_hash) { papp_code_free(code_base); code_base = NULL; return false; }
   }
   code_end = code_base + CODE_SIZE / 4;

   /* entry: save ra, s0..s11; s0 = cpu, s5 = tables, s1 = timestamp; jump to the block (a1) */
   ep = code_base; eend = code_end; eover = false; nfix = 0;
   int dfix[7];
   ADDI(SP, SP, -64);
   SW(RA, 60, SP);
   static const int sv[12] = { S0, S1, S2, S3, S4, S5, S6, S7, S8, S9, S10, S11 };
   for(int k = 0; k < 12; k++) SW(sv[k], 56 - 4 * k, SP);
   MV(R_CPU, A0);
   MV(R_TAB, A2);
   LW(R_TS, V810Jit::off_ts, R_CPU);
   JALR(X0, A1, 0);
   /* exits: flags back to PSW, lastop (a1), timestamp; return a0 = next PC */
   for(int w = 0; w < 8; w++)
   {
      exit_stub[w] = ep;
      pack_flags(w);
      if(w < 7) dfix[w] = fwd_jump();
   }
   /* dispatcher: the next block runs straight away when the C hook would run it (no interrupt pending,
    * cache not dropped, its first slot in the hash table, every instruction before the next event, Z and S
    * not both set); otherwise back to C */
   for(int w = 0; w < 7; w++) land(dfix[w]);
   SW(A1, V810Jit::off_lastop, R_CPU);
   int o[7];
#ifdef VB_JIT_VERIFY
   int ov = fwd_jump();   /* verify build: every block back to C */
#endif
   LW(T0, V810Jit::off_ipend, R_CPU); o[0] = fwd_branch(BNE, T0, X0);
   LW(T0, 68, R_TAB);                 o[1] = fwd_branch(BNE, T0, X0);
   li(T1, (uint32)(uintptr_t)v810_jit_hash);
   SLLI(T2, A0, 31 - V810_JIT_HBITS); SRLI(T2, T2, 32 - V810_JIT_HBITS - 4);   /* ((pc >> 1) & mask) * 16 */
   ADD(T1, T1, T2);
   LW(T2, 0, T1);                     o[2] = fwd_branch(BNE, T2, A0);
   LW(T3, 8, T1);                     o[3] = fwd_branch(BEQ, T3, X0);
   LW(T4, V810Jit::off_sreg_psw, R_CPU); ANDI(T4, T4, 3); ADDI(T5, X0, 3); o[5] = fwd_branch(BEQ, T4, T5);
   SW(X0, 328, R_TAB);
#ifdef VB_PROF
   SW(A0, 332, R_TAB);
#endif
   LW(T2, 4, T1); ADD(T2, R_TS, T2); LW(T4, V810Jit::off_next, R_CPU);
   { int nb = fwd_branch(BGE, T2, T4); JALR(X0, T3, 0); land(nb); }
   o[6] = fwd_branch(BGE, R_TS, T4);                  /* the event is due now: C runs it */
   LW(T3, 12, T1); o[4] = fwd_branch(BEQ, T3, X0);   /* the next event may come inside: its checked copy */
   JALR(X0, T3, 0);
   for(int k = 0; k < 7; k++) land(o[k]);
#ifdef VB_JIT_VERIFY
   land(ov);
#endif
   SW(R_TS, V810Jit::off_ts, R_CPU);
   LW(RA, 60, SP);
   for(int k = 0; k < 12; k++) LW(sv[k], 56 - 4 * k, SP);
   ADDI(SP, SP, 64);
   JALR(X0, RA, 0);
   if(eover) { printf("jit: stub emit failed\n"); return false; }
   code_blocks = ep;
   papp_code_sync(code_base, (uint8 *)ep - (uint8 *)code_base);

   memset(&v810_jit_tab, 0, sizeof(v810_jit_tab));
   v810_jit_tab.rbase[5] = wram;  v810_jit_tab.rmask[5] = 0xFFFF;
   v810_jit_tab.rbase[6] = gpram; v810_jit_tab.rmask[6] = gpram_mask;
   v810_jit_tab.rbase[7] = gprom; v810_jit_tab.rmask[7] = gprom_mask;
   v810_jit_tab.wram = wram;
   v810_jit_wram_written();
   st_flush_wram = 0;
   v810_jit_tab.flushed = 0;
   v810_jit_enter = (v810_jit_enter_t)(void *)code_base;
   printf("jit: on, %u KB code memory\n", (unsigned)(CODE_SIZE >> 10));
   return true;
}

#endif
