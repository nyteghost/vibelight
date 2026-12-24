package com.limelight.tv.logic;

import java.util.ArrayList;
import java.util.List;
import java.util.Map;

/** Chooses the game the home screen opens on. {@code running} maps each known PC to its running game id, 0 for none. */
public final class HomeHero {
    private HomeHero() {}

    public static RecentGames.Entry pick(List<RecentGames.Entry> recents, Map<String, Integer> running) {
        RecentGames.Entry newest = null;
        for (RecentGames.Entry e : recents) {
            Integer now = running.get(e.hostUuid);
            if (now == null) continue;
            if (now != 0 && now == e.appId) return e;
            if (newest == null || e.startedAt > newest.startedAt) newest = e;
        }
        return newest;
    }

    public static List<RecentGames.Entry> others(List<RecentGames.Entry> recents, Map<String, Integer> running, RecentGames.Entry hero) {
        List<RecentGames.Entry> out = new ArrayList<>();
        for (RecentGames.Entry e : recents) if (e != hero && running.containsKey(e.hostUuid)) out.add(e);
        return out;
    }
}
