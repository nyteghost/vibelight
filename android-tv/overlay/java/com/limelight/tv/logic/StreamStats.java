package com.limelight.tv.logic;

import java.util.Arrays;
import java.util.List;
import java.util.Locale;

/** One measured window of the running stream. NaN or a negative number means "not measured", never zero. */
public final class StreamStats {
    public final int targetFps, rttMs, rttVarianceMs, kbps;
    public final double receivedFps, renderedFps, lossPercent, decodeMs, hostMs;

    public StreamStats(int targetFps, double receivedFps, double renderedFps, double lossPercent, int rttMs, int rttVarianceMs,
                       double decodeMs, double hostMs, int kbps) {
        this.targetFps = targetFps; this.receivedFps = receivedFps; this.renderedFps = renderedFps; this.lossPercent = lossPercent;
        this.rttMs = rttMs; this.rttVarianceMs = rttVarianceMs; this.decodeMs = decodeMs; this.hostMs = hostMs; this.kbps = kbps;
    }

    private static boolean known(double v) { return !Double.isNaN(v) && !Double.isInfinite(v) && v >= 0; }

    private String loss() {
        if (lossPercent == 0) return "0%";
        return lossPercent < 0.1 ? "under 0.1%" : String.format(Locale.US, "%.1f%%", lossPercent);
    }

    /** One line for the corner of the screen. */
    public String compact() {
        StringBuilder s = new StringBuilder();
        if (known(receivedFps)) s.append(Math.round(receivedFps)).append(" FPS");
        if (rttMs >= 0) s.append(s.length() > 0 ? "  ·  " : "").append(rttMs).append(" ms network");
        if (known(lossPercent)) s.append(s.length() > 0 ? "  ·  " : "").append(loss()).append(" lost");
        return s.length() == 0 ? "Measuring…" : s.toString();
    }

    private static String line(String name, double v, String unit) {
        return name + ": " + (known(v) ? String.format(Locale.US, "%.1f", v) + unit : "not measured");
    }

    public List<String> lines() {
        return Arrays.asList(
                line("Frames received", receivedFps, " FPS"),
                line("Frames shown", renderedFps, " FPS"),
                "Lost on the network: " + (known(lossPercent) ? loss() : "not measured"),
                "Network round trip: " + (rttMs < 0 ? "not measured" : rttMs + " ms" + (rttVarianceMs >= 0 ? " (varies by " + rttVarianceMs + " ms)" : "")),
                line("TV decoding", decodeMs, " ms"),
                line("PC processing", hostMs, " ms"),
                line("Bitrate", kbps < 0 ? Double.NaN : kbps / 1000.0, " Mbps"));
    }

    /** Plain-language reading of the numbers, worst cause first. */
    public String verdict() {
        if (!known(receivedFps)) return "Measuring…";
        if (known(lossPercent) && lossPercent >= 1) return "The network is dropping data. A cable or a lower-bitrate preset should help.";
        if ((known(decodeMs) && decodeMs > 1000.0 / targetFps) || (known(renderedFps) && renderedFps < receivedFps * 0.85))
            return "This TV is struggling to decode in time. Try a lower resolution or frame rate.";
        if (receivedFps < targetFps * 0.7) return "The PC is sending few frames. That is normal for a still picture, or the game is running slowly.";
        if (rttMs >= 30) return "The network round trip is long, so controls may feel delayed.";
        return "Running well.";
    }
}
