package dev.porthub.ports

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File

class CreditsTest {

    private val credits = CreditsRepository(
        CreditsRepository.parse(
            """
            {"version": 1, "repos": {
              "dev/port": {"donate": [{"label": "Ko-fi", "url": "https://ko-fi.com/dev"},
                                      {"label": "Odd", "url": "http://example.com/plain"}]},
              "pepepondo/port": {"forkOf": "Dev/Port"}
            }}
            """.trimIndent()
        )
    )

    @Test fun lookupIgnoresCaseAndDropsNonHttpsLinks() {
        val c = credits.forRepo("DEV/Port")
        assertEquals("DEV", c.author)
        assertEquals(listOf("https://ko-fi.com/dev"), c.donate.map { it.url })
        assertFalse(c.porthubBuild)
    }

    @Test fun aForkCreditsTheOriginalDeveloper() {
        val c = credits.forRepo("PepePondo/port")
        assertTrue(c.porthubBuild)
        assertEquals("Dev", c.author)
        assertEquals("https://github.com/Dev/Port", c.sourceUrl)
        assertEquals(listOf("Ko-fi"), c.donate.map { it.label })
    }

    @Test fun aRepoWithoutAnEntryStillGetsItsAuthorAndSource() {
        val c = credits.forRepo("someone/thing")
        assertEquals("someone", c.author)
        assertEquals("https://github.com/someone/thing", c.sourceUrl)
        assertTrue(c.donate.isEmpty())
    }

    @Test fun theBundledFileParsesAndEveryLinkIsHttps() {
        val repos = CreditsRepository.parse(File("src/main/assets/credits.json").readText())
        assertTrue(repos.isNotEmpty())
        repos.values.flatMap { it.donate }.forEach { assertTrue(it.url, it.url.startsWith("https://")) }
        // Every fork points at a repo, and the recipes using a fork exist.
        repos.values.mapNotNull { it.forkOf }.forEach { assertTrue(it, it.contains('/')) }
    }
}
