package com.limelight.tv.ui;

import android.app.Activity;
import android.graphics.drawable.GradientDrawable;
import android.view.Gravity;
import android.view.View;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.TextView;

import com.limelight.nvstream.http.ComputerDetails;
import com.limelight.nvstream.http.NvApp;

/** Wide game card with the host's box art, used by the home screen and the library. */
public final class GameBanner {
    private GameBanner() {}

    public static FrameLayout build(Activity a, ComputerDetails host, String uniqueId, NvApp app, ArtworkLoader.Callback done) {
        final FrameLayout card = new FrameLayout(a);
        card.setFocusable(true);
        card.setClickable(true);
        card.setContentDescription(app.getAppName());
        card.setForeground(Vibe.focusable(a, 0, Vibe.RADIUS_SMALL_DP));
        card.setBackground(Vibe.rounded(a, Vibe.SURFACE, 0, Vibe.RADIUS_SMALL_DP, 0));
        card.setClipToOutline(true);
        final ImageView bg = new ImageView(a);
        bg.setScaleType(ImageView.ScaleType.CENTER_CROP);
        bg.setAlpha(0.35f);
        card.addView(bg, new FrameLayout.LayoutParams(-1, -1));
        final ImageView fg = new ImageView(a);
        fg.setScaleType(ImageView.ScaleType.FIT_CENTER);
        card.addView(fg, new FrameLayout.LayoutParams(-1, -1));
        // The name alone is the fallback until (or unless) host art arrives.
        final TextView name = Vibe.oneLine(a, app.getAppName(), Vibe.LABEL, Vibe.TEXT, true);
        name.setPadding(Vibe.dp(a, 14), Vibe.dp(a, 22), Vibe.dp(a, 14), Vibe.dp(a, 10));
        name.setBackground(new GradientDrawable(GradientDrawable.Orientation.BOTTOM_TOP, new int[]{0xE6060918, 0x00060918}));
        card.addView(name, Vibe.frame(-1, -2, Gravity.BOTTOM));
        if (app.isHdrSupported()) badge(a, card, "HDR", Vibe.ACCENT2, Gravity.END);
        if (host.runningGameId == app.getAppId()) badge(a, card, "Running", Vibe.ACCENT, Gravity.START);
        ArtworkLoader.get(a).load(a, fg, host, uniqueId, app, bmp -> {
            if (bmp != null) bg.setImageBitmap(bmp);
            if (done != null) done.onResult(bmp);
        });
        return card;
    }

    private static void badge(Activity a, FrameLayout card, String text, int color, int side) {
        TextView t = Vibe.oneLine(a, text, Vibe.LABEL, Vibe.BG, true);
        t.setPadding(Vibe.dp(a, 10), Vibe.dp(a, 2), Vibe.dp(a, 10), Vibe.dp(a, 2));
        t.setBackground(Vibe.rounded(a, color, 0, 999, 0));
        FrameLayout.LayoutParams lp = Vibe.frame(-2, -2, Gravity.TOP | side);
        lp.setMargins(Vibe.dp(a, 8), Vibe.dp(a, 8), Vibe.dp(a, 8), 0);
        card.addView(t, lp);
    }

    /** Runs {@code onFocus} when the card gains focus, on top of the shared focus motion. */
    public static void focus(View card, Runnable onFocus) {
        Vibe.focusMotion(card, 1.06f);
        final View.OnFocusChangeListener motion = card.getOnFocusChangeListener();
        card.setOnFocusChangeListener((v, has) -> {
            motion.onFocusChange(v, has);
            if (has && onFocus != null) onFocus.run();
        });
    }
}
