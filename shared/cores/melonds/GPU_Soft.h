/*
    Copyright 2016-2026 melonDS team

    This file is part of melonDS.

    melonDS is free software: you can redistribute it and/or modify it under
    the terms of the GNU General Public License as published by the Free
    Software Foundation, either version 3 of the License, or (at your option)
    any later version.

    melonDS is distributed in the hope that it will be useful, but WITHOUT ANY
    WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
    FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.

    You should have received a copy of the GNU General Public License along
    with melonDS. If not, see http://www.gnu.org/licenses/.
*/

#ifndef GPU_SOFT_H
#define GPU_SOFT_H

#include "GPU.h"
#include "GPU2D_Soft.h"
#include "GPU3D_Soft.h"

namespace melonDS
{

class SoftRenderer : public Renderer
{
public:
    explicit SoftRenderer(melonDS::NDS& nds);
    ~SoftRenderer() override;
    bool Init() override { return true; }
    void Reset() override;
    void Stop() override;

    void PreSavestate() override;
    void PostSavestate() override;

    void SetRenderSettings(RendererSettings& settings) override;

    void DrawScanline(u32 line) override;
    void DrawSprites(u32 line) override;

    void VBlank() override {};
    void VBlankEnd() override {};

    void AllocCapture(u32 bank, u32 start, u32 len) override {};
    void SyncVRAMCapture(u32 bank, u32 start, u32 len, bool complete) override {};

    bool GetFramebuffers(void** top, void** bottom) override;

private:
    friend class SoftRenderer2D;
    friend class SoftRenderer3D;

    u32* Framebuffer[2][2];

    u32* Output3D;
    alignas(8) u32 Output2D[2][256];

    void DrawScanlineA(u32 line, u32* dst);
    void DrawScanlineB(u32 line, u32* dst);

    void DoCapture(u32 line);

    void ApplyMasterBrightness(u16 regval, u32* dst);
    void ExpandColor(u32* dst);

    /* HN: engine B (the other screen) is composed on a core-1 worker while this thread does engine A + 3D
       + capture for the same scanline; joined before StartHBlank goes on, so no emulated state changes
       while both run. Off: hn_2d_thread = false (/sd/config/nds_2dthread.txt "0"). */
    Platform::Thread* HnThr2D = nullptr;
    Platform::Semaphore* HnSemGo = nullptr;
    std::atomic<bool> HnDone{false};      /* worker -> main: set when engine B's line is drawn (main spins: it has nothing else to do) */
    volatile bool HnQuit = false;
    bool HnBPending = false;
    u32 HnLine = 0, HnSprLine = 0;
    u32* HnDstB = nullptr;
    void HnDrawB(u32 line, u32* dst);
    void HnJoinB();
    void HnWorker();
    void HnAdapt();
    bool HnUseW = true;                   /* adaptive: worker (true) or inline for this frame */
    int64_t HnWinW = 0, HnWinO = 0;       /* window: B work us / hand-off cost us (post + wait) */
    int64_t HnOLast = 0;                  /* hand-off cost per frame in the last worker window */
    int HnWinFrames = 0, HnInlineWins = 0;
};

}

#endif // GPU_SOFT_H
