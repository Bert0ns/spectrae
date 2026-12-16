package io.github.bert0ns.spectrae

import android.app.Activity
import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.media.projection.MediaProjection
import android.media.projection.MediaProjectionManager
import android.os.Build
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import android.util.Log

/**
 * Foreground service of type mediaProjection that holds the opt-in AudioPlaybackCapture session.
 * Android requires it to be in the foreground before the consent result becomes a MediaProjection.
 */
class CaptureForegroundService : Service() {

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.Q) {
            stopSelf() // The activity never starts it there: playback capture needs Android 10.
            return START_NOT_STICKY
        }
        // Foreground first, then getMediaProjection (required since Android 10, enforced on 14+).
        startForeground(NOTIFICATION_ID, buildNotification(),
            ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PROJECTION)

        val resultCode = intent?.getIntExtra(EXTRA_RESULT_CODE, Activity.RESULT_CANCELED)
            ?: Activity.RESULT_CANCELED
        val data = intent?.let { consentData(it) }
        val manager = getSystemService(MediaProjectionManager::class.java)
        val projection = if (resultCode == Activity.RESULT_OK && data != null) {
            try {
                manager.getMediaProjection(resultCode, data)
            } catch (e: RuntimeException) {
                // Android 14+ throws for an expired or reused single-use consent token.
                Log.w(TAG, "getMediaProjection failed: $e")
                null
            }
        } else {
            null
        }
        val capture = AudioCapture.active
        if (projection == null || capture == null) {
            Log.w(TAG, "no MediaProjection (result $resultCode); staying on Visualizer(0)")
            projection?.stop()
            stopSelf()
            return START_NOT_STICKY
        }
        // API 34+ requires a callback before the projection is used.
        projection.registerCallback(object : MediaProjection.Callback() {
            override fun onStop() {
                Log.i(TAG, "MediaProjection stopped")
                capture.onProjectionStopped(projection)
            }
        }, Handler(Looper.getMainLooper()))
        capture.usePlaybackCapture(projection)
        return START_NOT_STICKY
    }

    private fun consentData(intent: Intent): Intent? =
        if (Build.VERSION.SDK_INT >= 33) {
            intent.getParcelableExtra(EXTRA_DATA, Intent::class.java)
        } else {
            @Suppress("DEPRECATION")
            intent.getParcelableExtra(EXTRA_DATA)
        }

    private fun buildNotification(): Notification {
        val manager = getSystemService(NotificationManager::class.java)
        manager.createNotificationChannel(NotificationChannel(
            CHANNEL_ID, getString(R.string.capture_channel), NotificationManager.IMPORTANCE_LOW))
        return Notification.Builder(this, CHANNEL_ID)
            .setSmallIcon(R.drawable.ic_stat_spectrae)
            .setContentTitle(getString(R.string.app_name))
            .setContentText(getString(R.string.capture_notification))
            .setOngoing(true)
            .build()
    }

    companion object {
        private const val TAG = "CaptureService"
        private const val CHANNEL_ID = "capture"
        private const val NOTIFICATION_ID = 1
        private const val EXTRA_RESULT_CODE = "result_code"
        private const val EXTRA_DATA = "data"

        /** Starts the service with the MediaProjection consent result. */
        fun start(context: Context, resultCode: Int, data: Intent) {
            val intent = Intent(context, CaptureForegroundService::class.java)
                .putExtra(EXTRA_RESULT_CODE, resultCode)
                .putExtra(EXTRA_DATA, data)
            context.startForegroundService(intent)
        }

        fun stop(context: Context) {
            context.stopService(Intent(context, CaptureForegroundService::class.java))
        }
    }
}
