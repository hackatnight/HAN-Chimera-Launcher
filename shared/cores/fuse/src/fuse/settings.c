/* settings_init replaced so the glue sets Fuse's settings without an argv (from the libretro core).
   P4: the values the libretro core took from its core options are fixed here or come from the glue. */
#include <externs.h>
#include "p4_fuse.h"

#define settings_init fuse_settings_init
#include <fuse/settings.c>
#undef settings_init

int settings_init(int *first_arg, int argc, char **argv)
{
   int res = fuse_settings_init(first_arg, argc, argv);

   settings_current.start_machine = utils_safe_strdup(p4_fuse_start_machine);
   settings_current.detect_loader = 1;
   settings_current.printer = 0;
   settings_current.bw_tv = 0;
   settings_current.sound = 1;
   settings_current.sound_force_8bit = 0;
   settings_current.sound_freq = P4_FUSE_RATE;
   settings_current.sound_load = 1;                     /* tape noise while loading, as on the real machine */
   settings_current.speaker_type = utils_safe_strdup("TV speaker");
   settings_current.stereo_ay = utils_safe_strdup("None");
   settings_current.joy_kempston = 1;
   settings_current.joystick_1_output = p4_fuse_joystick;
   settings_current.emulation_speed = 100;
   settings_current.auto_load = 1;                      /* types LOAD "" (or picks Tape Loader) by itself */
   settings_current.fastload = 1;                       /* runs flat out while the tape plays */
   settings_current.accelerate_loader = 1;
   settings_current.tape_traps = 1;                     /* ROM-loader blocks load at once */
   settings_current.slt_traps = 1;
   settings_current.beta128 = p4_fuse_beta128;          /* TR-DOS disks (.trd/.scl): Beta 128 on a 128K */
   settings_current.frame_rate = 1;
   return res;
}
