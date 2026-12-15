// Copyright 2021, Qualcomm Innovation Center, Inc.
// SPDX-License-Identifier: BSL-1.0
// Java counterpart of the pinned Monado SystemUiController.kt.
package org.freedesktop.monado.auxiliary;

import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.view.View;
import android.view.WindowInsets;
import android.view.WindowInsetsController;

public final class SystemUiController {
    private final View view;
    private final Handler handler = new Handler(Looper.getMainLooper());
    public SystemUiController(View view) {
        this.view = view;
    }
    @SuppressWarnings("deprecation")
    public void hide() {
        handler.post(() -> {
            if (Build.VERSION.SDK_INT >= 30) {
                WindowInsetsController controller = view.getWindowInsetsController();
                if (controller != null) {
                    controller.hide(WindowInsets.Type.displayCutout() | WindowInsets.Type.statusBars() | WindowInsets.Type.navigationBars());
                    controller.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
                }
            } else {
                view.setSystemUiVisibility(View.SYSTEM_UI_FLAG_LAYOUT_STABLE | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                        | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_FULLSCREEN
                        | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY);
            }
        });
    }
}
