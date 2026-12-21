package org.pocketxr;

import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.os.BatteryManager;
import android.os.Binder;
import android.os.Bundle;
import android.os.PowerManager;
import android.os.SystemClock;
import java.io.File;
import java.io.FileWriter;
import org.json.JSONObject;

/** One explicitly armed comparison in a live game. Never persist preview overrides. */
final class PreviewTrial {
    private static final int[] ORDER = {0, 1, 2, 2, 1, 0};
    private static final int BLOCK = 10;
    private static String owner;
    private static int pid, index;
    private static long last;

    static synchronized int sample(Context context, String game, String backend, Bundle metrics, int saved) {
        long now = SystemClock.elapsedRealtime();
        if (owner != null && now - last > 2500) owner = null;
        if (owner != null && !owner.equals(game)) return saved;
        File root = new File(context.getCacheDir(), "preview-trial-" + game);
        File request = new File(root, "request");
        File active = new File(root, "active");
        if (owner == null) {
            if (!request.isFile()) return saved;
            long age = System.currentTimeMillis() - request.lastModified();
            if (age < 0 || age > 15000 || !request.renameTo(active)) return saved;
            owner = game;
            pid = Binder.getCallingPid();
            index = 0;
            last = now;
        }
        if (metrics == null || backend == null || backend.isEmpty() || pid != Binder.getCallingPid()
                || !active.isFile()) {
            owner = null;
            active.delete();
            return saved;
        }
        last = now;
        // The first row is the pre-test baseline. After 60 intervals return to
        // the saved value, then observe two more intervals to verify restoration.
        int next = index < ORDER.length * BLOCK ? ORDER[index / BLOCK] : saved;
        long identity = Binder.clearCallingIdentity();
        try {
            JSONObject row = new JSONObject().put("index", index).put("time_ms", now)
                .put("backend", backend).put("saved", saved).put("next", next);
            for (String key : new String[]{"width", "height", "hz", "encoder_target", "rejected_target",
                    "app_fps", "fresh_fps", "reuse_fps", "fps", "kbps", "encode_us", "video_drops",
                    "preview_mode", "preview_fps", "preview_limit", "input_skips", "swap_peak_us",
                    "fence_peak_us", "queue_us", "send_us", "queue_depth", "loss_events", "network_us",
                    "decode_us", "decoder_queue_us", "pipeline_us", "client_fps", "rtt_us"})
                row.put(key, metrics.getInt(key, -1));
            Intent battery = context.registerReceiver(null, new IntentFilter(Intent.ACTION_BATTERY_CHANGED));
            if (battery != null && battery.hasExtra(BatteryManager.EXTRA_TEMPERATURE)) {
                row.put("battery_deci_c", battery.getIntExtra(BatteryManager.EXTRA_TEMPERATURE, 0));
                row.put("plugged", battery.getIntExtra(BatteryManager.EXTRA_PLUGGED, -1));
            }
            row.put("thermal_status", context.getSystemService(PowerManager.class).getCurrentThermalStatus());
            try (FileWriter out = new FileWriter(new File(root, "samples.jsonl"), index != 0)) {
                out.write(row.toString() + "\n");
            }
            if (++index == ORDER.length * BLOCK + 3) {
                owner = null;
                active.renameTo(new File(root, "done"));
            }
            return next;
        } catch (Exception failure) {
            owner = null;
            active.delete();
            return saved;
        } finally {
            Binder.restoreCallingIdentity(identity);
        }
    }
}
