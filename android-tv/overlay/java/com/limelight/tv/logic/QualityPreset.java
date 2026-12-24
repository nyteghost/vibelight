package com.limelight.tv.logic;

/** Named picture/timing choices, matching the desktop client. Resolution, HDR and codec are never part of one. */
public enum QualityPreset {
    GAMING("Gaming", "Lowest delay", "latency", 75),
    BALANCED("Balanced", "Good for most games", "balanced", 100),
    QUALITY("Quality", "Best picture, slightly more delay", "smoothness", 125);

    public static final int MIN_KBPS = 5000, MAX_KBPS = 150000;

    public final String label, detail, pacing;
    private final int percent;

    QualityPreset(String label, String detail, String pacing, int percent) {
        this.label = label; this.detail = detail; this.pacing = pacing; this.percent = percent;
    }

    /** Frame rate for a TV whose fastest usable mode is {@code maxFps} (0 when unknown). */
    public int fps(int maxFps) { return this == GAMING ? Math.max(60, Math.min(120, maxFps)) : 60; }

    /** Bitrate, given the core's default for the chosen resolution at this preset's frame rate. */
    public int kbps(int defaultKbps) {
        return (int) Math.max(MIN_KBPS, Math.min(MAX_KBPS, (long) defaultKbps * percent / 100));
    }

    /** The preset these settings equal, or null when they were edited by hand. */
    public static QualityPreset match(int fps, int kbps, String pacing, int maxFps, int default60Kbps, int defaultGamingKbps) {
        for (QualityPreset p : values()) {
            if (p.fps(maxFps) == fps && p.pacing.equals(pacing) && p.kbps(p == GAMING ? defaultGamingKbps : default60Kbps) == kbps) return p;
        }
        return null;
    }
}
