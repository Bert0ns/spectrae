package io.github.bert0ns.spectrae

import android.Manifest
import android.content.Intent
import android.content.pm.PackageManager
import android.media.projection.MediaProjectionManager
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.provider.OpenableColumns
import android.provider.Settings
import android.util.Log
import android.view.KeyEvent
import android.view.WindowManager
import android.window.OnBackInvokedDispatcher
import java.util.concurrent.ConcurrentLinkedQueue
import java.util.concurrent.atomic.AtomicBoolean
import org.libsdl.app.SDLActivity

/**
 * SDLActivity running the native host (libspectrae.so). Kotlin only asks for permissions, starts
 * capture, hands the native audio source to the host, and relays the overlay to screen readers
 * ([ScreenReaderBridge]); everything else is C++.
 *
 * The capture source comes from the "audio" extra (the launcher shortcuts set it):
 * "visualizer" (default), "playback" (MediaProjection consent), or "mic".
 */
class SpectraeActivity : SDLActivity() {

    private var capture: AudioCapture? = null
    private var pendingSource: String? = null
    private var screenReader: ScreenReaderBridge? = null
    private val accessibilityUpdatePending = AtomicBoolean(false)
    private val accessibilityAnnouncements = ConcurrentLinkedQueue<String>()
    private val permissionPrefs by lazy { getSharedPreferences(PREFS_NAME, MODE_PRIVATE) }

    override fun getLibraries(): Array<String> = arrayOf("SDL3", "projectM-4", "spectrae")

    override fun getArguments(): Array<String> =
        SelftestIntent.arguments(intent, applicationInfo, filesDir)

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        if (SDLActivity.mBrokenLibraries) {
            return
        }
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        handleBackGesture()
        mSurface?.let { surface ->
            screenReader = ScreenReaderBridge(surface).also { it.install() }
        }
        val audio = AudioCapture(this)
        capture = audio
        AudioCapture.active = audio
        nativeSetAudioHandle(audio.handle)

