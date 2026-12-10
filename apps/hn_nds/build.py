"""Nintendo DS app (melonDS core, interpreter): python apps/hn_nds/build.py -> build/apps/hn_nds/hn_nds.papp
DS mode only: no DSi DSP (Teakra), no JIT, no OpenGL."""
import glob
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(ROOT, "papp-sdk", "tools"))
import papp_build  # noqa: E402

CORE = os.path.join(ROOT, "shared", "cores", "melonds")
PLATFORM = os.path.join(ROOT, "shared", "platform")
SKIP = {"Platform.cpp"}
core = sorted(f for f in glob.glob(os.path.join(CORE, "*.cpp")) if os.path.basename(f) not in SKIP)
core += sorted(glob.glob(os.path.join(CORE, "NDSCart", "*.cpp")))
core += sorted(glob.glob(os.path.join(CORE, "DSP_HLE", "*.cpp")))
core += [os.path.join(CORE, "fatfs", f) for f in ("ff.c", "ffsystem.c", "ffunicode.c")]
core += [os.path.join(CORE, "blip-buf", "blip_buf.c"), os.path.join(CORE, "sha1", "sha1.c"),
         os.path.join(CORE, "tiny-AES-c", "aes.c"), os.path.join(CORE, "xxhash", "xxhash.c")]
core = [f for f in core if os.path.isfile(f)]
cxx = ["-std=gnu++17", "-O2", "-fno-exceptions", "-fno-threadsafe-statics"]   # melonDS uses dynamic_cast
fe = [os.path.join(HERE, "main.cpp"), os.path.join(HERE, "platform.cpp")]
# Hot code in FAST (internal SRAM, ~124 KB of the 192 KB region): ARM interpreter + CP15 (ARM9 memory fast path) + the
# software 2D renderer. NDS_NO_FAST=1 in the environment keeps it in PSRAM (A/B measurement).
FAST = [] if os.environ.get("NDS_NO_FAST") else [os.path.join(CORE, f + ".cpp") for f in (
    "ARM", "ARMInterpreter", "ARMInterpreter_ALU", "ARMInterpreter_Branch", "ARMInterpreter_LoadStore", "CP15", "GPU2D_Soft")]
papp_build.build("hn_nds", fe + [os.path.join(ROOT, "shared", "frontend", "emu_shell.c"),
                                 os.path.join(PLATFORM, "cxx_papp.c")] + core,
                 includes=[CORE, os.path.join(CORE, "teakra", "include"), PLATFORM,
                           os.path.join(ROOT, "shared", "frontend"), os.path.join(ROOT, "components", "lx_gfx")],
                 libc=True, out_dir=os.path.join(ROOT, "build", "apps", "hn_nds"), icon_dir=HERE,
                 extra_cflags=["-DP4_PLATFORM", "-DHN_ROM_STREAM", "-DHN_DS_ONLY", "-DHN_NO_TEAKRA"]
                 + (["-DHN_PROF_TIME"] if os.environ.get("HN_PROF_TIME") else []),   # ARM/geo/SPU ms in the log
                 app_cflags=["-Wno-unused-variable", "-Wno-unused-function", "-Wno-unused-but-set-variable"],
                 per_file_cflags={s: (cxx if s.endswith(".cpp") else ["-O2"]) for s in fe + core}, fast_sources=FAST,
                 extra_libs=["-lstdc++", "-lsupc++"])
