package dev.porthub.ports

import android.content.Context
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import java.io.BufferedOutputStream
import java.io.File
import java.util.zip.CRC32
import java.util.zip.ZipEntry
import java.util.zip.ZipInputStream
import java.util.zip.ZipOutputStream

/**
 * Builds the app of a macOS game ([Recipe.macos]) on the device: PortHub's template APK (tools/macos-runner/template)
 * with PortHub's macOS runner library, the game's package name, title and icon, and a porthub.properties saying
 * where the game's files are. Nothing of the game goes into the app: it runs the files in shared storage.
 * Signed with the same key as Unity games' apps ([UnityBuilder.sign]).
 */
class MacBuilder(
    private val context: Context,
    private val unity: UnityBuilder,
    private val placer: DataPlacer,
    private val icons: GameIcon,
) {
    private val libDir get() = File(context.applicationInfo.nativeLibraryDir)

    fun rootDir(spec: MacosSpec) = File(placer.sharedRoot(), spec.root)
    fun homeDir(spec: MacosSpec) = File(placer.sharedRoot(), spec.home)
    /** Written once every file is in place; the executable alone shows up early in a move. */
    private fun placedMarker(spec: MacosSpec) = File(rootDir(spec), ".porthub-placed")
    fun isPlaced(spec: MacosSpec) = placedMarker(spec).isFile && File(rootDir(spec), spec.exe).isFile
    fun setPlaced(spec: MacosSpec, placed: Boolean) {
        if (placed) placedMarker(spec).apply { parentFile?.mkdirs() }.writeText("") else placedMarker(spec).delete()
    }

    suspend fun build(recipe: Recipe, progress: (Float?, String) -> Unit): File = withContext(Dispatchers.IO) {
        val spec = requireNotNull(recipe.macos)
        val runner = File(libDir, RUNNER)
        check(runner.exists()) { "This PortHub build doesn't include the macOS runner (arm64 devices only)" }
        val root = rootDir(spec)
        check(isPlaced(spec)) { "The game files aren't all in ${root.path} yet. Set up again to finish moving them." }
        val home = homeDir(spec).apply { mkdirs() }
        progress(null, "Getting the game's icon")
        val icon = recipe.steamAppIds.firstOrNull()?.let { icons.forSteamApp(it) }
        progress(null, "Building the game's app")
        val work = File(context.cacheDir, "macbuild").apply { mkdirs() }
        val unsigned = File(work, "${recipe.id}-unsigned.apk")
        val signed = File(work, "${recipe.id}.apk")
        try {
            val props = "root=${root.path}\nexe=${spec.exe}\nhome=${home.path}\nlog=${File(root.parentFile, "Logs/game.log").path}\n"
            assemble(unsigned, recipe, spec, icon, props, listOf(runner, File(libDir, "libc++_shared.so")))
            progress(null, "Signing the game's app")
            unity.sign(unsigned, signed)
            signed
        } catch (t: Throwable) {
            signed.delete()
            throw t
        } finally {
            unsigned.delete()
        }
    }

    private fun assemble(out: File, recipe: Recipe, spec: MacosSpec, icon: ByteArray?, properties: String, libs: List<File>) {
        val counter = UnityBuilder.CountingStream(BufferedOutputStream(out.outputStream(), 1 shl 16))
        ZipOutputStream(counter).use { zip ->
            fun put(name: String, bytes: ByteArray, store: Boolean) {
                val e = ZipEntry(name)
                if (store) unity.storedEntry(e, bytes.size.toLong(), CRC32().apply { update(bytes) }.value, counter.count, name)
                zip.putNextEntry(e); zip.write(bytes); zip.closeEntry()
            }
            context.assets.open(TEMPLATE).use { raw ->
                ZipInputStream(raw).use { tpl ->
                    while (true) {
                        val e = tpl.nextEntry ?: break
                        if (e.isDirectory || e.name.startsWith("META-INF/")) continue
                        val bytes = tpl.readBytes()
                        when {
                            e.name == "AndroidManifest.xml" -> put(e.name, ResStrings.setVersionCode(ResStrings.rewrite(bytes) { s ->
                                if (s == TEMPLATE_PACKAGE) spec.packageName else s
                            }, (System.currentTimeMillis() / 60_000).toInt()), store = false)
                            e.name == "resources.arsc" -> put(e.name, ResStrings.renameTablePackage(
                                ResStrings.rewrite(bytes) { s -> if (s == TEMPLATE_TITLE) recipe.game ?: recipe.name else s },
                                spec.packageName,
                            ), store = true)
                            // The template's only PNG is its launcher icon.
                            icon != null && e.name.startsWith("res/") && e.name.endsWith(".png") ->
                                put(e.name, icon, store = e.method == ZipEntry.STORED)
                            else -> put(e.name, bytes, store = e.method == ZipEntry.STORED)
                        }
                    }
                }
            }
            put("assets/porthub.properties", properties.toByteArray(Charsets.UTF_8), store = false)
            for (f in libs) put("lib/arm64-v8a/${f.name}", f.readBytes(), store = false)
        }
    }

    companion object {
        const val RUNNER = "libporthub_macos.so"
        const val TEMPLATE = "macos/macos-template.apk"
        /** The template APK's placeholder package name and title (tools/macos-runner/template). */
        const val TEMPLATE_PACKAGE = "dev.porthub.macos.template"
        const val TEMPLATE_TITLE = "PortHub macOS game title placeholder"
    }
}
