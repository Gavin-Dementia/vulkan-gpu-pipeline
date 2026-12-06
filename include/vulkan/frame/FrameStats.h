#pragma once

#include <array>
#include <cstdint>

// Per-frame readback statistics, owned by FrameRenderer (VulkanContext
// split step 1 - docs/TECHNICAL_NOTES.md section 51). Written by
// FrameRenderer::readbackFrameStats() after the frame slot's fence wait,
// read by the ImGui "GPU Culling Stats" window during the same frame.

struct FrameStats
{
    // GPU timing (ms), read back from the previous use of the current
    // frame slot's timestamp query pool - see FrameRenderer::drawFrame().
    // graphicsMs covers GeometryPass + ImGuiPass combined (not split
    // further - ImGui's own cost isn't worth a 5th timestamp marker).
    struct GpuTiming
    {
        float cullingMs    = 0.0f;
        float rayTracingMs = 0.0f;   // Phase 24 - ~0 whenever the RT pass is skipped
        float shadowMs   = 0.0f;
        float graphicsMs = 0.0f;
        float totalMs    = 0.0f;
    };

    // Per-LOD visible instance counts from the fine culling pass.
    std::array<uint32_t, 3> visibleCount{};

    // Coarse-pass cluster counts (out of VulkanContext::CLUSTER_COUNT).
    uint32_t clusterVisibleCamera = 0;
    uint32_t clusterVisibleLight  = 0;

    GpuTiming gpu;
};
