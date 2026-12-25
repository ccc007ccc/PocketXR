// SPDX-License-Identifier: GPL-3.0-or-later
package org.pocketxr;

import android.app.Notification;
import android.app.NotificationManager;
import android.content.ComponentName;
import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.drawable.Drawable;
import android.os.Build;
import android.os.Bundle;
import android.os.SystemClock;
import android.service.notification.NotificationListenerService;
import android.service.notification.StatusBarNotification;
import android.util.Base64;

import java.io.ByteArrayOutputStream;
import java.nio.charset.StandardCharsets;
import java.util.LinkedHashMap;
import java.util.concurrent.ArrayBlockingQueue;
import java.util.concurrent.ThreadPoolExecutor;
import java.util.concurrent.TimeUnit;

/** Mirrors new notifications through the runtime's existing session broker. */
public final class NotificationRelayService extends NotificationListenerService {
    private static final String PREFS = "notification_relay";
    private static final String GAME = "game";
    private static final String UID = "uid";
    private static final int NO_WRAP = Base64.URL_SAFE | Base64.NO_WRAP | Base64.NO_PADDING;
    private static final LinkedHashMap<String, String> recent = new LinkedHashMap<>();
    // Only the newest card matters. Drawable loading and PNG compression never
    // hold up the notification callback or the game's Binder polling thread.
    private static final ThreadPoolExecutor icons = new ThreadPoolExecutor(0, 1, 10, TimeUnit.SECONDS,
            new ArrayBlockingQueue<>(1), new ThreadPoolExecutor.DiscardOldestPolicy());
    private static byte[] pending;
    private static long postedAt, generation;

    public static boolean isEnabled(Context context) {
        return context.getSystemService(NotificationManager.class).isNotificationListenerAccessGranted(
                new ComponentName(context, NotificationRelayService.class));
    }

    public static boolean isAllowed(Context context, String game) {
        try {
            return isAllowed(context, game, context.getPackageManager().getPackageUid(game, 0));
        } catch (android.content.pm.PackageManager.NameNotFoundException ignored) {
            return false;
        }
    }

    private static boolean isAllowed(Context context, String game, int uid) {
        var prefs = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
        return game.equals(prefs.getString(GAME, "")) && uid == prefs.getInt(UID, -1);
    }

    public static synchronized boolean setAllowed(Context context, String game, boolean allowed) {
        var editor = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit();
        if (allowed) {
            try {
                editor.putString(GAME, game).putInt(UID, context.getPackageManager().getPackageUid(game, 0));
            } catch (android.content.pm.PackageManager.NameNotFoundException ignored) {
                return false;
            }
        } else {
            editor.clear();
        }
        clearPending();
        editor.apply();
        return allowed;
    }

    static synchronized void saveOptions(Context context, NotificationOptions options) {
        options.store(context);
        clearPending();
    }

    private static synchronized void clearPending() {
        ++generation;
        icons.getQueue().clear();
        pending = null;
        recent.clear();
    }

    @Override public void onListenerDisconnected() {
        clearPending();
    }

    static synchronized byte[] take(Context context, String game, int uid) {
        if (pending == null || !isAllowed(context, game, uid)) return null;
        byte[] result = pending;
        pending = null;
        return isEnabled(context) && SystemClock.elapsedRealtime() - postedAt < 3500 ? result : null;
    }

    private static String png(Drawable drawable) {
        if (drawable == null) return "";
        Bitmap bitmap = Bitmap.createBitmap(64, 64, Bitmap.Config.ARGB_8888);
        try {
            drawable.setBounds(0, 0, 64, 64);
            drawable.draw(new Canvas(bitmap));
            // A few apps provide a transparent placeholder as their small icon.
            int[] pixels = new int[64 * 64];
            bitmap.getPixels(pixels, 0, 64, 0, 0, 64, 64);
            boolean visible = false;
            for (int pixel : pixels) {
                if ((pixel >>> 24) >= 32) {
                    visible = true;
                    break;
                }
            }
            if (!visible) return "";
            ByteArrayOutputStream output = new ByteArrayOutputStream();
            return bitmap.compress(Bitmap.CompressFormat.PNG, 100, output) && output.size() <= 18432
                    ? Base64.encodeToString(output.toByteArray(), NO_WRAP) : "";
        } finally {
            bitmap.recycle();
        }
    }