        pendingSource = intent?.getStringExtra(EXTRA_AUDIO)
        val granted = audio.hasRecordPermission()
        nativeSetAudioPermission(granted)
        if (granted) {
            applyPendingSource()
        } else if (SelftestIntent.arguments(intent, applicationInfo, filesDir).contains("--selftest")) {
            requestPermissions(arrayOf(Manifest.permission.RECORD_AUDIO), REQUEST_RECORD_AUDIO)
        }
    }

    /**
     * From Android 13 on, Back arrives here and not as a key, and on Android 16 an app targeting
     * API 36 gets neither KEYCODE_BACK nor onBackPressed. Send SDL the key it would have seen, so
     * the native host still decides what Back does. Older releases deliver the key themselves.
     */
    private fun handleBackGesture() {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.TIRAMISU) return
        onBackInvokedDispatcher.registerOnBackInvokedCallback(
            OnBackInvokedDispatcher.PRIORITY_DEFAULT,
        ) {
            onNativeKeyDown(KeyEvent.KEYCODE_BACK)
            onNativeKeyUp(KeyEvent.KEYCODE_BACK)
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
        val audio = capture ?: return
        val granted = audio.hasRecordPermission()
        nativeSetAudioPermission(granted)
        if (granted && pendingSource != null) {
            applyPendingSource()
        }
        audio.onResume()
    }

    override fun onPause() {
        capture?.onPause()
        super.onPause()
    }

    override fun onDestroy() {
        screenReader?.uninstall()
        screenReader = null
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
        val granted = grantResults.firstOrNull() == PackageManager.PERMISSION_GRANTED
        nativeSetAudioPermission(granted)
        if (granted) {
            applyPendingSource() // onResume, which follows, starts the capture.
        } else {
            Log.w(TAG, "RECORD_AUDIO denied; the visualizer runs without audio")
        }
    }

    /**
     * Called over JNI from the render thread when the screen reader nodes changed or a message
     * should be read out (null for none).
     */
    @Suppress("unused")
    fun onAccessibilityUpdate(announcement: String?) {
        // Posts coalesce: one queued run reads the latest nodes and every announcement since.
        if (!announcement.isNullOrEmpty()) {
            accessibilityAnnouncements.add(announcement)
        }
        if (accessibilityUpdatePending.compareAndSet(false, true)) {
            runOnUiThread {
                accessibilityUpdatePending.set(false)
                val spoken = generateSequence { accessibilityAnnouncements.poll() }.joinToString(". ")
                screenReader?.onNativeUpdate(spoken.ifEmpty { null })
            }
        }
    }

    /** Called over JNI when the user chooses Allow and start on the first-run screen. */
    @Suppress("unused")
    fun requestAudioPermission() {
        runOnUiThread {
            val audio = capture ?: return@runOnUiThread
            if (audio.hasRecordPermission()) {
                nativeSetAudioPermission(true)
                applyPendingSource()
                audio.onResume()
                return@runOnUiThread
            }
            permissionPrefs.edit().putBoolean(KEY_ASKED_RECORD_AUDIO, true).apply()
            requestPermissions(arrayOf(Manifest.permission.RECORD_AUDIO), REQUEST_RECORD_AUDIO)
        }
    }

    /**
     * Called over JNI when the user chooses Allow access on the No sound yet sheet. Re-requests
     * RECORD_AUDIO, or opens app settings once Android no longer shows the permission dialog.
     */
    @Suppress("unused")
    fun allowAudioAccess() {
        runOnUiThread {
            val audio = capture ?: return@runOnUiThread
            if (audio.hasRecordPermission()) {
                nativeSetAudioPermission(true)
                applyPendingSource()
                audio.onResume()
                return@runOnUiThread
            }
            val askedBefore = permissionPrefs.getBoolean(KEY_ASKED_RECORD_AUDIO, false)
            if (askedBefore &&
                !shouldShowRequestPermissionRationale(Manifest.permission.RECORD_AUDIO)
            ) {
                val settingsIntent = Intent(
                    Settings.ACTION_APPLICATION_DETAILS_SETTINGS,
                    Uri.fromParts("package", packageName, null),
                )
                startActivity(settingsIntent)
            } else {
                permissionPrefs.edit().putBoolean(KEY_ASKED_RECORD_AUDIO, true).apply()
                requestPermissions(arrayOf(Manifest.permission.RECORD_AUDIO), REQUEST_RECORD_AUDIO)
            }
        }
    }

    /** Called over JNI when the user selects This device in Settings -> Listening to. */
    @Suppress("unused")
    fun useDevice() {
        runOnUiThread {
            val audio = capture ?: return@runOnUiThread
            pendingSource = SOURCE_VISUALIZER
            if (audio.hasRecordPermission()) {
                applyPendingSource()
            } else {
                allowAudioAccess()
            }
        }
    }

    /** Called over JNI at start: whether the UI offers the microphone. Never on a TV. */
    @Suppress("unused")
    fun hasMicrophone(): Boolean =
        packageManager.hasSystemFeature(PackageManager.FEATURE_MICROPHONE) &&
            !packageManager.hasSystemFeature(PackageManager.FEATURE_LEANBACK)

    /** Called over JNI when the user chooses Use microphone on the No sound yet sheet. */
    @Suppress("unused")
    fun useMicrophone() {
        runOnUiThread {
            val audio = capture ?: return@runOnUiThread
            pendingSource = SOURCE_MIC
            if (audio.hasRecordPermission()) {
                applyPendingSource()
            } else {
                allowAudioAccess()
            }
        }
    }

    /** Called over JNI when the user taps Add visuals in Settings -> Your visuals. */
    @Suppress("unused")
    fun openImportPicker() {
        runOnUiThread {
            val pickIntent = Intent(Intent.ACTION_OPEN_DOCUMENT).apply {
                addCategory(Intent.CATEGORY_OPENABLE)
                type = "*/*"
                putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true)
            }
            @Suppress("DEPRECATION")
            startActivityForResult(pickIntent, REQUEST_IMPORT_VISUALS)
        }
    }

    /** Called over JNI when the user taps Export liked in Settings -> Your visuals. */
    @Suppress("unused")
    fun openExportPicker() {
        runOnUiThread {
            val saveIntent = Intent(Intent.ACTION_CREATE_DOCUMENT).apply {
                addCategory(Intent.CATEGORY_OPENABLE)
                type = "application/zip"
                putExtra(Intent.EXTRA_TITLE, "spectrae-liked.zip")
            }
            @Suppress("DEPRECATION")
            startActivityForResult(saveIntent, REQUEST_EXPORT_LIKED)
        }
    }

    private fun queryDisplayName(uri: Uri): String {
        contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)
            ?.use { cursor ->
                if (cursor.moveToFirst()) {
                    val idx = cursor.getColumnIndex(OpenableColumns.DISPLAY_NAME)
                    if (idx >= 0) {
                        cursor.getString(idx)?.let { if (it.isNotEmpty()) return it }
                    }
                }
            }
        return uri.lastPathSegment ?: "preset.milk"
    }

    @Deprecated("SDLActivity is a plain Activity without the result API")
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        super.onActivityResult(requestCode, resultCode, data)
        when (requestCode) {
            REQUEST_MEDIA_PROJECTION -> {
                if (resultCode == RESULT_OK && data != null) {
                    CaptureForegroundService.start(this, resultCode, data)
                } else {
                    Log.i(TAG, "playback capture declined; staying on Visualizer(0)")
                }
            }
            REQUEST_IMPORT_VISUALS -> {
                if (resultCode != RESULT_OK || data == null) return
                val uris = mutableListOf<Uri>()
                data.clipData?.let { clip ->
                    for (i in 0 until clip.itemCount) {
                        clip.getItemAt(i)?.uri?.let { uris.add(it) }
                    }
                }
                if (uris.isEmpty()) {
                    data.data?.let { uris.add(it) }
                }
                if (uris.isEmpty()) return
                val fds = mutableListOf<Int>()
                val names = mutableListOf<String>()
                for (uri in uris) {
                    try {
                        val name = queryDisplayName(uri)
                        val pfd = contentResolver.openFileDescriptor(uri, "r") ?: continue
                        fds.add(pfd.detachFd())
                        names.add(name)
                    } catch (e: Exception) {
                        Log.w(TAG, "could not open selected file: ${e.message}")
                    }
                }
                if (fds.isNotEmpty()) {
                    nativeOnImportFiles(fds.toIntArray(), names.toTypedArray())
                }
            }
            REQUEST_EXPORT_LIKED -> {
                if (resultCode != RESULT_OK || data?.data == null) return
                try {
                    val pfd = contentResolver.openFileDescriptor(data.data!!, "wt") ?: return
                    nativeOnExportFile(pfd.detachFd())
                } catch (e: Exception) {
                    Log.w(TAG, "could not open export file: ${e.message}")
                }
            }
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
        private const val REQUEST_IMPORT_VISUALS = 0x5352
        private const val REQUEST_EXPORT_LIKED = 0x5353
        private const val PREFS_NAME = "spectrae_permissions"
        private const val KEY_ASKED_RECORD_AUDIO = "asked_record_audio"

        @JvmStatic private external fun nativeSetAudioHandle(handle: Long)
        @JvmStatic private external fun nativeSetAudioPermission(granted: Boolean)
        @JvmStatic private external fun nativeOnImportFiles(fds: IntArray, names: Array<String>)
        @JvmStatic private external fun nativeOnExportFile(fd: Int)
    }
}
