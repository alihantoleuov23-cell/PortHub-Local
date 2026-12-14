package dev.porthub.gog

import android.content.Context
import android.net.Uri
import android.util.Log
import dev.porthub.security.KeystoreCipher
import dev.porthub.security.SecretCodec
import dev.porthub.security.clearWebSignIns
import dev.porthub.security.getSecret
import dev.porthub.security.putSecret
import dev.porthub.security.sealLegacy
import dev.porthub.store.LibraryGame
import dev.porthub.store.SpeedMeter
import dev.porthub.store.Store
import dev.porthub.store.StoreDownloader
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.async
import kotlinx.coroutines.awaitAll
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.delay
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.Semaphore
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.sync.withPermit
import kotlinx.coroutines.withContext
import kotlinx.serialization.builtins.ListSerializer
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.contentOrNull
import kotlinx.serialization.json.intOrNull
import kotlinx.serialization.json.jsonArray
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import kotlinx.serialization.json.longOrNull
import okhttp3.OkHttpClient
import okhttp3.Request
import java.io.File
import java.io.IOException
import java.io.RandomAccessFile
import java.security.MessageDigest
import java.util.concurrent.atomic.AtomicLong
import java.util.zip.Inflater

/**
 * GOG: Galaxy-client OAuth, owned-games list, and a content-system v2 downloader
 * (modelled on Heroic's gogdl). Only the access/refresh tokens are stored.
 */
class GogClient(context: Context, private val http: OkHttpClient, private val scope: CoroutineScope) : StoreDownloader {

    private val prefs = context.getSharedPreferences("gog", Context.MODE_PRIVATE)
    private val secrets = SecretCodec(KeystoreCipher()).also { prefs.sealLegacy(it, KEY_ACCESS, KEY_REFRESH) }
    private val cacheFile = File(context.filesDir, "gog_library.json")
    private val tokenLock = Mutex()

    private val _signedIn = MutableStateFlow(prefs.getString(KEY_REFRESH, null) != null)
    val signedIn: StateFlow<Boolean> = _signedIn

    private val _library = MutableStateFlow<List<LibraryGame>>(emptyList())
    val library: StateFlow<List<LibraryGame>> = _library

    private val _loading = MutableStateFlow(false)
    val loading: StateFlow<Boolean> = _loading

    init {
        if (_signedIn.value && cacheFile.exists()) runCatching {
            _library.value = LibJson.decodeFromString(ListSerializer(LibraryGame.serializer()), cacheFile.readText())
        }
    }

    // --------------------------------------------------------------------- auth

    /** True when a WebView navigation is GOG's post-login redirect. */
    fun isLoginRedirect(url: String) = url.startsWith(REDIRECT_PREFIX)

    /** Exchanges the `code` from the login redirect for tokens. */
    suspend fun completeLogin(redirectUrl: String) = withContext(Dispatchers.IO) {
        val code = Uri.parse(redirectUrl).getQueryParameter("code") ?: error("GOG didn't return a login code")
        val url = "$AUTH/token?client_id=$CLIENT_ID&client_secret=$CLIENT_SECRET&grant_type=authorization_code" +
            "&redirect_uri=${Uri.encode(REDIRECT)}&code=${Uri.encode(code)}"
        saveTokens(getJson(url, auth = false).jsonObject)
        _signedIn.value = true
        refreshLibrary()
    }

    /**
     * Forgets the tokens and the sign-in page's cookies. GOG has no public way to revoke a token, so a
     * copy taken earlier keeps working until GOG expires it.
     */
    fun logout() {
        prefs.edit().clear().apply()
        cacheFile.delete()
        _library.value = emptyList()
        _signedIn.value = false
        clearWebSignIns()
    }

    private suspend fun accessToken(): String = tokenLock.withLock {
        val token = prefs.getSecret(secrets, KEY_ACCESS)
        if (token != null && System.currentTimeMillis() < prefs.getLong(KEY_EXPIRES, 0)) return token
        val refresh = prefs.getSecret(secrets, KEY_REFRESH) ?: error("Not signed in to GOG. Please sign in again.")
        val url = "$AUTH/token?client_id=$CLIENT_ID&client_secret=$CLIENT_SECRET" +
            "&grant_type=refresh_token&refresh_token=${Uri.encode(refresh)}"
        val j = Json.parseToJsonElement(get(url, auth = false).decodeToString()).jsonObject
        saveTokens(j)
        j.str("access_token")!!
    }

