import com.limelight.tv.logic.*;
import java.util.*;

/** Plain-JVM tests for Vibelight TV's Android-independent logic. */
public final class LogicTest {
    private static int checks;
    private static void check(boolean ok, String what) {
        checks++;
        if (!ok) throw new AssertionError(what);
    }

    public static void main(String[] args) {
        hostStatus();
        recentGames();
        presets();
        playPlan();
        hero();
        reconnect();
        hostReason();
        stats();
        place();
        tune();
        stages();
        panel();
        library();
        settings();
        greeting();
        art();
        System.out.println(checks + " Vibelight TV logic checks passed");
    }

    static void hostReason() {
        String core = "Failed to start BioShock (error 503)";
        check(HostReason.describe(null, "Desk", core).equals(core) && HostReason.describe("  ", "Desk", core).equals(core), "without a reason the core's text stays");
        check(HostReason.describe("Host PC returned error: The app is updating (Error code: 409)", "Desk", core).equals("Desk says: The app is updating (error 409)"), "the PC's own reason is shown");
        check(HostReason.describe("Failed to launch application", "Desk", core).equals("Failed to launch application\n" + core), "other messages keep the core's text");
        String display = HostReason.describe("Host PC returned error: No unreserved Linux private display could be connected (Error code: 503)", "Desk", core);
        check(display.startsWith("Desk couldn't create the virtual screen") && display.contains("Vibebeam update") && display.endsWith("(error 503)"), "missing virtual screen explained: " + display);
        check(HostReason.describe("Host PC returned error:  (Error code: 500)", "Desk", core).equals(core), "an empty reason adds nothing");
    }

    static void hostStatus() {
        HostStatus s = HostStatus.of(HostStatus.Reachability.UNKNOWN, true, 0, false);
        check(s.kind == HostStatus.Kind.CHECKING && !s.canOpenLibrary, "unknown is checking, not offline");
        s = HostStatus.of(HostStatus.Reachability.OFFLINE, true, 0, false);
        check(s.kind == HostStatus.Kind.OFFLINE && !s.canWake, "offline without MAC cannot wake");
        check(!s.label.toLowerCase().contains("asleep") && !s.detail.toLowerCase().contains("asleep"), "never claims asleep");
        s = HostStatus.of(HostStatus.Reachability.OFFLINE, true, 0, true);
        check(s.kind == HostStatus.Kind.OFFLINE_WAKEABLE && s.canWake && !s.canOpenLibrary, "offline with MAC can wake");
        s = HostStatus.of(HostStatus.Reachability.ONLINE, false, 0, true);
        check(s.kind == HostStatus.Kind.PAIRING_NEEDED && s.canPair && !s.canOpenLibrary, "unpaired needs pairing");
        s = HostStatus.of(HostStatus.Reachability.ONLINE, false, 7, true);
        check(s.kind == HostStatus.Kind.PAIRING_NEEDED && !s.canResume, "unpaired never offers resume");
        s = HostStatus.of(HostStatus.Reachability.ONLINE, true, 7, false);
        check(s.kind == HostStatus.Kind.GAME_RUNNING && s.canResume && s.canOpenLibrary, "running game resumable");
        s = HostStatus.of(HostStatus.Reachability.ONLINE, true, 0, false);
        check(s.kind == HostStatus.Kind.READY && !s.canResume, "ready host");
        check(HostStatus.of(null, true, 0, false).kind == HostStatus.Kind.CHECKING, "null reachability treated as unknown");
    }

