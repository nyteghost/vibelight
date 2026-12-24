package com.limelight.tv;

import android.app.Activity;
import android.content.Intent;
import android.graphics.Bitmap;
import android.graphics.drawable.GradientDrawable;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.text.format.DateUtils;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.widget.FrameLayout;
import android.widget.HorizontalScrollView;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import com.limelight.binding.PlatformBinding;
import com.limelight.computers.ComputerManagerService;
import com.limelight.nvstream.http.ComputerDetails;
import com.limelight.nvstream.http.NvApp;
import com.limelight.nvstream.http.NvHTTP;
import com.limelight.nvstream.http.PairingManager;
import com.limelight.nvstream.wol.WakeOnLanSender;
import com.limelight.tv.logic.Greeting;
import com.limelight.tv.logic.HomeHero;
import com.limelight.tv.logic.HostStatus;
import com.limelight.tv.logic.PlayPlan;
import com.limelight.tv.logic.RecentGames;
import com.limelight.tv.logic.SettingsCatalog;
import com.limelight.tv.ui.ArtworkLoader;
import com.limelight.tv.ui.GameBanner;
import com.limelight.tv.ui.RingView;
import com.limelight.tv.ui.Vibe;
import com.limelight.tv.ui.VibeDialog;
import com.limelight.utils.ServerHelper;

import java.io.IOException;
import java.util.Calendar;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

/** Home: continue the last game with one press, then recent games, then PCs. */
public final class TvLauncherActivity extends Activity implements HostService.Listener {
    private final Handler ui = new Handler(Looper.getMainLooper());
    private final Map<String, Card> byUuid = new LinkedHashMap<>();
    private HostService service;

    private ImageView backdrop, heroArt;
    private View page, recentSection;
    private TextView eyebrow, title, meta, play, quality, quit, pcsButton, notice, waitTitle, waitDetail;
    private LinearLayout recentRow, cards, heroButtons, emptyActions;
    private View emptyState, waitView, waitCancel;

    private List<RecentGames.Entry> recents;
    private RecentGames.Entry hero;
    private String shownArt = "", shownRecents = "";
    private boolean userNavigated, heroLocked;
    private Pending pending;

    /** One Play or Connect press being carried out. Replaced or cleared to cancel it. */
    private static final class Pending {
        final String uuid, game;
        final int appId; // 0 opens the library
        final long startedAt = SystemClock.elapsedRealtime();
        long wokeAt = -1;
        boolean launching;
        Pending(String uuid, int appId, String game) { this.uuid = uuid; this.appId = appId; this.game = game; }
    }

    private final class Card {
        final LinearLayout view = Vibe.column(TvLauncherActivity.this, 8);
        final TextView name = Vibe.oneLine(TvLauncherActivity.this, "", Vibe.H2, Vibe.TEXT, true);
        final TextView state = Vibe.oneLine(TvLauncherActivity.this, "", Vibe.LABEL, Vibe.TEXT2, false);
        final TextView action = Vibe.oneLine(TvLauncherActivity.this, "", Vibe.LABEL, Vibe.ACCENT2, true);
        ComputerDetails host;
        HostStatus status;

        Card(ComputerDetails h) {
            view.setPadding(dp(24), dp(18), dp(24), dp(18));
            view.setBackground(Vibe.focusable(TvLauncherActivity.this, Vibe.SURFACE, Vibe.RADIUS_DP));
            view.setFocusable(true);
            view.setClickable(true);
            view.addView(name);
            view.addView(state);
            view.addView(action);
            view.setOnClickListener(v -> connect(this));
            GameBanner.focus(view, () -> TvPrefs.setLastHost(TvLauncherActivity.this, h.uuid));
            update(h);
        }

        void update(ComputerDetails h) {
            host = h;
            status = statusOf(h);
            name.setText(nameOf(h));
            String where = TvDevice.networkLabel(TvLauncherActivity.this, h);
            state.setText(status.label + (where.isEmpty() || !status.canOpenLibrary ? "" : " · " + where));
            action.setText(status.canOpenLibrary ? "Open library" : status.canPair ? "Pair" : status.kind == HostStatus.Kind.OFFLINE_WAKEABLE ? "Wake and connect"
                    : status.kind == HostStatus.Kind.CHECKING ? "Checking…" : "Not reachable");
        }
    }