    private fun saveTokens(j: JsonObject) {
        val access = j.str("access_token") ?: error("GOG sign-in failed: ${j.str("error_description") ?: j}")
        val expiresIn = j["expires_in"]?.jsonPrimitive?.longOrNull ?: 3600
        prefs.edit()
            .putSecret(secrets, KEY_ACCESS, access)
            .apply { j.str("refresh_token")?.let { putSecret(secrets, KEY_REFRESH, it) } }
            .putLong(KEY_EXPIRES, System.currentTimeMillis() + (expiresIn - 120) * 1000)
            .apply()
    }

    // ------------------------------------------------------------------ library

    suspend fun refreshLibrary() = withContext(Dispatchers.IO) {
        if (_loading.value || !_signedIn.value) return@withContext
        _loading.value = true
        try {
            val owned = getJson("https://embed.gog.com/user/data/games").jsonObject["owned"]?.jsonArray
                ?.mapNotNull { it.jsonPrimitive.longOrNull }.orEmpty()
            val gate = Semaphore(8)
            val games = coroutineScope {
                owned.map { id ->
                    async { gate.withPermit { runCatching { product(id) }.getOrNull() } }
                }.awaitAll().filterNotNull()
            }.sortedBy { it.name.lowercase() }
            _library.value = games
            cacheFile.writeText(LibJson.encodeToString(ListSerializer(LibraryGame.serializer()), games))
            Log.i(TAG, "library: ${owned.size} owned, ${games.size} games")
        } catch (t: Throwable) {
            Log.e(TAG, "library refresh failed", t)
        } finally {
            _loading.value = false
        }
    }

    /** Public product info; null for DLC, packs and anything that isn't a game. */
    private suspend fun product(id: Long): LibraryGame? {
        val j = getJson("https://api.gog.com/products/$id", auth = false).jsonObject
        val type = j.str("game_type") ?: "game"
        if (type != "game") return null
        val title = j.str("title") ?: return null
        val images = j["images"] as? JsonObject
        val image = (images?.str("logo2x") ?: images?.str("background"))?.let { if (it.startsWith("//")) "https:$it" else it }
        return LibraryGame(Store.GOG, id.toString(), title, image)
    }

    // ----------------------------------------------------------------- download

    override suspend fun download(game: LibraryGame, dir: File, onProgress: (Float, String) -> Unit) =
        withContext(Dispatchers.IO) {
            dir.mkdirs()
            onProgress(0f, "Finding the Windows build…")
            val builds = getJson("$CONTENT/products/${game.id}/os/windows/builds?&generation=2").jsonObject
            val items = builds["items"]?.jsonArray?.map { it.jsonObject }.orEmpty()
            check(items.isNotEmpty()) { "GOG has no Windows build of ${game.name} for the Galaxy downloader" }
            val build = items.firstOrNull { it["branch"] == null || it["branch"] is kotlinx.serialization.json.JsonNull } ?: items[0]
            check(build["generation"]?.jsonPrimitive?.intOrNull != 1) {
                "${game.name} only has an old-style (generation 1) GOG build, which PortHub can't download yet"
            }

            val manifest = getZlibJson(build.str("link")!!).jsonObject
            check(manifest["version"]?.jsonPrimitive?.intOrNull != 1) { "Old-style GOG manifest isn't supported yet" }
            val baseProduct = manifest.str("baseProductId") ?: game.id
            val depots = manifest["depots"]!!.jsonArray.map { it.jsonObject }.filter { d ->
                d.str("productId") == baseProduct && languageOk(d) && bitnessOk(d)
            }
            check(depots.isNotEmpty()) { "No English Windows depot found for ${game.name}" }

            val endpoints = secureLinks(baseProduct)
            val files = ArrayList<GogFile>()
            for (depot in depots) {
                onProgress(0f, "Reading file list…")
                val dm = getZlibJson("$CDN/content-system/v2/meta/${galaxyPath(depot.str("manifest")!!)}")
                    .jsonObject["depot"]!!.jsonObject
                val sfc = dm["smallFilesContainer"]?.jsonObject?.let { parseChunks(it["chunks"]) }
                val sfcFile = sfc?.let { GogFile(".sfc/${depot.str("manifest")}", it, null) }
                if (sfcFile != null) files += sfcFile
                for (item in dm["items"]!!.jsonArray.map { it.jsonObject }) {
                    val path = item.str("path")!!.replace('\\', '/').trimStart('/')
                    when (item.str("type")) {
                        "DepotFile" -> {
                            val flags = item["flags"]?.jsonArray?.map { it.jsonPrimitive.content }.orEmpty()
                            if ("support" in flags) continue // installer support files, not game data
                            val ref = item["sfcRef"]?.jsonObject
                            val chunks = parseChunks(item["chunks"])
                            files += if (ref != null && chunks.isEmpty() && sfcFile != null) {
                                GogFile(path, emptyList(), SfcRef(sfcFile, ref.long("offset"), ref.long("size")))
                            } else GogFile(path, chunks, null)
                        }
                        "DepotDirectory" -> File(dir, path).mkdirs()
                        else -> Unit // DepotLink: symlinks aren't needed by ports
                    }
                }
            }

            val total = files.sumOf { f -> f.chunks.sumOf { it.compressedSize } }.coerceAtLeast(1)
            val done = AtomicLong(0)
            val meter = SpeedMeter()
            fun report(force: Boolean = false) {
                if (meter.shouldEmit(force)) onProgress(done.get().toFloat() / total, meter.line(done.get()))
            }

            // Containers first: the small files are cut out of them afterwards.
            val (containers, rest) = files.partition { it.sfc == null && it.path.startsWith(".sfc/") }
            val gate = Semaphore(PARALLEL)
            coroutineScope {
                containers.map { f -> async { gate.withPermit { fetchFile(dir, f, endpoints, done, ::report) } } }.awaitAll()
                rest.map { f -> async { gate.withPermit { fetchFile(dir, f, endpoints, done, ::report) } } }.awaitAll()
            }
            File(dir, ".sfc").deleteRecursively()
            report(force = true)
            onProgress(1f, "Download complete")
        }

