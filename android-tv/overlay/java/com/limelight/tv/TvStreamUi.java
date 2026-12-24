package com.limelight.tv;

import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.preference.PreferenceManager;
import android.view.Gravity;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;

import com.limelight.Game;
import com.limelight.binding.PlatformBinding;
import com.limelight.binding.input.ControllerHandler;
import com.limelight.nvstream.http.ComputerDetails;
import com.limelight.nvstream.http.NvHTTP;
import com.limelight.tv.logic.ConnectionStages;
import com.limelight.tv.logic.HostReason;
import com.limelight.tv.logic.NetworkPlace;
import com.limelight.tv.logic.PanelGeometry;
import com.limelight.tv.logic.QualityPreset;
import com.limelight.tv.logic.RecentGames;
import com.limelight.tv.logic.Reconnect;
import com.limelight.tv.logic.SettingsCatalog;
import com.limelight.tv.logic.StreamStats;
import com.limelight.tv.ui.RingView;
import com.limelight.tv.ui.Vibe;

import java.security.cert.CertificateFactory;
import java.security.cert.X509Certificate;
import java.io.ByteArrayInputStream;
import java.util.List;
import java.util.WeakHashMap;

/**
 * Vibelight's connection screen and in-stream side panel, hosted inside the
 * upstream Game activity through small checked hooks. Views only: no Compose in
 * the stream activity. When the panel is closed nothing here runs per frame.
 */
public final class TvStreamUi {
    private TvStreamUi() {}

    private static final WeakHashMap<Activity, TvStreamUi.Holder> HOLDERS = new WeakHashMap<>();
    private static final Handler UI = new Handler(Looper.getMainLooper());
    /** Which automatic attempt an intent is; absent for a stream the person started. */
    private static final String EXTRA_ATTEMPT = "vibe_reconnect_attempt";
    private static volatile boolean inputBlocked, statsWanted;

    /** Read by the patched ControllerHandler: no controller packets while the panel owns input. */
    public static boolean inputBlocked() { return inputBlocked; }

    private enum Page { MENU, HEALTH, QUALITY, CONFIRM_QUIT }

    static final class Holder {
        final Activity activity;
        final ConnectionStages stages;
        final String hostName, appName;
        FrameLayout connectView;
        RingView ring;
        LinearLayout stageList;
        TextView title, detail;
        LinearLayout actions;
        boolean connected, failed, finishedByUs;
        String hostMessage;
        FrameLayout panelRoot;
        LinearLayout panel;
        boolean panelOpen;
        Page page = Page.MENU;
        TextView readout, healthVerdict, healthLines;
        StreamStats stats;
        long connectedAt;
        boolean backDown;
        long lastHatMove;

        Holder(Activity a) {
            activity = a;
            Intent i = a.getIntent();
            hostName = nonEmpty(i.getStringExtra(Game.EXTRA_PC_NAME), "your PC");
            appName = nonEmpty(i.getStringExtra(Game.EXTRA_APP_NAME), "");
            stages = new ConnectionStages(appName);
        }
    }

    private static String nonEmpty(String s, String d) { return s == null || s.isEmpty() ? d : s; }

    private static Holder holder(Activity a) {
        synchronized (HOLDERS) { return HOLDERS.get(a); }
    }

    // ---------------------------------------------------------------- connection screen

