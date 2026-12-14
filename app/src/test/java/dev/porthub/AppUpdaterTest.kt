package dev.porthub

import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class AppUpdaterTest {
    @Test fun comparesVersions() {
        assertTrue(AppUpdater.isNewer("0.2.0", "0.1.1"))
        assertTrue(AppUpdater.isNewer("0.1.10", "0.1.9"))
        assertTrue(AppUpdater.isNewer("1.0", "0.9.9"))
        assertFalse(AppUpdater.isNewer("0.1.1", "0.1.1"))
        assertFalse(AppUpdater.isNewer("0.1.0", "0.1.1"))
        assertFalse(AppUpdater.isNewer("0.1.1-beta", "0.1.1"))
    }
}
