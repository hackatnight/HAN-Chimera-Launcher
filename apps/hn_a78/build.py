"""Atari 7800 app (ProSystem core): python apps/hn_a78/build.py -> build/apps/hn_a78/hn_a78.papp
-O2 on the core, -Os on the front end.
A78_NO_FAST=1 in the environment builds the hot code, tables and the 64 KB address space in PSRAM (A/B measurement)."""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(ROOT, "papp-sdk", "tools"))
import papp_build  # noqa: E402

CORE = os.path.join(ROOT, "shared", "cores", "prosystem")
core = [os.path.join(CORE, f + ".c") for f in (
    "Bios", "Cartridge", "Database", "Hash", "Maria", "Memory", "Palette", "Pokey", "ProSystem", "Region", "Riot",
    "Sally", "Tia")]
defs = ["ESP_ATTR_NO_FAST", "ESP_HEAP_NO_FAST"] if os.environ.get("A78_NO_FAST") else []
papp_build.build("hn_a78", [os.path.join(HERE, "main.c"), os.path.join(ROOT, "shared", "frontend", "emu_shell.c")] + core,
                 includes=[CORE, os.path.join(ROOT, "shared", "platform"), os.path.join(ROOT, "shared", "frontend"),
                           os.path.join(ROOT, "components", "lx_gfx")],
                 libc=True, out_dir=os.path.join(ROOT, "build", "apps", "hn_a78"), icon_dir=HERE,
                 extra_cflags=["-D" + d for d in defs],
                 app_cflags=["-Wno-unused-variable", "-Wno-unused-function", "-Wno-unused-but-set-variable"],
                 per_file_cflags={s: ["-O2"] for s in core})
