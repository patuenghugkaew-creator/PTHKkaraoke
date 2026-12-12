package com.pthk.remote

import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.os.Build
import android.os.IBinder
import androidx.core.app.NotificationCompat
import androidx.core.app.ServiceCompat
import androidx.core.content.ContextCompat

// Keeps the app alive in the background while this phone has a song waiting, so Shop can tell
// "your song is next" with the screen off. It stops itself when nothing is waiting.
class WatchService : Service() {
    override fun onBind(intent: Intent?): IBinder? = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        val open = PendingIntent.getActivity(this, 0, Intent(this, MainActivity::class.java)
            .addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP), PendingIntent.FLAG_IMMUTABLE)
        val n = NotificationCompat.Builder(this, "watch")
            .setSmallIcon(R.drawable.ic_mic)
            .setContentTitle("กำลังรอคิวเพลงของคุณ")
            .setContentText("จะเตือนเมื่อใกล้ถึงคิว")
            .setOngoing(true)
            .setContentIntent(open)
            .build()
        try {
            ServiceCompat.startForeground(this, 1, n,
                if (Build.VERSION.SDK_INT >= 29) ServiceInfo.FOREGROUND_SERVICE_TYPE_DATA_SYNC else 0)
        } catch (e: Exception) {
            stopSelf()          // not allowed now (for example started from the background)
        }
        return START_NOT_STICKY
    }

    override fun onTimeout(startId: Int, fgsType: Int) {
        stopSelf()              // Android 15: data sync services get a few hours a day
    }

    companion object {
        private var running = false

        fun start(ctx: Context) {
            if (running) return
            try {
                ContextCompat.startForegroundService(ctx, Intent(ctx, WatchService::class.java))
                running = true
            } catch (e: Exception) {
            }
        }

        fun stop(ctx: Context) {
            if (!running) return
            running = false
            ctx.stopService(Intent(ctx, WatchService::class.java))
        }
    }
}
