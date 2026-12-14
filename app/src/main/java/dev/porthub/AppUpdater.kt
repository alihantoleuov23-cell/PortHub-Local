package dev.porthub

import android.content.Context
import dev.porthub.ports.ApkInstaller
import dev.porthub.ports.PortJson
import dev.porthub.ports.ResolvedApk
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import kotlinx.serialization.Serializable
import okhttp3.OkHttpClient
import okhttp3.Request
import java.io.File

/**
 * Keeps PortHub itself up to date from its GitHub releases (github.com/PepePondo/PortHub). It checks the latest
 * release when PortHub starts (at most every few hours, if the player leaves it on) and offers the update; one tap
 * downloads the APK and hands it to Android's installer, which asks the player to confirm. Releases are signed with
 * the same key, so they install over the current version and keep everything.
 */
class AppUpdater(
    private val context: Context,
    private val http: OkHttpClient,
    private val installer: ApkInstaller,
    private val scope: CoroutineScope,
) {
    @Serializable
    private data class Asset(val name: String, val browser_download_url: String, val size: Long = 0)

    @Serializable
    private data class Release(
        val tag_name: String = "",
        val name: String? = null,
        val body: String? = null,
        val html_url: String = "",
        val draft: Boolean = false,
        val prerelease: Boolean = false,
        val assets: List<Asset> = emptyList(),
    )

    data class Update(val version: String, val notes: String, val page: String, val apk: ResolvedApk, val size: Long)

    sealed interface State {
        data object Idle : State
        data object Checking : State
        data class UpToDate(val version: String) : State
        data class Available(val update: Update) : State
        data class Downloading(val update: Update, val progress: Float?) : State
        data class Failed(val message: String, val update: Update? = null) : State
    }

    private val prefs = context.getSharedPreferences("app_update", Context.MODE_PRIVATE)
    private val _state = MutableStateFlow<State>(State.Idle)
    val state: StateFlow<State> = _state

    val currentVersion: String = BuildConfig.VERSION_NAME

    /** Check for updates when PortHub starts. On by default. */
    var autoCheck: Boolean
        get() = prefs.getBoolean(KEY_AUTO, true)
        set(v) = prefs.edit().putBoolean(KEY_AUTO, v).apply()

    /** The version the player said "Later" to: the library doesn't show it again (Accounts still does). */
    var dismissed: String?
        get() = prefs.getString(KEY_DISMISSED, null)
        set(v) = prefs.edit().putString(KEY_DISMISSED, v).apply()

    /** On start: checks if automatic checks are on and the last check was a while ago. */
    fun checkIfDue() {
        if (!autoCheck) return
        val last = prefs.getLong(KEY_LAST, 0)
        if (System.currentTimeMillis() - last < CHECK_EVERY_MS) {
            // Still show an update found by the last check without asking GitHub again.
            prefs.getString(KEY_FOUND, null)?.let { found -> if (isNewer(found, currentVersion)) check() }
            return
        }
        check()
    }

    fun check() {
        val s = _state.value
        if (s is State.Checking || s is State.Downloading) return
        _state.value = State.Checking
        scope.launch {
            _state.value = runCatching { fetch() }.fold(
                onSuccess = { u ->
                    prefs.edit().putLong(KEY_LAST, System.currentTimeMillis()).putString(KEY_FOUND, u?.version).apply()
                    if (u != null) State.Available(u) else State.UpToDate(currentVersion)
                },
                onFailure = { State.Failed("Couldn't check for updates: ${it.message ?: it.javaClass.simpleName}") },
            )
        }
    }

    /** Downloads the update and starts Android's install. PortHub closes when the update is installed. */
    fun install(update: Update) {
        if (_state.value is State.Downloading) return
        _state.value = State.Downloading(update, 0f)
        scope.launch {
            runCatching {
                val dir = File(context.cacheDir, "update").apply { deleteRecursively(); mkdirs() }
                val file = installer.download(update.apk, dir) { p -> _state.value = State.Downloading(update, p) }
                _state.value = State.Downloading(update, null)
                installer.install(file)
                file.delete()
            }.onFailure { e ->
                _state.value = State.Failed("Update failed: ${e.message ?: e.javaClass.simpleName}", update)
            }.onSuccess {
                _state.value = State.UpToDate(update.version)
            }
        }
    }

    private suspend fun fetch(): Update? = withContext(Dispatchers.IO) {
        val req = Request.Builder().url("https://api.github.com/repos/$REPO/releases/latest")
            .header("Accept", "application/vnd.github+json").build()
        val rel = http.newCall(req).execute().use { r ->
            check(r.isSuccessful) { "GitHub returned HTTP ${r.code}" }
            PortJson.decodeFromString(Release.serializer(), r.body.string())
        }
        val version = rel.tag_name.removePrefix("v")
        if (rel.draft || rel.prerelease || !isNewer(version, currentVersion)) return@withContext null
        val apks = rel.assets.filter { it.name.endsWith(".apk", ignoreCase = true) }
        val abi = if (android.os.Build.SUPPORTED_ABIS.firstOrNull() == "x86_64") "x86_64" else "arm64"
        val asset = apks.firstOrNull { abi in it.name.lowercase() }
            ?: apks.firstOrNull { "universal" in it.name.lowercase() }
            ?: apks.singleOrNull()
            ?: error("PortHub $version has no APK for this device")
        Update(
            version = version,
            notes = rel.body.orEmpty().trim(),
            page = rel.html_url,
            apk = ResolvedApk(asset.browser_download_url, asset.name, rel.tag_name),
            size = asset.size,
        )
    }

    companion object {
        const val REPO = "PepePondo/PortHub"
        private const val KEY_AUTO = "auto_check"
        private const val KEY_LAST = "last_check"
        private const val KEY_FOUND = "found_version"
        private const val KEY_DISMISSED = "dismissed_version"
        private const val CHECK_EVERY_MS = 6L * 3600 * 1000

        /** Compares dotted versions ("0.2.0" > "0.1.10"); any suffix after '-' is ignored. */
        fun isNewer(candidate: String, current: String): Boolean {
            fun parts(v: String) = v.substringBefore('-').split('.').map { it.toIntOrNull() ?: 0 }
            val a = parts(candidate)
            val b = parts(current)
            for (i in 0 until maxOf(a.size, b.size)) {
                val x = a.getOrElse(i) { 0 }
                val y = b.getOrElse(i) { 0 }
                if (x != y) return x > y
            }
            return false
        }
    }
}
