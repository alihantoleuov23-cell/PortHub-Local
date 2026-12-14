package dev.porthub.ports

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Assume.assumeTrue
import org.junit.Test
import java.io.File
import java.util.zip.ZipFile

class ResStringsTest {
    private fun strings(file: ByteArray): List<String> {
        val seen = ArrayList<String>()
        ResStrings.rewrite(file) { seen.add(it); it }
        return seen
    }

    /** The template APK the build makes (tools/unity-runner/template); skipped when it hasn't been built. */
    private fun template(): ZipFile? =
        File("../tools/unity-runner/template/build/outputs/apk/release").listFiles { f -> f.name.endsWith(".apk") }
            ?.firstOrNull()?.let(::ZipFile)

    @Test fun renamesTemplatePackageAndTitle() {
        val zip = template()
        assumeTrue("template APK not built", zip != null)
        zip!!.use { z ->
            val manifest = z.getInputStream(z.getEntry("AndroidManifest.xml")).readBytes()
            val arsc = z.getInputStream(z.getEntry("resources.arsc")).readBytes()
            assertTrue(UnityBuilder.TEMPLATE_PACKAGE in strings(manifest))
            assertTrue(UnityBuilder.TEMPLATE_TITLE in strings(arsc))

            val m2 = ResStrings.rewrite(manifest) { if (it == UnityBuilder.TEMPLATE_PACKAGE) "dev.porthub.unity.etg" else it }
            val before = strings(manifest)
            val after = strings(m2)
            assertEquals(before.size, after.size)
            assertEquals("dev.porthub.unity.etg", after[before.indexOf(UnityBuilder.TEMPLATE_PACKAGE)])
            assertEquals(m2.size, java.nio.ByteBuffer.wrap(m2).order(java.nio.ByteOrder.LITTLE_ENDIAN).getInt(4))

            val a2 = ResStrings.renameTablePackage(
                ResStrings.rewrite(arsc) { if (it == UnityBuilder.TEMPLATE_TITLE) "Enter the Gungeon" else it }, "dev.porthub.unity.etg")
            assertTrue("Enter the Gungeon" in strings(a2))
            assertEquals(a2.size, java.nio.ByteBuffer.wrap(a2).order(java.nio.ByteOrder.LITTLE_ENDIAN).getInt(4))

            // For a manual check with aapt2: build/tmp/renamed-template.apk.
            val out = File("build/tmp/renamed-template.apk").apply { parentFile.mkdirs() }
            java.util.zip.ZipOutputStream(out.outputStream()).use { o ->
                for (e in z.entries()) {
                    if (e.isDirectory || e.name.startsWith("META-INF/")) continue
                    val bytes = when (e.name) {
                        "AndroidManifest.xml" -> ResStrings.setVersionCode(m2, 29_000_000)
                        "resources.arsc" -> a2
                        else -> z.getInputStream(e).readBytes()
                    }
                    o.putNextEntry(java.util.zip.ZipEntry(e.name)); o.write(bytes); o.closeEntry()
                }
            }
        }
    }

    @Test fun setsVersionCode() {
        val zip = template()
        assumeTrue("template APK not built", zip != null)
        zip!!.use { z ->
            val manifest = z.getInputStream(z.getEntry("AndroidManifest.xml")).readBytes()
            val bumped = ResStrings.setVersionCode(manifest, 29_000_000)
            assertEquals(manifest.size, bumped.size)
            // Exactly four bytes change: the versionCode value, 1 -> 29,000,000.
            val diff = manifest.indices.filter { manifest[it] != bumped[it] }
            assertTrue("changed bytes: $diff", diff.isNotEmpty() && diff.last() - diff.first() < 4)
            val at = diff.first() - diff.first() % 4
            assertEquals(29_000_000, java.nio.ByteBuffer.wrap(bumped).order(java.nio.ByteOrder.LITTLE_ENDIAN).getInt(at))
            assertEquals(1, java.nio.ByteBuffer.wrap(manifest).order(java.nio.ByteOrder.LITTLE_ENDIAN).getInt(at))
        }
    }

    @Test fun unchangedFileIsReturnedAsIs() {
        val zip = template()
        assumeTrue("template APK not built", zip != null)
        zip!!.use { z ->
            val manifest = z.getInputStream(z.getEntry("AndroidManifest.xml")).readBytes()
            assertTrue(ResStrings.rewrite(manifest) { it } === manifest)
        }
    }
}
