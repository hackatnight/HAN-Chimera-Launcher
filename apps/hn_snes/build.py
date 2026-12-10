"""SNES app (snes9x core): python apps/hn_snes/build.py -> build/apps/hn_snes/hn_snes.papp
-O3 on the core (as the launcher's app), -Os on the front end.
SNES_NO_FAST=1 in the environment keeps WRAM/VRAM/tile cache in PSRAM (A/B measurement);
SNES_HASH=1 logs picture and sound hashes every 60 frames (output regression check)."""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(ROOT, "papp-sdk", "tools"))
import papp_build  # noqa: E402

CORE = os.path.join(ROOT, "shared", "cores", "snes9x")
core = [os.path.join(CORE, f) for f in (
    "spc700.c", "memmap.c", "apu.c", "globals.c", "c4emu.c", "cpuops.c", "dsp1emu.c", "srtc.c", "apu_blargg.c",
    "clip.c", "cpu.c", "gfx.c", "soundux.c", "cpuexec.c", "obc1.c", "dsp2emu.c", "tile.c", "ppu.c", "dma.c",
    "save.c", "c4.c", "dsp1.c", "getset.c", "sa1.c", "sa1cpu.c", "fxemu.c", "fxinst.c")]
defs = (["ESP_HEAP_NO_FAST"] if os.environ.get("SNES_NO_FAST") else []) + (["SNES_FRAMEHASH"] if os.environ.get("SNES_HASH") else [])
papp_build.build("hn_snes", [os.path.join(HERE, "main.c"), os.path.join(ROOT, "shared", "frontend", "emu_shell.c")] + core,
                 includes=[CORE, os.path.join(ROOT, "shared", "platform"), os.path.join(ROOT, "shared", "frontend"),
                           os.path.join(ROOT, "components", "lx_gfx")], libc=True,
                 out_dir=os.path.join(ROOT, "build", "apps", "hn_snes"),
                 extra_cflags=["-DP4_PLATFORM", "-DNO_ZERO_LUT"] + ["-D" + d for d in defs] +
                              ["-Wno-unused-variable", "-Wno-unused-function", "-Wno-unused-but-set-variable",
                               "-Wno-incompatible-pointer-types", "-Wno-pointer-sign", "-Wno-int-conversion"],
                 per_file_cflags={s: ["-O3"] for s in core})
