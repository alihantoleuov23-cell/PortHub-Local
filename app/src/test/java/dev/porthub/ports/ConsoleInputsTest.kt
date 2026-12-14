package dev.porthub.ports

import kotlinx.serialization.decodeFromString
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File

class ConsoleInputsTest {
    private val inputs: Map<String, PortInput> =
        PortJson.decodeFromString(File("src/main/assets/console_inputs.json").readText())

    @Test fun portsThatReadAFixedFolderGetTheirDiscExtractedThere() {
        val extracting = inputs.filterValues { it.extractTo != null }
        assertTrue("expected the Xbox fixed-folder ports", extracting.size >= 14)
        for ((repo, input) in extracting) {
            assertTrue("$repo: extractTo needs iso", input.iso)
            // Setup only installs these ports after extracting, so nothing must be left to pick in them.
            assertTrue("$repo: should be a no-pick port", input.noPick)
            val dir = input.extractTo!!
            assertTrue("$repo: '$dir' must be relative to internal storage", !dir.startsWith("/") && ".." !in dir && dir.isNotBlank())
        }
    }

    @Test fun mostWantedExtractsWhereItsReadmeSays() {
        assertTrue(inputs.getValue("ranggacasper/mostwanted-android").extractTo == "MostWanted")
    }
}
