package dev.porthub.steam

import org.junit.Assert.*
import org.junit.Test
import kotlinx.coroutines.async

class SteamDownloadsTest {
    @Test fun retriesOnlyMissingListsBeforeTransferAndStopsAfterTenAttempts() {
        val missing = "Depot 1145361, 1145363 not listed for app 1145360"
        assertEquals(listOf(2, 4, 6, 8, 10, 10, 10, 10, 10, null), (1..10).map {
            SteamDownloads.depotRetrySeconds(it, missing, false)
        })
        assertEquals(2, SteamDownloads.depotRetrySeconds(1, "Couldn't find any depots", false))
        assertNull(SteamDownloads.depotRetrySeconds(1, missing, true))
        assertNull(SteamDownloads.depotRetrySeconds(1, "No license", false))
        assertNull(SteamDownloads.depotRetrySeconds(1, null, false))
    }

    @Test fun coldLoginWaitsForBothConnectionAndLicenses() = kotlinx.coroutines.runBlocking {
        val stages = mutableListOf<String>()
        val snapshots = listOf(null, emptyList(), listOf(41)).iterator()
        val ready = waitForSteamDownload({ stages.add(it) }) { snapshots.next() }
        assertEquals(listOf(41), ready)
        assertEquals(2, stages.size)
    }

    @Test fun readyLoginDoesNotPause() = kotlinx.coroutines.runBlocking {
        val ready = waitForSteamDownload({ fail("Unexpected wait") }) { listOf(42) }
        assertEquals(listOf(42), ready)
    }

    @Test fun missingLicensesHaveABoundedWait() = kotlinx.coroutines.runBlocking {
        val error = runCatching { waitForSteamDownload<Int>({}, timeoutMs = 30) { emptyList() } }.exceptionOrNull()
        assertTrue(error is IllegalStateException)
    }

    @Test fun libraryWaitsForEachPendingDownloadAndResumesOnRelease() = kotlinx.coroutines.runBlocking {
        val priority = DepotPriority()
        val first = priority.start(this)
        val second = priority.start(this)
        val refresh = async(start = kotlinx.coroutines.CoroutineStart.UNDISPATCHED) { priority.yieldLibrary() }
        first.close()
        first.close()
        kotlinx.coroutines.yield()
        assertFalse(refresh.isCompleted)
        second.close()
        kotlinx.coroutines.withTimeout(1000) { refresh.await() }
    }
}
