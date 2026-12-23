package org.pocketxr;

import android.app.Notification;
import android.content.ComponentName;
import android.content.Intent;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.drawable.Drawable;
import android.provider.Settings;
import android.service.notification.NotificationListenerService;
import android.service.notification.StatusBarNotification;
import android.util.Base64;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.HashSet;
import java.util.List;
import java.util.Set;

/** Bridges phone notifications to the active PocketXR receiver connection. */
public final class NotificationRelayService extends NotificationListenerService {
    private static final Object FILE_LOCK = new Object();
    private static final int MAX_EVENTS = 64;
    private static final Set<String> RECENT = new HashSet<>();
    private volatile boolean running;
    private Thread clickThread;

    private File root() {
        File root = new File(getFilesDir(), "pocketxr-stream-state/pocketxr");
        if (!root.isDirectory()) root.mkdirs();
        return root;
    }

    private static String encode(String value) {
        String clean = value == null ? "" : value.replace('\n', ' ').replace('\r', ' ').replace('\t', ' ');
        return Base64.encodeToString(clean.getBytes(StandardCharsets.UTF_8),
                Base64.URL_SAFE | Base64.NO_WRAP | Base64.NO_PADDING);
    }

    private String saveIcon(StatusBarNotification status) {
        try {
            Notification notification = status.getNotification();
            if (notification == null || notification.getSmallIcon() == null) return "";
            String key = Integer.toUnsignedString((status.getPackageName() + "\n" + status.getId()).hashCode(), 16);
            File directory = new File(root(), "notification-icons");
            if (!directory.isDirectory() && !directory.mkdirs()) return "";
            File output = new File(directory, key + ".png");
            if (output.isFile() && output.length() > 0) return output.getName();
            Drawable drawable = notification.getSmallIcon().loadDrawable(this);
            if (drawable == null) return "";
            int size = 64;
            Bitmap bitmap = Bitmap.createBitmap(size, size, Bitmap.Config.ARGB_8888);
            Canvas canvas = new Canvas(bitmap);
            drawable.setBounds(0, 0, size, size);
            drawable.draw(canvas);
            ByteArrayOutputStream bytes = new ByteArrayOutputStream();
            if (!bitmap.compress(Bitmap.CompressFormat.PNG, 100, bytes)) return "";
            byte[] data = bytes.toByteArray();
            if (data.length > 64 * 1024) return "";
            try (FileOutputStream stream = new FileOutputStream(output, false)) {
                stream.write(data);
                stream.getFD().sync();
            }
            return output.getName();
        } catch (Exception ignored) {
            return "";
        }
    }

    private void appendEvent(StatusBarNotification status, String title, String text) {
        String icon = saveIcon(status);
        String line = encode(status.getPackageName()) + '\t' + encode(title) + '\t' + encode(text) + '\t' + encode(icon) + '\n';
        File file = new File(root(), "notification-events");
        synchronized (FILE_LOCK) {
            try (FileOutputStream output = new FileOutputStream(file, true)) {
                output.write(line.getBytes(StandardCharsets.US_ASCII));
                output.getFD().sync();
                List<String> lines = Files.readAllLines(file.toPath(), StandardCharsets.US_ASCII);
                if (lines.size() > MAX_EVENTS) {
                    try (FileOutputStream trimmed = new FileOutputStream(file, false)) {
                        for (String retained : lines.subList(lines.size() - MAX_EVENTS, lines.size())) {
                            trimmed.write(retained.getBytes(StandardCharsets.US_ASCII));
                            trimmed.write('\n');
                        }
                        trimmed.getFD().sync();
                    }
                }
            } catch (Exception ignored) {
                // Notification mirroring must never affect the game process.
            }
        }
    }

    private void consumeClicks() {
        File file = new File(root(), "notification-clicks");
        if (!file.isFile()) return;
        List<String> clicks;
        synchronized (FILE_LOCK) {
            try {
                clicks = Files.readAllLines(file.toPath(), StandardCharsets.UTF_8);
                if (!clicks.isEmpty()) new FileOutputStream(file, false).close();
            } catch (Exception ignored) {
                return;
            }
        }
        for (String packageName : clicks) {
            String value = packageName.trim();
            if (!value.matches("[A-Za-z0-9_]+(\\.[A-Za-z0-9_]+)+")) continue;
            try {
                Intent launch = getPackageManager().getLaunchIntentForPackage(value);
                if (launch == null) continue;
                launch.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_RESET_TASK_IF_NEEDED);
                startActivity(launch);
            } catch (Exception ignored) {
                // Android may reject a background activity launch.
            }
        }
    }

    @Override public void onListenerConnected() {
        super.onListenerConnected();
        running = true;
        clickThread = new Thread(() -> {
            while (running) {
                consumeClicks();
                try { Thread.sleep(250L); } catch (InterruptedException ignored) { break; }
            }
        }, "PocketXR-notification-clicks");
        clickThread.start();
    }

    @Override public void onListenerDisconnected() {
        running = false;
        if (clickThread != null) clickThread.interrupt();
        clickThread = null;
        super.onListenerDisconnected();
    }

    @Override public void onDestroy() {
        running = false;
        if (clickThread != null) clickThread.interrupt();
        super.onDestroy();
    }

    @Override public void onNotificationPosted(StatusBarNotification status) {
        if (status == null || getPackageName().equals(status.getPackageName())) return;
        Notification notification = status.getNotification();
        if (notification == null || (notification.flags & Notification.FLAG_GROUP_SUMMARY) != 0) return;
        CharSequence titleValue = notification.extras == null ? null
                : notification.extras.getCharSequence(Notification.EXTRA_TITLE);
        CharSequence textValue = notification.extras == null ? null
                : notification.extras.getCharSequence(Notification.EXTRA_TEXT);
        String title = titleValue == null ? status.getPackageName() : titleValue.toString().trim();
        String text = textValue == null ? "" : textValue.toString().trim();
        if (title.isEmpty() && text.isEmpty()) return;
        title = title.substring(0, Math.min(title.length(), 256));
        text = text.substring(0, Math.min(text.length(), 768));
        String fingerprint = status.getKey() + '\n' + title + '\n' + text;
        synchronized (RECENT) {
            if (!RECENT.add(fingerprint)) return;
            if (RECENT.size() > 256) RECENT.clear();
        }
        appendEvent(status, title, text);
    }

    public static boolean isEnabled(android.content.Context context) {
        String enabled = Settings.Secure.getString(context.getContentResolver(), "enabled_notification_listeners");
        return enabled != null && enabled.contains(new ComponentName(context, NotificationRelayService.class).flattenToString());
    }
}
