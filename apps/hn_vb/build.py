"""Virtual Boy app (Beetle VB core): python apps/hn_vb/build.py -> build/apps/hn_vb/hn_vb.papp
-O2 on the core, -Os on the front end.
Hot code (V810 CPU, bus handlers in vb_p4.cpp, VIP renderer) and the 64 KB work RAM go to FAST (internal SRAM);
VB_NO_FAST=1 in the environment keeps them in PSRAM (A/B measurement).
VB_SCAN_THREAD=0 / 2: frame scan-out at the frame end (Mednafen) / row by row on the main core; default 1 = on core 1, one frame later.
VB_SCAN_PPA=1 (with the thread): convert into a cached buffer and let the PPA copy it into the surface (board: same speed, opt-in).
VB_JIT=0: no V810 recompiler (interpreter only).
VB_JIT_CHECK=1: fixed input script + a "jitchk" state hash every 50 frames, to compare a VB_JIT=0 build with the default.
VB_PROF=1: profiling build, a "vbprof:" line every 250 frames (CPU / VIP / events / VSU ms, VIP reads, V810 instructions per frame)."""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(ROOT, "papp-sdk", "tools"))
import papp_build  # noqa: E402

CORE = os.path.join(ROOT, "shared", "cores", "beetle_vb")
MED = os.path.join(CORE, "mednafen")
PLATFORM = os.path.join(ROOT, "shared", "platform")
core = [os.path.join(CORE, "vb_p4.cpp"), os.path.join(MED, "hw_cpu", "v810", "v810_cpu.cpp"),
        os.path.join(MED, "hw_cpu", "v810", "v810_jit.cpp")]
core_c = [os.path.join(MED, "vb", f) for f in ("vip.c", "vsu.c", "input.c", "timer.c")] + \
         [os.path.join(MED, "hw_cpu", "v810", "fpu-new", "softfloat.c"), os.path.join(MED, "sound", "Blip_Buffer.c"),
          os.path.join(MED, "state.c"), os.path.join(MED, "settings.c"), os.path.join(CORE, "compat_strl.c")]
NO_FAST = bool(os.environ.get("VB_NO_FAST"))
FAST = [] if NO_FAST else [os.path.join(CORE, "vb_p4.cpp"), os.path.join(MED, "hw_cpu", "v810", "v810_cpu.cpp"),
                           os.path.join(MED, "vb", "vip.c")]
CXX = ["-O2", "-include", "retro_inline.h", "-fno-exceptions", "-fno-rtti", "-fno-threadsafe-statics", "-w"]
papp_build.build("hn_vb", [os.path.join(HERE, "main.c"), os.path.join(ROOT, "shared", "frontend", "emu_shell.c"),
                           os.path.join(PLATFORM, "cxx_papp.c")] + core + core_c,
                 includes=[CORE, MED, os.path.join(MED, "include"), os.path.join(CORE, "include"), PLATFORM,
                           os.path.join(ROOT, "shared", "frontend"), os.path.join(ROOT, "components", "lx_gfx")],
                 libc=True, out_dir=os.path.join(ROOT, "build", "apps", "hn_vb"), icon_dir=HERE,
                 extra_cflags=["-DP4_PLATFORM", "-DWANT_16BPP", "-DFRONTEND_SUPPORTS_RGB565", "-D__LIBRETRO__",
                              "-DMEDNAFEN_VERSION_NUMERIC=931", "-D__STDC_LIMIT_MACROS"] + (["-DVB_NO_FAST"] if NO_FAST else []) + (["-DVB_PROF"] if os.environ.get("VB_PROF") else []) + ([f"-DVB_SCAN_THREAD={os.environ['VB_SCAN_THREAD']}"] if os.environ.get("VB_SCAN_THREAD") else []) + (["-DVB_SCAN_PPA"] if os.environ.get("VB_SCAN_PPA") == "1" else []) + ([] if os.environ.get("VB_JIT") == "0" else ["-DVB_JIT"]) + (["-DVB_JIT_CHECK"] if os.environ.get("VB_JIT_CHECK") == "1" else []) + (["-DVB_JIT_VERIFY"] if os.environ.get("VB_JIT_VERIFY") == "1" else []) + ([f"-DVB_JIT_CHECK_FROM={os.environ['VB_JIT_CHECK_FROM']}"] if os.environ.get("VB_JIT_CHECK_FROM") else []),
                 fast_sources=FAST,
                 app_cflags=["-Wno-unused-variable", "-Wno-unused-function", "-Wno-unused-but-set-variable"],
                 per_file_cflags={**{s: CXX for s in core}, **{s: ["-O2", "-w", "-include", "retro_inline.h"] for s in core_c},
                                  os.path.join(HERE, "main.c"): ["-Os"]},
                 extra_libs=["-lstdc++", "-lsupc++"])
