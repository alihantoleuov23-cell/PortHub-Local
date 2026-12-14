package dev.porthub.backup

import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.delay
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.launch

/** Output and exit code of a finished process. */
data class ProcessResult(val output: String, val exit: Int)

/**
 * Runs a command line by line, for long-running tools like hactool:
 *  - cancelling the calling coroutine kills the process;
 *  - if it prints nothing for [idleLimitMs] it is killed and this throws IllegalStateException;
 *  - otherwise returns its output (stderr merged; capped at [maxOutput] chars) and exit code.
 */
object ProcessRunner {
    suspend fun run(
        command: List<String>,
        env: Map<String, String> = emptyMap(),
        idleLimitMs: Long,
        pollMs: Long = 30_000,
        maxOutput: Int = 200_000,
        onLine: (String) -> Unit = {},
    ): ProcessResult = coroutineScope {
        val pb = ProcessBuilder(command).redirectErrorStream(true)
        pb.environment().putAll(env)
        val p = pb.start()
        val watch = Watch()
        // A separate coroutine, so it can kill the process while this one is blocked reading its output.
        val watcher = launch(Dispatchers.IO) {
            try {
                while (true) {
                    delay(pollMs)
                    if (System.currentTimeMillis() - watch.lastOutput > idleLimitMs) {
                        watch.idleKilled = true
                        p.destroyForcibly()
                    }
                }
            } finally {
                if (p.isAlive) p.destroyForcibly()
            }
        }
        val sb = StringBuilder()
        try {
            p.inputStream.bufferedReader().useLines { lines ->
                lines.forEach { line ->
                    watch.lastOutput = System.currentTimeMillis()
                    if (sb.length < maxOutput) sb.appendLine(line)
                    onLine(line)
                }
            }
        } catch (_: java.io.IOException) {
            // The stream closes under us when the process is killed; the checks below say why.
        }
        val exit = p.waitFor()
        watcher.cancel()
        coroutineContext.ensureActive() // cancelled: stop here with a CancellationException
        check(!watch.idleKilled) { "stopped responding (no output for ${idleLimitMs / 1000} s), so it was stopped" }
        ProcessResult(sb.toString(), exit)
    }

    private class Watch {
        @Volatile var lastOutput = System.currentTimeMillis()
        @Volatile var idleKilled = false
    }
}
