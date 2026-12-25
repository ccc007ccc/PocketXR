package org.pocketxr;

import android.content.ContentProvider;
import android.content.ContentValues;
import android.database.Cursor;
import android.database.MatrixCursor;
import android.net.Uri;
import android.os.Bundle;
import android.os.ParcelFileDescriptor;
import android.os.SystemClock;
import java.util.LinkedHashMap;

/** Read-only OpenXR Android runtime broker interface consumed by the Khronos loader. */
public final class RuntimeProvider extends ContentProvider {
    private static final LinkedHashMap<String,Bundle> sessions=new LinkedHashMap<>();
    static synchronized Bundle session(String game) {
        Bundle value=sessions.get(game);
        return value!=null && SystemClock.elapsedRealtime()-value.getLong("at")<3500 ? new Bundle(value) : null;
    }
    private static synchronized boolean record(String caller,String backend,Bundle sample) {
        sessions.remove(caller);
        if(sample==null || !("pocketxr".equals(backend) || "wivrn".equals(backend) || "alvr".equals(backend) || "alxr".equals(backend))) return false;
        Bundle data=new Bundle();
        data.putLong("at",SystemClock.elapsedRealtime());
        data.putString("backend",backend);
        if(sample.containsKey("app_fps")) data.putInt("app_fps",sample.getInt("app_fps"));
        for(String key:new String[]{"width","height","fps","kbps","encode_us","hz","video_drops","encoder_target","rejected_target",
                "preview_mode","preview_fps","preview_limit","input_skips","swap_peak_us","fence_peak_us",
                "queue_us","send_us","queue_depth","loss_events","network_us","decode_us","decoder_queue_us",
                "pipeline_us","rtt_us","active_codec","active_encoder","requested_encoder","live_controls","video_rejected",
                "video_queue","keyframe_seconds","haptic_percent","stick_deadzone","game_audio","headset_mic",
                "render_width","render_height","source_width","source_height","render_scale_percent","stream_limit_percent","initial_audio","initial_mic"})
            data.putInt(key,sample.getInt(key));
        if(sample.containsKey("client_fps")) data.putInt("client_fps",sample.getInt("client_fps"));
        for(String key:new String[]{"active_game_foveation","game_foveation","game_foveation_blocked","auto_bitrate_cap","auto_bitrate_goal","grip_offset_mm"})
            if(sample.containsKey(key)) data.putInt(key,sample.getInt(key));
        if(sample.containsKey("fresh_fps") && sample.containsKey("reuse_fps")) {
            data.putInt("fresh_fps",sample.getInt("fresh_fps"));
            data.putInt("reuse_fps",sample.getInt("reuse_fps"));
        }
        sessions.put(caller,data);
        if(sessions.size()>16) sessions.remove(sessions.keySet().iterator().next());
        return true;
    }
    private static final String[] COLUMNS = {"package_name", "native_lib_dir", "so_filename", "has_functions"};
    @Override public boolean onCreate() { return true; }
    @Override public Bundle call(String method,String arg,Bundle extras) {
        // Android validates getCallingPackage against the caller's Binder UID.
        // A game can only read its own profile.
        String caller=getCallingPackage();
        if(caller==null) throw new SecurityException("Missing caller package");
        if("session_sample".equals(method)) {
            boolean connected=record(caller,arg,extras);
            HotspotLimit.sample(getContext(),caller,android.os.Binder.getCallingUid(),connected);
            Bundle reply=StreamProfiles.read(getContext(),caller);
            int saved=reply.getInt("phone_preview");
            reply.putInt("phone_preview",PreviewTrial.sample(getContext(),caller,arg,extras,saved));
            if ("pocketxr".equals(arg)) {
                byte[] notification = NotificationRelayService.take(getContext(), caller, android.os.Binder.getCallingUid());
                if (notification != null) reply.putByteArray("phone_notification", notification);
            }
            return reply;
        }
        if("session_status".equals(method)) return session(caller);
        if("headset_geometry".equals(method) && extras!=null) {
            StreamProfiles.headset(getContext(),caller,extras); return new Bundle();
        }
        if(!"stream_profile".equals(method)) throw new IllegalArgumentException("Unknown runtime request");
        if("com.vrchat.oculus.quest".equals(caller) && extras!=null) {
            android.os.IBinder token=extras.getBinder("game_lifetime");
            if(token!=null) AdapterUpdates.watchGame(getContext(),token);
        }
        Bundle profile = StreamProfiles.read(getContext(),caller);
        // The runtime executes in the game's process. Do not expose a path
        // inside PocketXR's private data directory. Pass a read-only FD and
        // let native code copy it into the game's own private directory.
        GpuDriver driver = GpuDriverManager.INSTANCE.selected(getContext());
        if (driver != null) {
            try {
                profile.putParcelable("vulkan_driver_fd", ParcelFileDescriptor.open(
                        driver.getLibrary(), ParcelFileDescriptor.MODE_READ_ONLY));
                profile.putString("vulkan_driver_api", driver.getApi());
            } catch (java.io.FileNotFoundException ignored) {
                // The system driver remains available when the imported file is missing.
            }
        }
        return profile;
    }
    @Override public Cursor query(Uri uri, String[] projection, String selection, String[] args, String order) {
        String[] columns = projection == null ? COLUMNS : projection;
        MatrixCursor cursor = new MatrixCursor(columns);
        if (!"/openxr/1/abi/arm64-v8a/runtimes/active".equals(uri.getPath())) return cursor;
        Object[] row = new Object[columns.length];
        for (int i = 0; i < columns.length; ++i) {
            switch (columns[i]) {
                case "package_name": row[i] = getContext().getPackageName(); break;
                case "native_lib_dir": row[i] = getContext().getApplicationInfo().nativeLibraryDir; break;
                case "so_filename": row[i] = "libpocketxr_openxr.so"; break;
                case "has_functions": row[i] = 0; break;
                case "_id": row[i] = 1; break;
                default: throw new IllegalArgumentException("Unknown runtime column");
            }
        }
        cursor.addRow(row);
        return cursor;
    }
    @Override public String getType(Uri uri) { return "vnd.android.cursor.item/vnd.khronos.openxr.runtime"; }
    @Override public Uri insert(Uri uri, ContentValues values) { throw new UnsupportedOperationException(); }
    @Override public int delete(Uri uri, String selection, String[] args) { throw new UnsupportedOperationException(); }
    @Override public int update(Uri uri, ContentValues values, String selection, String[] args) { throw new UnsupportedOperationException(); }
}