    /** Replaces the upstream connection spinner. Called right after setContentView. */
    public static void attach(Activity a) {
        final Holder h = new Holder(a);
        synchronized (HOLDERS) { HOLDERS.put(a, h); }
        inputBlocked = false;
        Context c = a;
        FrameLayout root = new FrameLayout(c);
        root.setBackgroundColor(Vibe.BG);
        root.setClickable(true);
        LinearLayout col = Vibe.column(c, 18);
        col.setGravity(Gravity.CENTER_HORIZONTAL);
        h.ring = new RingView(c);
        col.addView(h.ring, new LinearLayout.LayoutParams(Vibe.dp(c, 132), Vibe.dp(c, 132)));
        h.title = Vibe.text(c, (attempt(h) > 0 ? "Reconnecting to " : "Connecting to ") + h.hostName, Vibe.H1, Vibe.TEXT, true);
        h.title.setGravity(Gravity.CENTER);
        col.addView(h.title);
        boolean pinned = a.getIntent().getByteArrayExtra(Game.EXTRA_SERVER_CERT) != null;
        h.detail = Vibe.text(c, (h.appName.isEmpty() ? "" : h.appName + "  ·  ")
                + (pinned ? "Paired · using this PC's saved certificate" : "Certificate not saved; pairing will be checked"), Vibe.BODY, Vibe.TEXT2, false);
        h.detail.setGravity(Gravity.CENTER);
        col.addView(h.detail);
        h.stageList = Vibe.column(c, 6);
        h.stageList.setPadding(Vibe.dp(c, 28), Vibe.dp(c, 18), Vibe.dp(c, 28), Vibe.dp(c, 18));
        h.stageList.setBackground(Vibe.rounded(c, Vibe.BG2, Vibe.OUTLINE, Vibe.RADIUS_DP, 1));
        col.addView(h.stageList, new LinearLayout.LayoutParams(Math.min(Vibe.dp(c, 680), contentWidth(c)), -2));
        h.actions = Vibe.row(c, 16);
        h.actions.setGravity(Gravity.CENTER);
        col.addView(h.actions, new LinearLayout.LayoutParams(-1, -2));
        root.addView(col, Vibe.frame(contentWidth(c), -2, Gravity.CENTER));
        h.connectView = root;
        a.addContentView(root, new ViewGroup.LayoutParams(-1, -1));
        renderStages(h);
        showConnectingActions(h);
        // A request only: a TV with automatic low-latency mode switches, others ignore it.
        if (Build.VERSION.SDK_INT >= 30 && prefs(a).getBoolean(SettingsCatalog.KEY_GAME_MODE, true)) a.getWindow().setPreferMinimalPostProcessing(true);
    }

    /** LinearLayout ignores match-parent children when sizing a wrap-content column, so give it a width. */
    private static int contentWidth(Context c) {
        int screen = c.getResources().getDisplayMetrics().widthPixels;
        return Math.min(Vibe.dp(c, 860), screen - Vibe.dp(c, 96));
    }

    private static void renderStages(Holder h) {
        Context c = h.activity;
        h.stageList.removeAllViews();
        for (ConnectionStages.Step s : h.stages.steps()) {
            String glyph; int color;
            switch (s.state) {
                case DONE: glyph = "✓"; color = Vibe.ACCENT2; break;
                case ACTIVE: glyph = "●"; color = Vibe.TEXT; break;
                case FAILED: glyph = "✕"; color = Vibe.ERROR; break;
                default: glyph = "○"; color = Vibe.TEXT2; break;
            }
            TextView t = Vibe.oneLine(c, glyph + "   " + s.label, Vibe.BODY, color, s.state == ConnectionStages.State.ACTIVE);
            h.stageList.addView(t);
        }
    }

    private static void showConnectingActions(final Holder h) {
        h.actions.removeAllViews();
        TextView cancel = Vibe.button(h.activity, "Cancel", false, v -> cancel(h));
        h.actions.addView(cancel);
        cancel.requestFocus();
    }

    private static void cancel(Holder h) {
        h.stages.invalidate();
        h.finishedByUs = true;
        h.activity.finish();
    }

    public static void stageStarting(Activity a, final String stage) {
        final Holder h = holder(a);
        if (h == null) return;
        final long gen = h.stages.generation();
        a.runOnUiThread(() -> {
            if (gen != h.stages.generation() || h.connected || h.failed) return;
            h.stages.starting(stage);
            renderStages(h);
        });
    }

    public static void stageComplete(Activity a, final String stage) {
        final Holder h = holder(a);
        if (h == null) return;
        final long gen = h.stages.generation();
        a.runOnUiThread(() -> {
            if (gen != h.stages.generation() || h.connected || h.failed) return;
            h.stages.complete(stage);
            renderStages(h);
        });
    }

    /** Stream is up: record truthful history and remove the connection screen. */
    public static void connectionStarted(final Activity a) {
        final Holder h = holder(a);
        recordRecent(a);
        if (h == null) return;
        a.runOnUiThread(() -> {
            if (h.failed) return;
            h.connected = true;
            h.connectedAt = SystemClock.elapsedRealtime();
            updateReadout(h);
            h.stages.connected();
            renderStages(h);
            h.ring.setMode(RingView.Mode.DONE);
            final View v = h.connectView;
            if (v == null) return;
            if (Vibe.reducedEffects(a)) removeView(v);
            else v.animate().alpha(0f).setDuration(220).withEndAction(() -> removeView(v)).start();
            h.connectView = null;
            refocusStream(a);
        });
    }

