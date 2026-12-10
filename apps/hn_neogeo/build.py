"""Neo Geo app (gngeo core): python apps/hn_neogeo/build.py -> build/apps/hn_neogeo/hn_neogeo.papp
-O2 on the core (-O3 on the 68K and the
memory map, as the old app), -Os on the front end. Switch: NEO_CPU_COPY=1 = CPU rows instead of the PPA crop."""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(ROOT, "papp-sdk", "tools"))
import papp_build  # noqa: E402

CORE = os.path.join(ROOT, "shared", "cores", "gngeo")
G68K = ["generator68k/cpu68k.c"] + [f"generator68k/cpu68k-{c}.c" for c in "0123456789abcdef"] + ["generator68k/reg68k.c"]
SRCS = ["emu.c", "memory.c", "video.c", "timer.c", "pd4990a.c", "frame_skip.c", "neoboot.c", "roms.c", "neocrypt.c",
        "unzip.c", "stb_zlib.c", "stb_image.c", "resfile.c", "mame_layer.c", "state.c", "list.c", "gnutil.c",
        "transpack.c", "adpcm_cache.c", "generator68k_interf.c", "mamez80/z80.c", "mamez80_interf.c",
        "ym2610/ym2610.c", "ym2610/2610intf.c"] + G68K
core = [os.path.join(CORE, f) for f in SRCS]
hot = set(os.path.join(CORE, f) for f in G68K + ["memory.c"])
defs = ["-DP4_PLATFORM", "-DUSE_MAMEZ80=1", "-DHAVE_BASENAME=1", "-DESP32_PLATFORM=1", "-DEMBEDDED_FS=1", "-DHAVE_LIBZ=1",
        "-DUSE_GENERATOR68K=1", '-DROOTPATH="/sd/SAVES/NEOGEO/cache/"', '-DGN_SAVE_DIR="/sd/SAVES/NEOGEO/"']
if os.environ.get("NEO_CPU_COPY") == "1":
    defs.append("-DNEO_CPU_COPY")
papp_build.build("hn_neogeo", [os.path.join(HERE, "main.c"), os.path.join(ROOT, "shared", "frontend", "emu_shell.c"),
                               os.path.join(ROOT, "components", "lx_gfx", "lx_gfx.c")] + core,
                 includes=[os.path.join(CORE, "include"), CORE, os.path.join(CORE, "generator68k"),
                           os.path.join(CORE, "mamez80"), os.path.join(CORE, "ym2610"),
                           os.path.join(ROOT, "shared", "platform"), os.path.join(ROOT, "shared", "frontend"),
                           os.path.join(ROOT, "components", "lx_gfx", "include"), os.path.join(ROOT, "components", "lx_gfx")],
                 libc=True, out_dir=os.path.join(ROOT, "build", "apps", "hn_neogeo"),
                 extra_cflags=defs + ["-fno-strict-aliasing", "-include", "stdio.h", "-include", "stdarg.h", "-include", "p4_compat.h",
                                      "-Wno-old-style-definition", "-Wno-shift-count-overflow", "-Wno-unused-variable",
                                      "-Wno-unused-function", "-Wno-unused-but-set-variable", "-Wno-pointer-sign",
                                      "-Wno-incompatible-pointer-types", "-Wno-discarded-qualifiers"],
                 per_file_cflags={s: ["-O3" if s in hot else "-O2"] for s in core})