    static String icon(Context context, String pkg, Notification notification) {
        var manager = context.getPackageManager();
        // Some apps override the application icon on the launcher activity.
        try {
            var launch = manager.getLaunchIntentForPackage(pkg);
            if (launch != null) {
                var drawable = manager.getActivityIcon(launch);
                if (Build.VERSION.SDK_INT < 30 || !manager.isDefaultApplicationIcon(drawable)) {
                    String image = png(drawable);
                    if (!image.isEmpty()) return image;
                }
            }
        } catch (Exception ignored) { }
        try {
            var drawable = manager.getApplicationIcon(pkg);
            if (Build.VERSION.SDK_INT < 30 || !manager.isDefaultApplicationIcon(drawable)) {
                String image = png(drawable);
                if (!image.isEmpty()) return image;
            }
        } catch (Exception ignored) { }
        try {
            var small = notification.getSmallIcon();
            if (small != null) return png(small.loadDrawable(context));
        } catch (Exception ignored) { }
        return "";
    }

    private static String clean(CharSequence value, int maxLength) {
        if (value == null) return "";
        String text = value.toString().replaceAll("[\\p{Cc}\\p{Zl}\\p{Zp}]+", " ").trim();
        int length = text.codePointCount(0, text.length());
        return length <= maxLength ? text : text.substring(0, text.offsetByCodePoints(0, maxLength - 1)) + "…";
    }

    static String content(String pkg, Notification notification, NotificationOptions options) {
        if (!options.accepts(pkg) || notification == null || notification.visibility == Notification.VISIBILITY_SECRET ||
                (notification.flags & Notification.FLAG_GROUP_SUMMARY) != 0) return null;
        Bundle extras = notification.extras;
        if (extras == null) return null;
        String title = clean(extras.getCharSequence(Notification.EXTRA_TITLE), 96);
        String body = options.getStyle().getShowBody() ? clean(extras.getCharSequence(Notification.EXTRA_TEXT), 256) : "";
        if (title.isEmpty() && body.isEmpty() && (options.getStyle().getShowBody() ||
                !extras.containsKey(Notification.EXTRA_TEXT))) return null;
        return (title.isEmpty() ? pkg : title) + '\t' + body;
    }

    static byte[] encode(Context context, String pkg, Notification notification, String content, NotificationStyle style) {
        String image = style.getShowIcon() ? icon(context, pkg, notification) : "";
        String message = "PXN3\t" + pkg + '\t' + content + '\t' + image + '\t' + style.getScale() + '\t' +
                style.getOpacity() + '\t' + style.getLegacyBlur() + '\t' + style.getSeconds() + '\t' +
                (style.getShowIcon() ? "1" : "0") + '\t' + style.getMaterial();
        return message.getBytes(StandardCharsets.UTF_8);
    }

    @Override public void onNotificationPosted(StatusBarNotification status) {
        if (status == null || getPackageName().equals(status.getPackageName())) return;
        var prefs = getSharedPreferences(PREFS, Context.MODE_PRIVATE);
        String game = prefs.getString(GAME, "");
        Bundle session = RuntimeProvider.session(game);
        if (session == null || !"pocketxr".equals(session.getString("backend"))) return;
        String pkg = status.getPackageName();
        Notification notification = status.getNotification();
        String key = status.getKey();
        synchronized (NotificationRelayService.class) {
            if (!game.equals(prefs.getString(GAME, ""))) return;
            var options = NotificationOptions.read(this);
            String content = content(pkg, notification, options);
            if (content == null || content.equals(recent.get(key))) return;
            recent.put(key, content);
            if (recent.size() > 64) recent.remove(recent.keySet().iterator().next());
            long id = ++generation;
            pending = null;
            postedAt = SystemClock.elapsedRealtime();
            icons.execute(() -> {
                byte[] message = encode(getApplicationContext(), pkg, notification, content, options.getStyle());
                synchronized (NotificationRelayService.class) {
                    if (id == generation) pending = message;
                }
            });
        }
    }
}
