"""PC Engine app (HuExpress core): python apps/hn_pce/build.py -> build/apps/hn_pce/hn_pce.papp
-O2 on the core (as the launcher's app), -Os on the front end.
PCE_NO_FAST=1 in the environment keeps the CPU loop, core RAM and tables in PSRAM (A/B measurement)."""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(ROOT, "papp-sdk", "tools"))
import papp_build  # noqa: E402

CORE = os.path.join(ROOT, "shared", "cores", "huexpress")
SRCS = ["engine/" + s + ".c" for s in (
    "bios", "bp", "cd", "cheat", "debug", "dis", "edit_ram", "followop", "format", "gfx", "h6280", "hard_pce", "hcd",
    "lsmp3", "mix", "ogglength", "optable", "pce", "pcecd", "romdb", "sound", "sprite", "subs_eagle", "trans_fx")] + \
       ["iniconfig.c", "utils.c", "osd_dummy_cd.c"]
core = [os.path.join(CORE, s) for s in SRCS]
# the core is 2000s C: as the launcher's build (apps/common/odroid/emubuild.py QUIET), old-style code stays warnings
CORE_QUIET = ["-w", "-Wno-error=implicit-int", "-Wno-error=implicit-function-declaration", "-Wno-error=incompatible-pointer-types",
              "-Wno-error=int-conversion", "-Wno-error=return-mismatch"]
defs = ["LSB_FIRST=1"] + (["PCE_NO_FAST", "ESP_HEAP_NO_FAST"] if os.environ.get("PCE_NO_FAST") else [])
papp_build.build("hn_pce", [os.path.join(HERE, "main.c"), os.path.join(ROOT, "shared", "frontend", "emu_shell.c")] + core,
                 includes=[os.path.join(CORE, d) for d in (".", "includes", "engine", "compat")] +
                          [os.path.join(ROOT, "shared", "platform"), os.path.join(ROOT, "shared", "frontend"),
                           os.path.join(ROOT, "components", "lx_gfx")],
                 libc=True, out_dir=os.path.join(ROOT, "build", "apps", "hn_pce"), icon_dir=HERE,
                 extra_cflags=["-D" + d for d in defs] + ["-fgnu89-inline", "-include", "myadd.h"],
                 app_cflags=["-Wno-unused-variable", "-Wno-unused-function", "-Wno-unused-but-set-variable",
                             "-Wno-pointer-sign"],
                 per_file_cflags={s: ["-O2"] + CORE_QUIET for s in core})