    private static void removeView(View v) {
        if (v.getParent() instanceof ViewGroup) ((ViewGroup) v.getParent()).removeView(v);
    }

    private static void recordRecent(Activity a) {
        Intent i = a.getIntent();
        String host = i.getStringExtra(Game.EXTRA_PC_UUID);
        int appId = i.getIntExtra(Game.EXTRA_APP_ID, 0);
        String name = i.getStringExtra(Game.EXTRA_APP_NAME);
        SharedPreferences p = PreferenceManager.getDefaultSharedPreferences(a);
        synchronized (TvStreamUi.class) {
            List<RecentGames.Entry> cur = RecentGames.decode(p.getString(TvPrefs.KEY_RECENT_GAMES, ""));
            p.edit().putString(TvPrefs.KEY_RECENT_GAMES, RecentGames.encode(RecentGames.record(cur, host, appId, name, System.currentTimeMillis()))).apply();
        }
    }

    /**
     * Keeps a message reported while connecting for the failure screen instead of a brief toast.
     * @return true when kept here
     */
    public static boolean hostMessage(Activity a, String message) {
        Holder h = holder(a);
        if (h == null || h.connected || h.failed || h.finishedByUs) return false;
        h.hostMessage = message;
        return true;
    }

    /**
     * Replaces the upstream failure dialog with an actionable screen. Text comes from
     * the core (stage, error code, port findings); nothing is guessed.
     * @return true when handled here
     */
    public static boolean failed(final Activity a, final String title, final String coreText, final String stage, final int errorCode) {
        final Holder h = holder(a);
        if (h == null || h.finishedByUs) return h != null;
        closePanel(h, false);
        h.failed = true;
        final String message = h.connected ? coreText : HostReason.describe(h.hostMessage, h.hostName, coreText);
        h.stages.failed(stage);
        if (h.connectView == null) {
            // Failure after the stream started: bring the screen back over the stream.
            attachFailureOnly(h);
        }
        updateReadout(h);
        renderStages(h);
        long ranFor = h.connectedAt == 0 ? -1 : SystemClock.elapsedRealtime() - h.connectedAt;
        int next = Reconnect.attemptAfter(attempt(h), ranFor, errorCode);
        if (next > 0 && prefs(a).getBoolean(SettingsCatalog.KEY_RECONNECT, true)) {
            countDown(h, next, () -> showFailure(h, title, message, stage));
            return true;
        }
        showFailure(h, title, message, stage);
        return true;
    }

    private static void showFailure(final Holder h, String title, String message, String stage) {
        final Activity a = h.activity;
        // The core's message can be long (port lists); keep the actions on screen by
        // collapsing the stage list (its failed step is named in the text) and the ring.
        h.stageList.setVisibility(View.GONE);
        h.ring.getLayoutParams().width = h.ring.getLayoutParams().height = Vibe.dp(a, 72);
        h.ring.requestLayout();
        h.ring.setMode(RingView.Mode.FAILED);
        h.title.setText(title);
        h.title.setTextColor(Vibe.ERROR);
        String label = stage == null ? "" : h.stages.describeStage(stage);
        String what = label.isEmpty() ? "" : "Stopped at: " + label + ".\n";
        h.detail.setText(what + message);
        h.actions.removeAllViews();
        TextView retry = Vibe.button(a, "Try again", true, v -> retry(h));
        h.actions.addView(retry);
        h.actions.addView(Vibe.button(a, "Back to PCs", false, v -> backToPcs(h)));
        retry.requestFocus();
    }

    // ---------------------------------------------------------------- automatic reconnect

    private static int attempt(Holder h) { return h.activity.getIntent().getIntExtra(EXTRA_ATTEMPT, 0); }

    private static SharedPreferences prefs(Context c) { return PreferenceManager.getDefaultSharedPreferences(c); }