    static HostStatus statusOf(ComputerDetails h) {
        HostStatus.Reachability r = h.state == ComputerDetails.State.ONLINE ? HostStatus.Reachability.ONLINE
                : h.state == ComputerDetails.State.OFFLINE ? HostStatus.Reachability.OFFLINE : HostStatus.Reachability.UNKNOWN;
        boolean paired = h.pairState == PairingManager.PairState.PAIRED && h.serverCert != null;
        return HostStatus.of(r, paired, h.runningGameId, h.macAddress != null && !h.macAddress.isEmpty());
    }

    private static String nameOf(ComputerDetails h) { return h == null || h.name == null || h.name.isEmpty() ? "your PC" : h.name; }

    private int dp(float v) { return Vibe.dp(this, v); }

    // ---------------------------------------------------------------- layout

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        TvPreferences.initialize(this);
        Vibe.applyWindow(this);
        FrameLayout root = new FrameLayout(this);
        root.setBackground(new GradientDrawable(GradientDrawable.Orientation.TL_BR, new int[]{0xFF141A3A, Vibe.BG, Vibe.BG}));
        backdrop = new ImageView(this);
        backdrop.setScaleType(ImageView.ScaleType.CENTER_CROP);
        backdrop.setAlpha(0.5f);
        root.addView(backdrop, new FrameLayout.LayoutParams(-1, -1));
        View scrim = new View(this);
        scrim.setBackground(new GradientDrawable(GradientDrawable.Orientation.BOTTOM_TOP, new int[]{Vibe.BG, 0xCC060918, 0x66060918}));
        root.addView(scrim, new FrameLayout.LayoutParams(-1, -1));

        LinearLayout column = Vibe.column(this, 14);
        column.setPadding(dp(48), dp(24), dp(48), 0);
        page = column;
        root.addView(column, new FrameLayout.LayoutParams(-1, -1));
        LinearLayout top = Vibe.row(this, 14);
        top.addView(Vibe.brand(this), Vibe.weight(1));
        pcsButton = Vibe.button(this, "PCs", false, v -> { if (cards.getChildCount() > 0) cards.getChildAt(0).requestFocus(); });
        top.addView(pcsButton);
        top.addView(Vibe.button(this, "Add PC", false, v -> startActivity(new Intent(this, TvAddPcActivity.class))));
        top.addView(Vibe.button(this, "Settings", false, v -> startActivity(new Intent(this, TvSettingsActivity.class))));
        column.addView(top, new LinearLayout.LayoutParams(-1, -2));

        ScrollView scroll = new ScrollView(this);
        scroll.setFocusable(false);
        scroll.setVerticalScrollBarEnabled(false);
        LinearLayout body = Vibe.column(this, 10);
        body.setPadding(0, dp(4), 0, dp(28));
        scroll.addView(body);
        column.addView(scroll, new LinearLayout.LayoutParams(-1, 0, 1));

        body.addView(buildHero(), new LinearLayout.LayoutParams(-1, -2));
        notice = Vibe.text(this, "", Vibe.LABEL, Vibe.TEXT2, false);
        notice.setVisibility(View.GONE);
        body.addView(notice);

        recentRow = Vibe.row(this, 18);
        recentSection = section(body, "Recent games", recentRow);
        cards = Vibe.row(this, 18);
        section(body, "Your PCs", cards);
        emptyState = Vibe.state(this, "Looking for PCs on your network…",
                "Make sure Vibebeam or Sunshine is running on your PC. If nothing appears, add it by IP address.", false);
        Vibe.pulse(emptyState);
        body.addView(emptyState, new LinearLayout.LayoutParams(-1, -2));
        emptyActions = Vibe.row(this, 16);
        emptyActions.addView(Vibe.button(this, "Add PC by IP address", false, v -> startActivity(new Intent(this, TvAddPcActivity.class))));
        emptyActions.addView(Vibe.button(this, "Classic dashboard", false, v -> startActivity(new Intent(this, TvHomeActivity.class))));
        body.addView(emptyActions);

