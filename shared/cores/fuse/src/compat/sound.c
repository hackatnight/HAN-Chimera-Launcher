/* P4: Fuse's sound output: one emulated frame of mono samples at a time, handed to the app. */
#include <libspectrum.h>
#include <externs.h>

int sound_lowlevel_init(const char *device, int *freqptr, int *stereoptr)
{
   (void)device;
   (void)freqptr;          /* settings_current.sound_freq, set by the glue */
   *stereoptr = 0;
   return 0;
}

void sound_lowlevel_end(void) {}

void sound_lowlevel_frame(libspectrum_signed_word *data, int len)
{
   p4_sound_out(data, len);
   some_audio = 1;
}
