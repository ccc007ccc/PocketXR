// SPDX-License-Identifier: GPL-3.0-or-later
package org.pocketxr;

import android.content.ContentProviderClient;
import android.content.Context;
import android.net.Uri;
import android.os.Binder;
import android.os.Bundle;
import android.os.IBinder;
import android.os.ParcelFileDescriptor;
import android.util.Log;
import android.view.Surface;
import java.io.IOException;
import java.util.concurrent.atomic.AtomicBoolean;

/** The client method is loaded into the game. Only the provider runs native GL. */
public final class VideoProducer {
    private static final AtomicBoolean busy = new AtomicBoolean();
    private final ContentProviderClient provider;
    private final IBinder worker;
    private VideoProducer(ContentProviderClient provider, IBinder worker) {
        this.provider = provider;
        this.worker = worker;
    }

    public boolean checkWorker() { return worker.pingBinder(); }
    public void close() { provider.close(); }

    // Keep the provider referenced while streaming, but let the game survive
    // its death. The socket signals disconnect and the renderer can recover.
    public static VideoProducer connect(Context context, Surface left, Surface right, int fd) {
        ContentProviderClient client = null;
        try (ParcelFileDescriptor pipe = ParcelFileDescriptor.fromFd(fd)) {
            client = context.getApplicationContext().getContentResolver().acquireUnstableContentProviderClient(
                Uri.parse("content://org.pocketxr.platform"));
            // Even a no-display Activity can pause the Unity player mid-game.
            if (client == null) return null;
            Bundle values = new Bundle();
            values.putParcelable("left", left);
            values.putParcelable("right", right);
            values.putParcelable("pipe", pipe);
            Bundle result = client.call("video_producer", null, values);
            IBinder worker = result == null ? null : result.getBinder("worker");
            if (worker != null) return new VideoProducer(client,worker);
        } catch (Exception error) {
            Log.w("PocketXRRuntime", "Cannot connect video producer", error);
        } finally {
            left.release();
            right.release();
        }
        if (client != null) client.close();
        return null;
    }

    @SuppressWarnings("deprecation")
    static Bundle start(Bundle request) {
        Bundle result = new Bundle();
        if (request == null) return result;
        Surface left = request.getParcelable("left"), right = request.getParcelable("right");
        ParcelFileDescriptor pipe = request.getParcelable("pipe");
        boolean acquired = false, started = false;
        try {
            if (left == null || right == null || pipe == null || !left.isValid() || !right.isValid()) return result;
            acquired = busy.compareAndSet(false, true);
            if (!acquired) return result;
            System.loadLibrary("pocketxr_probe");
            Thread worker = new Thread(() -> {
                try (pipe) { run(left, right, pipe.getFd()); }
                catch (IOException error) { Log.w("PocketXRRuntime", "Producer pipe closed", error); }
                finally { left.release(); right.release(); busy.set(false); }
            }, "PocketXR-swap");
            worker.start();
            started = true;
            result.putBinder("worker",new Binder());
            return result;
        } finally {
            if (!started) {
                if (acquired) busy.set(false);
                if (left != null) left.release();
                if (right != null) right.release();
                if (pipe != null) try { pipe.close(); } catch (IOException ignored) {}
            }
        }
    }
    private static native void run(Surface left, Surface right, int fd);
}