    static void recentGames() {
        List<RecentGames.Entry> r = new ArrayList<>();
        r = RecentGames.record(r, "host-a", 1, "Game\tOne\nX\\Y", 100);
        r = RecentGames.record(r, "host-a", 2, "Two", 200);
        r = RecentGames.record(r, "host-b", 1, "Other host", 300);
        r = RecentGames.record(r, "host-a", 1, "Game\tOne\nX\\Y", 400);
        check(r.size() == 3, "one entry per host+app");
        check(r.get(0).appId == 1 && r.get(0).startedAt == 400, "re-recorded entry moves to front");
        List<RecentGames.Entry> back = RecentGames.decode(RecentGames.encode(r));
        check(back.size() == 3 && back.get(0).appName.equals("Game\tOne\nX\\Y"), "escaping round-trips");
        List<RecentGames.Entry> a = RecentGames.forHost(back, "host-a");
        check(a.size() == 2 && a.get(0).appId == 1 && a.get(1).appId == 2, "per-host newest first");
        check(RecentGames.decode("garbage\nhost\tnot-a-number\tx\t5\n" + RecentGames.encode(r)).size() == 3, "corrupt lines skipped");
        check(RecentGames.decode(null).isEmpty() && RecentGames.decode("").isEmpty(), "empty storage");
        check(RecentGames.record(r, "", 9, "x", 5).size() == 3, "missing host not recorded");
        check(RecentGames.record(r, "h", 9, "x", 0).size() == 3, "missing time not recorded");
        List<RecentGames.Entry> many = new ArrayList<>();
        for (int i = 0; i < 40; i++) many = RecentGames.record(many, "h", i, "g" + i, 1000 + i);
        check(many.size() == RecentGames.MAX && many.get(0).appId == 39, "bounded history keeps newest");
    }

    static void presets() {
        QualityPreset g = QualityPreset.GAMING, b = QualityPreset.BALANCED, q = QualityPreset.QUALITY;
        check(g.fps(120) == 120 && g.fps(144) == 120 && g.fps(60) == 60 && g.fps(0) == 60, "gaming follows the display within 60..120");
        check(b.fps(120) == 60 && q.fps(120) == 60, "balanced and quality stay at 60");
        check(g.kbps(80000) == 60000 && b.kbps(80000) == 80000 && q.kbps(80000) == 100000, "share of the default bitrate");
        check(q.kbps(140000) == 150000 && g.kbps(1000) == 5000, "bitrate limits");
        check(g.pacing.equals("latency") && b.pacing.equals("balanced") && q.pacing.equals("smoothness"), "core pacing values");
        check(QualityPreset.match(60, 80000, "balanced", 120, 80000, 113000) == b, "balanced recognised");
        check(QualityPreset.match(120, 84750, "latency", 120, 80000, 113000) == g, "gaming uses the bitrate for its own frame rate");
        check(QualityPreset.match(60, 80000, "latency", 120, 80000, 113000) == null, "edited values are custom");
    }

    static void playPlan() {
        HostStatus.Reachability on = HostStatus.Reachability.ONLINE, off = HostStatus.Reachability.OFFLINE;
        check(PlayPlan.next(HostStatus.of(on, true, 0, true), 0, 5, -1, 0) == PlayPlan.Step.START, "ready starts");
        check(PlayPlan.next(HostStatus.of(on, true, 5, true), 5, 5, -1, 0) == PlayPlan.Step.START, "same game resumes");
        check(PlayPlan.next(HostStatus.of(on, true, 9, true), 9, 5, -1, 0) == PlayPlan.Step.OTHER_GAME, "never replaces another game");
        check(PlayPlan.next(HostStatus.of(on, false, 0, true), 0, 5, 4000, 9000) == PlayPlan.Step.PAIR, "unpaired goes to pairing, even after waking");
        check(PlayPlan.next(HostStatus.of(off, true, 0, true), 0, 5, -1, 0) == PlayPlan.Step.WAKE, "asleep or off is woken");
        check(PlayPlan.next(HostStatus.of(off, true, 0, true), 0, 5, 3000, 3000) == PlayPlan.Step.WAIT, "one wake at a time");
        check(PlayPlan.next(HostStatus.of(off, true, 0, true), 0, 5, 10000, 30000) == PlayPlan.Step.WAKE, "wake repeated every 10 s");
        check(PlayPlan.next(HostStatus.of(off, true, 0, true), 0, 5, 1000, PlayPlan.TIMEOUT_MS) == PlayPlan.Step.GIVE_UP, "bounded wait");
        check(PlayPlan.next(HostStatus.of(off, true, 0, false), 0, 5, -1, 0) == PlayPlan.Step.GIVE_UP, "no MAC, no wake");
        check(PlayPlan.next(HostStatus.of(null, true, 0, false), 0, 5, -1, 1000) == PlayPlan.Step.WAIT, "still checking");
        check(PlayPlan.next(HostStatus.of(null, true, 0, false), 0, 5, -1, PlayPlan.TIMEOUT_MS) == PlayPlan.Step.GIVE_UP, "checking is bounded too");
    }

