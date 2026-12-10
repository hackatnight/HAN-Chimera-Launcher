"""GBA app (gpSP core in shared/cores/gpsp): python apps/hn_gba/build.py -> build/apps/hn_gba/hn_gba.papp
-O2 on everything."""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
LAUNCHER = ROOT
sys.path.insert(0, os.path.join(LAUNCHER, "papp-sdk", "tools"))
import papp_build  # noqa: E402

SIM = getattr(papp_build.build, "sim", False)
CORE = os.path.join(ROOT, "shared", "cores", "gpsp")
LRC = "libretro/libretro-common/"
core = ["bios_data.S", "video.cc", "cpu.cc", "main.c", "gba_memory.c", "gba_rom_scan.c", "savestate.c", "input.c",
        "sound.c", "cheats.c", "memmap.c", "serial.c", "gbp.c", "rfu.c", "serial_proto.c", "libretro/libretro.c",
        "gba_cc_lut.c"] + [LRC + f for f in (
            "compat/compat_posix_string.c", "compat/compat_strl.c", "compat/fopen_utf8.c", "encodings/encoding_utf.c",
            "file/file_path.c", "file/file_path_io.c", "streams/file_stream.c", "string/stdstring.c", "time/rtime.c",
            "vfs/vfs_implementation.c")]
defs = ["HAVE_STRINGS_H", "HAVE_STDINT_H", "HAVE_INTTYPES_H", "__LIBRETRO__", "INLINE=inline", "NDEBUG", 'GIT_VERSION="3f112ae"']
if not SIM:                                   # RISC-V JIT
    core += ["cpu_threaded.c"] + ["riscv/" + f for f in (
        "rv32_arm_alu.c", "rv32_arm_branch.c", "rv32_arm_mul.c", "rv32_codegen.c", "rv32_fallback.c",
        "rv32_platform.c", "rv32_thumb_alu.c", "rv32_stub.S", "rv32_arm_memory.c", "rv32_arm_system.c",
        "rv32_block_emit.c", "rv32_block_link.c", "rv32_ram_units.c", "rv32_thumb_memory.c",
        "rv32_flow_timing.c", "rv32_arm_flow_alu.c", "rv32_arm_flow_full.c", "rv32_thumb_flow_full.c",
        "rv32_block_runtime.cc", "rv32_arm_io.S", "rv32_arm_palette.S", "rv32_interpreter_stub.S",
        "rv32_rom_load.S", "rv32_thumb_multi_ram.S", "rv32_thumb_ram_helper.S", "rv32_thumb_ram_store.S",
        "rv32_thumb_exit_shared.S")]
    defs += ["GPSP_RV32_JIT=1", "GPSP_RV32_CODE_CHUNK_KIB=64"]

# Profiling build: GBA_BENCH=1 (time per part of the frame, printed every 5 s), or a comma list of gpSP's detail
# switches, e.g. GBA_BENCH=JIT_DETAIL,INSTRET (see shared/cores/gpsp/riscv/README.md). Board only.
BENCH = "" if SIM else os.environ.get("GBA_BENCH", "")
if BENCH:
    defs += ["GPSP_BENCHMARK=1"] + ["GPSP_BENCHMARK_" + s.strip() for s in BENCH.split(",") if s.strip() not in ("", "1")]
    core.append("gpsp_benchmark_timing.c")
# JIT A/B switch for the board: GBA_RVC=1 makes the JIT emit compressed (C) instructions (smaller hot code)
if not SIM and os.environ.get("GBA_RVC") == "1":
    defs += ["GPSP_RV32_USE_RVC=1"]

sources = [os.path.join(HERE, "main.c"), os.path.join(ROOT, "shared", "frontend", "emu_shell.c"),
           os.path.join(LAUNCHER, "apps", "common", "odroid", "cxx_papp.c")] + [os.path.join(CORE, s) for s in core]
papp_build.build("hn_gba", sources,
                 includes=[CORE, os.path.join(CORE, "include"), os.path.join(CORE, "libretro"), os.path.join(CORE, LRC + "include"),
                           os.path.join(ROOT, "shared", "frontend"), os.path.join(ROOT, "shared", "platform"),
                           os.path.join(LAUNCHER, "components", "lx_gfx")], libc=True,
                 out_dir=os.path.join(ROOT, "build", "apps", "hn_gba"),
                 app_cflags=["-D" + d for d in defs] + ["-O2", "-fomit-frame-pointer", "-fno-exceptions", "-fno-rtti",
                             "-fno-threadsafe-statics", "-w"],
                 extra_libs=["-lstdc++", "-lsupc++"])
