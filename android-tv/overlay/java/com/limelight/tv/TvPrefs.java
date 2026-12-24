package com.limelight.tv;

import android.content.Context;
import android.content.SharedPreferences;
import android.preference.PreferenceManager;

import com.limelight.preferences.PreferenceConfiguration;
import com.limelight.tv.logic.QualityPreset;
import com.limelight.tv.logic.RecentGames;

import java.util.List;

/** Vibelight preference helpers, all on the core's own keys. */
public final class TvPrefs {
    private TvPrefs() {}

    public static final String KEY_RECENT_GAMES = "vibe_recent_games";
    public static final String KEY_LAST_HOST = "vibe_last_host";
    static final String RESOLUTION = "list_resolution", FPS = "list_fps", BITRATE = "seekbar_bitrate_kbps", PACING = "frame_pacing",
            LABEL = "vibe_tv_profile";

    public static SharedPreferences get(Context c) { return PreferenceManager.getDefaultSharedPreferences(c); }

    static String resolution(Context c) { return get(c).getString(RESOLUTION, "1280x720"); }

    private static int maxFps(Context c) {
        try {
            String[] wh = resolution(c).split("x");
            return TvDevice.maxFps(c, Integer.parseInt(wh[0]), Integer.parseInt(wh[1]));
        } catch (RuntimeException unknownResolution) {
            return 60;
        }
    }

    private static int defaultKbps(Context c, int fps) {
        try {
            return PreferenceConfiguration.getDefaultBitrate(resolution(c), String.valueOf(fps));
        } catch (RuntimeException unknownResolution) {
            return 20000;
        }
    }

    static int fpsFor(Context c, QualityPreset p) { return p.fps(maxFps(c)); }

    static int kbpsFor(Context c, QualityPreset p) { return p.kbps(defaultKbps(c, fpsFor(c, p))); }

    /** Sets frame rate, bitrate and pacing for the next stream. Resolution, HDR and codec keep their values. */
    public static boolean applyPreset(Context c, QualityPreset p) {
        return get(c).edit().putString(FPS, String.valueOf(fpsFor(c, p))).putInt(BITRATE, kbpsFor(c, p))
                .putString(PACING, p.pacing).putString(LABEL, p.label)
                .remove("vibe_undo_bitrate").remove("vibe_applied_bitrate").commit();
    }

    /** The preset the current settings equal, or null when they were edited by hand. */
    public static QualityPreset preset(Context c) {
        SharedPreferences p = get(c);
        int max = maxFps(c), fps;
        try {
            fps = Integer.parseInt(p.getString(FPS, "60"));
        } catch (NumberFormatException e) {
            return null;
        }
        return QualityPreset.match(fps, p.getInt(BITRATE, 0), p.getString(PACING, "latency"), max,
                defaultKbps(c, 60), defaultKbps(c, QualityPreset.GAMING.fps(max)));
    }

    /** For example "Balanced", or "Custom" for hand-edited settings. */
    public static String presetLabel(Context c) {
        QualityPreset p = preset(c);
        return p == null ? "Custom" : p.label;
    }

    /** For example "4K · 60 FPS · 80 Mbps". */
    public static String streamSummary(Context c) {
        String res = resolution(c);
        String size = res.endsWith("x2160") ? "4K" : res.contains("x") ? res.substring(res.indexOf('x') + 1) + "p" : res;
        return size + " · " + get(c).getString(FPS, "60") + " FPS · " + get(c).getInt(BITRATE, 0) / 1000 + " Mbps";
    }

    public static List<RecentGames.Entry> recent(Context c) {
        return RecentGames.decode(get(c).getString(KEY_RECENT_GAMES, ""));
    }

    public static String lastHost(Context c) { return get(c).getString(KEY_LAST_HOST, null); }

    public static void setLastHost(Context c, String uuid) {
        if (uuid != null) get(c).edit().putString(KEY_LAST_HOST, uuid).apply();
    }
}