    private suspend fun fetchFile(
        dir: File, f: GogFile, endpoints: List<JsonObject>, done: AtomicLong, report: (Boolean) -> Unit,
    ) {
        val out = File(dir, f.path)
        out.parentFile?.mkdirs()
        f.sfc?.let { ref ->
            val src = File(dir, ref.container.path)
            RandomAccessFile(src, "r").use { raf ->
                val buf = ByteArray(ref.size.toInt())
                raf.seek(ref.offset); raf.readFully(buf)
                out.writeBytes(buf)
            }
            return
        }
        val size = f.chunks.sumOf { it.size }
        if (out.exists() && out.length() == size && chunksMatch(out, f.chunks)) {
            done.addAndGet(f.chunks.sumOf { it.compressedSize }); report(false)
            return
        }
        val part = File(out.path + ".part")
        part.outputStream().buffered(1 shl 20).use { os ->
            for (c in f.chunks) {
                currentCoroutineContext().ensureActive()
                val raw = fetchChunk(c, endpoints)
                os.write(inflate(raw, c.size.toInt()))
                done.addAndGet(c.compressedSize); report(false)
            }
        }
        out.delete()
        if (!part.renameTo(out)) throw IOException("Couldn't write ${f.path}")
    }

    private suspend fun fetchChunk(c: GogChunk, endpoints: List<JsonObject>): ByteArray {
        var lastError: Throwable? = null
        repeat(5) { attempt ->
            val ep = endpoints[attempt % endpoints.size]
            try {
                val bytes = http.newCall(Request.Builder().url(chunkUrl(ep, c.compressedMd5)).build()).execute().use { r ->
                    if (!r.isSuccessful) throw IOException("HTTP ${r.code}")
                    r.body.bytes()
                }
                if (md5(bytes) != c.compressedMd5) throw IOException("checksum mismatch")
                return bytes
            } catch (t: Throwable) {
                lastError = t
                delay(1000L * (attempt + 1))
            }
        }
        throw IOException("Chunk ${c.compressedMd5} failed: ${lastError?.message}")
    }

    /** True when every chunk of an existing file has the expected uncompressed MD5. */
    private fun chunksMatch(file: File, chunks: List<GogChunk>): Boolean = runCatching {
        file.inputStream().buffered(1 shl 20).use { input ->
            chunks.all { c ->
                val buf = ByteArray(c.size.toInt())
                var read = 0
                while (read < buf.size) {
                    val n = input.read(buf, read, buf.size - read)
                    if (n < 0) return@all false
                    read += n
                }
                md5(buf) == c.md5
            }
        }
    }.getOrDefault(false)

    private suspend fun secureLinks(productId: String): List<JsonObject> {
        val urls = getJson("$CONTENT/products/$productId/secure_link?_version=2&generation=2&path=/")
            .jsonObject["urls"]?.jsonArray?.map { it.jsonObject }.orEmpty()
        check(urls.isNotEmpty()) { "GOG didn't return any download servers" }
        return urls
    }

    /** url_format with {name} placeholders filled from parameters; the chunk path is appended to "path". */
    private fun chunkUrl(endpoint: JsonObject, compressedMd5: String): String {
        val params = endpoint["parameters"]!!.jsonObject.mapValues { (_, v) -> (v as? JsonPrimitive)?.content ?: v.toString() }
            .toMutableMap()
        params["path"] = (params["path"] ?: "") + "/" + galaxyPath(compressedMd5)
        var url = endpoint.str("url_format")!!
        for ((k, v) in params) url = url.replace("{$k}", v)
        return url
    }

