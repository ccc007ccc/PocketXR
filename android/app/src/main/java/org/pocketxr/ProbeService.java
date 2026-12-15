package org.pocketxr;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.Service;
import android.content.Intent;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.PowerManager;
import android.os.Process;
import android.util.Log;
import java.io.File;
import java.io.FileOutputStream;
import java.nio.charset.StandardCharsets;
import java.util.concurrent.atomic.AtomicBoolean;

public final class ProbeService extends Service {
    static { System.loadLibrary("pocketxr_probe"); }
    private static native int runProbe(String directory, String mime, int width, int height,
                                       int fps, int seconds, int streams, boolean capture);
    private final AtomicBoolean running = new AtomicBoolean(false);
    private final Handler handler = new Handler(Looper.getMainLooper());
    private PowerManager.WakeLock wakeLock;

    @Override public IBinder onBind(Intent intent) { return null; }

    @Override public int onStartCommand(Intent intent, int flags, int startId) {
        if (intent == null || !running.compareAndSet(false, true)) return START_NOT_STICKY;
        NotificationManager manager = getSystemService(NotificationManager.class);
        manager.createNotificationChannel(new NotificationChannel("probe", getString(R.string.probe_channel), NotificationManager.IMPORTANCE_LOW));
        startForeground(1, new Notification.Builder(this, "probe")
            .setSmallIcon(android.R.drawable.stat_sys_upload)
            .setContentTitle("PocketXR")
            .setContentText(getString(R.string.probing))
            .setOngoing(true).build());
        String name = intent.getStringExtra("run");
        if (name == null) name = "probe-" + System.currentTimeMillis();
        if (!name.matches("[A-Za-z0-9_-]{1,64}")) { stopSelf(); return START_NOT_STICKY; }
        File directory = new File(new File(getFilesDir(), "runs"), name);
        if (!directory.mkdirs() && !directory.isDirectory()) { stopSelf(); return START_NOT_STICKY; }
        String mime = intent.getStringExtra("mime");
        if (mime == null) mime = "video/hevc";
        int width = intent.getIntExtra("width", 1280), height = intent.getIntExtra("height", 1280);
        int fps = intent.getIntExtra("fps", 72), seconds = intent.getIntExtra("seconds", 6);
        int streams = intent.getIntExtra("streams", 2);
        if (seconds < 1 || seconds > 30) { stopSelf(); return START_NOT_STICKY; }
        final String selectedMime = mime;
        final boolean capture = intent.getBooleanExtra("capture", false);
        PowerManager power = getSystemService(PowerManager.class);
        wakeLock = power.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "PocketXR:probe");
        wakeLock.acquire((seconds + 15L) * 1000L);
        Runnable watchdog = () -> {
            if (running.get()) {
                write(new File(directory, "exit-code.txt"), "124\n");
                Log.e("PocketXR", "Probe watchdog expired: " + directory);
                Process.killProcess(Process.myPid());
            }
        };
        handler.postDelayed(watchdog, (seconds + 10L) * 1000L);
        new Thread(() -> {
            int status = 1;
            try { status = runProbe(directory.getAbsolutePath(), selectedMime, width, height, fps, seconds, streams, capture); }
            catch (Throwable failure) { Log.e("PocketXR", "Native probe failed", failure); }
            write(new File(directory, "exit-code.txt"), status + "\n");
            Log.i("PocketXR", "Probe finished: status=" + status + " directory=" + directory);
            handler.post(() -> {
                handler.removeCallbacks(watchdog);
                if (wakeLock != null && wakeLock.isHeld()) wakeLock.release();
                stopForeground(STOP_FOREGROUND_REMOVE);
                running.set(false);
                stopSelf();
            });
        }, "PocketXR-probe").start();
        return START_NOT_STICKY;
    }

    private static void write(File file, String text) {
        try (FileOutputStream out = new FileOutputStream(file)) { out.write(text.getBytes(StandardCharsets.UTF_8)); }
        catch (Exception failure) { Log.e("PocketXR", "Cannot write result", failure); }
    }
}
