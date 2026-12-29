package io.github.bert0ns.spectrae

import android.Manifest
import android.annotation.SuppressLint
import android.content.Context
import android.content.pm.PackageManager
import android.media.AudioFormat
import android.media.AudioRecord
import android.media.MediaRecorder
import android.media.audiofx.Visualizer
import android.os.Handler
import android.os.HandlerThread
import android.os.Looper
import android.os.SystemClock
import android.util.Log
import java.util.Locale

/**
 * Audio capture for the native visualizer, following ADR-0003:
 *
 * - Default: `Visualizer(0)` waveform snapshots, needing only RECORD_AUDIO and
 *   MODIFY_AUDIO_SETTINGS and no per-session consent.
 * - Microphone: only when the user picks it. When it cannot start or stops working, capture falls
 *   back to `Visualizer(0)`.
 *
 * Everything lands in one native `AndroidAudioSource` (the JNI bridge in
 * adapters/audio_android/src/android_audio_jni.cpp). The native ring is single-producer, so every
 * push runs under [pushLock] and drops data from a superseded backend ([generation]).
 *
 * Call the public methods from the main thread.
 */
class AudioCapture(private val context: Context) {

    /** Values of the native AndroidCaptureMode enum. */
    enum class Mode(val native: Int) {
        NONE(0),
        VISUALIZER(1),
        MICROPHONE(2),
    }

    /** This side's share of the native source. The render thread takes its own in C++. */
    private val handle: Long = nativeCreate(SAMPLE_RATE, CHANNELS)

    private val pushLock = Any()
    @Volatile private var generation = 0
    private val visualizerThread = HandlerThread("SpectraeVisualizer").apply { start() }
    private val visualizerHandler = Handler(visualizerThread.looper)
    private val mainHandler = Handler(Looper.getMainLooper())

    private var visualizer: Visualizer? = null
    private var visualizerReason = DEFAULT_REASON
    private var recorder: Recorder? = null
    private var resumed = false
    @Volatile private var workerTimedOut = false

    /** The backend that should run while the activity is visible. */
    var mode: Mode = Mode.VISUALIZER
        private set

    init {
        if (handle == 0L) {
            Log.e(TAG, "nativeCreate failed")
        }
    }

    fun hasRecordPermission(): Boolean =
        context.checkSelfPermission(Manifest.permission.RECORD_AUDIO) ==
            PackageManager.PERMISSION_GRANTED

    fun onResume() {
        resumed = true
        when (mode) {
            Mode.VISUALIZER -> startVisualizer(visualizerReason)
            Mode.MICROPHONE -> startMicrophone()
            else -> Unit
        }
    }

    /** Capture only runs while the activity is visible. */
    fun onPause() {
        resumed = false
        when (mode) {
            Mode.VISUALIZER -> stopVisualizer()
            Mode.MICROPHONE -> stopRecorder()
            else -> Unit
        }
    }

    /** The default zero-friction path, also used when the user switches back to it. */
    fun useVisualizer(reason: String = DEFAULT_REASON) {
        stopRecorder()
        mode = Mode.VISUALIZER
        visualizerReason = reason
        if (resumed) {
            startVisualizer(reason)
        }
    }

    fun useMicrophone() {
        stopVisualizer()
        stopRecorder()
        mode = Mode.MICROPHONE
        if (resumed) {
            startMicrophone()
        }
    }

    /**
     * Stops every backend. The native source stays valid until [destroyNative]. Returns false when
     * a worker thread did not end in time and may still hold the native source.
     */
    fun shutdown(): Boolean {
        stopVisualizer()
        stopRecorder()
        visualizerThread.quitSafely()
        visualizerThread.join(JOIN_TIMEOUT_MS)
        if (visualizerThread.isAlive) {
            Log.w(TAG, "visualizer thread did not stop in time")
            workerTimedOut = true
        }
        setMode(Mode.NONE, "stopped")
        return !workerTimedOut
    }

