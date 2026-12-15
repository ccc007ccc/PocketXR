// Copyright 2022, Qualcomm Innovation Center, Inc.
// SPDX-License-Identifier: BSL-1.0
// Java equivalent of the pinned Monado ActivityLifecycleListener.kt.
package org.freedesktop.monado.auxiliary;
import android.app.Activity;
import android.app.Application;
import android.os.Bundle;

public final class ActivityLifecycleListener implements Application.ActivityLifecycleCallbacks {
    private final long nativePtr;
    public ActivityLifecycleListener(long pointer) { nativePtr = pointer; }
    public void registerCallback(Activity activity) { activity.getApplication().registerActivityLifecycleCallbacks(this); }
    public void unregisterCallback(Activity activity) { activity.getApplication().unregisterActivityLifecycleCallbacks(this); }
    @Override public void onActivityCreated(Activity a, Bundle state) { nativeOnActivityCreated(nativePtr, a); }
    @Override public void onActivityStarted(Activity a) { nativeOnActivityStarted(nativePtr, a); }
    @Override public void onActivityResumed(Activity a) { nativeOnActivityResumed(nativePtr, a); }
    @Override public void onActivityPaused(Activity a) { nativeOnActivityPaused(nativePtr, a); }
    @Override public void onActivityStopped(Activity a) { nativeOnActivityStopped(nativePtr, a); }
    @Override public void onActivitySaveInstanceState(Activity a, Bundle state) { nativeOnActivitySaveInstanceState(nativePtr, a); }
    @Override public void onActivityDestroyed(Activity a) { nativeOnActivityDestroyed(nativePtr, a); }
    private native void nativeOnActivityCreated(long pointer, Activity activity);
    private native void nativeOnActivityStarted(long pointer, Activity activity);
    private native void nativeOnActivityResumed(long pointer, Activity activity);
    private native void nativeOnActivityPaused(long pointer, Activity activity);
    private native void nativeOnActivityStopped(long pointer, Activity activity);
    private native void nativeOnActivitySaveInstanceState(long pointer, Activity activity);
    private native void nativeOnActivityDestroyed(long pointer, Activity activity);
}
