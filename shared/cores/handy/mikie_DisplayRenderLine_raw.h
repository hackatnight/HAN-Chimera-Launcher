   /* P4: each Lynx line goes straight into the app's RGB565 surface (lynx_line_dst), with the palette
    * of that moment computed per line (16 entries; no 4096-entry colour map, no raw frame copy).
    * lynx_line_rot: 0 = as is (160x102), 1 = turned left, 2 = turned right (102x160). DISPCTL flip
    * reverses the line. lynx_line_dst NULL = skip drawing (the DMA timing is still charged). */
   ULONG work_done=0;

   if(!mpDisplayBits) return 0;
   if(!mpDisplayCurrent) return 0;
   if(!mDISPCTL_DMAEnable) return 0;

   // Set the timer interrupt flag
   if(mTimerInterruptMask&0x01)
   {
      mTimerStatusFlags|=0x01;
      gSystemIRQ=TRUE;  // Added 19/09/06 fix for IRQ issue
   }

   // Logic says it should be 101 but testing on an actual lynx shows the rest
   // persiod is between lines 102,101,100 with the new line being latched at
   // the beginning of count==99 hence the code below !!

   // Emulate REST signal
   if(mLynxLine==mTIM_2_BKUP-2 || mLynxLine==mTIM_2_BKUP-3 || mLynxLine==mTIM_2_BKUP-4) mIODAT_REST_SIGNAL=TRUE; else mIODAT_REST_SIGNAL=FALSE;

   if(mLynxLine==(mTIM_2_BKUP-3))
   {
      mLynxAddr=mDisplayAddress&0xfffc;
      if(mDISPCTL_Flip) mLynxAddr+=3;
      // Trigger line rending to start
      mLynxLineDMACounter=102;
   }

   // Decrement line counter logic
   if(mLynxLine) mLynxLine--;

   // Do 102 lines, nothing more, less is OK.
   if(mLynxLineDMACounter)
   {
      mLynxLineDMACounter--;

      // Cycle hit for a 80 RAM access in rendering a line
      work_done+=80*DMA_RDWR_CYC;

      const UBYTE *r;
      if(mDISPCTL_Flip) { mLynxAddr-=SCREEN_WIDTH/2; r=&mpRamPointer[mLynxAddr&0xffff]; }
      else              { r=&mpRamPointer[mLynxAddr&0xffff]; mLynxAddr+=SCREEN_WIDTH/2; }

      uint16_t *base=lynx_line_dst;
      if(base)
      {
         const int y=101-(int)mLynxLineDMACounter;          /* 0..101 */
         const int stride=lynx_line_stride;
         uint16_t lut[16];
         for(int i=0;i<16;i++)
         {
            const uint32_t c=mPalette[i].Index;                  /* green 3:0, red 7:4, blue 11:8 */
            const uint32_t rr=(c>>4)&15, gg=c&15, bb=(c>>8)&15;
            lut[i]=(uint16_t)((rr<<12)|((rr>>3)<<11)|(gg<<7)|((gg>>2)<<5)|(bb<<1)|(bb>>3));
         }
         uint16_t *d; int step;                                 /* first pixel and the step to the next one */
         switch(lynx_line_rot)
         {
            case 1:  d=base+(101-y);                     step=stride;  break;   /* turned left: column 101-y, top down */
            case 2:  d=base+(SCREEN_WIDTH-1)*stride+y;   step=-stride; break;   /* turned right: column y, bottom up */
            default: d=base+y*stride;                    step=1;       break;
         }
         if(mDISPCTL_Flip) { d+=step*(SCREEN_WIDTH-1); step=-step; }
         if(step==1 && !((uintptr_t)d&3))
         {
            uint32_t *d32=(uint32_t *)d;                        /* two pixels per 32-bit store */
            for(int x=0;x<SCREEN_WIDTH/2;x++)
            {
               const uint32_t s=r[x];
               d32[x]=lut[s>>4]|((uint32_t)lut[s&15]<<16);
            }
         }
         else
         {
            for(int x=0;x<SCREEN_WIDTH/2;x++)
            {
               const uint32_t s=r[x];
               d[0]=lut[s>>4];
               d[step]=lut[s&15];
               d+=2*step;
            }
         }
      }
      mpDisplayCurrent+=mDisplayPitch;
   }
   return work_done;   // Stop any further line rendering
