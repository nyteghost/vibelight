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
}
