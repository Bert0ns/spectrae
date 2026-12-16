package io.github.bert0ns.spectrae

import android.Manifest
import android.content.Intent
import android.content.pm.PackageManager
import android.media.projection.MediaProjectionManager
import android.os.Build
import android.os.Bundle
import android.util.Log
import android.view.WindowManager
import org.libsdl.app.SDLActivity

/**
 * SDLActivity running the native host (libspectrae.so). Kotlin only asks for permissions, starts
 * capture, and hands the native audio source to the host; everything else is C++.
 *
 * The capture source comes from the "audio" extra (the launcher shortcuts set it):
 * "visualizer" (default), "playback" (MediaProjection consent), or "mic".
 */
class SpectraeActivity : SDLActivity() {

    private var capture: AudioCapture? = null
    private var pendingSource: String? = null

    override fun getLibraries(): Array<String> = arrayOf("SDL3", "projectM-4", "spectrae")

    override fun getArguments(): Array<String> =
        SelftestIntent.arguments(intent, applicationInfo, filesDir)

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        if (SDLActivity.mBrokenLibraries) {
            return
        }
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        val audio = AudioCapture(this)
        capture = audio
        AudioCapture.active = audio
        nativeSetAudioHandle(audio.handle)

        pendingSource = intent?.getStringExtra(EXTRA_AUDIO)
        if (audio.hasRecordPermission()) {
            applyPendingSource()
        } else {
            requestPermissions(arrayOf(Manifest.permission.RECORD_AUDIO), REQUEST_RECORD_AUDIO)
        }
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        setIntent(intent)
        pendingSource = intent.getStringExtra(EXTRA_AUDIO) ?: return
        if (capture?.hasRecordPermission() == true) {
            applyPendingSource()
        }
    }

    override fun onResume() {
        super.onResume()
        capture?.onResume()
    }

    override fun onPause() {
        capture?.onPause()
        super.onPause()
    }

    override fun onDestroy() {
        val audio = capture
        capture = null
        if (AudioCapture.active === audio) {
            AudioCapture.active = null
        }
        val workersStopped = audio?.shutdown() ?: true
        CaptureForegroundService.stop(this)
        // SDLActivity.onDestroy asks the native thread to quit and waits for it (up to 1 s).
        super.onDestroy()
        if (audio != null) {
            if (SDLActivity.mSDLThread?.isAlive == true || !workersStopped) {
                // The render loop or a capture thread may still use the source: leak it rather
                // than free it under them.
                Log.w(TAG, "a thread is still running; keeping the audio source")
            } else {
                nativeSetAudioHandle(0)
                audio.destroyNative()
            }
        }
    }

    override fun onRequestPermissionsResult(
        requestCode: Int,
        permissions: Array<String>,
        grantResults: IntArray,
    ) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults)
        if (requestCode != REQUEST_RECORD_AUDIO) {
            return
        }
        if (grantResults.firstOrNull() == PackageManager.PERMISSION_GRANTED) {
            applyPendingSource() // onResume, which follows, starts the capture.
        } else {
            Log.w(TAG, "RECORD_AUDIO denied; the visualizer runs without audio")
        }
    }

    @Deprecated("SDLActivity is a plain Activity without the result API")
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        super.onActivityResult(requestCode, resultCode, data)
        if (requestCode != REQUEST_MEDIA_PROJECTION) {
            return
        }
        if (resultCode == RESULT_OK && data != null) {
            CaptureForegroundService.start(this, resultCode, data)
        } else {
            Log.i(TAG, "playback capture declined; staying on Visualizer(0)")
        }
    }

    private fun applyPendingSource() {
        val audio = capture ?: return
        val source = pendingSource ?: SOURCE_VISUALIZER
        pendingSource = null
        Log.i(TAG, "audio source: $source")
        when (source) {
            SOURCE_PLAYBACK -> {
                // Visualizer(0) keeps the visuals alive until the user answers the consent dialog.
                audio.useVisualizer()
                if (Build.VERSION.SDK_INT < Build.VERSION_CODES.Q) {
                    Log.w(TAG, "playback capture needs Android 10; staying on Visualizer(0)")
                    return
                }
                val manager = getSystemService(MediaProjectionManager::class.java)
                @Suppress("DEPRECATION")
                startActivityForResult(manager.createScreenCaptureIntent(), REQUEST_MEDIA_PROJECTION)
            }
            SOURCE_MIC -> audio.useMicrophone()
            else -> audio.useVisualizer()
        }
    }

    companion object {
        private const val TAG = "SpectraeActivity"
        const val EXTRA_AUDIO = "audio"
        const val SOURCE_VISUALIZER = "visualizer"
        const val SOURCE_PLAYBACK = "playback"
        const val SOURCE_MIC = "mic"
        private const val REQUEST_RECORD_AUDIO = 0x5350
        private const val REQUEST_MEDIA_PROJECTION = 0x5351

        @JvmStatic private external fun nativeSetAudioHandle(handle: Long)
    }
}
