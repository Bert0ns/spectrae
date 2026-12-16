package io.github.bert0ns.spectrae

import android.content.Intent
import android.content.pm.ApplicationInfo
import android.util.Log
import java.io.File

/**
 * Turns the `spectrae.selftest*` intent extras that `./x hw phone` sends into the native host's
 * command line; the selftest itself is C++. Only debuggable builds accept them.
 */
internal object SelftestIntent {
    private const val TAG = "SelftestIntent"
    private const val PREFIX = "spectrae.selftest"
    private const val DEFAULT_REPORT = "hw_selftest.json"

    fun arguments(intent: Intent?, info: ApplicationInfo, filesDir: File): Array<String> {
        if (intent == null || !intent.getBooleanExtra(PREFIX, false)) {
            return emptyArray()
        }
        if (info.flags and ApplicationInfo.FLAG_DEBUGGABLE == 0) {
            Log.w(TAG, "selftest extras ignored: not a debuggable build")
            return emptyArray()
        }
        val args = mutableListOf("--selftest")
        // Each extra is a string extra named after the native flag it becomes.
        for (name in arrayOf("frames", "seconds", "hold", "engine", "run-id")) {
            intent.getStringExtra("$PREFIX.$name")?.let { args += listOf("--$name", it) }
        }
        intent.getStringExtra(SpectraeActivity.EXTRA_AUDIO)?.let { args += listOf("--audio", it) }
        // A bare file name: the report always stays in the app's own directory.
        val report = File(intent.getStringExtra("$PREFIX.out") ?: DEFAULT_REPORT).name
        args += listOf("--out", File(filesDir, report).path)
        return args.toTypedArray()
    }
}
