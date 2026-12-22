// SPDX-License-Identifier: GPL-3.0-or-later
package org.pocketxr;

import android.app.Activity;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.view.Gravity;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;
import java.net.Inet4Address;
import java.net.NetworkInterface;
import java.util.Collections;

/** Loaded from the runtime APK into the host Activity. Use platform APIs only. */
public final class PhonePanel {
    private final Activity host;
    private final android.content.Context strings;
    private final String pin;
    private final int protocol;
    private final Handler ui = new Handler(Looper.getMainLooper());
    private volatile Surface surface;
    private View overlay;
    private int mode, width, height;

    public PhonePanel(Activity activity, String pin, int protocol) {
        this.host = activity;
        // The host Activity can belong to a game with its own resource IDs.
        try {
            strings = activity.createPackageContext("org.pocketxr", 0);
        } catch (android.content.pm.PackageManager.NameNotFoundException e) {
            throw new IllegalStateException("PocketXR resources unavailable", e);
        }
        this.pin = pin;
        this.protocol = protocol;
    }

    // Called by the runtime telemetry worker. Never enumerate networks on the UI thread.
    public Surface update(int next, int w, int h) {
        if (next < 0 && host.getPackageName().equals("org.pocketxr.scene")) next = 0;
        if (next != mode || w != width || h != height) {
            mode = next;
            width = w;
            height = h;
            surface = null;
            final int displayMode = next;
            String ip = next < 0 ? address() : "";
            ui.post(() -> {
                try {
                    detach();
                    if (host.isFinishing() || host.isDestroyed() || displayMode == 0) return;
                    if (displayMode < 0) waiting(ip);
                    else preview(w, h);
                } catch (RuntimeException ignored) {
                    Log.w("PocketXRPreview", "Phone display unavailable");
                }
            });
            return null;
        }
        Surface current = surface;
        return current != null && current.isValid() ? current : null;
    }

    private void detach() {
        if (overlay != null && overlay.getParent() instanceof ViewGroup parent) parent.removeView(overlay);
        overlay = null;
        surface = null;
    }

    private String address() {
        try {
            for (NetworkInterface net : Collections.list(NetworkInterface.getNetworkInterfaces())) {
                if (!net.getName().startsWith("wlan") && !net.getName().startsWith("eth")) continue;
                for (var ip : Collections.list(net.getInetAddresses())) {
                    if (ip instanceof Inet4Address && !ip.isLoopbackAddress()) return ip.getHostAddress();
                }
            }
        } catch (Exception ignored) { /* Some phones restrict network enumeration. */ }
        return strings.getString(R.string.wifi);
    }
    private int dp(int n) { return Math.round(host.getResources().getDisplayMetrics().density * n); }
    private void line(LinearLayout panel, String value, int size, int tint, int gap) {
        TextView label = new TextView(host);
        label.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
        label.setTextSize(size);
        label.setTextColor(tint);
        label.setText(value);
        label.setPadding(0, dp(gap), 0, 0);
        panel.addView(label);
    }
    private void waiting(String ip) {
        LinearLayout card = new LinearLayout(host);
        card.setOrientation(LinearLayout.VERTICAL);
        GradientDrawable bg = new GradientDrawable(GradientDrawable.Orientation.TL_BR,
                new int[]{0xff192849, 0xff11192e});
        bg.setCornerRadius(dp(22));
        bg.setStroke(dp(1), 0xff384b75);
        card.setBackground(bg);
        card.setPadding(dp(24),dp(18),dp(24),dp(20));
        line(card,strings.getString(R.string.overlay_wait),17,0xff71e9db,0);
        line(card,ip,24,0xfff1f5ff,10);
        if (!pin.isEmpty()) line(card,strings.getString(R.string.overlay_pin,pin),16,0xffc6c3ff,6);
        line(card,switch (protocol) {
            case 4 -> strings.getString(R.string.overlay_pocketxr);
            case 0 -> strings.getString(R.string.overlay_wivrn);
            case 1 -> strings.getString(R.string.overlay_alvr);
            case 2 -> strings.getString(R.string.overlay_alxr);
            default -> strings.getString(R.string.overlay_auto);
        },13,0xffbbcce9,10);
        FrameLayout.LayoutParams pos = new FrameLayout.LayoutParams(-2,-2,Gravity.CENTER);
        pos.setMargins(dp(12),dp(8),dp(12),dp(8));
        overlay = card;
        host.addContentView(card,pos);
        card.post(() -> {
            if (card.isShown()) Log.i("PocketXRPreview","Waiting panel visible");
        });
    }
    private void preview(int w, int h) {
        FrameLayout frame = new FrameLayout(host);
        frame.setBackgroundColor(0xff040811);
        SurfaceView view = new SurfaceView(host);
        view.setZOrderMediaOverlay(true);
        view.getHolder().setFixedSize(w, h);
        view.getHolder().addCallback(new SurfaceHolder.Callback() {
            @Override public void surfaceCreated(SurfaceHolder holder) {}
            @Override public void surfaceChanged(SurfaceHolder holder,int format,int x,int y) {
                if (overlay == frame && x == w && y == h) surface = holder.getSurface();
            }
            @Override public void surfaceDestroyed(SurfaceHolder holder) {
                if (overlay == frame) surface = null;
            }
        });
        frame.addView(view,new FrameLayout.LayoutParams(w,h,Gravity.CENTER));
        frame.addOnLayoutChangeListener((v,l,t,r,b,ol,ot,or,ob) -> {
            float scale = Math.min((r-l)/(float)w,(b-t)/(float)h);
            if (scale <= 0) return;
            var pos = view.getLayoutParams();
            int targetW = Math.round(scale*w), targetH = Math.round(scale*h);
            if (pos.width == targetW && pos.height == targetH) return;
            pos.width = targetW;
            pos.height = targetH;
            view.setLayoutParams(pos);
        });
        overlay = frame;
        host.addContentView(frame,new FrameLayout.LayoutParams(-1,-1));
    }
}
