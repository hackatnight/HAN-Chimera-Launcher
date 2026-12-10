"""NES app (H@N nofrendo core): python apps/hn_nes/build.py -> build/apps/hn_nes/hn_nes.papp
-O2 on the core, -Os on the front end."""
import glob
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(ROOT, "papp-sdk", "tools"))
import papp_build  # noqa: E402

CORE = os.path.join(ROOT, "shared", "cores", "nofrendo")
core = sorted(glob.glob(os.path.join(CORE, "*.c")) + glob.glob(os.path.join(CORE, "nes", "*.c")) + glob.glob(os.path.join(CORE, "mappers", "*.c")))
papp_build.build("hn_nes", [os.path.join(HERE, "main.c"), os.path.join(ROOT, "shared", "frontend", "emu_shell.c")] + core,
                 includes=[CORE, os.path.join(ROOT, "components", "lx_gfx"), os.path.join(CORE, "nes"), os.path.join(ROOT, "shared", "platform"), os.path.join(ROOT, "shared", "frontend")], libc=True,
                 out_dir=os.path.join(ROOT, "build", "apps", "hn_nes"),
                 extra_cflags=["-DNES_AUDIO_S16", "-DP4_PLATFORM", "-DNES6502_JUMPTABLE", "-fno-strict-aliasing", "-Wno-unused-variable", "-Wno-unused-function",
                               "-Wno-unused-but-set-variable", "-Wno-pointer-sign"],
                 per_file_cflags={s: ["-O2"] for s in core})
