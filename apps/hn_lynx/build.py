"""Atari Lynx app (Handy core): python apps/hn_lynx/build.py -> build/apps/hn_lynx/hn_lynx.papp
-O2 on the core, -Os on the front end.
LYNX_NO_FAST=1 in the environment builds the hot code and RAM in PSRAM (A/B measurement)."""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(ROOT, "papp-sdk", "tools"))
import papp_build  # noqa: E402

CORE = os.path.join(ROOT, "shared", "cores", "handy")
PLATFORM = os.path.join(ROOT, "shared", "platform")
core = [os.path.join(CORE, f) for f in (
    "cart.cpp", "eeprom.cpp", "lynxdec.cpp", "memmap.cpp", "mikie.cpp", "ram.cpp", "rom.cpp", "susie.cpp", "system.cpp")]
defs = ["LYNX_NO_FAST"] if os.environ.get("LYNX_NO_FAST") else []   # core switches (MY_*) are in myadd.h
papp_build.build("hn_lynx", [os.path.join(HERE, "main.cpp"), os.path.join(ROOT, "shared", "frontend", "emu_shell.c"),
                             os.path.join(PLATFORM, "cxx_papp.c")] + core,
                 includes=[CORE, PLATFORM, os.path.join(ROOT, "shared", "frontend"), os.path.join(ROOT, "components", "lx_gfx")],
                 libc=True, out_dir=os.path.join(ROOT, "build", "apps", "hn_lynx"), icon_dir=HERE,
                 extra_cflags=["-DP4_PLATFORM"] + ["-D" + d for d in defs],
                 app_cflags=["-Wno-unused-variable", "-Wno-unused-function", "-Wno-unused-but-set-variable",
                             "-include", "stdio.h", "-include", "stdlib.h", "-include", "string.h"],
                 per_file_cflags={**{s: ["-O2", "-fno-exceptions", "-fno-rtti", "-fno-threadsafe-statics"] for s in core},
                                  os.path.join(HERE, "main.cpp"): ["-Os", "-fno-exceptions", "-fno-rtti", "-fno-threadsafe-statics"]},
                 extra_libs=["-lstdc++", "-lsupc++"])