        root.addView(buildWait(), new FrameLayout.LayoutParams(-1, -1));
        setContentView(root);
        recents = TvPrefs.recent(this);
        render();
        service = new HostService(this, this);
        service.create();
    }

    private View buildHero() {
        LinearLayout row = Vibe.row(this, 32);
        LinearLayout text = Vibe.column(this, 10);
        eyebrow = Vibe.oneLine(this, "", Vibe.BODY, Vibe.ACCENT2, true);
        text.addView(eyebrow);
        title = Vibe.text(this, "", Vibe.DISPLAY, Vibe.TEXT, true);
        title.setMaxLines(2);
        title.setEllipsize(android.text.TextUtils.TruncateAt.END);
        text.addView(title);
        meta = Vibe.text(this, "", Vibe.BODY, Vibe.TEXT2, false);
        meta.setMaxLines(2);
        text.addView(meta);
        heroButtons = Vibe.row(this, 14);
        play = Vibe.button(this, "Play", true, v -> { if (hero != null) begin(new Pending(hero.hostUuid, hero.appId, hero.appName)); });
        quality = Vibe.button(this, "Quality", false, v -> TvQuality.choose(this, service, hero == null ? null : hero.hostUuid, this::render));
        quit = Vibe.button(this, "Quit game…", false, v -> confirmQuit());
        heroButtons.addView(play);
        heroButtons.addView(quality);
        heroButtons.addView(quit);
        text.addView(heroButtons);
        row.addView(text, Vibe.weight(1));
        heroArt = new ImageView(this);
        heroArt.setScaleType(ImageView.ScaleType.CENTER_CROP);
        heroArt.setClipToOutline(true);
        heroArt.setBackground(Vibe.rounded(this, Vibe.SURFACE, Vibe.OUTLINE, Vibe.RADIUS_DP, 1));
        heroArt.setVisibility(View.GONE);
        row.addView(heroArt, new LinearLayout.LayoutParams(dp(150), dp(200)));
        return row;
    }

    private View section(LinearLayout body, String heading, LinearLayout row) {
        LinearLayout s = Vibe.column(this, 4);
        s.addView(Vibe.oneLine(this, heading, Vibe.BODY, Vibe.TEXT, true));
        HorizontalScrollView h = new HorizontalScrollView(this);
        h.setFocusable(false);
        h.setHorizontalScrollBarEnabled(false);
        h.setClipToPadding(false);
        h.setPadding(dp(8), dp(8), dp(8), dp(8));
        h.addView(row);
        s.addView(h, new LinearLayout.LayoutParams(-1, -2));
        s.setVisibility(View.GONE);
        body.addView(s, new LinearLayout.LayoutParams(-1, -2));
        return s;
    }

    private View buildWait() {
        LinearLayout box = Vibe.column(this, 18);
        box.setGravity(Gravity.CENTER);
        box.setPadding(dp(96), 0, dp(96), 0);
        box.addView(new RingView(this), new LinearLayout.LayoutParams(dp(120), dp(120)));
        waitTitle = Vibe.text(this, "", Vibe.H1, Vibe.TEXT, true);
        waitTitle.setGravity(Gravity.CENTER);
        box.addView(waitTitle);
        waitDetail = Vibe.text(this, "", Vibe.BODY, Vibe.TEXT2, false);
        waitDetail.setGravity(Gravity.CENTER);
        box.addView(waitDetail);
        waitCancel = Vibe.button(this, "Cancel", false, v -> stopWaiting());
        box.addView(waitCancel, new LinearLayout.LayoutParams(-2, -2));
        box.setVisibility(View.GONE);
        waitView = box;
        return box;
    }

    // ---------------------------------------------------------------- lifecycle

    @Override protected void onResume() {
        super.onResume();
        recents = TvPrefs.recent(this);
        heroLocked = false;
        service.resume();
        render();
    }

    /** Leaving the screen cancels a wait, so nothing starts later behind another app. */
    @Override protected void onPause() { stopWaiting(); service.pause(); super.onPause(); }

    @Override protected void onDestroy() { service.destroy(); super.onDestroy(); }

    @Override public void onReady(ComputerManagerService.ComputerManagerBinder binder) { render(); }

    @Override public void onLost() { say("The host service stopped. Reopen Vibelight to retry."); }

    @Override public void onHost(ComputerDetails snapshot) {
        Card c = byUuid.get(snapshot.uuid);
        if (c == null) {
            c = new Card(snapshot);
            byUuid.put(snapshot.uuid, c);
            cards.addView(c.view, new LinearLayout.LayoutParams(dp(330), -2));
        } else {
            c.update(snapshot);
        }
        render();
        // Focus never moves once a key was pressed. Before that, Play takes it, or the remembered PC.
        if (!userNavigated && pending == null) {
            if (hero != null) play.requestFocus();
            else if (!(getCurrentFocus() != null && getCurrentFocus().getParent() == cards) || snapshot.uuid.equals(TvPrefs.lastHost(this))) c.view.requestFocus();
        }
        if (pending != null && pending.uuid.equals(snapshot.uuid)) advance();
    }

    @Override public boolean dispatchKeyEvent(KeyEvent event) {
        // From the first key press the shown game is fixed, so Play always starts what was on screen.
        if (event.getAction() == KeyEvent.ACTION_DOWN) userNavigated = heroLocked = true;
        return super.dispatchKeyEvent(event);
    }

    @Override public void onBackPressed() {
        if (pending != null) stopWaiting(); else super.onBackPressed();
    }

    // ---------------------------------------------------------------- content

    private void say(String text) {
        notice.setText(text);
        notice.setVisibility(text.isEmpty() ? View.GONE : View.VISIBLE);
    }

    private void render() {
        Map<String, Integer> running = new HashMap<>();
        for (Map.Entry<String, Card> e : byUuid.entrySet()) running.put(e.getKey(), e.getValue().status.canResume ? e.getValue().host.runningGameId : 0);
        if (hero == null || !heroLocked || !running.containsKey(hero.hostUuid)) hero = HomeHero.pick(recents, running);

        boolean known = !byUuid.isEmpty();
        ((View) cards.getParent().getParent()).setVisibility(known ? View.VISIBLE : View.GONE);
        emptyState.setVisibility(known ? View.GONE : View.VISIBLE);
        emptyActions.setVisibility(known ? View.GONE : View.VISIBLE);
        renderHero();
        renderRecents(HomeHero.others(recents, running, hero));
    }

    private void renderHero() {
        String hello = Greeting.forHour(Calendar.getInstance().get(Calendar.HOUR_OF_DAY), TvPrefs.get(this).getString(SettingsCatalog.KEY_DISPLAY_NAME, ""));
        boolean has = hero != null;
        heroButtons.setVisibility(has ? View.VISIBLE : View.GONE);
        pcsButton.setVisibility(has ? View.VISIBLE : View.GONE);
        if (!has) {
            eyebrow.setText("Vibelight TV");
            title.setText(hello);
            meta.setText("Choose a PC to play");
            heroArt.setVisibility(View.GONE);
            backdrop.setImageDrawable(null);
            shownArt = "";
            return;
        }
        Card c = byUuid.get(hero.hostUuid);
        String pc = nameOf(c.host);
        boolean mine = c.status.canResume && c.host.runningGameId == hero.appId;
        eyebrow.setText(hello + "  ·  Continue on " + pc);
        title.setText(hero.appName);
        String now;
        switch (c.status.kind) {
            case GAME_RUNNING: now = mine ? "Running now" : pc + " is running another game"; break;
            case READY: now = "Ready to play"; break;
            case PAIRING_NEEDED: now = "Pair " + pc + " first"; break;
            case OFFLINE_WAKEABLE: now = pc + " isn't answering. Play will try to wake it."; break;
            case OFFLINE: now = pc + " isn't answering"; break;
            default: now = "Checking " + pc + "…"; break;
        }
        String where = TvDevice.networkLabel(this, c.host);
        meta.setText(now + (c.status.canOpenLibrary && !where.isEmpty() ? "  ·  " + where : "")
                + "  ·  Last played " + DateUtils.getRelativeTimeSpanString(hero.startedAt));
        play.setText(mine ? "Resume" : c.status.canPair ? "Pair" : c.status.kind == HostStatus.Kind.OFFLINE_WAKEABLE ? "Wake and play" : "Play");
        quality.setText("Quality: " + TvPrefs.presetLabel(this));
        if (!mine && quit.hasFocus()) play.requestFocus();
        quit.setVisibility(mine ? View.VISIBLE : View.GONE);
        loadHeroArt(c);
    }

    private void loadHeroArt(Card c) {
        // Tried once per game, and once more when its PC comes online and can send the art.
        String key = hero.hostUuid + "/" + hero.appId + "/" + c.status.canOpenLibrary;
        if (key.equals(shownArt) || service == null || service.binder() == null) return;
        shownArt = key;
        ArtworkLoader.get(this).load(this, heroArt, c.host, service.binder().getUniqueId(), new NvApp(hero.appName, hero.appId, false), art -> {
            heroArt.setVisibility(art == null ? View.GONE : View.VISIBLE);
            // A 24 px wide copy scaled up with filtering gives a cheap, static soft backdrop.
            backdrop.setImageBitmap(art == null ? null : Bitmap.createScaledBitmap(art, 24, Math.max(1, 24 * art.getHeight() / Math.max(1, art.getWidth())), true));
        });
    }

    private void renderRecents(List<RecentGames.Entry> list) {
        StringBuilder key = new StringBuilder();
        for (RecentGames.Entry e : list) {
            Card c = byUuid.get(e.hostUuid);
            key.append(e.hostUuid).append('/').append(e.appId).append('/').append(c.status.canOpenLibrary).append(c.host.runningGameId == e.appId).append(' ');
        }
        if (key.toString().equals(shownRecents) || service == null || service.binder() == null) return;
        shownRecents = key.toString();
        View focused = getCurrentFocus();
        Object keep = focused != null && focused.getParent() == recentRow ? focused.getTag() : null;
        recentRow.removeAllViews();
        for (RecentGames.Entry e : list) {
            NvApp app = new NvApp(e.appName, e.appId, false);
            View card = GameBanner.build(this, byUuid.get(e.hostUuid).host, service.binder().getUniqueId(), app, null);
            card.setTag(e.hostUuid + "/" + e.appId);
            card.setOnClickListener(v -> begin(new Pending(e.hostUuid, e.appId, e.appName)));
            GameBanner.focus(card, null);
            recentRow.addView(card, new LinearLayout.LayoutParams(dp(224), dp(126)));
        }
        recentSection.setVisibility(list.isEmpty() ? View.GONE : View.VISIBLE);
        if (keep != null) {
            View again = recentRow.findViewWithTag(keep);
            (again != null ? again : play).requestFocus();
        }
    }

    // ---------------------------------------------------------------- play, wake, connect

    private void connect(Card c) {
        if (c.status.canOpenLibrary) openLibrary(c.host.uuid);
        else begin(new Pending(c.host.uuid, 0, ""));
    }

    private void begin(Pending p) {
        pending = p;
        say("");
        page.setVisibility(View.INVISIBLE);
        waitView.setVisibility(View.VISIBLE);
        waitCancel.requestFocus();
        tick();
    }

    private void stopWaiting() {
        if (pending == null) return;
        pending = null;
        waitView.setVisibility(View.GONE);
        page.setVisibility(View.VISIBLE);
        if (hero != null) play.requestFocus(); else if (cards.getChildCount() > 0) cards.getChildAt(0).requestFocus();
    }

    /** Once a second while waiting, so the timer moves and the wake packet repeats without host updates. */
    private void tick() {
        final Pending mine = pending;
        if (mine == null) return;
        advance();
        ui.postDelayed(() -> { if (pending == mine) tick(); }, 1000);
    }

    private void advance() {
        final Pending p = pending;
        if (p == null || p.launching) return;
        Card c = byUuid.get(p.uuid);
        if (c == null) { stopWaiting(); return; }
        String pc = nameOf(c.host);
        long now = SystemClock.elapsedRealtime(), elapsed = now - p.startedAt;
        PlayPlan.Step step = PlayPlan.next(c.status, c.host.runningGameId, p.appId, p.wokeAt < 0 ? -1 : now - p.wokeAt, elapsed);
        if (p.appId == 0 && step == PlayPlan.Step.OTHER_GAME) step = PlayPlan.Step.START;
        switch (step) {
            case START:
                if (p.appId == 0) { stopWaiting(); openLibrary(p.uuid); }
                else launch(p, new ComputerDetails(c.host));
                return;
            case PAIR:
                stopWaiting();
                startActivity(new Intent(this, TvPairActivity.class).putExtra(TvPairActivity.EXTRA_HOST, p.uuid));
                return;
            case OTHER_GAME:
                stopWaiting();
                VibeDialog.show(this, pc + " is running another game", "Open the library to resume it, or to quit it and start " + p.game + ".",
                        new VibeDialog.Choice("Cancel", false, null), new VibeDialog.Choice("Open library", true, () -> openLibrary(p.uuid)));
                return;
            case GIVE_UP:
                stopWaiting();
                VibeDialog.show(this, pc + " didn't answer", c.status.canWake
                        ? "Wake packets were sent for two minutes. Check that the PC is plugged in, that Wake-on-LAN is on, and that Vibebeam starts with it."
                        : "Its network hardware address isn't known yet, so it can't be woken from here. Turn it on, then try again.");
                return;
            case WAKE:
                p.wokeAt = now;
                sendWake(new ComputerDetails(c.host));
                break;
            default:
                break;
        }
        waitTitle.setText(p.wokeAt >= 0 ? "Waking " + pc : "Looking for " + pc);
        waitDetail.setText((p.appId == 0 ? "Its library opens" : p.game + " starts") + " as soon as it answers  ·  " + elapsed / 1000 + " s");
    }

    private void sendWake(ComputerDetails h) {
        new Thread(() -> {
            try {
                WakeOnLanSender.sendWolPacket(h);
            } catch (IOException e) {
                ui.post(() -> say("Couldn't send the wake packet: " + e.getMessage()));
            }
        }).start();
    }

    /** Asks the PC for its game list first: it confirms the game still exists and whether it supports HDR. */
    private void launch(final Pending p, final ComputerDetails h) {
        p.launching = true;
        waitTitle.setText("Starting " + p.game);
        waitDetail.setText("On " + nameOf(h));
        final String uniqueId = service.binder() == null ? "" : service.binder().getUniqueId();
        new Thread(() -> {
            NvApp found = null;
            String problem = null;
            try {
                for (NvApp a : new NvHTTP(ServerHelper.getCurrentAddressFromComputer(h), h.httpsPort, uniqueId, h.serverCert, PlatformBinding.getCryptoProvider(this)).getAppList())
                    if (a.getAppId() == p.appId) found = a;
                if (found == null) problem = p.game + " is no longer in the library on " + nameOf(h) + ".";
            } catch (Exception e) {
                problem = nameOf(h) + " didn't send its game list: " + (e.getMessage() == null ? e.getClass().getSimpleName() : e.getMessage());
            }
            final NvApp app = found;
            final String why = problem;
            ui.post(() -> {
                if (pending != p || service.binder() == null) return;
                stopWaiting();
                if (app != null) { ServerHelper.doStart(this, app, h, service.binder()); return; }
                VibeDialog.show(this, "Couldn't start " + p.game, why,
                        new VibeDialog.Choice("Close", false, null), new VibeDialog.Choice("Open library", true, () -> openLibrary(p.uuid)));
            });
        }).start();
    }

    private void openLibrary(String uuid) {
        startActivity(new Intent(this, TvLibraryActivity.class).putExtra(TvLibraryActivity.EXTRA_HOST, uuid));
    }

    private void confirmQuit() {
        final RecentGames.Entry game = hero;
        final ComputerDetails h = game == null ? null : service.fresh(game.hostUuid);
        if (h == null) return;
        VibeDialog.show(this, "Quit " + game.appName + "?", "The game closes on " + nameOf(h) + ". Unsaved progress may be lost.",
                new VibeDialog.Choice("Keep it running", true, null),
                new VibeDialog.Choice("Quit game", false, () -> {
                    if (service.binder() == null) return;
                    ServerHelper.doQuit(this, h, new NvApp(game.appName, game.appId, false), service.binder(),
                            () -> ui.post(() -> { if (service.binder() != null) service.binder().invalidateStateForComputer(h.uuid); }));
                }));
    }
}
