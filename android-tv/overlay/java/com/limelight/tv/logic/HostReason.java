package com.limelight.tv.logic;

import java.util.regex.Matcher;
import java.util.regex.Pattern;

/** Turns what the core reported while connecting into the text on the failure screen. */
public final class HostReason {
    // HostHttpResponseException.getMessage()
    private static final Pattern HOST = Pattern.compile("Host PC returned error: (.*) \\(Error code: (-?\\d+)\\)", Pattern.DOTALL);

    private HostReason() {}

    /**
     * @param message last message the core showed before it gave up, or null
     * @param coreText the core's generic failure text
     */
    public static String describe(String message, String hostName, String coreText) {
        if (message == null || message.trim().isEmpty()) return coreText;
        Matcher m = HOST.matcher(message);
        if (!m.matches()) return message.trim() + "\n" + coreText;
        String reason = m.group(1).trim(), code = " (error " + m.group(2) + ")";
        if (reason.isEmpty()) return coreText;
        if (reason.contains("private display could be connected"))
            return hostName + " couldn't create the virtual screen it streams from. This can follow a system update, so check the PC for a Vibebeam update.\n" + reason + code;
        return hostName + " says: " + reason + code;
    }
}