    /** Waits, then asks the PC what is running before reconnecting. Cancel shows the original error. */
    private static void countDown(final Holder h, final int attempt, final Runnable giveUp) {
        final Activity a = h.activity;
        final long gen = h.stages.invalidate();
        h.stageList.setVisibility(View.GONE);
        h.ring.setMode(RingView.Mode.WORKING);
        h.title.setTextColor(Vibe.TEXT);
        h.title.setText("Reconnecting to " + h.hostName);
        h.actions.removeAllViews();
        TextView cancel = Vibe.button(a, "Cancel", false, v -> { h.stages.invalidate(); giveUp.run(); });
        h.actions.addView(cancel);
        cancel.requestFocus();
        final int[] left = {Reconnect.delaySeconds(attempt)};
        UI.post(new Runnable() {
            @Override public void run() {
                if (gen != h.stages.generation() || a.isFinishing() || a.isDestroyed()) return;
                h.detail.setText("The stream stopped. Your game keeps running on the PC.\nTry " + attempt + " of " + Reconnect.MAX_ATTEMPTS
                        + (left[0] > 0 ? " in " + left[0] + " s" : "…"));
                if (left[0]-- > 0) { UI.postDelayed(this, 1000); return; }
                askThenReconnect(h, attempt, gen, giveUp);
            }
        });
    }

    private static void askThenReconnect(final Holder h, final int attempt, final long gen, final Runnable giveUp) {
        final Intent i = h.activity.getIntent();
        final Context app = h.activity.getApplicationContext();
        new Thread(() -> {
            boolean reachable = false;
            int running = 0;
            try {
                NvHTTP http = http(app, i);
                running = http.getCurrentGame(http.getServerInfo(true));
                reachable = true;
            } catch (Exception notAnswering) {
                // Counted as unreachable; the next attempt asks again.
            }
            final Reconnect.Answer answer = Reconnect.check(reachable, running, i.getIntExtra(Game.EXTRA_APP_ID, 0));
            UI.post(() -> {
                if (gen != h.stages.generation() || h.activity.isFinishing() || h.activity.isDestroyed()) return;
                switch (answer) {
                    case RELAUNCH: relaunch(h, attempt); break;
                    case GAME_ENDED: showFailure(h, "The game has closed", (h.appName.isEmpty() ? "It" : h.appName) + " is no longer running on " + h.hostName + ". Try again starts it fresh.", null); break;
                    case OTHER_GAME: showFailure(h, "Another game is running", h.hostName + " is now running a different game, so it was left alone.", null); break;
                    default:
                        if (attempt < Reconnect.MAX_ATTEMPTS) countDown(h, attempt + 1, giveUp); else giveUp.run();
                }
            });
        }).start();
    }

    private static NvHTTP http(Context app, Intent i) throws Exception {
        X509Certificate cert = null;
        byte[] der = i.getByteArrayExtra(Game.EXTRA_SERVER_CERT);
        if (der != null) cert = (X509Certificate) CertificateFactory.getInstance("X.509").generateCertificate(new ByteArrayInputStream(der));
        return new NvHTTP(new ComputerDetails.AddressTuple(i.getStringExtra(Game.EXTRA_HOST), i.getIntExtra(Game.EXTRA_PORT, NvHTTP.DEFAULT_HTTP_PORT)),
                i.getIntExtra(Game.EXTRA_HTTPS_PORT, 0), i.getStringExtra(Game.EXTRA_UNIQUEID), cert, PlatformBinding.getCryptoProvider(app));
    }

    /** The core's internet port test only delays the answer when the PC is on this network. */
    public static boolean skipPortTest(Activity a) {
        NetworkPlace p = NetworkPlace.of(a.getIntent().getStringExtra(Game.EXTRA_HOST));
        return p == NetworkPlace.HOME || p == NetworkPlace.VPN;
    }

    // ---------------------------------------------------------------- live measurements

    /** Read by the patched decoder once per second; false means it computes nothing extra. */
    public static boolean statsWanted() { return statsWanted; }

    /** One measured window from the decoder thread. */
    public static void stats(Context c, final StreamStats s) {
        if (!(c instanceof Activity)) return;
        final Holder h = holder((Activity) c);
        if (h == null) return;
        UI.post(() -> {
            h.stats = s;
            if (h.readout != null) h.readout.setText(s.compact());
            if (h.panelOpen && h.page == Page.HEALTH) showStats(h);
        });
    }