    static void hero() {
        List<RecentGames.Entry> r = Arrays.asList(new RecentGames.Entry("a", 1, "One", 300), new RecentGames.Entry("b", 2, "Two", 200),
                new RecentGames.Entry("gone", 3, "Three", 400));
        Map<String, Integer> running = new HashMap<>();
        check(HomeHero.pick(r, running) == null, "nothing until a known PC is listed");
        running.put("a", 0); running.put("b", 0);
        check(HomeHero.pick(r, running).appId == 1, "newest on a known PC");
        running.put("b", 2);
        check(HomeHero.pick(r, running).appId == 2, "a running game comes first");
        running.put("b", 77);
        check(HomeHero.pick(r, running).appId == 1, "an unknown running game is not guessed");
        List<RecentGames.Entry> rest = HomeHero.others(r, running, HomeHero.pick(r, running));
        check(rest.size() == 1 && rest.get(0).appId == 2, "others exclude the hero and removed PCs");
    }

    static void reconnect() {
        check(Reconnect.attemptAfter(0, 5000, -102) == 1, "first drop");
        check(Reconnect.attemptAfter(2, 5000, -102) == 3, "short connections keep counting");
        check(Reconnect.attemptAfter(4, 60000, -102) == 1, "a stable connection starts over");
        check(Reconnect.attemptAfter(5, 5000, -102) == 0, "gives up after five");
        check(Reconnect.attemptAfter(0, -1, 11) == 0, "a failed first launch is not retried");
        check(Reconnect.attemptAfter(1, -1, 11) == 2, "a failed relaunch is");
        check(Reconnect.attemptAfter(0, 60000, -103) == 0 && Reconnect.attemptAfter(1, 60000, -104) == 0, "protected content and conversion errors are final");
        check(Reconnect.attemptAfter(0, 10000, -100) == 0, "no video on the first try is a setup problem");
        check(Reconnect.delaySeconds(1) == 2 && Reconnect.delaySeconds(5) == 10 && Reconnect.delaySeconds(99) == 10, "growing bounded delay");
        check(Reconnect.check(true, 5, 5) == Reconnect.Answer.RELAUNCH, "same game still running");
        check(Reconnect.check(true, 0, 5) == Reconnect.Answer.GAME_ENDED, "closed game is not started again");
        check(Reconnect.check(true, 6, 5) == Reconnect.Answer.OTHER_GAME, "other game is left alone");
        check(Reconnect.check(false, 5, 5) == Reconnect.Answer.UNREACHABLE, "PC not answering");
    }

    static void stats() {
        StreamStats s = new StreamStats(60, 59.6, 59.4, 0, 4, 1, 3.2, 5.1, 61200);
        check(s.compact().equals("60 FPS  ·  4 ms network  ·  0% lost"), "compact: " + s.compact());
        check(s.verdict().startsWith("Running well"), "healthy");
        StreamStats u = new StreamStats(60, Double.NaN, Double.NaN, Double.NaN, -1, -1, Double.NaN, -1, -1);
        check(u.compact().equals("Measuring…"), "nothing measured: " + u.compact());
        for (String line : u.lines()) check(line.endsWith("not measured"), "unknown is not zero: " + line);
        check(new StreamStats(60, 58, 58, 3.4, 4, 1, 3, 5, 60000).verdict().contains("network"), "loss names the network");
        check(new StreamStats(60, 60, 41, 0, 4, 1, 24, 5, 60000).verdict().contains("decode"), "slow decoder named");
        check(new StreamStats(60, 22, 22, 0, 4, 1, 3, 5, 9000).verdict().contains("still picture"), "few frames is not called a fault");
        check(new StreamStats(60, 60, 60, 0.04, 4, 1, 3, 5, 60000).compact().endsWith("under 0.1% lost"), "small loss is not zero");
    }

