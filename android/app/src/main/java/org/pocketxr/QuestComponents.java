// SPDX-License-Identifier: GPL-3.0-or-later
package org.pocketxr;

/** Venture's native-host planner. A null result means no eligible native XR entry point. */
final class QuestComponents {
    static { System.loadLibrary("pocketxr_platform_core"); }
    private QuestComponents() {}
    static native String[] select(String[] entries, int minSdk, int targetSdk, int api);
}
