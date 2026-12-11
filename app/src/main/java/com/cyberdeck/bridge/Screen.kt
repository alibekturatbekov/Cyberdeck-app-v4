package com.cyberdeck.bridge

import android.app.Activity
import android.app.KeyguardManager
import android.content.Context
import android.content.Intent
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.PowerManager
import android.view.WindowManager
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit

/** Включение экрана на время работы с Gemini. */
object Screen {
    fun hold(ctx: Context, ms: Long): PowerManager.WakeLock? = try {
        val pm = ctx.getSystemService(Context.POWER_SERVICE) as PowerManager
        @Suppress("DEPRECATION")
        val wl = pm.newWakeLock(
            PowerManager.SCREEN_BRIGHT_WAKE_LOCK or PowerManager.ACQUIRE_CAUSES_WAKEUP or PowerManager.ON_AFTER_RELEASE,
            "cyberdeck:screen"
        )
        wl.setReferenceCounted(false)
        wl.acquire(ms)
        wl
    } catch (_: Throwable) { null }

    fun release(wl: PowerManager.WakeLock?) {
        try { if (wl != null && wl.isHeld) wl.release() } catch (_: Throwable) {}
    }

    fun unlocked(ctx: Context): Boolean {
        val pm = ctx.getSystemService(Context.POWER_SERVICE) as PowerManager
        val km = ctx.getSystemService(Context.KEYGUARD_SERVICE) as KeyguardManager
        return pm.isInteractive && !km.isKeyguardLocked
    }

    /** true — экран включён и не заблокирован. Простую блокировку «свайп» снимаем сами, пароль/PIN снять нельзя. */
    fun ensureUnlocked(ctx: Context, launcher: Context): Boolean {
        if (unlocked(ctx)) return true
        try {
            launcher.startActivity(Intent(ctx, WakeActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
        } catch (e: Throwable) { AppLog.i("не удалось разбудить экран: $e") }
        val end = System.currentTimeMillis() + 7000
        while (System.currentTimeMillis() < end) {
            try { Thread.sleep(250) } catch (_: InterruptedException) { return false }
            if (unlocked(ctx)) return true
        }
        return false
    }
}

/** Прозрачное окно: включает экран и снимает блокировку «без пароля». */
class WakeActivity : Activity() {
    private val h = Handler(Looper.getMainLooper())

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        if (Build.VERSION.SDK_INT >= 27) {
            setShowWhenLocked(true)
            setTurnScreenOn(true)
        } else {
            @Suppress("DEPRECATION")
            window.addFlags(
                WindowManager.LayoutParams.FLAG_SHOW_WHEN_LOCKED or WindowManager.LayoutParams.FLAG_TURN_SCREEN_ON
            )
        }
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        try {
            val km = getSystemService(Context.KEYGUARD_SERVICE) as KeyguardManager
            km.requestDismissKeyguard(this, object : KeyguardManager.KeyguardDismissCallback() {
                override fun onDismissSucceeded() { finish() }
                override fun onDismissCancelled() { finish() }
                override fun onDismissError() { finish() }
            })
        } catch (_: Throwable) {}
        h.postDelayed({ if (!isFinishing) finish() }, 7000)
    }

    override fun onDestroy() {
        h.removeCallbacksAndMessages(null)
        super.onDestroy()
    }
}

/** Прозрачное окно в фокусе: только оно (а не фоновая служба) вправе читать буфер обмена на Android 10+. */
class ClipboardActivity : Activity() {
    private var done = false

    override fun onWindowFocusChanged(hasFocus: Boolean) {
        super.onWindowFocusChanged(hasFocus)
        if (hasFocus && !done) {
            done = true
            Handler(Looper.getMainLooper()).postDelayed({
                try {
                    val cm = getSystemService(Context.CLIPBOARD_SERVICE) as android.content.ClipboardManager
                    val clip = cm.primaryClip
                    result = if (clip != null && clip.itemCount > 0) clip.getItemAt(0).coerceToText(this)?.toString() else null
                } catch (_: Throwable) { result = null }
                latch?.countDown()
                finish()
            }, 150)
        }
    }

    companion object {
        @Volatile private var latch: CountDownLatch? = null
        @Volatile private var result: String? = null

        /** Запускает окно, ждёт и возвращает содержимое буфера (или null). */
        fun read(launcher: Context, ctx: Context, timeoutMs: Long): String? {
            result = null
            val l = CountDownLatch(1)
            latch = l
            try {
                launcher.startActivity(
                    Intent(ctx, ClipboardActivity::class.java)
                        .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_NO_ANIMATION)
                )
            } catch (e: Throwable) { AppLog.i("буфер: окно не запустилось: $e"); return null }
            try { l.await(timeoutMs, TimeUnit.MILLISECONDS) } catch (_: InterruptedException) {}
            latch = null
            return result
        }
    }
}
