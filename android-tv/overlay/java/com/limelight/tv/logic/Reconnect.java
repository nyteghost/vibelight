package com.limelight.tv.logic;

/** When a dropped stream is retried on its own, and when it is left alone. */
public final class Reconnect {
    public enum Answer { RELAUNCH, GAME_ENDED, OTHER_GAME, UNREACHABLE }

    public static final int MAX_ATTEMPTS = 5;
    private static final long STABLE_MS = 30_000;
    // MoonBridge.ML_ERROR_*
    private static final int ENDED = 0, NO_VIDEO_TRAFFIC = -100, NO_VIDEO_FRAME = -101, PROTECTED = -103, CONVERSION = -104;

    private Reconnect() {}

    /**
     * @param previous attempt that produced this connection, 0 for one the person started
     * @param connectedMs how long the stream ran, negative if it never connected
     * @return the next attempt number, or 0 to stop and show the error
     */
    public static int attemptAfter(int previous, long connectedMs, int errorCode) {
        if (connectedMs < 0) return previous == 0 || previous >= MAX_ATTEMPTS ? 0 : previous + 1;
        if (errorCode == ENDED || errorCode == PROTECTED || errorCode == CONVERSION) return 0;
        if (previous == 0 && (errorCode == NO_VIDEO_TRAFFIC || errorCode == NO_VIDEO_FRAME)) return 0;
        if (connectedMs >= STABLE_MS) return 1;
        return previous >= MAX_ATTEMPTS ? 0 : previous + 1;
    }

    public static int delaySeconds(int attempt) { return Math.max(2, Math.min(10, attempt * 2)); }

    public static Answer check(boolean reachable, int runningId, int appId) {
        if (!reachable) return Answer.UNREACHABLE;
        if (runningId == 0) return Answer.GAME_ENDED;
        return runningId == appId ? Answer.RELAUNCH : Answer.OTHER_GAME;
    }
}
