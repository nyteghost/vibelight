#pragma once

namespace vibelight {
// Highest bitrate a host profile may store (kbps).
constexpr int MaxProfileBitrateKbps = 150000;
constexpr int MinProfileBitrateKbps = 500;

// Explicit per-host overrides. Other settings continue to inherit global defaults.
struct HostProfile {
    int width = 1920;
    int height = 1080;
    int fps = 60;
    int bitrateKbps = 20000;
    bool adaptiveBitrate = false;
    int yuv444 = -1;  // -1 inherits the global setting, 0 is standard color, 1 is full color.
    int vrrMode = -1; // -1 inherits the global setting, else StreamingPreferences::VrrLatencyMode.

    bool valid() const {
        return width >= 256 && width <= 8192 && height >= 256 && height <= 8192 &&
               fps >= 10 && fps <= 9999 && bitrateKbps >= MinProfileBitrateKbps && bitrateKbps <= MaxProfileBitrateKbps &&
               yuv444 >= -1 && yuv444 <= 1 && vrrMode >= -1 && vrrMode <= 2;
    }
};

enum class QualityPreset { Gaming, Balanced, Quality };

// Starting points, not measured optima. The caller picks the bitrate for the result.
constexpr HostProfile presetProfile(QualityPreset preset, HostProfile profile, int refreshHz) {
    const bool gaming = preset == QualityPreset::Gaming;
    const bool quality = preset == QualityPreset::Quality;
    profile.fps = !gaming || refreshHz < 60 ? 60 : refreshHz > 120 ? 120 : refreshHz;
    profile.yuv444 = quality ? 1 : 0;
    profile.vrrMode = gaming ? 2 : quality ? 0 : 1;
    return profile;
}
}
