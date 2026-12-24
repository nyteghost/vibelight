package com.limelight.tv;

import android.app.Activity;
import android.app.Dialog;
import android.content.SharedPreferences;
import android.widget.LinearLayout;
import android.widget.TextView;

import com.limelight.binding.PlatformBinding;
import com.limelight.nvstream.http.ComputerDetails;
import com.limelight.nvstream.http.HostHttpResponseException;
import com.limelight.nvstream.http.NvHTTP;
import com.limelight.tv.logic.HostStatus;
import com.limelight.tv.logic.QualityPreset;
import com.limelight.tv.logic.TuneAdvice;
import com.limelight.tv.ui.RingView;
import com.limelight.tv.ui.Vibe;
import com.limelight.tv.ui.VibeDialog;
import com.limelight.utils.ServerHelper;

import java.io.FileNotFoundException;
import java.util.concurrent.atomic.AtomicBoolean;

/** The quality picker and "Tune for this TV". Settings change only when the person chooses. */
final class TvQuality {
    private TvQuality() {}

    static void choose(Activity a, HostService service, String uuid, Runnable changed) {
        LinearLayout list = Vibe.column(a, 10);
        final Dialog[] d = new Dialog[1];
        QualityPreset current = TvPrefs.preset(a);
        TextView focus = null;
        for (QualityPreset p : QualityPreset.values()) {
            TextView b = Vibe.button(a, (p == current ? "✓  " : "") + describe(a, p), p == current, v -> {
                TvPrefs.applyPreset(a, p);
                d[0].dismiss();
                changed.run();
            });
            list.addView(b, new LinearLayout.LayoutParams(-1, -2));
            if (focus == null || p == current) focus = b;
        }
        d[0] = VibeDialog.show(a, "Streaming quality", "Now: " + TvPrefs.streamSummary(a) + (current == null ? " (custom)" : "")
                        + ". A preset sets frame rate, bitrate and smoothness for the next stream.", list,
                new VibeDialog.Choice("Tune for this TV", false, () -> tune(a, service, uuid, changed)),
                new VibeDialog.Choice("Close", false, null));
        focus.post(focus::requestFocus);
    }

    static String describe(Activity a, QualityPreset p) {
        return p.label + " · " + TvPrefs.fpsFor(a, p) + " FPS · " + TvPrefs.kbpsFor(a, p) / 1000 + " Mbps";
    }

    /** The preferred PC when it can be measured, else any paired PC that is online. */
    private static ComputerDetails measurable(HostService service, String uuid) {
        ComputerDetails preferred = service.hosts().get(uuid);
        if (preferred != null && TvLauncherActivity.statusOf(preferred).canOpenLibrary) return new ComputerDetails(preferred);
        for (ComputerDetails h : service.hosts().values()) if (TvLauncherActivity.statusOf(h).canOpenLibrary) return new ComputerDetails(h);
        return null;
    }

    static void tune(Activity a, HostService service, String uuid, Runnable changed) {
        final ComputerDetails host = measurable(service, uuid);
        final String uniqueId = service.binder() == null ? null : service.binder().getUniqueId();
        LinearLayout box = Vibe.column(a, 0);
        box.addView(new RingView(a), new LinearLayout.LayoutParams(Vibe.dp(a, 56), Vibe.dp(a, 56)));
        final AtomicBoolean stop = new AtomicBoolean();
        final Dialog d = VibeDialog.show(a, "Checking this TV…", "Testing the network to your PC for about three seconds, then the video decoder and display. Nothing changes until you choose.",
                box, new VibeDialog.Choice("Cancel", false, null));
        d.setOnDismissListener(x -> stop.set(true));
        new Thread(() -> {
            double mbps = -1;
            String note = null;
            if (host == null || uniqueId == null) note = "No paired PC is online, so the network speed wasn't tested.";
            else try {
                mbps = new NvHTTP(ServerHelper.getCurrentAddressFromComputer(host), host.httpsPort, uniqueId, host.serverCert,
                        PlatformBinding.getCryptoProvider(a)).vibeDownloadMbps(stop);
            } catch (FileNotFoundException e) {
                note = host.name + " doesn't offer a speed test. Vibebeam does.";
            } catch (HostHttpResponseException e) {
                note = e.getErrorCode() == 409 ? "Someone is streaming from " + host.name + ", so its speed test is off." : host.name + " refused the speed test (" + e.getErrorCode() + ").";
            } catch (Exception e) {
                note = "The speed test failed: " + (e.getMessage() == null ? e.getClass().getSimpleName() : e.getMessage());
            }
            boolean decoderChecked = true, uhd = false;
            try {
                uhd = TvDevice.decodes(3840, 2160, 60);
            } catch (RuntimeException e) {
                decoderChecked = false;
            }
            final TuneAdvice advice = TuneAdvice.of(Boolean.TRUE.equals(TvDevice.wired(a)), mbps, TvDevice.displayHeight(a), uhd, decoderChecked);
            final String extra = note;
            a.runOnUiThread(() -> {
                if (stop.get() || a.isFinishing() || a.isDestroyed()) return;
                d.dismiss();
                suggest(a, advice, extra, changed);
            });
        }).start();
    }

    private static void suggest(Activity a, TuneAdvice advice, String note, Runnable changed) {
        final SharedPreferences p = TvPrefs.get(a);
        final String res = TvPrefs.resolution(a), fps = p.getString(TvPrefs.FPS, "60"), pacing = p.getString(TvPrefs.PACING, "latency"), label = p.getString(TvPrefs.LABEL, "");
        final int kbps = p.getInt(TvPrefs.BITRATE, 0);
        String why = advice.reasons() + (note == null ? "" : "\n" + note)
                + (TvDevice.supportsGameMode(a) ? "\nYour TV can switch to its game mode by itself." : "\nYour TV doesn't report automatic game mode, so turn its game mode on yourself.");
        String size = advice.resolution.endsWith("2160") ? "4K" : "1080p";
        String limit = advice.maxKbps > 0 ? ", at most " + advice.maxKbps / 1000 + " Mbps" : "";
        VibeDialog.show(a, "Suggested: " + size + ", " + advice.preset.label + limit, why,
                new VibeDialog.Choice("Keep my settings", false, null),
                new VibeDialog.Choice("Use this", true, () -> {
                    p.edit().putString(TvPrefs.RESOLUTION, advice.resolution).commit();
                    TvPrefs.applyPreset(a, advice.preset);
                    if (advice.maxKbps > 0 && p.getInt(TvPrefs.BITRATE, 0) > advice.maxKbps) p.edit().putInt(TvPrefs.BITRATE, advice.maxKbps).commit();
                    changed.run();
                    VibeDialog.show(a, "Settings changed", "The next stream uses " + TvPrefs.streamSummary(a) + ".",
                            new VibeDialog.Choice("Undo", false, () -> {
                                p.edit().putString(TvPrefs.RESOLUTION, res).putString(TvPrefs.FPS, fps).putInt(TvPrefs.BITRATE, kbps)
                                        .putString(TvPrefs.PACING, pacing).putString(TvPrefs.LABEL, label).commit();
                                changed.run();
                            }),
                            new VibeDialog.Choice("Done", true, null));
                }));
    }
}
