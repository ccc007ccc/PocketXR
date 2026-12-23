package org.pocketxr;

import android.content.Context;
import android.os.Build;
import java.io.File;

/** The private account vault and per-application Platform SDK providers. */
final class PlatformAccount {
    static { System.loadLibrary("pocketxr_platform_core"); }
    private static boolean initialized;
    private PlatformAccount() {}
    static synchronized void init(Context context) {
        if (initialized) return;
        Context app = context.getApplicationContext();
        initialize(app, new File(app.getFilesDir(), "platform").getAbsolutePath(),
                app.getCacheDir().getAbsolutePath(), Build.VERSION.SDK_INT);
        initialized = true;
    }
    private static native void initialize(Context context, String files, String cache, int api);
    static native String status();
    static native String beginSignIn();
    static native String finishSignIn(String callback);
    static native void signOut();
    static native String request(String request, String game, long version, String appId, String binaryId, String owner,
                                 String revision, String installedAssets);
    static native String storeLibrary(String owner);
    static native String storePlan(String owner,String appId);
    static native byte[] storeArtwork(String address);
    static native String downloadStoreFile(String owner,String appId,String binaryId,String fileId,
                                            String fileName,long expected,StoreProgress progress);
    interface StoreProgress { void onProgress(long done,long total); }
}
