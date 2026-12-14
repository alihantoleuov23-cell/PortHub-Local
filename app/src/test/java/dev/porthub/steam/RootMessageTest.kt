package dev.porthub.steam

import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import java.util.concurrent.CancellationException

class RootMessageTest {
    @Test fun innermostMessageWins() {
        val e = java.io.IOException("outer", IllegalStateException("Steam is offline"))
        assertEquals("Steam is offline", e.rootMessage())
    }

    @Test fun timedOutSteamRequestSaysWhatFailed() {
        val e = java.io.IOException("Steam access token failed after retries", CancellationException())
        assertEquals("Steam access token failed after retries (Steam didn't answer in time)", e.rootMessage())
    }

    @Test fun bareTimeoutStillReadable() {
        assertEquals("Steam didn't answer in time. Try again in a moment.", CancellationException().rootMessage())
    }

    @Test fun timeoutVersusCancelledCoroutine() = runBlocking {
        assertTrue(CancellationException().isSteamTimeout())
        assertFalse(IllegalStateException().isSteamTimeout())
    }
}
