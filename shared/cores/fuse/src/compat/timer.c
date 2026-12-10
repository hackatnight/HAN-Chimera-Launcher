/* Fuse's clock = emulated time (total_time_ms, one frame per p4_fuse_frame); sleeping only counts, so
   timer_frame()'s real-time throttle (reached while sound is off, i.e. fast-loading) always makes progress.
   From the libretro core. */
#include <externs.h>

static double slept_ms;

double compat_timer_get_time(void)
{
   return (total_time_ms + slept_ms) / 1000.0;
}

void compat_timer_sleep(int ms)
{
   slept_ms += ms;
}
