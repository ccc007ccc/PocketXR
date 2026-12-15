package org.pocketxr;

final class BitrateCheck {
    static { System.loadLibrary("pocketxr_probe"); }
    static native String preview(boolean stereo,android.view.Surface right,android.view.Surface both);
    static native String measure(boolean stereo);
}
