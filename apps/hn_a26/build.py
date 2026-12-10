"""Atari 2600 app (Stella core): python apps/hn_a26/build.py -> build/apps/hn_a26/hn_a26.papp
-O2 on the core, -Os on the front end.
A26_NO_FAST=1 in the environment builds the hot code and tables in PSRAM (A/B measurement)."""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(ROOT, "papp-sdk", "tools"))
import papp_build  # noqa: E402

CORE = os.path.join(ROOT, "shared", "cores", "stella")
PLATFORM = os.path.join(ROOT, "shared", "platform")
# the files the launcher's a26 app built (CartDPCPlus/CTY/Thumbulator/KidVid... were not built there either)
core = [os.path.join(CORE, f) for f in (
    "common/Base.cpp", "common/MouseControl.cpp", "common/SoundSDL.cpp", "emucore/Booster.cpp", "emucore/Cart.cpp",
    "emucore/Cart2K.cpp", "emucore/Cart3E.cpp", "emucore/Cart3F.cpp", "emucore/Cart4K.cpp", "emucore/CartAR.cpp",
    "emucore/CartCV.cpp", "emucore/CartDPC.cpp", "emucore/CartE0.cpp", "emucore/CartE7.cpp", "emucore/CartF4.cpp",
    "emucore/CartF4SC.cpp", "emucore/CartF6.cpp", "emucore/CartF6SC.cpp", "emucore/CartF8.cpp", "emucore/CartF8SC.cpp",
    "emucore/CartFA.cpp", "emucore/CartFE.cpp", "emucore/CartUA.cpp", "emucore/Console.cpp", "emucore/Control.cpp",
    "emucore/Driving.cpp", "emucore/Genesis.cpp", "emucore/Joystick.cpp", "emucore/Keyboard.cpp", "emucore/M6502.cpp",
    "emucore/M6532.cpp", "emucore/MD5.cpp", "emucore/NullDev.cpp", "emucore/Paddles.cpp", "emucore/Props.cpp",
    "emucore/PropsSet.cpp", "emucore/Random.cpp", "emucore/Serializer.cpp", "emucore/Settings.cpp",
    "emucore/StateManager.cpp", "emucore/Stubs.cpp", "emucore/Switches.cpp", "emucore/System.cpp", "emucore/TIA.cpp",
    "emucore/TIASnd.cpp", "emucore/TIATables.cpp", "emucore/TrackBall.cpp")]
defs = ["SOUND_SUPPORT=1", "JUMP_TABLES_IN_TEXT_SECTION=1"] + (["ESP_ATTR_NO_FAST", "ESP_HEAP_NO_FAST"] if os.environ.get("A26_NO_FAST") else [])
cxx = ["-fno-exceptions", "-fno-rtti", "-fno-threadsafe-statics"]
papp_build.build("hn_a26", [os.path.join(HERE, "main.cpp"), os.path.join(ROOT, "shared", "frontend", "emu_shell.c"),
                            os.path.join(PLATFORM, "cxx_papp.c")] + core,
                 includes=[os.path.join(CORE, d) for d in ("", "common", "emucore", "gui")] +
                          [PLATFORM, os.path.join(ROOT, "shared", "frontend"), os.path.join(ROOT, "components", "lx_gfx")],
                 libc=True, out_dir=os.path.join(ROOT, "build", "apps", "hn_a26"), icon_dir=HERE,
                 extra_cflags=["-DP4_PLATFORM"] + ["-D" + d for d in defs],
                 app_cflags=["-Wno-unused-variable", "-Wno-unused-function", "-Wno-unused-but-set-variable"],
                 per_file_cflags={**{s: ["-O2"] + cxx for s in core}, os.path.join(HERE, "main.cpp"): ["-Os"] + cxx},
                 extra_libs=["-lstdc++", "-lsupc++"])
