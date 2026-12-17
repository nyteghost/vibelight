#pragma once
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
}