    /** Lets go of the native source. Only once [shutdown] has returned true. */
    fun destroyNative() {
        nativeDestroy(handle)
    }

    // --- Visualizer(0) -------------------------------------------------------------------------

    private fun startVisualizer(reason: String) {
        if (!hasRecordPermission()) {
            setMode(Mode.NONE, "RECORD_AUDIO not granted")
            return
        }
        val token = bumpGeneration()
        // Created on its own looper so capture callbacks never wait for the UI thread.
        visualizerHandler.post {
            if (token != generation) {
                return@post
            }
            releaseVisualizer()
            try {
                val v = Visualizer(0)
                v.enabled = false
                v.captureSize = Visualizer.getCaptureSizeRange()[1]
                val rate = Visualizer.getMaxCaptureRate()
                v.setDataCaptureListener(VisualizerListener(token), rate, true, false)
                v.enabled = true
                visualizer = v
                synchronized(pushLock) {
                    if (token == generation) {
                        setMode(Mode.VISUALIZER, reason)
                    }
                }
                Log.i(TAG, "Visualizer(0) started: capture_size=${v.captureSize} " +
                    "rate=${rate / 1000.0} Hz reason=$reason")
            } catch (e: RuntimeException) {
                Log.e(TAG, "Visualizer(0) unavailable: $e")
                synchronized(pushLock) {
                    if (token == generation) {
                        setMode(Mode.NONE, "Visualizer(0) unavailable")
                    }
                }
            }
        }
    }

    private fun stopVisualizer() {
        bumpGeneration()
        visualizerHandler.post { releaseVisualizer() }
    }

    private fun releaseVisualizer() {
        val v = visualizer ?: return
        visualizer = null
        try {
            v.enabled = false
        } catch (e: RuntimeException) {
            Log.w(TAG, "Visualizer disable failed: $e")
        }
        v.release()
        Log.i(TAG, "Visualizer(0) released")
    }

    private inner class VisualizerListener(private val token: Int) :
        Visualizer.OnDataCaptureListener {
        private var callbacks = 0
        private var peak = 0
        private var windowStart = SystemClock.elapsedRealtime()

        override fun onWaveFormDataCapture(v: Visualizer?, waveform: ByteArray?, rate: Int) {
            if (waveform == null) {
                return
            }
            synchronized(pushLock) {
                if (token != generation) {
                    return
                }
                nativePushVisualizerU8(handle, waveform)
            }
            ++callbacks
            for (b in waveform) {
                peak = maxOf(peak, kotlin.math.abs((b.toInt() and 0xFF) - 128))
            }
            val now = SystemClock.elapsedRealtime()
            if (now - windowStart >= STATS_INTERVAL_MS) {
                // peak is the largest deviation from silence (128) on the 8-bit scale, 0..128.
                val hz = callbacks * 1000.0 / (now - windowStart)
                Log.i(TAG, "Visualizer(0) callbacks=$callbacks " +
                    "rate=${String.format(Locale.ROOT, "%.1f", hz)} Hz peak=$peak/128")
                callbacks = 0
                peak = 0
                windowStart = now
            }
        }

        override fun onFftDataCapture(v: Visualizer?, fft: ByteArray?, rate: Int) = Unit
    }

    // --- AudioRecord (microphone) --------------------------------------------------------------

    private fun startMicrophone() {
        val record = try {
            buildMicrophoneRecord()
        } catch (e: RuntimeException) {
            Log.w(TAG, "microphone unavailable: $e")
            useVisualizer("microphone unavailable")
            return
        }
        startRecorder(record)
    }

    @SuppressLint("MissingPermission")
    private fun buildMicrophoneRecord(): AudioRecord {
        check(hasRecordPermission()) { "RECORD_AUDIO not granted" }
        return AudioRecord.Builder()
            .setAudioSource(MediaRecorder.AudioSource.MIC)
            .setAudioFormat(pcm16Stereo())
            .setBufferSizeInBytes(recordBufferBytes())
            .build()
    }

