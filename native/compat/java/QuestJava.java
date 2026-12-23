// SPDX-License-Identifier: GPL-3.0-or-later
package org.pocketxr.compat;

import android.content.Context;
import android.content.pm.FeatureInfo;
import android.content.pm.PackageManager;
import android.system.ErrnoException;
import android.system.Os;
import android.util.Log;
import dalvik.system.DexFile;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.util.ArrayList;

/** Loaded only by the XR client library, inside the calling game's own VM. */
public final class QuestJava {
    private static final String TAG = "PocketXRJava";
    private static final String[][] GROUPS = { /* generated groups */ };

    private static boolean missing(ClassLoader loader, String[] group) {
        for (String name : group) {
            try {
                Class.forName(name, false, loader);
                return false;
            } catch (ClassNotFoundException absent) {
                // Check the other classes before adding any from this package.
            } catch (LinkageError conflict) {
                return false;
            }
        }
        return true;
    }

    @SuppressWarnings("deprecation")
    private static void settings(Context context) {
        try {
            FeatureInfo[] features = context.getPackageManager().getPackageInfo(
                    context.getPackageName(), PackageManager.GET_CONFIGURATIONS).reqFeatures;
            if (features != null) for (FeatureInfo feature : features) {
                if (feature != null && "oculus.software.handtracking".equals(feature.name)
                        && (feature.flags & FeatureInfo.FLAG_REQUIRED) != 0) {
                    Os.setenv("VENTURE_HANDS_REQUIRED", "1", true);
                    break;
                }
            }
        } catch (PackageManager.NameNotFoundException | ErrnoException | RuntimeException ignored) {
            // Keep the default input mode.
        }
    }

    // A child loader alone is invisible to the game's Class.forName and JNI.
    // DexFile.loadClass targets the app's existing loader. Only the fixed list
    // from the pinned build can be defined. No changes to the APK or the VM.
    @SuppressWarnings("deprecation")
    public static void install(Context context, byte[] image) throws IOException {
        ClassLoader loader = context.getClassLoader();
        if (loader == null || loader == ClassLoader.getSystemClassLoader()) return;
        settings(context);
        ArrayList<String[]> groups = new ArrayList<>();
        for (String[] group : GROUPS) if (missing(loader, group)) groups.add(group);
        if (groups.isEmpty()) return;
        File dir = context.getCodeCacheDir();
        if (dir == null) throw new IOException("No private code cache");
        File file = File.createTempFile("pxr-", ".dex", dir);
        int loaded = 0;
        try {
            try (FileOutputStream stream = new FileOutputStream(file)) {
                if (!file.setReadOnly()) throw new IOException("Cannot protect Java image");
                stream.write(image);
            }
            DexFile dex = new DexFile(file);
            try {
                for (String[] group : groups) {
                    if (!missing(loader, group)) continue;
                    for (String name : group) {
                        Class<?> type = dex.loadClass(name, loader);
                        if (type == null || type.getClassLoader() != loader)
                            throw new IOException("Class unavailable: " + name);
                        loaded++;
                    }
                }
            } finally {
                dex.close();
            }
        } finally {
            if (!file.delete()) Log.w(TAG, "Could not remove temporary compatibility file");
        }
        Log.i(TAG, "Loaded " + loaded + " compatibility classes");
    }
}
