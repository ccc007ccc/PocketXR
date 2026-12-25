package org.pocketxr.test

import android.content.BroadcastReceiver
import android.content.IntentFilter
import android.content.Context
import android.content.res.Configuration
import android.content.Intent
import android.app.Activity
import android.app.Instrumentation
import android.app.Presentation
import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.PixelFormat
import android.hardware.display.DisplayManager
import android.media.ImageReader
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.view.KeyEvent
import android.view.PixelCopy
import android.view.Window
import android.view.WindowManager
import androidx.activity.OnBackPressedDispatcher
import androidx.activity.OnBackPressedDispatcherOwner
import androidx.activity.setViewTreeOnBackPressedDispatcherOwner
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.ui.input.InputMode
import androidx.compose.ui.input.InputModeManager
import androidx.compose.ui.platform.ComposeView
import androidx.compose.ui.platform.LocalInputModeManager
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.ViewRootForTest
import androidx.compose.ui.semantics.*
import androidx.compose.ui.text.AnnotatedString
import androidx.lifecycle.*
import androidx.savedstate.*
import java.io.File
import java.util.concurrent.CompletableFuture
import java.util.concurrent.FutureTask
import java.util.concurrent.TimeUnit

/** Draw only on an app-owned, non-focusable display. Never ask Android to launch a task. */
abstract class OffscreenSuite : Instrumentation() {
    private lateinit var root: ComposeView
    private lateinit var testWindow: Window
    protected val output get() = File(targetContext.cacheDir, "offscreen-ui").apply { mkdirs() }
    protected abstract fun exercise()
    override fun onCreate(arguments: Bundle?) { super.onCreate(arguments); start() }
    override fun onStart() {
        val result = Bundle()
        // During the test a shell-only heartbeat keeps ColorOS from freezing
        // the background instrumentation. Never register this in a normal app.
        val heartbeat = object: BroadcastReceiver() {
            override fun onReceive(context: Context, intent: Intent) = Unit
        }
        val error = runCatching {
            targetContext.registerReceiver(heartbeat, IntentFilter("org.pocketxr.test.ACTIVE"),
                "android.permission.DUMP", null, Context.RECEIVER_EXPORTED)
            check(output.deleteRecursively()) { "Cannot clear previous instrumentation output" }
            exercise()
        }.exceptionOrNull()
        runCatching { targetContext.unregisterReceiver(heartbeat) }
        result.putString("stream", error?.stackTraceToString()?.take(3000) ?: "PocketXR offscreen checks passed")
        finish(if (error == null) Activity.RESULT_OK else Activity.RESULT_CANCELED, result)
    }
    protected fun <T> main(block: () -> T): T {
        val task = FutureTask(block)
        runOnMainSync(task)
        return task.get()
    }
    private class Owners : SavedStateRegistryOwner, ViewModelStoreOwner, OnBackPressedDispatcherOwner {
        override val lifecycle = LifecycleRegistry(this)
        override val viewModelStore = ViewModelStore()
        override val onBackPressedDispatcher = OnBackPressedDispatcher()
        private val controller = SavedStateRegistryController.create(this)
        override val savedStateRegistry get() = controller.savedStateRegistry
        init {
            controller.performAttach()
            controller.performRestore(null)
            lifecycle.currentState = Lifecycle.State.RESUMED
        }
        fun close() { lifecycle.currentState = Lifecycle.State.DESTROYED; viewModelStore.clear() }
    }
    // Provide a non-touch navigation mode only inside the test composition. Do not change
    // the device's touch mode or request window focus from another display.
    private object ControllerInput : InputModeManager {
        override val inputMode = InputMode.Keyboard
        override fun requestInputMode(inputMode: InputMode) = inputMode == InputMode.Keyboard
    }
    protected fun display(width: Int, height: Int, content: @Composable () -> Unit,
                          language: String = "zh-CN", test: () -> Unit) {
        val manager = targetContext.getSystemService(DisplayManager::class.java)
        ImageReader.newInstance(width, height, PixelFormat.RGBA_8888, 3).use { reader ->
            val display = checkNotNull(manager.createVirtualDisplay("PocketXR test", width, height, 160,
                reader.surface, DisplayManager.VIRTUAL_DISPLAY_FLAG_OWN_CONTENT_ONLY or DisplayManager.VIRTUAL_DISPLAY_FLAG_PRESENTATION))
            try {
                val (popup, owners) = main {
                    reader.setOnImageAvailableListener({ it.acquireLatestImage()?.close() }, null)
                    val dialog = Presentation(targetContext, display.display)
                    val owner = Owners()
                    val window = checkNotNull(dialog.window)
                    testWindow = window
                    window.addFlags(WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE or WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE)
                    window.decorView.apply {
                        setViewTreeLifecycleOwner(owner)
                        setViewTreeViewModelStoreOwner(owner)
                        setViewTreeSavedStateRegistryOwner(owner)
                        setViewTreeOnBackPressedDispatcherOwner(owner)
                    }
                    root = ComposeView(dialog.context).apply {
                        val config = Configuration(dialog.context.resources.configuration).apply {
                            setLocale(java.util.Locale.forLanguageTag(language))
                        }
                        val localized = dialog.context.createConfigurationContext(config)
                        setContent {
                            CompositionLocalProvider(LocalInputModeManager provides ControllerInput,
                                LocalConfiguration provides config, LocalContext provides localized, content = content)
                        }
                    }
                    dialog.setContentView(root)
                    dialog.show()
                    dialog to owner
                }
                try {
                    await { root.width > 0 && root.height > 0 && root.childCount > 0 }
                    Thread.sleep(220)
                    test()
                } finally { main { popup.dismiss(); owners.close() } }
            } finally { display.release() }
        }
    }
    protected val contentParent get() = root.parent as android.widget.FrameLayout
    protected fun await(condition: () -> Boolean) {
        repeat(80) {
            if (main(condition)) return
            Thread.sleep(75)
        }
        error("Timed out waiting for UI state")
    }
    private fun nodes(): List<SemanticsNode> {
        val view = root.getChildAt(0) as ViewRootForTest
        fun visit(node: SemanticsNode): List<SemanticsNode> = listOf(node) + node.children.flatMap(::visit)
        return visit(view.semanticsOwner.rootSemanticsNode)
    }
    private fun labels(node: SemanticsNode) = node.config.getOrNull(SemanticsProperties.Text).orEmpty().map { it.text } +
        node.config.getOrNull(SemanticsProperties.ContentDescription).orEmpty()
    protected fun has(label: String) = nodes().any { label in labels(it) }
    protected fun gamepad(label: String, code: Int) {
        main {
            val node = nodes().first { label in labels(it) && SemanticsActions.RequestFocus in it.config }
            check(node.config[SemanticsActions.RequestFocus].action!!.invoke()) { "Cannot focus $label" }
        }
        await { nodes().any { label in labels(it) && it.config.getOrNull(SemanticsProperties.Focused) == true } }
        main {
            // Dispatch directly to this virtual display's Compose view, never through InputManager.
            check(root.dispatchKeyEvent(KeyEvent(KeyEvent.ACTION_DOWN, code))) { "Key down $code" }
            check(root.dispatchKeyEvent(KeyEvent(KeyEvent.ACTION_UP, code))) { "Key up $code" }
        }
        Thread.sleep(340)
    }
    protected fun setText(value: String) {
        main {
            val node = nodes().single { SemanticsActions.SetText in it.config }
            check(node.config[SemanticsActions.SetText].action!!.invoke(AnnotatedString(value)))
        }
        Thread.sleep(130)
    }
    protected fun click(label: String) {
        main {
            val target = nodes().firstOrNull { label in labels(it) && SemanticsActions.OnClick in it.config }
                ?: error("Missing action $label")
            check(SemanticsProperties.Disabled !in target.config)
            check(target.config[SemanticsActions.OnClick].action!!.invoke())
        }
        Thread.sleep(if (label in listOf("首页","游戏库","画面","串流","设置","全局默认画面","返回游戏","保存","撤销修改")) 360 else 150)
    }
    protected fun setProgress(label: String, value: Float) {
        main {
            val node = nodes().first { label in labels(it) && SemanticsActions.SetProgress in it.config }
            check(node.config[SemanticsActions.SetProgress].action!!.invoke(value))
        }
        Thread.sleep(130)
    }
    protected fun shot(name: String, hardware: Boolean = false) {
        Thread.sleep(400)
        val bitmap = main {
            val image = Bitmap.createBitmap(root.width, root.height, Bitmap.Config.ARGB_8888)
            if (!hardware) root.draw(Canvas(image))
            image
        }
        if (hardware) {
            // RuntimeShader requires the actual app-owned display surface.
            val result = CompletableFuture<Int>()
            main { PixelCopy.request(testWindow, bitmap, { result.complete(it) }, Handler(Looper.getMainLooper())) }
            check(result.get(5, TimeUnit.SECONDS) == PixelCopy.SUCCESS) { "Could not copy test window" }
        }
        File(output, "$name.png").outputStream().use { check(bitmap.compress(Bitmap.CompressFormat.PNG, 100, it)) }
        bitmap.recycle()
    }
}