    static void place() {
        for (String a : new String[]{"192.168.1.5", "10.200.1.30", "172.16.0.1", "172.31.9.9", "169.254.1.1", "fe80::1", "fd12::1", "[fd12::1]", "cachyos.local"})
            check(NetworkPlace.of(a) == NetworkPlace.HOME, a + " is home");
        for (String a : new String[]{"100.64.0.1", "100.127.1.1", "fd7a:115c:a1e0::1"}) check(NetworkPlace.of(a) == NetworkPlace.VPN, a + " is VPN");
        for (String a : new String[]{"8.8.8.8", "172.32.0.1", "100.128.0.1", "192.169.0.1"}) check(NetworkPlace.of(a) == NetworkPlace.AWAY, a + " is away");
        for (String a : new String[]{null, "", "pc.example.com", "300.1.1.1", "10.evil.com", "2001:db8::1", "127.0.0.1"}) check(NetworkPlace.of(a) == NetworkPlace.UNKNOWN, a + " is unknown");
        check(NetworkPlace.HOME.label(true).equals("Home network · wired") && NetworkPlace.HOME.label(false).equals("Home network · Wi-Fi"), "labels");
        check(NetworkPlace.UNKNOWN.label(null).isEmpty(), "unknown is not labelled");
    }

    static void tune() {
        TuneAdvice a = TuneAdvice.of(true, 700, 2160, true, true);
        check(a.resolution.equals("3840x2160") && a.preset == QualityPreset.BALANCED && a.maxKbps == 0, "wired 4K: " + a.resolution);
        a = TuneAdvice.of(true, 700, 1080, true, true);
        check(a.resolution.equals("1920x1080"), "never above the display");
        a = TuneAdvice.of(true, 700, 2160, false, true);
        check(a.resolution.equals("1920x1080"), "never above the decoder");
        a = TuneAdvice.of(false, 60, 2160, true, true);
        check(a.resolution.equals("1920x1080") && a.preset == QualityPreset.GAMING && a.maxKbps == 24000, "slow Wi-Fi: " + a.maxKbps);
        a = TuneAdvice.of(false, 400, 2160, true, true);
        check(a.resolution.equals("3840x2160") && a.preset == QualityPreset.BALANCED, "fast Wi-Fi");
        a = TuneAdvice.of(true, -1, 2160, true, true);
        check(a.maxKbps == 0 && a.reasons().contains("wasn't measured"), "unknown speed is said, not guessed");
        check(TuneAdvice.of(false, -1, 2160, true, true).resolution.equals("1920x1080"), "4K is not suggested over unmeasured Wi-Fi");
        a = TuneAdvice.of(false, 8, 2160, true, true);
        check(a.maxKbps == 5000, "bitrate floor");
        check(TuneAdvice.of(true, 700, 2160, true, false).reasons().contains("couldn't be checked"), "unknown decoder is said");
    }

    static void stages() {
        ConnectionStages c = new ConnectionStages("Desktop");
        check(c.steps().size() == 4, "four visible steps");
        c.starting("Desktop");
        check(c.steps().get(0).state == ConnectionStages.State.ACTIVE, "launch active");
        c.complete("Desktop");
        c.starting("name resolution");
        check(c.steps().get(0).state == ConnectionStages.State.DONE && c.steps().get(1).state == ConnectionStages.State.ACTIVE, "network active after launch");
        c.starting("RTSP handshake");
        check(c.steps().get(1).state == ConnectionStages.State.DONE && c.steps().get(2).state == ConnectionStages.State.ACTIVE, "rtsp active");
        c.starting("video stream initialization");
        c.complete("video stream initialization");
        check(c.steps().get(3).state == ConnectionStages.State.ACTIVE, "streams step stays active until connected");
        c.failed("video stream establishment");
        check(c.steps().get(3).state == ConnectionStages.State.FAILED, "failure marks the right step");
        check(c.describeStage("something new").equals("something new"), "unknown stages shown verbatim");
        ConnectionStages d = new ConnectionStages("Game");
        d.starting("Game"); d.connected();
        for (ConnectionStages.Step s : d.steps()) check(s.state == ConnectionStages.State.DONE, "connected completes all");
        long g = d.generation();
        check(d.invalidate() == g + 1, "invalidate bumps generation");
        ConnectionStages e = new ConnectionStages("Game");
        e.starting("Game"); e.failed("unrecognized");
        check(e.steps().get(0).state == ConnectionStages.State.FAILED, "unrecognized failure marks the active step");
    }

