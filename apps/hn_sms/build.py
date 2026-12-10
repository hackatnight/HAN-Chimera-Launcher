"""Sega 8-bit + ColecoVision apps (SMS Plus core), one per system so each has its own launcher tile:
python apps/hn_sms/build.py -> build/apps/{hn_gg,hn_sms,hn_col}/<name>.papp
-O2 on the core, -Os on the front end."""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(ROOT, "papp-sdk", "tools"))
import papp_build  # noqa: E402

CORE = os.path.join(ROOT, "shared", "cores", "smsplus")
core = [os.path.join(CORE, f) for f in (
    "config.c", "crc32.c", "error.c", "hvc.c", "loadrom.c", "memz80.c", "pio.c", "render.c", "render_bp_lut.c",
    "render_lut.c", "sms.c", "state.c", "system.c", "tms.c", "tms_bp_expand.c", "tms_lookup.c", "tms_mc_lookup.c",
    "tms_obj_lut.c", "tms_txt_lookup.c", "vdp.c", "cpu/z80.c",
    "sound/emu2413.c", "sound/fmintf.c", "sound/sn76489.c", "sound/sound.c", "sound/ym2413.c")]
for var, name in enumerate(("hn_gg", "hn_sms", "hn_col")):
  papp_build.build(name, [os.path.join(HERE, "main.c"), os.path.join(ROOT, "shared", "frontend", "emu_shell.c")] + core,
                 includes=[os.path.join(CORE, "include"), CORE, os.path.join(CORE, "cpu"), os.path.join(CORE, "sound"),
                           os.path.join(ROOT, "shared", "platform"), os.path.join(ROOT, "shared", "frontend"),
                           os.path.join(ROOT, "components", "lx_gfx")], libc=True,
                 out_dir=os.path.join(ROOT, "build", "apps", name), icon_dir=os.path.join(HERE, "icons", name),
                 extra_cflags=["-DP4_PLATFORM", "-std=gnu17", f"-DHN_SYS={var}", "-Dsnd=smsplus_snd", "-Dsound_reset=smsplus_sound_reset", "-fno-strict-aliasing",
                               "-Wno-unused-variable", "-Wno-unused-function", "-Wno-unused-but-set-variable", "-Wno-pointer-sign", "-Wno-incompatible-pointer-types", "-Wno-discarded-qualifiers"],
                 per_file_cflags={s: ["-O2"] for s in core})
