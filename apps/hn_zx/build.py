"""ZX Spectrum app (Fuse core): python apps/hn_zx/build.py -> build/apps/hn_zx/hn_zx.papp
-O2 on the Z80, ULA/display, memory and sound,
-Os on the rest. ZX_NO_FAST=1 in the environment builds the hot code in PSRAM (A/B measurement)."""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(ROOT, "papp-sdk", "tools"))
import papp_build  # noqa: E402

CORE = os.path.join(ROOT, "shared", "cores", "fuse")
F = lambda *p: os.path.join(CORE, *p)  # noqa: E731

glue = [F("src", "p4_fuse.c")] + [F("src", "compat", f + ".c") for f in (
    "dir", "display", "file", "paths", "sound", "timer", "ui")] + [F("src", "fuse", f + ".c") for f in (
    "fuse", "getopt", "getopt1", "options_enumerate", "settings", "snapshot", "ui", "utils")]
fuse = [F("fuse", f + ".c") for f in (
    "infrastructure/startup_manager",
    "debugger/breakpoint", "debugger/command", "debugger/commandl", "debugger/commandy", "debugger/debugger",
    "debugger/disassemble", "debugger/event", "debugger/expression", "debugger/variable",
    "debugger/system_variable",
    "machines/machines_periph", "machines/pentagon", "machines/spec128", "machines/spec16", "machines/spec48",
    "machines/spec48_ntsc", "machines/specplus2", "machines/specplus2a", "machines/specplus3",
    "peripherals/disk/beta", "peripherals/disk/crc", "peripherals/disk/disciple", "peripherals/disk/disk",
    "peripherals/disk/fdd", "peripherals/disk/opus", "peripherals/disk/plusd", "peripherals/disk/upd_fdc",
    "peripherals/disk/wd_fdc", "peripherals/disk/didaktik", "peripherals/disk/trdos",
    "peripherals/flash/am29f010",
    "peripherals/ide/divide", "peripherals/ide/ide", "peripherals/ide/simpleide", "peripherals/ide/zxatasp",
    "peripherals/ide/zxcf", "peripherals/ide/divmmc", "peripherals/ide/divxxx", "peripherals/ide/zxmmc",
    "peripherals/ay", "peripherals/dck", "peripherals/fuller", "peripherals/if1", "peripherals/if2",
    "peripherals/joystick", "peripherals/kempmouse", "peripherals/melodik", "peripherals/printer",
    "peripherals/scld", "peripherals/speccyboot", "peripherals/specdrum", "peripherals/spectranet",
    "peripherals/ula", "peripherals/multiface", "peripherals/ttx2000s", "peripherals/usource",
    "peripherals/covox", "peripherals/sound/sp0256", "peripherals/sound/uspeech",
    "pokefinder/pokefinder", "pokefinder/pokemem",
    "sound/blipbuffer", "timer/timer", "timer/native", "unittests/unittests",
    "z80/z80", "z80/z80_ops", "z80/z80_debugger_variables",
    "display", "event", "input", "keyboard", "loader", "machine", "memory_pages", "mempool", "module",
    "periph", "psg", "rectangle", "rzx", "slt", "sound", "spectrum", "tape", "uidisplay",
    "phantom_typist", "uimedia", "svg")]
lspec = [F("libspectrum", f + ".c") for f in (
    "buffer", "creator", "crypto", "csw", "dck", "ide", "libspectrum", "memory", "microdrive",
    "myglib/garray", "myglib/ghash", "myglib/gslist", "plusd", "pzx_read", "rzx", "sna", "snapshot",
    "snap_accessors", "snp", "sp", "symbol_table", "szx", "tap", "tape", "tape_accessors", "tape_block",
    "tape_set", "timings", "tzx_read", "tzx_write", "utilities", "warajevo_read", "wav", "z80", "z80em",
    "zxs", "mmc")]   # no dll.c (Windows DllMain), no zip.c (zlib)
core = glue + fuse + lspec
hot = [F("fuse", f + ".c") for f in ("z80/z80_ops", "z80/z80", "display", "memory_pages", "event",
                                     "peripherals/ula", "peripherals/ay", "sound", "sound/blipbuffer", "spectrum",
                                     "tape")] + [F("src", "compat", "display.c")]
defs = ["ESP_ATTR_NO_FAST", "ESP_HEAP_NO_FAST"] if os.environ.get("ZX_NO_FAST") else []
papp_build.build("hn_zx", [os.path.join(HERE, "main.c"), os.path.join(ROOT, "shared", "frontend", "emu_shell.c")] + core,
                 includes=[F("src", "p4"), CORE, F("src"), F("src", "compat"), F("fuse"), F("fuse", "compat"),
                           F("libspectrum"), os.path.join(ROOT, "shared", "platform"),
                           os.path.join(ROOT, "shared", "frontend"), os.path.join(ROOT, "components", "lx_gfx")],
                 libc=True, out_dir=os.path.join(ROOT, "build", "apps", "hn_zx"), icon_dir=HERE,
                 extra_cflags=["-D" + d for d in defs] + ["-DHAVE_CONFIG_H", "-DFUSE_P4", "-std=gnu17"],   # Fuse predates C23
                 app_cflags=["-Wno-unused-variable", "-Wno-unused-function", "-Wno-unused-but-set-variable",
                             "-Wno-implicit-fallthrough", "-Wno-sign-compare", "-Wno-pointer-sign"],
                 per_file_cflags={s: ["-O2"] for s in hot})
