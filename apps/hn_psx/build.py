"""PS1 app (PCSX-ReARMed in shared/cores/pcsx_rearmed): python apps/hn_psx/build.py -> build/apps/hn_psx/hn_psx.papp
Step 1 (correctness): psxinterpreter + gpu_unai (gpulib) + dfsound + libchdr (miniz/lzma/zstd), libretro frontend
in the core, our frontend = main.c on shared/frontend (emu_shell). No dynarec (DRC_DISABLE), no threads, no mmap."""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(ROOT, "papp-sdk", "tools"))
import papp_build  # noqa: E402

CORE = os.path.join(ROOT, "shared", "cores", "pcsx_rearmed")
CHD = "deps/libchdr/"
LZMA = CHD + "deps/lzma-26.02/"
ZSTD = CHD + "deps/zstd-1.5.7/"
MINIZ = CHD + "deps/miniz-3.1.2/"
core = ["libpcsxcore/" + f for f in (
    "cdriso.c", "cdrom.c", "cdrom-async.c", "cheat.c", "database.c", "decode_xa.c", "mdec.c", "misc.c", "plugins.c",
    "ppf.c", "psxbios.c", "psxcommon.c", "psxcounters.c", "psxdma.c", "psxhw.c", "psxinterpreter.c", "psxmem.c",
    "psxevents.c", "r3000a.c", "sio.c", "spu.c", "gpu.c", "pad.c", "gte.c", "gte_nf.c", "gte_divider.c",
    "new_dynarec/emu_if.c")]
core += ["plugins/dfsound/" + f for f in ("dma.c", "freeze.c", "registers.c", "spu.c", "out.c", "nullsnd.c")]
core += ["plugins/gpulib/gpu.c", "plugins/gpulib/gpu_async.c", "plugins/gpulib/vout_pl.c", "plugins/gpulib/prim.c", "plugins/gpu_unai/gpulib_if.cpp"]
core += [CHD + "src/libchdr_" + f + ".c" for f in (
    "bitstream", "cdrom", "chd", "codec_cdfl", "codec_cdlz", "codec_cdzl", "codec_cdzs", "codec_flac", "codec_huff",
    "codec_lzma", "codec_zlib", "codec_zstd", "flac", "huffman")]
core += [LZMA + "src/LzmaDec.c", ZSTD + "zstddeclib.c", MINIZ + "miniz.c"]
core += ["frontend/cspace.c", "frontend/libretro.c", "frontend/main.c", "frontend/plugin.c"]

defs = ["NDEBUG", "HAVE_LIBRETRO", "NO_FRONTEND", "DRC_DISABLE", "GPU_UNAI", "USE_GPULIB=1", "GPU_UNAI_NO_OLD",
        "BUILTIN_GPU=unai", "REARMED", "HAVE_CHD", "USE_MINIZ", "MINIZ_NO_STDIO", "MINIZ_NO_DEFLATE_APIS",
        "MINIZ_NO_ARCHIVE_APIS", "P_HAVE_MMAP=0", "P_HAVE_POSIX_MEMALIGN=0", "DISABLE_MEM_LUTS=0",
        "NO_DYLIB", "HN_PSX", "USE_ASYNC_GPU", "HN_TEXCACHE", "HAVE_STRINGS_H", "HAVE_NO_LANGEXTRA"]

sources = [os.path.join(HERE, "main.c"), os.path.join(HERE, "hn_threads.c"), os.path.join(ROOT, "shared", "frontend", "emu_shell.c"),
           os.path.join(ROOT, "apps", "common", "odroid", "cxx_papp.c")] + [os.path.join(CORE, s) for s in core]
# FAST memory (internal SRAM): the interpreter, memory/IO, counters, DMA, GTE and SPU code (~90 KB); state with
# HN_FAST_BSS (psxRegs, interpreter I-cache, SPU state + mix buffers, unai state) + psxH (scratchpad/IO, 64 KB,
# psxmem.c) + CLUT cache (8 KB)
fast = [os.path.join(CORE, "libpcsxcore", f) for f in ("psxinterpreter.c", "psxmem.c", "psxhw.c", "r3000a.c",
        "psxcounters.c", "psxevents.c", "psxdma.c", "gte.c")] + [os.path.join(CORE, "plugins/dfsound/spu.c")]
if os.environ.get("HN_PSX_CDRLOG"):         # debug: every CD-ROM command/IRQ + the core's "unhandled" lines on stdout
    defs += ["LOG_UNHANDLED", "CDR_LOG_CMD"]
if os.environ.get("PSX_NO_FAST") == "1":     # board A/B: core code and HN_FAST_BSS state in PSRAM
    fast = []
    defs += ["HN_FAST_BSS=", "HN_PSX_NO_FAST"]  # psxH 64 KB page too (psxmem.c)
else:
    defs.append('HN_FAST_BSS=__attribute__((section(".fast.bss")))')
if os.environ.get("PSX_GPU_THREAD") == "0":  # board A/B: GPU on the emulation thread
    defs.append("HN_PSX_NO_GPU_THREAD")
papp_build.build("hn_psx", sources,
                 includes=[CORE, os.path.join(CORE, "include"), os.path.join(CORE, "libpcsxcore"),
                           os.path.join(CORE, "frontend"), os.path.join(CORE, "deps", "libretro-common", "include"),
                           os.path.join(CORE, CHD + "include"), os.path.join(CORE, LZMA + "include"),
                           os.path.join(CORE, MINIZ), os.path.join(CORE, ZSTD),
                           os.path.join(ROOT, "shared", "frontend"), os.path.join(ROOT, "shared", "platform"),
                           os.path.join(ROOT, "components", "lx_gfx")], libc=True,
                 out_dir=os.path.join(ROOT, "build", "apps", "hn_psx"),
                 app_cflags=["-D" + d for d in defs] + ["-O2", "-fomit-frame-pointer", "-fno-exceptions", "-fno-rtti",
                             "-fno-threadsafe-statics", "-fno-strict-aliasing", "-w"],
                 extra_libs=["-lstdc++", "-lsupc++"], fast_sources=fast)