    private static void updateReadout(Holder h) {
        boolean show = h.connected && !h.failed && prefs(h.activity).getBoolean(SettingsCatalog.KEY_READOUT, false);
        if (show && h.readout == null) {
            h.readout = Vibe.oneLine(h.activity, h.stats == null ? "Measuring…" : h.stats.compact(), Vibe.LABEL, Vibe.TEXT, false);
            h.readout.setPadding(Vibe.dp(h.activity, 16), Vibe.dp(h.activity, 6), Vibe.dp(h.activity, 16), Vibe.dp(h.activity, 6));
            h.readout.setBackground(Vibe.rounded(h.activity, 0xB3060918, 0, 999, 0));
            FrameLayout.LayoutParams lp = Vibe.frame(-2, -2, Gravity.TOP | Gravity.START);
            lp.setMargins(Vibe.dp(h.activity, 24), Vibe.dp(h.activity, 18), 0, 0);
            h.activity.addContentView(h.readout, lp);
        } else if (!show && h.readout != null) {
            removeView(h.readout);
            h.readout = null;
        }
        statsWanted = show || (h.panelOpen && h.page == Page.HEALTH);
    }

    private static void showStats(Holder h) {
        h.healthVerdict.setText(h.stats == null ? "Measuring…" : h.stats.verdict());
        h.healthLines.setText(h.stats == null ? "" : String.join("\n", h.stats.lines()));
    }

    private static void attachFailureOnly(Holder h) {
        Context c = h.activity;
        FrameLayout root = new FrameLayout(c);
        root.setBackgroundColor(Vibe.SCRIM);
        root.setClickable(true);
        LinearLayout col = Vibe.column(c, 18);
        col.setGravity(Gravity.CENTER_HORIZONTAL);
        h.ring = new RingView(c);
        col.addView(h.ring, new LinearLayout.LayoutParams(Vibe.dp(c, 96), Vibe.dp(c, 96)));
        h.title = Vibe.text(c, "", Vibe.H1, Vibe.TEXT, true);
        h.title.setGravity(Gravity.CENTER);
        col.addView(h.title);
        h.detail = Vibe.text(c, "", Vibe.BODY, Vibe.TEXT2, false);
        h.detail.setGravity(Gravity.CENTER);
        col.addView(h.detail);
        h.stageList = Vibe.column(c, 6);
        h.actions = Vibe.row(c, 16);
        h.actions.setGravity(Gravity.CENTER);
        col.addView(h.actions);
        root.addView(col, Vibe.frame(contentWidth(c), -2, Gravity.CENTER));
        h.connectView = root;
        h.activity.addContentView(root, new ViewGroup.LayoutParams(-1, -1));
    }

    private static void retry(Holder h) { relaunch(h, 0); }

    private static void relaunch(Holder h, int attempt) {
        h.stages.invalidate();
        h.finishedByUs = true;
        Intent again = new Intent(h.activity.getIntent()).putExtra(EXTRA_ATTEMPT, attempt);
        h.activity.finish();
        h.activity.startActivity(again);
    }

    private static void backToPcs(Holder h) {
        h.stages.invalidate();
        h.finishedByUs = true;
        Intent home = new Intent(h.activity, TvLauncherActivity.class).addFlags(Intent.FLAG_ACTIVITY_CLEAR_TOP | Intent.FLAG_ACTIVITY_SINGLE_TOP);
        h.activity.finish();
        h.activity.startActivity(home);
    }

    // ---------------------------------------------------------------- input routing

    /** Called first by Game.handleKeyDown/handleKeyUp. Returns true when consumed here. */
    public static boolean onKey(Activity a, KeyEvent e) {
        Holder h = holder(a);
        if (h == null) return false;
        boolean down = e.getAction() == KeyEvent.ACTION_DOWN;
        int code = e.getKeyCode();

        // Before the stream starts or after a failure, the connection screen owns input.
        if (!h.connected || h.failed) {
            if (code == KeyEvent.KEYCODE_BACK || code == KeyEvent.KEYCODE_BUTTON_B) {
                if (!down) { if (h.failed) backToPcs(h); else cancel(h); }
                return true;
            }
            return navigate(h.connectView, e);
        }

        if (h.panelOpen) {
            if (code == KeyEvent.KEYCODE_BACK || code == KeyEvent.KEYCODE_BUTTON_B || code == KeyEvent.KEYCODE_ESCAPE) {
                if (!down) { if (h.page == Page.MENU) closePanel(h, true); else show(h, Page.MENU); }
                return true;
            }
            return navigate(h.panel, e);
        }

        // Remote Back (not a game controller's Back/Select) opens the panel instead of
        // ending the stream at once. Disconnect is the panel's first action.
        if (code == KeyEvent.KEYCODE_BACK && !ControllerHandler.isGameControllerDevice(e.getDevice())
                && (e.getSource() & InputDevice.SOURCE_MOUSE) != InputDevice.SOURCE_MOUSE) {
            if (down) { h.backDown = true; return true; }
            if (h.backDown) { h.backDown = false; openPanel(h); }
            return true;
        }
        return false;
    }

