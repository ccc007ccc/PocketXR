package org.pocketxr;

import android.content.ContentProvider;
import android.content.ContentValues;
import android.content.Context;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.content.pm.Signature;
import android.database.Cursor;
import android.net.Uri;
import android.os.Binder;
import android.os.Bundle;
import android.os.Process;
import java.security.MessageDigest;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;

/** Serves only the installed, registered game version and signing certificate. */
public final class PlatformProvider extends ContentProvider {
    private static final String GAME = "com.vrchat.oculus.quest";
    private static final long VERSION = 1016070;
    static String signer(PackageInfo info) throws Exception {
        if (info.signingInfo == null) throw new SecurityException("Missing signer");
        List<String> values = new ArrayList<>();
        for (Signature certificate : info.signingInfo.getApkContentsSigners()) {
            byte[] digest = MessageDigest.getInstance("SHA-256").digest(certificate.toByteArray());
            StringBuilder hex = new StringBuilder();
            for (byte value : digest) hex.append(String.format(java.util.Locale.ROOT, "%02x", value & 255));
            values.add(hex.toString());
        }
        if (values.isEmpty()) throw new SecurityException("Missing signer");
        Collections.sort(values);
        return String.join(":", values);
    }
    static boolean registerInstalledGame(Context context) {
        try {
            PackageInfo info = context.getPackageManager().getPackageInfo(GAME, PackageManager.GET_SIGNING_CERTIFICATES);
            if (info.getLongVersionCode() != VERSION) return false;
            return context.getSharedPreferences("platform", Context.MODE_PRIVATE).edit()
                    .putString("game_signer", signer(info)).putLong("game_version", VERSION).commit();
        } catch (Exception error) { return false; }
    }
    private boolean allowed() {
        int uid = Binder.getCallingUid();
        if (uid == Process.myUid()) return true;
        try {
            String caller = getCallingPackage();
            if (!GAME.equals(caller)) return false;
            PackageInfo info = getContext().getPackageManager().getPackageInfo(GAME, PackageManager.GET_SIGNING_CERTIFICATES);
            String expected = getContext().getSharedPreferences("platform", Context.MODE_PRIVATE).getString("game_signer", "");
            return info.applicationInfo.uid == uid && info.getLongVersionCode() == VERSION
                    && !expected.isEmpty() && expected.equals(signer(info));
        } catch (Exception error) { return false; }
    }
    @Override public boolean onCreate() { PlatformAccount.init(getContext()); return true; }
    @Override public Bundle call(String method, String arg, Bundle extras) {
        if ("audio".equals(method)) {
            // Consent is scoped to the playback UID and validated Binder package.
            // This grant never authorizes a Platform SDK request.
            String caller = getCallingPackage();
            Bundle result = new Bundle();
            try { result.putParcelable("audio",AudioBridge.receiver(caller,Binder.getCallingUid())); } catch (Exception ignored) {}
            return result;
        }
        if ("video_producer".equals(method) || "v4l2_encoder".equals(method)) {
            boolean scene = "org.pocketxr.scene".equals(getCallingPackage()) &&
                getContext().getPackageManager().checkSignatures(Binder.getCallingUid(), Process.myUid()) == PackageManager.SIGNATURE_MATCH;
            if (!scene && !allowed()) throw new SecurityException("Unknown video producer client");
            if ("v4l2_encoder".equals(method)) {
                // Only the signed test Scene in debug builds uses an isolated in-memory profile.
                boolean test = scene && (getContext().getApplicationInfo().flags &
                    android.content.pm.ApplicationInfo.FLAG_DEBUGGABLE) != 0;
                if (!test && StreamProfiles.read(getContext(),getCallingPackage()).getInt("encoder_backend") != 2)
                    throw new SecurityException("V4L2 is not enabled for this game");
                return VideoProducer.startEncoder(getContext(),extras);
            }
            return VideoProducer.start(extras);
        }
        if (!"sdk".equals(method) || extras == null) throw new IllegalArgumentException("Unknown Platform request");
        String request = extras.getString("request");
        if (request == null || request.length() > 32768) throw new IllegalArgumentException("Invalid Platform request");
        Bundle result = new Bundle();
        if (allowed()) {
            result.putString("reply", PlatformAccount.request(request, GAME, VERSION, "1856672347794301", "", "", "", null));
        } else {
            result.putString("reply", StorePlatform.request(getContext(), getCallingPackage(), Binder.getCallingUid(), request));
        }
        return result;
    }
    @Override public Cursor query(Uri uri, String[] projection, String selection, String[] args, String order) { return null; }
    @Override public String getType(Uri uri) { return null; }
    @Override public Uri insert(Uri uri, ContentValues values) { throw new UnsupportedOperationException(); }
    @Override public int delete(Uri uri, String selection, String[] args) { throw new UnsupportedOperationException(); }
    @Override public int update(Uri uri, ContentValues values, String selection, String[] args) { throw new UnsupportedOperationException(); }
}
