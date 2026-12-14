package dev.porthub.ports

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import java.io.File
import java.util.zip.ZipFile

class DataPlacerTest {

    @get:Rule val tmp = TemporaryFolder()

    private fun file(root: File, rel: String, text: String = rel) =
        File(root, rel).apply { parentFile.mkdirs(); writeText(text) }

    @Test fun rootMarkerUsesTheShallowestFolderThatHoldsIt() {
        val dl = tmp.newFolder("download")
        file(dl, "DOSBox/dosbox.exe")
        file(dl, "XCOM/GEODATA/WORLD.DAT")
        file(dl, "XCOM/MAPS/AVENGER.MAP")
        file(dl, "XCOM/extra/GEODATA/decoy.dat") // deeper match must lose
        val plan = DataPlacer.planFiles(dl, DataSpec(mode = "shared", target = "openxcom/UFO", rootMarker = "geodata"))
        assertEquals(
            listOf("GEODATA/WORLD.DAT", "MAPS/AVENGER.MAP", "extra/GEODATA/decoy.dat"),
            plan.files.map { it.second }.sorted(),
        )
        assertTrue(plan.missing.isEmpty())
    }

    @Test fun aMissingRootMarkerIsReportedAndNothingIsCopied() {
        val dl = tmp.newFolder("download")
        file(dl, "game.exe")
        val plan = DataPlacer.planFiles(dl, DataSpec(mode = "shared", target = "x", rootMarker = "GEODATA"))
        assertTrue(plan.files.isEmpty())
        assertEquals(listOf("GEODATA"), plan.missing)
    }

    @Test fun withoutAMarkerPathsStayRelativeToTheDownload() {
        val dl = tmp.newFolder("download")
        file(dl, "base/pak000.pk4")
        file(dl, "q4base/pak001.pk4")
        val plan = DataPlacer.planFiles(dl, DataSpec(mode = "shared", target = "diii4a", include = listOf("base/**")))
        assertEquals(listOf("base/pak000.pk4"), plan.files.map { it.second })
    }

    @Test fun writeZipKeepsRelativePathsAndLeavesNoPartFile() {
        val dl = tmp.newFolder("download")
        file(dl, "REPO_Data/globalgamemanagers", "ggm")
        file(dl, "REPO_Data/StreamingAssets/a.bundle", "bundle")
        file(dl, "REPO.exe")
        val plan = DataPlacer.planFiles(dl, DataSpec(mode = "stage", target = "PortHub/REPO", include = listOf("REPO_Data/**")))
        val out = File(tmp.newFolder("out"), "REPO_Data.zip")
        var last = 0L
        DataPlacer.writeZip(plan, out) { last = it }
        assertEquals(plan.totalBytes, last)
        assertFalse(File(out.parentFile, "REPO_Data.zip.part").exists())
        ZipFile(out).use { zip ->
            val names = zip.entries().asSequence().map { it.name }.sorted().toList()
            assertEquals(listOf("REPO_Data/StreamingAssets/a.bundle", "REPO_Data/globalgamemanagers"), names)
            assertEquals("ggm", zip.getInputStream(zip.getEntry("REPO_Data/globalgamemanagers")).readBytes().decodeToString())
        }
    }
}
