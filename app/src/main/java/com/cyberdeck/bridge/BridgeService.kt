package com.cyberdeck.bridge

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.graphics.drawable.Icon
import android.os.Build
import android.os.IBinder

/** Держит мост живым в фоне (экран может быть выключен). */
class BridgeService : Service() {
    private var lastNotifyAt = 0L
    private val listener: () -> Unit = { updateNotification(false) }

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onCreate() {
        super.onCreate()
        val nm = getSystemService(Context.NOTIFICATION_SERVICE) as NotificationManager
        nm.createNotificationChannel(NotificationChannel(CH, "Мост Cyberdeck", NotificationManager.IMPORTANCE_LOW))
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        if (intent?.action == ACTION_STOP) {
            Cfg.wantRun = false
            Bridge.stop()
            stopForeground(STOP_FOREGROUND_REMOVE)
            stopSelf()
            return START_NOT_STICKY
        }
        if (intent == null && !Cfg.wantRun) { stopSelf(); return START_NOT_STICKY }
        try {
            val n = buildNotification()
            if (Build.VERSION.SDK_INT >= 29) startForeground(ID, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_DATA_SYNC)
            else startForeground(ID, n)
        } catch (e: Throwable) {
            AppLog.i("не удалось перейти в фоновый режим: $e")
            stopSelf()
            return START_NOT_STICKY
        }
        Cfg.wantRun = true
        Bridge.addListener(listener)
        Bridge.start(this)
        return START_STICKY
    }

    override fun onDestroy() {
        Bridge.removeListener(listener)
        super.onDestroy()
    }

    private fun buildNotification(): Notification {
        val open = PendingIntent.getActivity(this, 0, Intent(this, MainActivity::class.java), PendingIntent.FLAG_IMMUTABLE)
        val stop = PendingIntent.getService(
            this, 1, Intent(this, BridgeService::class.java).setAction(ACTION_STOP), PendingIntent.FLAG_IMMUTABLE
        )
        val text = Bridge.phase.ru + if (Bridge.detail.isNotEmpty()) ": " + Bridge.detail else ""
        return Notification.Builder(this, CH)
            .setSmallIcon(R.drawable.ic_stat)
            .setContentTitle("Cyberdeck Bridge")
            .setContentText(text)
            .setContentIntent(open)
            .setOngoing(true)
            .addAction(Notification.Action.Builder(Icon.createWithResource(this, R.drawable.ic_stat), "Стоп", stop).build())
            .build()
    }

    private fun updateNotification(force: Boolean) {
        val t = System.currentTimeMillis()
        if (!force && t - lastNotifyAt < 1500) return
        lastNotifyAt = t
        try {
            (getSystemService(Context.NOTIFICATION_SERVICE) as NotificationManager).notify(ID, buildNotification())
        } catch (_: Throwable) {}
    }

    companion object {
        private const val CH = "bridge"
        private const val ID = 7
        const val ACTION_STOP = "com.cyberdeck.bridge.STOP"
    }
}
