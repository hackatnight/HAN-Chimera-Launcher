"""Game Boy and Game Boy Color apps (H@N gnuboy core), one per system so each has its own launcher tile:
python apps/hn_gb/build.py -> build/apps/{hn_gb,hn_gbc}/<name>.papp
-O2 on the core, -Os on the front end."""
import glob
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(ROOT, "papp-sdk", "tools"))
import papp_build  # noqa: E402

CORE = os.path.join(ROOT, "shared", "cores", "gnuboy")
core = sorted(glob.glob(os.path.join(CORE, "*.c")))
for var, name in enumerate(("hn_gb", "hn_gbc")):
  papp_build.build(name, [os.path.join(HERE, "main.c"), os.path.join(ROOT, "shared", "frontend", "emu_shell.c")] + core,
                 includes=[CORE, os.path.join(ROOT, "components", "lx_gfx"), os.path.join(ROOT, "shared", "platform"), os.path.join(ROOT, "shared", "frontend")], libc=True,
                 out_dir=os.path.join(ROOT, "build", "apps", name), icon_dir=os.path.join(HERE, "icons", name),
                 extra_cflags=["-DP4_PLATFORM", f"-DHN_GBC={var}", "-DGB_AUDIO_S16", "-fno-strict-aliasing", "-Wno-unused-variable", "-Wno-unused-function",
                               "-Wno-unused-but-set-variable", "-Wno-pointer-sign"],
                 per_file_cflags={s: ["-O2"] for s in core})
