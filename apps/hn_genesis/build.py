"""Genesis / Mega Drive app (gwenesis core): python apps/hn_genesis/build.py -> build/apps/hn_genesis/hn_genesis.papp
-O3 on the core (as the launcher's app), -Os on the front end.
GEN_NO_FAST=1 in the environment keeps the core's RAM/VRAM/state in PSRAM (A/B measurement);
GEN_HASH=1 logs picture and sound hashes every 60 frames (output regression check)."""
import glob
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(ROOT, "papp-sdk", "tools"))
import papp_build  # noqa: E402

CORE = os.path.join(ROOT, "shared", "cores", "gwenesis", "src")
DIRS = ["bus", "cpus/M68K", "cpus/Z80", "io", "savestate", "sound", "vdp"]
core = [p for d in DIRS for p in sorted(glob.glob(os.path.join(CORE, d, "*.c")))
        if os.path.basename(p) not in ("Debug.c", "ConDebug.c")]
defs = (["ESP_HEAP_NO_FAST"] if os.environ.get("GEN_NO_FAST") else []) + (["GEN_FRAMEHASH"] if os.environ.get("GEN_HASH") else []) + ([] if os.environ.get("GEN_VDP_THREAD") == "0" else ["GEN_VDP_THREAD"])
papp_build.build("hn_genesis", [os.path.join(HERE, "main.c"), os.path.join(ROOT, "shared", "frontend", "emu_shell.c")] + core,
                 includes=[os.path.join(CORE, d) for d in DIRS] + [os.path.join(ROOT, "shared", "platform"),
                           os.path.join(ROOT, "shared", "frontend"), os.path.join(ROOT, "components", "lx_gfx")], libc=True,
                 out_dir=os.path.join(ROOT, "build", "apps", "hn_genesis"),
                 extra_cflags=["-DGWENESIS_AUDIO_ACCURATE=1", "-include", "stdint.h", "-include", "stdlib.h"] + ["-D" + d for d in defs] +
                              ["-Wno-unused-variable", "-Wno-unused-function", "-Wno-unused-but-set-variable",
                               "-Wno-pointer-sign"],
                 per_file_cflags={s: ["-O3"] for s in core})