    static void panel() {
        check(PanelGeometry.width(1920, 560, 320) == 560, "1080p uses design width");
        check(PanelGeometry.width(1280, 560, 320) <= 1280 / 3, "never more than a third");
        check(PanelGeometry.width(800, 560, 320) == 266, "small screen clamps to a third");
        check(PanelGeometry.width(3840, 1120, 640) == 1120, "4K density scaled design width");
        for (int w = 1; w < 5000; w += 37) check(PanelGeometry.width(w, 560, 320) * 3 <= w, "third rule at width " + w);
        check(PanelGeometry.width(0, 560, 320) == 0, "zero width");
    }

    static void library() {
        List<Library.Game> g = Arrays.asList(new Library.Game(3, "Zelda", false), new Library.Game(1, "alpha Racer", true),
                new Library.Game(2, "Beta Quest", false), new Library.Game(4, "Desktop", false));
        List<Library.Game> byName = Library.view(g, "", Library.Sort.NAME, null);
        check(byName.get(0).name.equals("alpha Racer") && byName.get(3).name.equals("Zelda"), "case-insensitive A-Z");
        check(Library.view(g, "  QUEST beta ", Library.Sort.NAME, null).size() == 1, "multi-word search");
        check(Library.view(g, "nothing", Library.Sort.NAME, null).isEmpty(), "no match");
        List<RecentGames.Entry> rec = Arrays.asList(new RecentGames.Entry("h", 3, "Zelda", 50), new RecentGames.Entry("h", 2, "Beta Quest", 90));
        List<Library.Game> recent = Library.view(g, "", Library.Sort.RECENT, rec);
        check(recent.get(0).id == 2 && recent.get(1).id == 3 && recent.get(2).name.equals("alpha Racer"), "recent first, then A-Z");
    }

    static void settings() {
        List<SettingsCatalog.Item> all = SettingsCatalog.all();
        Set<SettingsCatalog.Group> groups = EnumSet.noneOf(SettingsCatalog.Group.class);
        for (SettingsCatalog.Item i : all) groups.add(i.group);
        check(groups.size() == SettingsCatalog.Group.values().length, "every group has at least one item");
        Set<String> ids = new HashSet<>();
        for (SettingsCatalog.Item i : all) check(ids.add(i.id), "unique id " + i.id);
        check(!SettingsCatalog.search(all, "reduce effects").isEmpty(), "reduce effects searchable");
        check(!SettingsCatalog.search(all, "connection check").isEmpty(), "connection check searchable");
        check(!SettingsCatalog.search(all, "hevc").isEmpty(), "codec searchable");
        check(!SettingsCatalog.search(all, "controller").isEmpty(), "controller options searchable");
        check(!SettingsCatalog.search(all, "bitrate").isEmpty(), "profiles searchable");
        check(SettingsCatalog.search(all, "zzzz-none").isEmpty(), "no results");
        check(SettingsCatalog.search(all, "").size() == all.size(), "empty search shows all");
        for (SettingsCatalog.Item i : all) {
            if (i.type == SettingsCatalog.Type.CHOICE) {
                check(i.values.size() == i.labels.size() && i.values.contains(i.defaultValue), "choice integrity " + i.id);
            }
        }
        boolean reuses = false;
        for (SettingsCatalog.Item i : all) if ("checkbox_enable_hdr".equals(i.key)) reuses = true;
        check(reuses, "reuses existing HDR key");
    }

    static void greeting() {
        check(Greeting.forHour(8, null).equals("Good morning"), "morning");
        check(Greeting.forHour(13, " Mark ").equals("Good afternoon, Mark"), "afternoon with name");
        check(Greeting.forHour(23, "").equals("Good evening"), "evening");
        check(Greeting.forHour(2, null).equals("Good evening"), "night");
    }

    static void art() {
        check(ArtBudget.memoryBytes(512L << 20) == 48L << 20, "memory clamp high");
        check(ArtBudget.memoryBytes(16L << 20) == 8L << 20, "memory clamp low");
        check(ArtBudget.sampleSize(600, 800) == 1, "box art not downsampled");
        check(ArtBudget.sampleSize(3000, 4000) == 4, "large art downsampled");
        for (int e = 100; e < 9000; e += 113) check(Math.max(e, e / 2) / ArtBudget.sampleSize(e, e / 2) < ArtBudget.MAX_EDGE_PX * 2, "decoded edge bounded " + e);
    }
}