    private fun pcm16Stereo(): AudioFormat = AudioFormat.Builder()
        .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
        .setSampleRate(SAMPLE_RATE)
        .setChannelMask(AudioFormat.CHANNEL_IN_STEREO)
        .build()

    private fun recordBufferBytes(): Int {
        val min = AudioRecord.getMinBufferSize(
            SAMPLE_RATE, AudioFormat.CHANNEL_IN_STEREO, AudioFormat.ENCODING_PCM_16BIT)
        return maxOf(min, BLOCK_SAMPLES * 2 * 4)
    }

    private fun startRecorder(record: AudioRecord) {
        if (record.state != AudioRecord.STATE_INITIALIZED) {
            record.release()
            useVisualizer("microphone capture failed to initialize")
            return
        }
        val token = synchronized(pushLock) {
            setMode(Mode.MICROPHONE, "microphone selected")
            ++generation
        }
        recorder = Recorder(record, token).also { it.start() }
        Log.i(TAG, "MICROPHONE capture started: 48 kHz stereo PCM16")
    }

    private fun stopRecorder() {
        val r = recorder ?: return
        recorder = null
        bumpGeneration()
        r.finish()
    }

    /** Blocking reader thread for one AudioRecord. */
    private inner class Recorder(
        private val record: AudioRecord,
        private val token: Int,
    ) : Thread("SpectraeRecorder") {
        @Volatile private var running = true

        override fun run() {
            val block = ShortArray(BLOCK_SAMPLES)
            try {
                record.startRecording()
                while (running) {
                    val n = record.read(block, 0, block.size)
                    if (n < 0) {
                        Log.w(TAG, "AudioRecord.read error $n")
                        break
                    }
                    synchronized(pushLock) {
                        if (token != generation) {
                            return
                        }
                        nativePushPcmI16(handle, block, n)
                    }
                }
            } catch (e: RuntimeException) {
                Log.w(TAG, "AudioRecord failed: $e")
            }
            // Nobody stopped it: the microphone failed, so capture must not still report it.
            if (running) {
                mainHandler.post {
                    if (token == generation) {
                        useVisualizer("microphone capture failed")
                    }
                }
            }
        }

        fun finish() {
            running = false
            try {
                record.stop()
            } catch (e: IllegalStateException) {
                Log.w(TAG, "AudioRecord.stop: $e")
            }
            join(JOIN_TIMEOUT_MS)
            if (isAlive) {
                Log.w(TAG, "recorder thread did not stop in time")
                workerTimedOut = true
            }
            record.release()
        }
    }

    /** Invalidates the running backend; its in-flight push either finishes first or is dropped. */
    private fun bumpGeneration(): Int = synchronized(pushLock) { ++generation }

    private fun setMode(newMode: Mode, reason: String) {
        nativeSetMode(handle, newMode.native, reason)
    }

    private external fun nativeCreate(sampleRate: Int, channels: Int): Long
    private external fun nativeDestroy(handle: Long)
    private external fun nativePushPcmF32(handle: Long, samples: FloatArray, count: Int): Int
    private external fun nativePushPcmI16(handle: Long, samples: ShortArray, count: Int): Int
    private external fun nativePushVisualizerU8(handle: Long, waveform: ByteArray): Int
    private external fun nativeSetMode(handle: Long, mode: Int, reason: String)

    companion object {
        private const val TAG = "AudioCapture"
        const val SAMPLE_RATE = 48000
        const val CHANNELS = 2
        /** Matches adapters/audio_android kDefaultModeReason: Visualizer(0) without a banner. */
        const val DEFAULT_REASON = "default"
        private const val BLOCK_SAMPLES = 960 * CHANNELS // 20 ms.
        private const val STATS_INTERVAL_MS = 5000L
        private const val JOIN_TIMEOUT_MS = 1000L
    }
}
