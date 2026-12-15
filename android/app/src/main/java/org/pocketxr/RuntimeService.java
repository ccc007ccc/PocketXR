package org.pocketxr;
import android.app.Service;
import android.content.Intent;
import android.os.IBinder;

/** Advertises the package containing the in-process runtime's lifecycle classes. */
public final class RuntimeService extends Service {
    @Override public IBinder onBind(Intent intent) { return null; }
}
