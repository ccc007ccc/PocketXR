// SPDX-License-Identifier: GPL-3.0-or-later
package org.pocketxr

import android.content.Context
import android.os.SystemClock
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicInteger
import java.util.concurrent.atomic.AtomicReference

// Exercise the real controller and process pipes without requesting root or changing a network.
internal fun checkHotspotRules(context: Context) {
    val prefs = context.getSharedPreferences("offscreen_hotspot", 0)
    check(prefs.edit().clear().commit())
    val probe = AtomicReference("exit 1")
    val finish = AtomicReference("echo PX_DONE")
    val hot = AtomicBoolean(false)
    val admissions = AtomicInteger()
    val starts = AtomicInteger()
    val game = "org.test.game"
    val uid = 10500
    fun controller() = HotspotController(prefs, "enabled", trusted = { caller, id ->
        admissions.incrementAndGet()
        caller == game && id == uid
    }, critical = { hot.get() }, start = { id ->
        val command = if (id == null) probe.get() else {
            check(id == uid)
            starts.incrementAndGet()
            "IFS= read -r -n 1 beat || exit 1; echo PX_LIFTED; cat >/dev/null; ${finish.get()}"
        }
        ProcessBuilder("/system/bin/sh", "-c", command).redirectErrorStream(true).start()
    })
    fun HotspotController.expect(phase: HotspotPhase, enabled: Boolean = true) {
        val expected = HotspotUi(enabled, phase)
        val deadline = SystemClock.elapsedRealtime() + 7000
        while (state.value != expected && SystemClock.elapsedRealtime() < deadline) Thread.sleep(25)
        check(state.value == expected) { "Expected $expected, got ${state.value}" }
        check(prefs.getBoolean("enabled", false) == enabled)
    }
    try {
        val initial = controller()
        initial.expect(HotspotPhase.Idle, false)
        initial.sample(game, uid, true)
        initial.setEnabled(true)
        initial.expect(HotspotPhase.RootDenied, false)
        check(admissions.get() == 0 && starts.get() == 0)
        probe.set("echo PX_UNSUPPORTED; exit 1")
        initial.setEnabled(true)
        initial.expect(HotspotPhase.Unsupported, false)
        probe.set("echo PX_READY")
        initial.setEnabled(true)
        initial.expect(HotspotPhase.Idle)

        val saved = controller()
        saved.expect(HotspotPhase.Idle)
        check(starts.get() == 0)
        saved.sample("org.test.unknown", uid, true)
        saved.sample(game, uid + 1, true)
        saved.sample(game, uid, true)
        saved.expect(HotspotPhase.Lifted)
        check(admissions.get() == 3 && starts.get() == 1)
        saved.sample("org.test.unknown", uid, false)
        saved.sample(game, uid, false)
        saved.expect(HotspotPhase.Idle)
        hot.set(true)
        saved.sample(game, uid, true)
        saved.expect(HotspotPhase.Protected)
        check(starts.get() == 1)
        hot.set(false)
        saved.sample(game, uid, true)
        saved.expect(HotspotPhase.Lifted)
        hot.set(true)
        saved.sample(game, uid, true)
        saved.expect(HotspotPhase.Protected)
        hot.set(false)
        saved.sample(game, uid, true)
        saved.expect(HotspotPhase.Lifted)
        saved.expect(HotspotPhase.Idle) // No further heartbeats.
        saved.sample(game, uid, true)
        saved.expect(HotspotPhase.Lifted)
        saved.setEnabled(false)
        saved.expect(HotspotPhase.Idle, false)
        controller().expect(HotspotPhase.Idle, false)

        finish.set("echo PX_RESTORE_FAILED; exit 2")
        saved.setEnabled(true)
        saved.expect(HotspotPhase.Idle)
        saved.sample(game, uid, true)
        saved.expect(HotspotPhase.Lifted)
        saved.sample(game, uid, false)
        saved.expect(HotspotPhase.RestoreFailed)
        saved.setEnabled(false)
        saved.expect(HotspotPhase.RestoreFailed, false)
    } finally {
        check(prefs.edit().clear().commit())
    }
}