    // ------------------------------------------------------------------ helpers

    private fun languageOk(d: JsonObject): Boolean {
        val langs = d["languages"]?.jsonArray?.map { it.jsonPrimitive.content.lowercase() }.orEmpty()
        return langs.isEmpty() || langs.any { it == "*" || it == "en" || it.startsWith("en-") || it == "english" }
    }

    private fun bitnessOk(d: JsonObject): Boolean {
        val bits = d["osBitness"]?.jsonArray?.map { it.jsonPrimitive.content }.orEmpty()
        return bits.isEmpty() || "64" in bits
    }

    private fun parseChunks(e: JsonElement?): List<GogChunk> = (e as? JsonArray)?.map { c ->
        val o = c.jsonObject
        GogChunk(o.str("md5")!!, o.long("size"), o.str("compressedMd5")!!, o.long("compressedSize"))
    }.orEmpty()

    private suspend fun getJson(url: String, auth: Boolean = true): JsonElement =
        Json.parseToJsonElement(get(url, auth).decodeToString())

    /** GOG manifests are zlib-wrapped JSON, but fall back to plain JSON. */
    private suspend fun getZlibJson(url: String): JsonElement {
        val bytes = get(url, auth = false)
        val text = runCatching { inflate(bytes, bytes.size * 8).decodeToString() }.getOrNull()
            ?.takeIf { it.trimStart().startsWith("{") } ?: bytes.decodeToString()
        return Json.parseToJsonElement(text)
    }

    private suspend fun get(url: String, auth: Boolean): ByteArray {
        val b = Request.Builder().url(url).header("User-Agent", USER_AGENT)
        if (auth) b.header("Authorization", "Bearer ${accessToken()}")
        return http.newCall(b.build()).execute().use { r ->
            if (!r.isSuccessful) throw IOException("GOG returned HTTP ${r.code} for ${url.substringBefore('?')}")
            r.body.bytes()
        }
    }

    private fun JsonObject.str(k: String) = (this[k] as? JsonPrimitive)?.contentOrNull
    private fun JsonObject.long(k: String) = this[k]?.jsonPrimitive?.longOrNull ?: 0L

    private data class GogChunk(val md5: String, val size: Long, val compressedMd5: String, val compressedSize: Long)
    private data class SfcRef(val container: GogFile, val offset: Long, val size: Long)
    private data class GogFile(val path: String, val chunks: List<GogChunk>, val sfc: SfcRef?)

    companion object {
        private const val TAG = "GogClient"
        const val CLIENT_ID = "46899977096215655"
        private const val CLIENT_SECRET = "9d85c43b1482497dbbce61f6e4aa173a433796eeae2ca8c5f6129f2dc4de46d9"
        private const val REDIRECT = "https://embed.gog.com/on_login_success?origin=client"
        private const val REDIRECT_PREFIX = "https://embed.gog.com/on_login_success"
        private const val AUTH = "https://auth.gog.com"
        private const val CONTENT = "https://content-system.gog.com"
        private const val CDN = "https://gog-cdn-fastly.gog.com"
        private const val USER_AGENT = "PortHub/0.1 (Android)"
        private const val PARALLEL = 8
        private const val KEY_ACCESS = "access_token"
        private const val KEY_REFRESH = "refresh_token"
        private const val KEY_EXPIRES = "expires_at"
        private val LibJson = Json { ignoreUnknownKeys = true }

        val LOGIN_URL = "$AUTH/auth?client_id=$CLIENT_ID&redirect_uri=${Uri.encode(REDIRECT)}" +
            "&response_type=code&layout=galaxy"

        fun galaxyPath(hash: String) = if ('/' in hash) hash else "${hash.substring(0, 2)}/${hash.substring(2, 4)}/$hash"

        fun md5(b: ByteArray): String = MessageDigest.getInstance("MD5").digest(b).joinToString("") { "%02x".format(it) }

        fun inflate(data: ByteArray, sizeHint: Int): ByteArray {
            val inf = Inflater()
            inf.setInput(data)
            val out = java.io.ByteArrayOutputStream(sizeHint.coerceAtLeast(64))
            val buf = ByteArray(64 * 1024)
            while (!inf.finished()) {
                val n = inf.inflate(buf)
                if (n == 0 && (inf.needsInput() || inf.needsDictionary())) throw IOException("Truncated zlib data")
                out.write(buf, 0, n)
            }
            inf.end()
            return out.toByteArray()
        }
    }
}