    /** Called first by Game.handleMotionEvent. */
    public static boolean onMotion(Activity a, MotionEvent e) {
        Holder h = holder(a);
        if (h == null) return false;
        View host = !h.connected || h.failed ? h.connectView : h.panelOpen ? h.panel : null;
        if (host == null) return false;
        if ((e.getSource() & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK && e.getAction() == MotionEvent.ACTION_MOVE) {
            float x = e.getAxisValue(MotionEvent.AXIS_HAT_X), y = e.getAxisValue(MotionEvent.AXIS_HAT_Y);
            if (Math.abs(x) < 0.5f && Math.abs(y) < 0.5f) {
                x = e.getAxisValue(MotionEvent.AXIS_X); y = e.getAxisValue(MotionEvent.AXIS_Y);
                if (Math.abs(x) < 0.7f) x = 0; if (Math.abs(y) < 0.7f) y = 0;
            }
            long now = SystemClock.uptimeMillis();
            if ((x != 0 || y != 0) && now - h.lastHatMove > 220) {
                h.lastHatMove = now;
                int dir = Math.abs(y) >= Math.abs(x) ? (y > 0 ? View.FOCUS_DOWN : View.FOCUS_UP) : (x > 0 ? View.FOCUS_RIGHT : View.FOCUS_LEFT);
                moveFocus(host, dir);
            }
        }
        return true;
    }

    private static boolean navigate(View container, KeyEvent e) {
        if (container == null) return true;
        boolean down = e.getAction() == KeyEvent.ACTION_DOWN;
        int dir;
        switch (e.getKeyCode()) {
            case KeyEvent.KEYCODE_DPAD_UP: dir = View.FOCUS_UP; break;
            case KeyEvent.KEYCODE_DPAD_DOWN: dir = View.FOCUS_DOWN; break;
            case KeyEvent.KEYCODE_DPAD_LEFT: dir = View.FOCUS_LEFT; break;
            case KeyEvent.KEYCODE_DPAD_RIGHT: dir = View.FOCUS_RIGHT; break;
            case KeyEvent.KEYCODE_DPAD_CENTER: case KeyEvent.KEYCODE_ENTER: case KeyEvent.KEYCODE_NUMPAD_ENTER:
            case KeyEvent.KEYCODE_BUTTON_A: case KeyEvent.KEYCODE_SPACE:
                if (!down) {
                    View f = container.findFocus();
                    if (f != null) f.performClick();
                }
                return true;
            default:
                return true; // swallow everything else while the overlay owns input
        }
        if (down) moveFocus(container, dir);
        return true;
    }

    private static void moveFocus(View container, int dir) {
        View f = container.findFocus();
        if (f == null) { container.requestFocus(); return; }
        View next = f.focusSearch(dir);
        if (next != null && isDescendant(container, next)) next.requestFocus();
    }

    private static boolean isDescendant(View parent, View v) {
        for (Object p = v; p instanceof View; p = ((View) p).getParent()) if (p == parent) return true;
        return false;
    }

    private static void refocusStream(Activity a) {
        if (a instanceof Game) {
            View s = ((Game) a).vibeStreamView();
            if (s != null) s.requestFocus();
        }
    }

    // ---------------------------------------------------------------- side panel

    /** Patched quit combo (Start+Back+LB+RB). Returns true when the panel was opened instead. */
    public static boolean onQuitCombo(Activity a) {
        Holder h = holder(a);
        if (h == null || !h.connected || h.failed) return false;
        if (!PreferenceManager.getDefaultSharedPreferences(a).getBoolean(SettingsCatalog.KEY_PANEL_COMBO, true)) return false;
        return requestPanel(a);
    }

    /** Opens the panel when a stream is connected. Also used by the debug stream probe. */
    public static boolean requestPanel(Activity a) {
        final Holder h = holder(a);
        if (h == null || !h.connected || h.failed) return false;
        a.runOnUiThread(() -> openPanel(h));
        return true;
    }

    /** Debug/test visibility: the open panel's view, or null. */
    public static View panelView(Activity a) {
        Holder h = holder(a);
        return h == null || !h.panelOpen ? null : h.panel;
    }

    static void openPanel(final Holder h) {
        if (h.panelOpen || !h.connected || h.failed) return;
        final Activity a = h.activity;
        if (a instanceof Game) ((Game) a).vibeReleaseInput();
        inputBlocked = true;
        h.panelOpen = true;
        if (h.panelRoot == null) buildPanel(h);
        show(h, Page.MENU);
        h.panelRoot.setVisibility(View.VISIBLE);
        View slide = (View) h.panel.getParent();
        if (!Vibe.reducedEffects(a)) {
            slide.setTranslationX(slide.getLayoutParams().width);
            slide.animate().translationX(0).setDuration(160).start();
        } else {
            slide.setTranslationX(0);
        }
        focusFirst(h);
    }

    static void closePanel(Holder h, boolean animate) {
        if (!h.panelOpen) return;
        h.panelOpen = false;
        inputBlocked = false;
        h.page = Page.MENU;
        updateReadout(h);
        if (h.panelRoot != null) h.panelRoot.setVisibility(View.GONE);
        refocusStream(h.activity);
    }

    private static void buildPanel(final Holder h) {
        Activity a = h.activity;
        FrameLayout root = new FrameLayout(a);
        root.setVisibility(View.GONE);
        LinearLayout panel = Vibe.column(a, 12);
        panel.setPadding(Vibe.dp(a, 28), Vibe.dp(a, 28), Vibe.dp(a, 28), Vibe.dp(a, 28));
        panel.setBackground(Vibe.rounded(a, 0xF00D1424, Vibe.OUTLINE, 0, 0));
        int screen = a.getResources().getDisplayMetrics().widthPixels;
        int width = PanelGeometry.width(screen, Vibe.dp(a, 380), Vibe.dp(a, 280));
        android.widget.ScrollView scroll = new android.widget.ScrollView(a);
        scroll.setFocusable(false);
        scroll.setFillViewport(true);
        scroll.addView(panel);
        root.addView(scroll, Vibe.frame(width, -1, Gravity.END));
        h.panel = panel;
        h.panelRoot = root;
        a.addContentView(root, new ViewGroup.LayoutParams(-1, -1));
    }

    private static void focusFirst(Holder h) {
        View first = h.panel.findViewWithTag("first");
        if (first != null) first.requestFocus();
    }

    private static void show(Holder h, Page page) {
        h.page = page;
        h.panel.removeAllViews();
        switch (page) {
            case HEALTH: healthPage(h); break;
            case QUALITY: qualityPage(h, false); break;
            case CONFIRM_QUIT: quitPage(h); break;
            default: menuPage(h); break;
        }
        updateReadout(h);
        focusFirst(h);
    }

    private static TextView add(Holder h, String label, boolean primary, View.OnClickListener click) {
        TextView b = Vibe.button(h.activity, label, primary, click);
        h.panel.addView(b, new LinearLayout.LayoutParams(-1, -2));
        return b;
    }

    private static void menuPage(final Holder h) {
        final Activity a = h.activity;
        h.panel.addView(Vibe.brand(a));
        h.panel.addView(Vibe.oneLine(a, h.appName.isEmpty() ? h.hostName : h.appName, Vibe.BODY, Vibe.TEXT2, false));
        add(h, "Resume", true, v -> closePanel(h, true)).setTag("first");
        add(h, "Stream health", false, v -> show(h, Page.HEALTH));
        add(h, "Quality: " + TvPrefs.presetLabel(a), false, v -> show(h, Page.QUALITY));
        add(h, "Disconnect", false, v -> { closePanel(h, false); h.finishedByUs = true; a.finish(); });
        add(h, "Quit game…", false, v -> show(h, Page.CONFIRM_QUIT));
        h.panel.addView(Vibe.text(a, "Disconnect leaves the game running on your PC.", Vibe.LABEL, Vibe.TEXT2, false));
    }

    private static void healthPage(final Holder h) {
        final Activity a = h.activity;
        h.panel.addView(Vibe.text(a, "Stream health", Vibe.H2, Vibe.TEXT, true));
        add(h, "Back", true, v -> show(h, Page.MENU)).setTag("first");
        h.healthVerdict = Vibe.text(a, "", Vibe.BODY, Vibe.TEXT, true);
        h.panel.addView(h.healthVerdict);
        h.healthLines = Vibe.text(a, "", Vibe.LABEL, Vibe.TEXT2, false);
        h.panel.addView(h.healthLines);
        showStats(h);
        toggle(h, "Live readout", SettingsCatalog.KEY_READOUT, on -> updateReadout(h));
        toggle(h, "Details", "checkbox_enable_perf_overlay", on -> { if (a instanceof Game) ((Game) a).vibeSetPerfOverlay(on); });
    }

    private interface Changed { void to(boolean on); }

    private static void toggle(Holder h, String label, String key, Changed changed) {
        final SharedPreferences p = prefs(h.activity);
        TextView[] b = new TextView[1];
        b[0] = add(h, label + ": " + (p.getBoolean(key, false) ? "On" : "Off"), false, v -> {
            boolean on = !p.getBoolean(key, false);
            p.edit().putBoolean(key, on).apply();
            b[0].setText(label + ": " + (on ? "On" : "Off"));
            changed.to(on);
        });
    }

    private static void qualityPage(final Holder h, boolean changed) {
        final Activity a = h.activity;
        h.panel.removeAllViews();
        h.panel.addView(Vibe.text(a, "Quality", Vibe.H2, Vibe.TEXT, true));
        final QualityPreset current = TvPrefs.preset(a);
        for (final QualityPreset p : QualityPreset.values()) {
            TextView b = add(h, (p == current ? "✓  " : "") + p.label, p == current, v -> {
                TvPrefs.applyPreset(a, p);
                qualityPage(h, true);
                focusFirst(h);
            });
            if (p == current || (current == null && p == QualityPreset.GAMING)) b.setTag("first");
        }
        h.panel.addView(Vibe.text(a, (current == null ? "Custom. " : current.detail + ". ") + TvPrefs.streamSummary(a) + ".", Vibe.LABEL, Vibe.TEXT2, false));
        if (changed) {
            h.panel.addView(Vibe.text(a, "Used from the next connection. The game keeps running.", Vibe.LABEL, Vibe.TEXT2, false));
            add(h, "Reconnect now", false, v -> { closePanel(h, false); retry(h); });
        }
        add(h, "Back", false, v -> show(h, Page.MENU));
    }

    private static void quitPage(final Holder h) {
        final Activity a = h.activity;
        h.panel.addView(Vibe.text(a, "Quit " + (h.appName.isEmpty() ? "this game" : h.appName) + "?", Vibe.H2, Vibe.TEXT, true));
        h.panel.addView(Vibe.text(a, "The game closes on " + h.hostName + ". Unsaved progress may be lost.", Vibe.BODY, Vibe.TEXT2, false));
        add(h, "Keep playing", true, v -> show(h, Page.MENU)).setTag("first");
        add(h, "Quit game", false, v -> quitGame(h));
    }

    private static void quitGame(final Holder h) {
        final Activity a = h.activity;
        final Context app = a.getApplicationContext();
        final Intent i = a.getIntent();
        closePanel(h, false);
        h.finishedByUs = true;
        a.finish();
        new Thread(() -> {
            String msg;
            try {
                msg = http(app, i).quitApp() ? "Quit " + nonEmpty(i.getStringExtra(Game.EXTRA_APP_NAME), "the game") : "The PC did not quit the game";
            } catch (Exception e) {
                msg = "Could not quit the game: " + (e.getMessage() == null ? e.getClass().getSimpleName() : e.getMessage());
            }
            final String text = msg;
            UI.post(() -> Toast.makeText(app, text, Toast.LENGTH_LONG).show());
        }).start();
    }

    /** Game destroyed: drop references and never leave controller input blocked. */
    public static void detach(Activity a) {
        final Holder h;
        synchronized (HOLDERS) { h = HOLDERS.remove(a); }
        if (h != null) h.stages.invalidate();
        // After a reconnect the new stream attaches before the old activity is destroyed; leave its flags alone.
        synchronized (HOLDERS) { if (!HOLDERS.isEmpty()) return; }
        inputBlocked = statsWanted = false;
    }
}
