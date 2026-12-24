package com.limelight.tv.logic;

/** What pressing Play should do next, asked again on every host update while waiting. */
public final class PlayPlan {
    public enum Step { START, PAIR, OTHER_GAME, WAKE, WAIT, GIVE_UP }

    public static final long TIMEOUT_MS = 120_000, WAKE_EVERY_MS = 10_000;

    private PlayPlan() {}

    /** @param sinceWakeMs time since the last wake packet, negative if none was sent */
    public static Step next(HostStatus status, int runningId, int appId, long sinceWakeMs, long elapsedMs) {
        switch (status.kind) {
            case PAIRING_NEEDED: return Step.PAIR;
            case READY:
            case GAME_RUNNING: return runningId == 0 || runningId == appId ? Step.START : Step.OTHER_GAME;
            default: break;
        }
        if (elapsedMs >= TIMEOUT_MS) return Step.GIVE_UP;
        if (status.kind == HostStatus.Kind.CHECKING) return Step.WAIT;
        if (!status.canWake) return Step.GIVE_UP;
        return sinceWakeMs < 0 || sinceWakeMs >= WAKE_EVERY_MS ? Step.WAKE : Step.WAIT;
    }
}
