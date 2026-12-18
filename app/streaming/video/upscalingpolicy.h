#pragma once
#include <cstdint>
namespace vibelight {
enum class UpscalingMode { Off, Quality, Sharp };
inline UpscalingMode upscalingMode(int requested, int sourceWidth, int sourceHeight,
                                  int outputWidth, int outputHeight, bool hdr)
{
    if (hdr || sourceWidth <= 0 || sourceHeight <= 0 ||
        outputWidth < sourceWidth || outputHeight < sourceHeight ||
        (outputWidth == sourceWidth && outputHeight == sourceHeight))
        return UpscalingMode::Off;
    return requested == 1 ? UpscalingMode::Quality :
           requested == 2 ? UpscalingMode::Sharp : UpscalingMode::Off;
}

// Guardrails for the initial optional external shader experiment.
inline bool neuralUpscalingEligible(int sw, int sh, int dw, int dh, int fps)
{
    return sw > 0 && sh > 0 && sw <= 1920 && sh <= 1080 &&
           fps > 0 && fps <= 60 && dw >= sw && dh >= sh &&
           (dw > sw || dh > sh) && dw <= sw * 2 && dh <= sh * 2;
}

// First native compute experiment: meaningful enlargement in both axes,
// no HDR or unsupported preference, and the existing source/FPS bounds.
inline bool tinyNeuralEligible(int sw, int sh, int dw, int dh, int fps, bool hdr, int mode)
{
    return !hdr && (mode == 1 || mode == 2) &&
           neuralUpscalingEligible(sw, sh, dw, dh, fps) &&
           dw * 10 >= sw * 13 && dh * 10 >= sh * 13;
}

// Session-local, one-way fallback. CPU submission wall time and recent GPU
// pass estimates are different measurements; never add them together or
// substitute a missing GPU sample with zero.
class NeuralUpscalingBudget {
public:
    enum class Reason { WithinBudget, Submission, GpuPassEstimate };
    Reason observe(int fps, uint64_t submissionUs, uint64_t gpuEstimateUs,
                   bool gpuEstimateComplete)
    {
        if (m_Reason != Reason::WithinBudget || fps <= 0 || fps > 60) return m_Reason;
        if (m_Warmup < 30) { ++m_Warmup; return m_Reason; }
        const uint64_t period = 1000000u / unsigned(fps);
        const bool cpuHigh = submissionUs > period * 35 / 100;
        const bool gpuHigh = gpuEstimateComplete && gpuEstimateUs > period / 2;
        m_CpuHigh = cpuHigh ? m_CpuHigh + 1 : 0;
        m_GpuHigh = gpuHigh ? m_GpuHigh + 1 : 0;
        if (m_CpuHigh >= 12) m_Reason = Reason::Submission;
        else if (m_GpuHigh >= 12) m_Reason = Reason::GpuPassEstimate;
        return m_Reason;
    }
    void interrupt() { m_Warmup = m_CpuHigh = m_GpuHigh = 0; }
private:
    unsigned m_Warmup = 0, m_CpuHigh = 0, m_GpuHigh = 0;
    Reason m_Reason = Reason::WithinBudget;
};
}
