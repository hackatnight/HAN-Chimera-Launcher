"""Atari 800 / XL / 5200 app (atari800 core): python apps/hn_a800/build.py -> build/apps/hn_a800/hn_a800.papp
-O2 on the core, -Os on the front end.
A800_NO_FAST=1 in the environment builds the hot code, tables and the 64 KB address space in PSRAM (A/B measurement)."""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(ROOT, "papp-sdk", "tools"))
import papp_build  # noqa: E402

CORE = os.path.join(ROOT, "shared", "cores", "atari800")
PLATFORM = os.path.join(ROOT, "shared", "platform")
# the files the launcher's a800 app built, without its front end (atari800_run.cpp)
core = [os.path.join(CORE, f + ".cpp") for f in (
    "afile", "antic", "artifact", "atari", "binload", "cartridge", "cassette", "cfg", "compfile", "cpu", "crc32",
    "devices", "esc", "gtia", "img_tape", "input", "libatari800_exit", "libatari800_init", "libatari800_main",
    "libatari800_sound", "libatari800_statesav", "libatari800_video", "log", "memory", "pbi", "pia", "pokey",
    "pokeysnd", "roms_altirra_5200_os", "roms_altirra_basic", "roms_altirraos_800", "roms_altirraos_xl", "screen",
    "sio", "sndsave", "sound", "statesav", "sysrom", "util")]
defs = ["P4_PLATFORM", "ESP_PLATFORM=1", "_GNU_SOURCE"] + \
       (["ESP_ATTR_NO_FAST", "ESP_HEAP_NO_FAST"] if os.environ.get("A800_NO_FAST") else [])
cxx = ["-fno-exceptions", "-fno-rtti", "-fno-threadsafe-statics"]
papp_build.build("hn_a800", [os.path.join(HERE, "main.cpp"), os.path.join(ROOT, "shared", "frontend", "emu_shell.c"),
                             os.path.join(PLATFORM, "cxx_papp.c")] + core,
                 includes=[CORE, PLATFORM, os.path.join(ROOT, "shared", "frontend"), os.path.join(ROOT, "components", "lx_gfx")],
                 libc=True, out_dir=os.path.join(ROOT, "build", "apps", "hn_a800"), icon_dir=HERE,
                 extra_cflags=["-D" + d for d in defs],
                 app_cflags=["-Wno-unused-variable", "-Wno-unused-function", "-Wno-unused-but-set-variable"],
                 per_file_cflags={**{s: ["-O2"] + cxx for s in core}, os.path.join(HERE, "main.cpp"): ["-Os"] + cxx},
                 extra_libs=["-lstdc++", "-lsupc++"])
