package com.limelight.tv.logic;

import java.util.Locale;

/** Where a PC's address says it is. Decided from the address alone; nothing is looked up. */
public enum NetworkPlace {
    HOME("Home network"), VPN("VPN"), AWAY("Away from home"), UNKNOWN("");

    private final String text;
    NetworkPlace(String text) { this.text = text; }

    /** @param wired null when Android does not say */
    public String label(Boolean wired) {
        return this == UNKNOWN || wired == null ? text : text + (wired ? " · wired" : " · Wi-Fi");
    }

    public static NetworkPlace of(String address) {
        if (address == null) return UNKNOWN;
        String a = address.trim().toLowerCase(Locale.ROOT).replace("[", "").replace("]", "");
        if (a.endsWith(".local")) return HOME;
        if (a.contains(":")) {
            if (a.startsWith("fd7a:115c:a1e0:")) return VPN; // Tailscale
            // A public IPv6 address can belong to a PC on this same network, so it stays unknown.
            return a.matches("(fe[89ab]|f[cd]).*") ? HOME : UNKNOWN;
        }
        if (!a.matches("\\d{1,3}(\\.\\d{1,3}){3}")) return UNKNOWN;
        String[] p = a.split("\\.");
        int[] n = new int[4];
        for (int i = 0; i < 4; i++) if ((n[i] = Integer.parseInt(p[i])) > 255) return UNKNOWN;
        if (n[0] == 100 && n[1] >= 64 && n[1] <= 127) return VPN;
        if (n[0] == 0 || n[0] == 127) return UNKNOWN;
        boolean local = n[0] == 10 || (n[0] == 172 && n[1] >= 16 && n[1] <= 31) || (n[0] == 192 && n[1] == 168) || (n[0] == 169 && n[1] == 254);
        return local ? HOME : AWAY;
    }
}
