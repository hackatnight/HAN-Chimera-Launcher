/* V810 -> RV32IM recompiler (P4 board builds with VB_JIT; the simulator and other hosts keep the interpreter).
 * Blocks of V810 code become RISC-V code; V810::Run_Jit runs a block instead of interpreting when the result
 * is exactly the interpreter's (see RB_CPUHOOK in v810_cpu.cpp). */
#ifndef V810_JIT_H_
#define V810_JIT_H_

#if defined(VB_JIT) && defined(__riscv)
#define V810_JIT_ACTIVE 1

#include "../../mednafen-types.h"

class V810;

struct V810JitEntry
{
   uint32 pc;     /* 1 = empty slot */
   int32 bound;   /* cycles from the block start to the start of its last instruction (worst case) */
   void *code;    /* NULL = interpret this PC */
   void *code2;   /* checked copy (NULL = none yet): runs when the next event may come inside the block; it
                     checks the time before each instruction and runs the event handler there */
};

/* Read by the generated code through one register (offsets are fixed: v810_jit.cpp checks them). */
struct V810JitTables
{
   uint8 *rbase[8];      /*  0: memory read fast path per region ((A >> 24) & 7): host base, NULL = handler */
   uint32 rmask[8];      /* 32: offset mask of the region */
   uint8 *wram;          /* 64: work RAM (region 5), the only region written without the handler */
   uint32 flushed;       /* 68: the code cache was dropped during this block: it leaves at the next check */
   uint8 codepage[256];  /* 72: work RAM 256-byte pages that hold compiled code (a write there drops the cache) */
   uint32 midexit;       /* 328: the last block left in its middle (its PC is no block start candidate) */
   uint32 curblk;        /* 332: VB_PROF builds: the block running */
};

#define V810_JIT_HBITS 14
#define V810_JIT_HSIZE (1u << V810_JIT_HBITS)

typedef uint32 (*v810_jit_enter_t)(V810 *cpu, void *code, V810JitTables *tab);

extern V810JitEntry *v810_jit_hash;
extern V810JitTables v810_jit_tab;
extern v810_jit_enter_t v810_jit_enter;   /* NULL = no recompiler (no code memory): Run_Fast */
extern uint32 v810_jit_runs, v810_jit_noblk, v810_jit_nobound, v810_jit_ophist[128];   /* statistics */

V810JitEntry *v810_jit_compile(V810 *cpu, uint32 pc, bool boundary);
void *v810_jit_compile_checked(V810 *cpu, V810JitEntry *e);
extern int32 MDFN_FASTCALL (*v810_jit_evh)(const v810_timestamp_t timestamp);   /* Run_Jit's event handler */
extern uint32 v810_jit_last;   /* PC of the last interpreted instruction (straight-line successors are no block starts) */
bool v810_jit_init(V810 *cpu, uint8 *wram, uint8 *gpram, uint32 gpram_mask, uint8 *gprom, uint32 gprom_mask);
void v810_jit_wram_written(void);
void v810_jit_stats(char *buf, int len);
void v810_jit_hot(char *buf, int len);

static inline V810JitEntry *v810_jit_find(uint32 pc)
{
   uint32 i = (pc >> 1) & (V810_JIT_HSIZE - 1);
   for(;;)
   {
      V810JitEntry *e = &v810_jit_hash[i];
      if(e->pc == pc)
         return e;
      if(e->pc == 1)
         return 0;
      i = (i + 1) & (V810_JIT_HSIZE - 1);
   }
}

#endif
#endif
