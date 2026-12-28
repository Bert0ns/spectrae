package io.github.bert0ns.spectrae

import android.Manifest
import android.content.ActivityNotFoundException
import android.content.Intent
import android.content.pm.PackageManager
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.os.ParcelFileDescriptor
import android.provider.DocumentsContract
import android.provider.OpenableColumns
import android.provider.Settings
import android.util.Log
import android.view.KeyEvent
import android.view.WindowManager
import android.window.OnBackInvokedDispatcher
import java.io.IOException
import java.util.concurrent.ConcurrentLinkedQueue
import java.util.concurrent.atomic.AtomicBoolean
import org.libsdl.app.SDLActivity

/**
 * SDLActivity running the native host (libspectrae.so). Kotlin only asks for permissions, starts
 * capture, hands the native audio source to the host, and relays the overlay to screen readers
 * ([ScreenReaderBridge]); everything else is C++.
 *
 * The capture source is "visualizer" (default) or "mic", see [requestedSource]. Besides it, only
 * the user's choice in the app selects the microphone.
 */
class SpectraeActivity : SDLActivity() {

    private var capture: AudioCapture? = null
    private var pendingSource: String? = null
    private var screenReader: ScreenReaderBridge? = null
    @Volatile private var exportDocument: Uri? = null // The last one chosen.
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
        nativeSetAudioHandle(audio.handle)

        // A recreated activity, or one reopened from Recents, gets its old launch intent again:
        // that is not a new choice of source.
        val replayed = savedInstanceState != null ||
            intent.flags and Intent.FLAG_ACTIVITY_LAUNCHED_FROM_HISTORY != 0
        pendingSource = if (replayed) null else requestedSource(intent)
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
        pendingSource = requestedSource(intent) ?: return
        if (capture?.hasRecordPermission() == true) {
            applyPendingSource()
        }
    }

    /**
     * The source an intent asks for, null for none. Any app can start this exported activity with
     * any extra, so an extra selects the microphone only in a debuggable selftest (`./x hw phone`).
     * The Microphone shortcut is told apart by its component, a non-exported alias: Android writes
     * the component it resolved and permission-checked into the intent.
     */
    private fun requestedSource(intent: Intent): String? {
        if (intent.component?.className == MICROPHONE_ALIAS) return SOURCE_MIC
        val source = intent.getStringExtra(EXTRA_AUDIO)
        if (source == SOURCE_MIC &&
            SelftestIntent.arguments(intent, applicationInfo, filesDir).isEmpty()
        ) {
            Log.w(TAG, "audio=mic ignored: an intent extra cannot select the microphone")
            return null
        }
        return source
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
        val workersStopped = audio?.shutdown() ?: true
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
            startPicker(pickIntent, REQUEST_IMPORT_VISUALS)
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
            startPicker(saveIntent, REQUEST_EXPORT_LIKED)
        }
    }

    /** Some televisions ship without the system file picker. */
    private fun startPicker(intent: Intent, requestCode: Int) {
        try {
            @Suppress("DEPRECATION")
            startActivityForResult(intent, requestCode)
        } catch (e: ActivityNotFoundException) {
            Log.w(TAG, "no file picker: ${e.message}")
            android.widget.Toast.makeText(this, R.string.no_file_picker, android.widget.Toast.LENGTH_LONG)
                .show()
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
                importFiles(uris)
            }
            REQUEST_EXPORT_LIKED -> {
                if (resultCode != RESULT_OK || data?.data == null) return
                exportTo(data.data!!)
            }
        }
    }

    /** Hands the files over in one call. The native side duplicates the descriptors. */
    private fun importFiles(uris: List<Uri>) {
        val files = mutableListOf<ParcelFileDescriptor>()
        val names = mutableListOf<String>()
        try {
            for (uri in uris) {
                try {
                    val name = queryDisplayName(uri)
                    files.add(contentResolver.openFileDescriptor(uri, "r") ?: continue)
                    names.add(name)
                } catch (e: Exception) {
                    Log.w(TAG, "could not open selected file: ${e.message}")
                }
            }
            if (files.isNotEmpty() &&
                !nativeOnImportFiles(IntArray(files.size) { files[it].fd }, names.toTypedArray())
            ) {
                Log.w(TAG, "the app is closing; nothing imported")
            }
        } finally {
            files.forEach { closeQuietly(it) }
        }
    }

    private fun exportTo(document: Uri) {
        exportDocument = document
        var taken = false
        try {
            contentResolver.openFileDescriptor(document, "wt")?.let { file ->
                try {
                    taken = nativeOnExportFile(file.fd)
                } finally {
                    closeQuietly(file)
                }
            }
        } catch (e: Exception) {
            Log.w(TAG, "could not open export file: ${e.message}")
        }
        if (!taken) discardExport()
    }

    /**
     * Deletes the document the picker created, which would stay empty. Also called over JNI when the
     * app quits without having written it.
     */
    fun discardExport() {
        val document = exportDocument ?: return
        exportDocument = null
        try {
            DocumentsContract.deleteDocument(contentResolver, document)
        } catch (e: Exception) {
            Log.w(TAG, "could not delete the empty export file: ${e.message}")
        }
    }

    private fun closeQuietly(file: ParcelFileDescriptor) {
        try {
            file.close()
        } catch (e: IOException) {
            Log.w(TAG, "could not close a file: ${e.message}")
        }
    }

    private fun applyPendingSource() {
        val audio = capture ?: return
        val source = pendingSource ?: SOURCE_VISUALIZER
        pendingSource = null
        Log.i(TAG, "audio source: $source")
        when (source) {
            SOURCE_MIC -> audio.useMicrophone()
            else -> audio.useVisualizer()
        }
    }

    companion object {
        private const val TAG = "SpectraeActivity"
        const val EXTRA_AUDIO = "audio"
        const val SOURCE_VISUALIZER = "visualizer"
        const val SOURCE_MIC = "mic"
        private const val MICROPHONE_ALIAS = "io.github.bert0ns.spectrae.MicrophoneShortcut"
        private const val REQUEST_RECORD_AUDIO = 0x5350
        private const val REQUEST_IMPORT_VISUALS = 0x5352
        private const val REQUEST_EXPORT_LIKED = 0x5353
        private const val PREFS_NAME = "spectrae_permissions"
        private const val KEY_ASKED_RECORD_AUDIO = "asked_record_audio"

        @JvmStatic private external fun nativeSetAudioHandle(handle: Long)
        @JvmStatic private external fun nativeSetAudioPermission(granted: Boolean)
        @JvmStatic private external fun nativeOnImportFiles(fds: IntArray, names: Array<String>): Boolean
        @JvmStatic private external fun nativeOnExportFile(fd: Int): Boolean
    }
}
