package com.limelight.tv;

import android.content.Context;
import android.hardware.display.DisplayManager;
import android.media.MediaCodecInfo;
import android.media.MediaCodecList;
import android.net.ConnectivityManager;
import android.net.NetworkCapabilities;
import android.os.Build;
import android.view.Display;

import com.limelight.nvstream.http.ComputerDetails;
import com.limelight.tv.logic.NetworkPlace;

import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;

/** What Android reports about this TV box. Advertised capabilities, not measurements. */
final class TvDevice {
    private TvDevice() {}

    private static final Map<String, Boolean> DECODES = new ConcurrentHashMap<>();

    /** True for Ethernet, false for Wi-Fi, null when Android names neither. */
    static Boolean wired(Context c) {
        ConnectivityManager cm = (ConnectivityManager) c.getSystemService(Context.CONNECTIVITY_SERVICE);
        NetworkCapabilities caps = cm == null ? null : cm.getNetworkCapabilities(cm.getActiveNetwork());
        if (caps == null) return null;
        if (caps.hasTransport(NetworkCapabilities.TRANSPORT_ETHERNET)) return true;
        return caps.hasTransport(NetworkCapabilities.TRANSPORT_WIFI) ? false : null;
    }

    static String networkLabel(Context c, ComputerDetails h) {
        return NetworkPlace.of(h == null || h.activeAddress == null ? null : h.activeAddress.address).label(wired(c));
    }

    private static Display display(Context c) {
        return ((DisplayManager) c.getSystemService(Context.DISPLAY_SERVICE)).getDisplay(Display.DEFAULT_DISPLAY);
    }

    static int displayHeight(Context c) {
        int best = 0;
        for (Display.Mode m : display(c).getSupportedModes()) best = Math.max(best, Math.min(m.getPhysicalHeight(), m.getPhysicalWidth()));
        return best;
    }

    /** Fastest refresh rate that both a display mode and a decoder offer at this stream size, or 60. */
    static int maxFps(Context c, int width, int height) {
        int best = 60;
        for (Display.Mode m : display(c).getSupportedModes()) {
            int hz = Math.round(m.getRefreshRate());
            if (hz > best && Math.min(m.getPhysicalHeight(), m.getPhysicalWidth()) >= height && decodes(width, height, Math.min(120, hz))) best = hz;
        }
        return best;
    }

    /** Whether an HEVC or H.264 decoder advertises this mode. */
    static boolean decodes(int w, int h, int fps) {
        return DECODES.computeIfAbsent(w + "x" + h + "@" + fps, k -> {
            for (MediaCodecInfo info : new MediaCodecList(MediaCodecList.REGULAR_CODECS).getCodecInfos()) {
                if (info.isEncoder()) continue;
                for (String t : info.getSupportedTypes()) {
                    if (!t.equalsIgnoreCase("video/hevc") && !t.equalsIgnoreCase("video/avc")) continue;
                    MediaCodecInfo.VideoCapabilities v = info.getCapabilitiesForType(t).getVideoCapabilities();
                    if (v != null && v.areSizeAndRateSupported(w, h, fps)) return true;
                }
            }
            return false;
        });
    }

    /** Whether the TV says it can switch to its low-delay picture mode by itself. */
    static boolean supportsGameMode(Context c) {
        return Build.VERSION.SDK_INT >= 30 && display(c).isMinimalPostProcessingSupported();
    }
}
