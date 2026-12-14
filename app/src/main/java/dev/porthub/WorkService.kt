package dev.porthub

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.os.Build
import android.os.IBinder

/**
 * Foreground service that keeps the process alive while multi-gigabyte
 * downloads or copies run. It does no work itself; the jobs live in [Services.appScope].
 */
class WorkService : Service() {
    override fun onBind(intent: Intent?): IBinder? = null

    /**
     * Android 15: the dataSync time budget ran out. A service that doesn't stop within seconds
     * crashes the app, so stop it; the jobs carry on while PortHub stays open.
     */
    override fun onTimeout(startId: Int, fgsType: Int) {
        android.util.Log.w("WorkService", "foreground time limit reached; leaving the foreground")
        stopForeground(STOP_FOREGROUND_REMOVE)
        stopSelf()
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        val nm = getSystemService(NotificationManager::class.java)
        nm.createNotificationChannel(
            NotificationChannel(CHANNEL, "Downloads", NotificationManager.IMPORTANCE_LOW)
        )
        val text = intent?.getStringExtra(EXTRA_TEXT) ?: "Working…"
        val n = Notification.Builder(this, CHANNEL)
            .setSmallIcon(android.R.drawable.stat_sys_download)
            .setContentTitle("PortHub")
            .setContentText(text)
            .setOngoing(true)
            .build()
        // Always enter the foreground first: every startForegroundService() must be answered by
        // startForeground(), even when the job already finished (a quick import) and we stop at once.
        try {
            if (Build.VERSION.SDK_INT >= 29) {
                startForeground(1, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_DATA_SYNC)
            } else {
                startForeground(1, n)
            }
        } catch (e: Exception) {
            // Android 15 allows dataSync services 6 hours a day and then refuses to start one
            // (ForegroundServiceStartNotAllowedException). The jobs keep running while PortHub is
            // open; only the "keep running in the background" guarantee is lost.
            android.util.Log.w("WorkService", "can't run in the foreground", e)
            stopSelf()
            return START_NOT_STICKY
        }
        if (intent?.action == ACTION_STOP && !PortHubApp.services.jobs.anyRunning()) {
            stopForeground(STOP_FOREGROUND_REMOVE)
            stopSelf()
        }
        return START_NOT_STICKY
    }

    companion object {
        private const val CHANNEL = "work"
        private const val EXTRA_TEXT = "text"
        private const val ACTION_STOP = "dev.porthub.STOP"

        fun start(ctx: Context, text: String) {
            runCatching {
                ctx.startForegroundService(Intent(ctx, WorkService::class.java).putExtra(EXTRA_TEXT, text))
            }
        }

        /** Asks the service to stop itself once no job is running (it checks again on its own thread). */
        fun stopIfIdle(ctx: Context) {
            if (!PortHubApp.services.jobs.anyRunning()) {
                runCatching {
                    ctx.startForegroundService(Intent(ctx, WorkService::class.java).setAction(ACTION_STOP))
                }
            }
        }
    }
}
