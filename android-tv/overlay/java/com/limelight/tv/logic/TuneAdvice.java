package com.limelight.tv.logic;

import java.util.ArrayList;
import java.util.List;

/** Suggested settings from what was measured on this TV. Only a suggestion: the person applies it. */
public final class TuneAdvice {
    private static final int DEFAULT_4K60_KBPS = 80000;

    public final String resolution;
    public final QualityPreset preset;
    /** Highest bitrate the measured network should carry, 0 for no limit. */
    public final int maxKbps;
    private final List<String> reasons;

    private TuneAdvice(String resolution, QualityPreset preset, int maxKbps, List<String> reasons) {
        this.resolution = resolution; this.preset = preset; this.maxKbps = maxKbps; this.reasons = reasons;
    }

    public String reasons() { return String.join("\n", reasons); }

    /**
     * @param mbps measured download from the PC, negative when not measured
     * @param decodes4k whether the decoder says it handles 4K at 60; ignored unless {@code decoderChecked}
     */
    public static TuneAdvice of(boolean wired, double mbps, int displayHeight, boolean decodes4k, boolean decoderChecked) {
        List<String> why = new ArrayList<>();
        boolean measured = mbps >= 0;
        // Use at most 40% of the measured speed, so normal swings do not reach the stream.
        long safeKbps = measured ? Math.round(mbps * 400) : Long.MAX_VALUE;
        boolean slow = safeKbps < DEFAULT_4K60_KBPS;

        String link = wired ? "Wired connection" : "Wi-Fi connection";
        why.add(measured ? link + ": " + Math.round(mbps) + " Mbps from your PC." : link + ". The speed wasn't measured.");
        why.add(displayHeight >= 2160 ? "The TV shows 4K." : "The TV is set to " + displayHeight + "p.");
        why.add(!decoderChecked ? "The video decoder couldn't be checked." : decodes4k ? "The video decoder handles 4K at 60 FPS." : "The video decoder doesn't report 4K at 60 FPS.");

        boolean uhd = displayHeight >= 2160 && decoderChecked && decodes4k && !slow && (measured || wired);
        QualityPreset preset = safeKbps < DEFAULT_4K60_KBPS / 2 ? QualityPreset.GAMING : QualityPreset.BALANCED;
        int max = slow ? (int) Math.max(QualityPreset.MIN_KBPS, safeKbps) : 0;
        if (slow) why.add("Bitrate kept to " + max / 1000 + " Mbps to leave room on this network.");
        return new TuneAdvice(uhd ? "3840x2160" : "1920x1080", preset, max, why);
    }
}
