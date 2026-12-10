/* HN: per-frame profile counters for hn_nds (DS step 2: board budget). Read and cleared by apps/hn_nds/main.cpp.
   Instruction counts are summed in a local per Execute() call; idle = cycles skipped while the CPU is halted. */
#pragma once
#include <stdint.h>
struct HnProf {
    uint32_t i9, i7;            /* instructions executed (interpreter) */
    uint64_t idle9, idle7;      /* halted cycles (ARM9 at 2x the bus clock, ARM7 at the bus clock) */
    uint64_t skip9, skip7;      /* cycles skipped in idle loops (ARM.h HnIdleCheck) */
    int64_t  us2d;              /* main thread: 2D compose (GPU_Soft DrawScanline + DrawSprites, minus the 3D wait; c41+) */
    int64_t  us3d;              /* 3D rasterizer (render thread or inline) */
    int64_t  us3dwait;          /* main thread waiting for 3D scanlines */
    int64_t  us2db;             /* engine B 2D on the core-1 worker (GPU_Soft HnWorker) */
    int64_t  us2bwait;          /* main thread waiting for that worker (part of us2d) */
    uint32_t slong; uint64_t cyclong;  /* long scheduler slices (NDS::NextTarget) and the system cycles they cover */
    uint64_t copyit;            /* copy-loop iterations done by the ARM9 fast path (ARM.cpp HnCopyFast) */
    uint64_t copylong;          /* of those, iterations past the 64-cycle slice (long copy runs) */
    uint64_t gxit;              /* of those, geometry-command feed iterations (kind 3) */
    uint32_t f2dw;              /* frames with engine B on the worker (adaptive) */
    uint32_t polys, frames3d;   /* polygons rendered, frames with 3D work */
    int64_t  us9, us7;          /* time in ARM9 / ARM7 Execute() */
    int64_t  usgeo, usspu;      /* 3D geometry engine (GPU3D::Run), SPU mixing */
};
extern HnProf hn_prof;
extern bool hn_idle_skip;     /* HN idle-loop skip on (default) */
extern bool hn_2d_thread;     /* HN engine B 2D on a core-1 worker (default) */
extern bool hn_copy_fast;     /* HN copy-idiom fast path (default) */
extern bool hn_long_slice;    /* HN long slices while both CPUs idle (default) */
extern bool hn_copy_long;     /* copy fast path may run past the slice up to the next event (default; nds_copyfast.txt "1" = off) */
extern bool hn_copy_gx;       /* geometry-command feed loops (kind 3) in the copy fast path (default; nds_copyfast.txt "2" = off) */
extern bool hn_2d_adaptive;   /* worker only while it saves time (default; nds_2dthread.txt "2" = always) */
extern "C" int64_t hn_prof_us(void);
/* Adds the scope's duration to a counter. A microsecond clock read at both ends is unbiased on average
   (difference of two floors), so short scopes summed over a frame still come out right.
   These scopes run thousands of times a frame (ARM9/ARM7 slices, SPU mixes): build with HN_PROF_TIME=1 in the
   environment (apps/hn_nds/build.py -> -DHN_PROF_TIME) to turn them on; else they are empty and the ms read 0. */
#ifdef HN_PROF_TIME
struct HnProfScope {
    int64_t &acc; int64_t t0;
    explicit HnProfScope(int64_t &a) : acc(a), t0(hn_prof_us()) {}
    ~HnProfScope() { acc += hn_prof_us() - t0; }
};
#else
struct HnProfScope { explicit HnProfScope(int64_t &) {} };
#endif
