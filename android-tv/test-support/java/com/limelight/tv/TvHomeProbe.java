package com.limelight.tv;

import android.app.Activity;
import android.app.Instrumentation;
import android.content.Intent;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.Shader;
import android.os.Bundle;
import android.os.SystemClock;
import android.view.View;
import android.view.ViewGroup;
import android.widget.TextView;

import com.limelight.computers.ComputerDatabaseManager;
import com.limelight.nvstream.http.ComputerDetails;
import com.limelight.tv.logic.RecentGames;

import java.io.File;
import java.io.FileOutputStream;
import java.util.ArrayList;
import java.util.List;

/**
 * Debug-only home screen checks with one saved PC that never answers and made-up recent
 * games with drawn placeholder art. No PC, pairing or streaming is simulated.
 */
public final class TvHomeProbe extends Instrumentation {
    private static final String UUID = "home-probe-host";
    private File dir;

    @Override public void onCreate(Bundle args) { super.onCreate(args); start(); }

    private void check(boolean ok, String what) { if (!ok) throw new AssertionError(what); }

    private void save(Bitmap b, File f) throws Exception {
        try (FileOutputStream out = new FileOutputStream(f)) { b.compress(Bitmap.CompressFormat.PNG, 100, out); }
    }

    private void shot(String name) throws Exception {
        waitForIdleSync(); SystemClock.sleep(400);
        Bitmap b = getUiAutomation().takeScreenshot();
        if (b != null) save(b, new File(dir, name + ".png"));
    }

    private View find(View v, String text) {
        if (v instanceof TextView && v.isShown() && ((TextView) v).getText().toString().contains(text)) return v;
        if (v instanceof ViewGroup) for (int i = 0; i < ((ViewGroup) v).getChildCount(); i++) {
            View f = find(((ViewGroup) v).getChildAt(i), text);
            if (f != null) return f;
        }
        return null;
    }

    private View waitFor(Activity a, String text, long ms) {
        final View[] f = {null};
        for (long end = SystemClock.uptimeMillis() + ms; SystemClock.uptimeMillis() < end && f[0] == null; SystemClock.sleep(200))
            runOnMainSync(() -> f[0] = find(a.getWindow().getDecorView(), text));
        return f[0];
    }

    private void art(int app, int from, int to) throws Exception {
        Bitmap b = Bitmap.createBitmap(300, 400, Bitmap.Config.ARGB_8888);
        Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
        p.setShader(new LinearGradient(0, 0, 300, 400, from, to, Shader.TileMode.CLAMP));
        Canvas c = new Canvas(b);
        c.drawRect(0, 0, 300, 400, p);
        p.setShader(null); p.setColor(0x55FFFFFF);
        c.drawCircle(210, 130, 70, p);
        File cache = new File(getTargetContext().getCacheDir(), "vibe-art");
        //noinspection ResultOfMethodCallIgnored
        cache.mkdirs();
        save(b, new File(cache, UUID + "-" + app));
    }

    @Override public void onStart() {
        Bundle result = new Bundle();
        int code = Activity.RESULT_CANCELED;
        ComputerDatabaseManager db = new ComputerDatabaseManager(getTargetContext());
        ComputerDetails pc = new ComputerDetails();
        pc.uuid = UUID; pc.name = "Probe PC"; pc.macAddress = "02:00:00:00:00:01";
        pc.manualAddress = new ComputerDetails.AddressTuple("127.0.0.1", 9);
        try {
            dir = new File(getTargetContext().getFilesDir(), "probe");
            //noinspection ResultOfMethodCallIgnored
            dir.mkdirs();
            TvPreferences.initialize(getTargetContext());
            check(db.updateComputer(pc), "could not save the probe PC");
            List<RecentGames.Entry> r = new ArrayList<>();
            String[] names = {"Desktop", "Pixel Kart", "Deep Harbor", "Starfall Odyssey"};
            int[][] colors = {{0xFF1E3A5F, 0xFF64748B}, {0xFFEA580C, 0xFFFACC15}, {0xFF0F766E, 0xFF22D3EE}, {0xFF4C1D95, 0xFFF472B6}};
            for (int i = 0; i < names.length; i++) {
                r = RecentGames.record(r, UUID, i + 1, names[i], System.currentTimeMillis() - (names.length - i) * 3_600_000L);
                art(i + 1, colors[i][0], colors[i][1]);
            }
            TvPrefs.get(getTargetContext()).edit().putString(TvPrefs.KEY_RECENT_GAMES, RecentGames.encode(r)).commit();

            final Activity a = startActivitySync(new Intent(getTargetContext(), TvLauncherActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
            check(waitFor(a, "Continue on Probe PC", 10000) != null, "home did not open on the last game");
            check(waitFor(a, "Starfall Odyssey", 1000) != null, "newest game is not the one offered");
            check(waitFor(a, "Pixel Kart", 1000) != null && waitFor(a, "Recent games", 1000) != null, "recent games missing");
            final View play = waitFor(a, "Wake and play", 20000);
            check(play != null, "an unreachable PC with a MAC address does not offer to wake");
            final View[] focus = {null};
            runOnMainSync(() -> focus[0] = a.getCurrentFocus());
            check(focus[0] == play, "Play is not focused first");
            shot("10-home");
            runOnMainSync(play::performClick);
            check(waitFor(a, "Waking Probe PC", 3000) != null, "waiting screen missing");
            shot("11-home-waking");
            final View cancel = waitFor(a, "Cancel", 1000);
            runOnMainSync(cancel::performClick);
            check(waitFor(a, "Continue on Probe PC", 2000) != null, "Cancel did not return to the home screen");
            final View quality = waitFor(a, "Preset:", 1000);
            runOnMainSync(quality::performClick);
            shot("12-home-quality");
            sendKeyDownUpSync(android.view.KeyEvent.KEYCODE_BACK);
            runOnMainSync(a::finish);
            waitForIdleSync();
            result.putString("stream", "Home checks passed: continue, recent games, wake screen and cancel. No PC was simulated.");
            code = Activity.RESULT_OK;
        } catch (Throwable error) {
            try { shot("failure-home"); } catch (Exception ignored) { /* evidence only */ }
            result.putString("stream", android.util.Log.getStackTraceString(error));
        } finally {
            db.deleteComputer(pc);
            db.close();
            TvPrefs.get(getTargetContext()).edit().remove(TvPrefs.KEY_RECENT_GAMES).commit();
        }
        finish(code, result); // Ends the process, so it comes after the cleanup
    }
}
