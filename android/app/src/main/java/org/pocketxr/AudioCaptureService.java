package org.pocketxr;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Intent;
import android.content.Context;
import android.content.pm.ServiceInfo;
import android.media.AudioAttributes;
import android.media.AudioFormat;
import android.media.AudioPlaybackCaptureConfiguration;
import android.media.AudioRecord;
import android.media.projection.MediaProjection;
import android.media.projection.MediaProjectionManager;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.SystemClock;
import org.json.JSONObject;
import java.io.File;
import java.io.FileOutputStream;
import java.nio.charset.StandardCharsets;

/** Captures only the registered game's playback after Android's user consent. */
public final class AudioCaptureService extends Service {
    static final String STOP = "org.pocketxr.STOP_AUDIO";
    private AudioRecord recorder;
    private MediaProjection projection;
    private Thread reader;
    private volatile boolean running;
    private long frames, began;
    private long nonzeroSamples;
    private int peak;
    static volatile String lastError;
    private String failure;
    private void saveStatistics(boolean active) {
        try {
            JSONObject result = new JSONObject().put("captured_frames",frames).put("sample_rate",48000)
                    .put("channels",2).put("queue_drops",AudioBridge.droppedPackets())
                    .put("nonzero_samples",nonzeroSamples).put("peak_pcm16",peak).put("running",active)
                    .put("elapsed_ms",began==0?0:SystemClock.elapsedRealtime()-began);
            if (failure != null) result.put("error",failure);
            File directory = new File(getFilesDir(), "diagnostics"); directory.mkdirs();
            File temporary = new File(directory,"audio-capture.tmp");
            try (FileOutputStream output = new FileOutputStream(temporary)) {
                output.write(result.toString().getBytes(StandardCharsets.UTF_8));
            }
            if (!temporary.renameTo(new File(directory,"audio-capture.json"))) temporary.delete();
        } catch (Exception ignored) {}
    }
    static int captureUid(Context context, String game) {
        if (game == null || game.equals(context.getPackageName())) return -1;
        try {
            android.content.pm.PackageManager pm = context.getPackageManager();
            android.content.pm.PackageInfo info = pm.getPackageInfo(game, 0);
            if (info.sharedUserId != null || info.applicationInfo == null ||
                    !info.applicationInfo.enabled || info.applicationInfo.uid < android.os.Process.FIRST_APPLICATION_UID)
                return -1;
            return info.applicationInfo.uid;
        } catch (android.content.pm.PackageManager.NameNotFoundException ignored) { return -1; }
    }
    private void foreground(String game) {
        NotificationManager manager = getSystemService(NotificationManager.class);
        manager.createNotificationChannel(new NotificationChannel("game-audio", getString(R.string.audio_channel), NotificationManager.IMPORTANCE_LOW));
        Intent stop = new Intent(this, AudioCaptureService.class).setAction(STOP);
        PendingIntent action = PendingIntent.getService(this, 0, stop, PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
        Notification notification = new Notification.Builder(this, "game-audio")
                .setSmallIcon(android.R.drawable.ic_media_play).setContentTitle(getString(R.string.audio_title))
                .setContentText(getString(R.string.share_notification, game)).setOngoing(true)
                .addAction(new Notification.Action.Builder(null, getString(R.string.stop_share), action).build()).build();
        startForeground(2, notification, ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PROJECTION);
    }
    @Override public int onStartCommand(Intent intent, int flags, int id) {
        if (intent == null || STOP.equals(intent.getAction())) { stopSelf(); return START_NOT_STICKY; }
        if (running) return START_NOT_STICKY;
        lastError = null;
        try {
            String game = intent.getStringExtra("game");
            int uid = captureUid(this, game);
            if (uid < 0) throw new IllegalArgumentException("Game is missing or has a shared UID");
            foreground(game);
            if (checkSelfPermission(android.Manifest.permission.RECORD_AUDIO) != android.content.pm.PackageManager.PERMISSION_GRANTED)
                throw new SecurityException("Audio permission revoked");
            Intent consent = intent.getParcelableExtra("consent");
            int result = intent.getIntExtra("result", 0);
            if (consent == null || result != android.app.Activity.RESULT_OK) throw new SecurityException("Missing audio sharing consent");
            projection = getSystemService(MediaProjectionManager.class).getMediaProjection(result, consent);
            projection.registerCallback(new MediaProjection.Callback() {
                @Override public void onStop() { stopSelf(); }
            }, new Handler(Looper.getMainLooper()));
            AudioPlaybackCaptureConfiguration capture = new AudioPlaybackCaptureConfiguration.Builder(projection)
                    .addMatchingUid(uid).addMatchingUsage(AudioAttributes.USAGE_GAME)
                    .addMatchingUsage(AudioAttributes.USAGE_MEDIA).addMatchingUsage(AudioAttributes.USAGE_UNKNOWN).build();
            AudioFormat format = new AudioFormat.Builder().setSampleRate(48000)
                    .setChannelMask(AudioFormat.CHANNEL_IN_STEREO).setEncoding(AudioFormat.ENCODING_PCM_16BIT).build();
            int minimum = AudioRecord.getMinBufferSize(48000, AudioFormat.CHANNEL_IN_STEREO, AudioFormat.ENCODING_PCM_16BIT);
            recorder = new AudioRecord.Builder().setAudioPlaybackCaptureConfig(capture)
                    .setAudioFormat(format).setBufferSizeInBytes(Math.max(minimum,1920*4)).build();
            recorder.startRecording();
            if (recorder.getRecordingState() != AudioRecord.RECORDSTATE_RECORDING)
                throw new IllegalStateException("Cannot start capture");
            running = true; began = SystemClock.elapsedRealtime();
            AudioBridge.setTarget(game, uid);
            reader = new Thread(() -> {
                byte[] block = new byte[1920];
                long nextReport=SystemClock.elapsedRealtime();
                while (running) {
                    int size;
                    try { size = recorder.read(block, 0, block.length, AudioRecord.READ_BLOCKING); }
                    catch (RuntimeException error) { size = -1; }
                    if (size <= 0) { if (running) { failure="capture_read"; stopSelf(); } break; }
                    frames += size/4;
                    for(int position=0;position+1<size;position+=2) {
                        int value=(short)((block[position]&255) | (block[position+1]<<8));
                        if(value!=0) ++nonzeroSamples;
                        peak=Math.max(peak,Math.abs(value));
                    }
                    AudioBridge.submit(block,size);
                    long now=SystemClock.elapsedRealtime();
                    if(now>=nextReport) { saveStatistics(true); nextReport=now+1000; }
                }
            }, "PocketXRPlaybackCapture");
            reader.start();
        } catch (Exception error) { failure=error.getClass().getSimpleName(); stopSelf(); }
        return START_NOT_STICKY;
    }
    @Override public void onDestroy() {
        running = false; AudioBridge.setTarget(null, -1);
        if (recorder != null) { try { recorder.stop(); } catch (Exception ignored) {} }
        if (reader != null) { try { reader.join(1000); } catch (InterruptedException error) { Thread.currentThread().interrupt(); } }
        if (recorder != null) recorder.release();
        if (projection != null) projection.stop();
        lastError = failure;
        saveStatistics(false);
        super.onDestroy();
    }
    @Override public IBinder onBind(Intent intent) { return null; }
}
