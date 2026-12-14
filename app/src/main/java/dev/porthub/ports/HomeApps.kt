package dev.porthub.ports

import android.content.Context
import java.io.BufferedOutputStream
import java.io.File
import java.util.zip.CRC32
import java.util.zip.ZipEntry
import java.util.zip.ZipInputStream
import java.util.zip.ZipOutputStream
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

/**
 * Makes a home-screen app for a game played inside a shared runner ([Recipe.launch]: Rotating Art Launcher,
 * PortHub's LÖVE build), which otherwise only shows up as the runner's own app. Some home screens (the Retroid's)
 * show apps but not shortcuts, so this is an app: PortHub's template (tools/home-app/template) renamed to the
 * game's package and title, with the game's icon, and a porthub.properties naming the runner and the extras
 * [dev.porthub.Actions.launchPort] passes it. Signed with the key game apps are signed with ([UnityBuilder.sign]).
 */
class HomeApps(
    private val context: Context,
    private val signer: UnityBuilder,
    private val icons: GameIcon,
) {
    /** The home app's package name for [recipe]. */
    fun packageName(recipe: Recipe): String =
        "dev.porthub.home." + recipe.id.lowercase().replace(Regex("[^a-z0-9]+"), "_").trim('_').let { if (it.first().isDigit()) "g$it" else it }

    /**
     * Builds and signs the home app that starts [recipe]'s runner at [launch] with string [extras] and boolean
     * [flags]; returns the APK.
     */
    suspend fun build(
        recipe: Recipe, title: String, runnerPackage: String, launch: LaunchSpec,
        extras: Map<String, String>, flags: Map<String, Boolean> = emptyMap(),
    ): File =
        withContext(Dispatchers.IO) {
            val work = File(context.cacheDir, "home-apps").apply { mkdirs() }
            val unsigned = File(work, "${recipe.id}-unsigned.apk")
            val signed = File(work, "${recipe.id}.apk")
            val icon = recipe.steamAppIds.firstOrNull()?.let { runCatching { icons.forSteamApp(it) }.getOrNull() }
            val properties = buildString {
                append("package=").append(escape(runnerPackage)).append('\n')
                append("activity=").append(escape(launch.activity)).append('\n')
                for ((k, v) in extras) append("extra.").append(k).append('=').append(escape(v)).append('\n')
                for ((k, v) in flags) append("flag.").append(k).append('=').append(v).append('\n')
            }
            assemble(unsigned, packageName(recipe), title, icon, properties)
            signer.sign(unsigned, signed)
            unsigned.delete()
            signed
        }

    private fun assemble(out: File, pkg: String, title: String, icon: ByteArray?, properties: String) {
        val counter = UnityBuilder.CountingStream(BufferedOutputStream(out.outputStream(), 1 shl 16))
        ZipOutputStream(counter).use { zip ->
            fun put(name: String, bytes: ByteArray, store: Boolean) {
                val e = ZipEntry(name)
                if (store) signer.storedEntry(e, bytes.size.toLong(), CRC32().apply { update(bytes) }.value, counter.count, name)
                zip.putNextEntry(e); zip.write(bytes); zip.closeEntry()
            }
            context.assets.open("home/home-template.apk").use { raw ->
                ZipInputStream(raw).use { tpl ->
                    while (true) {
                        val e = tpl.nextEntry ?: break
                        if (e.isDirectory || e.name.startsWith("META-INF/")) continue
                        val bytes = tpl.readBytes()
                        when {
                            e.name == "AndroidManifest.xml" -> put(e.name, ResStrings.setVersionCode(
                                ResStrings.rewrite(bytes) { s -> if (s == TEMPLATE_PACKAGE) pkg else s },
                                (System.currentTimeMillis() / 60_000).toInt(),
                            ), store = false)
                            // Android 11+ needs the resource table stored and aligned.
                            e.name == "resources.arsc" -> put(e.name, ResStrings.renameTablePackage(
                                ResStrings.rewrite(bytes) { s -> if (s == TEMPLATE_TITLE) title else s }, pkg,
                            ), store = true)
                            // The template's only PNG is its launcher icon.
                            icon != null && e.name.startsWith("res/") && e.name.endsWith(".png") ->
                                put(e.name, icon, store = e.method == ZipEntry.STORED)
                            else -> put(e.name, bytes, store = e.method == ZipEntry.STORED)
                        }
                    }
                }
            }
            put("assets/porthub.properties", properties.toByteArray(Charsets.ISO_8859_1), store = false)
        }
    }

    /** java.util.Properties escaping, with non-Latin-1 characters as \uXXXX. */
    private fun escape(v: String): String = buildString {
        for (c in v) when {
            c == '\\' -> append("\\\\")
            c == '\n' -> append("\\n")
            c == '=' || c == ':' || c == '#' || c == '!' -> append('\\').append(c)
            c.code > 0xff || c.code < 0x20 -> append("\\u%04x".format(c.code))
            else -> append(c)
        }
    }

    companion object {
        /** The template's placeholder package name and title (tools/home-app/template). */
        const val TEMPLATE_PACKAGE = "dev.porthub.home.template"
        const val TEMPLATE_TITLE = "PortHub home app title placeholder"
    }
}
