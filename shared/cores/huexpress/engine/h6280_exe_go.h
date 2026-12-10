/* P4: one frame per call (the front end paces it). The CPU loop's counters and the line renderer's state
 * (GFX_Loop6502_Init: function statics) carry over from frame to frame; gfx_init() runs on the first call
 * and after exe_go_reset(). Returns at the end of the frame (pce_frame_end, set in gfx_Loop6502.h after the
 * picture is complete) or on INT_QUIT. */
uchar pce_frame_end;
static bool s_exe_go_init;
void exe_go_reset(void) { s_exe_go_init = false; }

PCE_HOT void
exe_go(void)
{
    GFX_Loop6502_Init
    uchar I;
    static uint32 CycleNew = 0;
#ifndef MY_h6280_INT_cycle_counter
    static uint32 cyclecountold = 0;
#endif
    static uint32 cycles = 0;

    if (!s_exe_go_init) {
        s_exe_go_init = true;
        gfx_init();
        video_dump_countdown = display_counter = last_display_counter = satb_dma_counter = 0;
        CycleNew = cycles = 0;
#ifndef MY_h6280_INT_cycle_counter
        cyclecountold = 0;
#endif
    }

    while (true) {
      while (cycles<=455)
      {
#ifdef USE_INSTR_SWITCH
        #include "h6280_instr_switch.h"
#else
        (*optable_runtime[PageR[reg_pc >> 13][reg_pc]].func_exe) ();
#endif
      }

        /* HSYNC: count cycles */ {
            CycleNew += cycles;
#ifdef MY_INLINE_GFX_Loop6502
{
            #include "gfx_Loop6502.h"
}
#else
            I = Loop6502();     /* Call the periodic handler */
#endif
            cycles = 0;

            if (I == INT_QUIT) return;

            if (I)
                Int6502(I);     /* Interrupt if needed  */

#ifdef MY_h6280_INT_cycle_counter
            if ((unsigned int) (CycleNew ) > (unsigned int) TimerPeriod * 2) CycleNew = 0;
#else
            if ((unsigned int) (CycleNew - cyclecountold) >
                (unsigned int) TimerPeriod * 2) cyclecountold = CycleNew;
#endif
        } {
#ifdef MY_h6280_INT_cycle_counter
            if (CycleNew  >= TimerPeriod) {
                CycleNew-= TimerPeriod;
#else
            if (CycleNew - cyclecountold >= TimerPeriod) {
                cyclecountold += TimerPeriod;
#endif
#ifdef MY_INLINE
                if (io.timer_start) {
                    io.timer_counter--;
                    if (io.timer_counter > 128) {
                        io.timer_counter = io.timer_reload;
                        if (!(io.irq_mask & TIRQ)) {
                            io.irq_status |= TIRQ;
                            I = INT_TIMER;
                        } else I = INT_NONE;
                    } else I = INT_NONE;
                } else I = INT_NONE;
#else
                I = TimerInt();
#endif
                if (I)
                    Int6502(I);
            }
        }
        if (pce_frame_end) {
            pce_frame_end = 0;
            return;
        }
    }
}
