package org.pocketxr;

import android.app.Notification;
import android.app.NotificationManager;
import android.content.ComponentName;
import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.drawable.Drawable;
import android.os.Bundle;
import android.os.SystemClock;
import android.service.notification.NotificationListenerService;
import android.service.notification.StatusBarNotification;
import android.util.Base64;

import java.io.ByteArrayOutputStream;
import java.nio.charset.StandardCharsets;
import java.util.LinkedHashMap;

/** Mirrors new notifications through the runtime's existing session broker. */
public final class NotificationRelayService extends NotificationListenerService {
    private static final String PREFS = "notification_relay";
    private static final String GAME = "game";
    private static final String UID = "uid";
    private static final int NO_WRAP = Base64.URL_SAFE | Base64.NO_WRAP | Base64.NO_PADDING;
    private static final LinkedHashMap<String, String> recent = new LinkedHashMap<>();
    private static byte[] pending;
    private static long postedAt;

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
        pending = null;
        recent.clear();
        editor.apply();
        return allowed;
    }

    static synchronized byte[] take(Context context, String game, int uid) {
        if (pending == null || !isAllowed(context, game, uid)) return null;
        byte[] result = pending;
        pending = null;
        return isEnabled(context) && SystemClock.elapsedRealtime() - postedAt < 3500 ? result : null;
    }

    private String icon(StatusBarNotification status) {
        try {
            var smallIcon = status.getNotification().getSmallIcon();
            if (smallIcon == null) return "";
            Drawable drawable = smallIcon.loadDrawable(this);
            if (drawable == null) return "";
            int size = 64;
            Bitmap bitmap = Bitmap.createBitmap(size, size, Bitmap.Config.ARGB_8888);
            drawable.setBounds(0, 0, size, size);
            drawable.draw(new Canvas(bitmap));
            ByteArrayOutputStream output = new ByteArrayOutputStream();
            return bitmap.compress(Bitmap.CompressFormat.PNG, 100, output)
                    ? Base64.encodeToString(output.toByteArray(), NO_WRAP) : "";
        } catch (Exception ignored) {
            return "";
        }
    }

    private static String clean(CharSequence value, int maxLength) {
        if (value == null) return "";
        String text = value.toString().replaceAll("[\\p{Cc}\\p{Zl}\\p{Zp}]+", " ").trim();
        int length = text.codePointCount(0, text.length());
        return length <= maxLength ? text : text.substring(0, text.offsetByCodePoints(0, maxLength - 1)) + "…";
    }

    @Override public void onNotificationPosted(StatusBarNotification status) {
        if (status == null || getPackageName().equals(status.getPackageName())) return;
        var prefs = getSharedPreferences(PREFS, Context.MODE_PRIVATE);
        String game = prefs.getString(GAME, "");
        Bundle session = RuntimeProvider.session(game);
        if (session == null || !"pocketxr".equals(session.getString("backend"))) return;
        Notification notification = status.getNotification();
        if (notification == null || notification.visibility == Notification.VISIBILITY_SECRET ||
                (notification.flags & Notification.FLAG_GROUP_SUMMARY) != 0) return;
        Bundle extras = notification.extras;
        String title = clean(extras == null ? null : extras.getCharSequence(Notification.EXTRA_TITLE), 96);
        String text = clean(extras == null ? null : extras.getCharSequence(Notification.EXTRA_TEXT), 256);
        if (title.isEmpty() && text.isEmpty()) return;
        String content = title + '\n' + text;
        String key = status.getKey();
        synchronized (NotificationRelayService.class) {
            if (!game.equals(prefs.getString(GAME, "")) || content.equals(recent.get(key))) return;
            recent.put(key, content);
            if (recent.size() > 64) recent.remove(recent.keySet().iterator().next());
            String message = "PXN1\t" + status.getPackageName() + '\t' +
                    (title.isEmpty() ? status.getPackageName() : title) + '\t' + text + '\t' + icon(status);
            pending = message.getBytes(StandardCharsets.UTF_8);
            postedAt = SystemClock.elapsedRealtime();
        }
    }
}
