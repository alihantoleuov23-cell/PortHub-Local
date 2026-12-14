package dev.porthub.ports

import dev.porthub.steam.SteamDownloads
import org.junit.Assert.*
import org.junit.Test

class DownloadCompatibilityTest {
    private val builds = listOf("game-x86_64.apk", "game-arm64-v8a.apk", "game-universal.apk", "game-armv7.apk")

    @Test fun followsTheDeviceAbiOrder() {
        assertEquals(1, compatibleAsset(builds, listOf("arm64-v8a", "armeabi-v7a")))
        assertEquals(0, compatibleAsset(builds, listOf("x86_64", "x86")))
        assertEquals(3, compatibleAsset(builds, listOf("armeabi-v7a")))
        assertEquals(2, compatibleAsset(builds, listOf("x86")))
    }

    @Test fun rejectsExplicitMismatchButAllowsUntaggedApks() {
        assertNull(compatibleAsset(listOf("game-x86_64.apk"), listOf("x86")))
        assertNull(compatibleAsset(listOf("game-arm64.apk"), listOf("armeabi-v7a")))
        assertEquals(1, compatibleAsset(listOf("game-arm64.apk", "game.apk"), listOf("x86")))
        assertEquals(0, compatibleAsset(listOf("game-AARCH64.zip"), listOf("arm64-v8a")))
    }

    @Test fun countsPendingDepotsBeforeFirstChunk() {
        assertEquals(0f, SteamDownloads.transferFraction(emptyList(), 0))
        assertEquals(.25f, SteamDownloads.transferFraction(listOf(.5f), 2))
        assertEquals(.5f, SteamDownloads.transferFraction(listOf(1f, 0f), 2))
        assertEquals(.75f, SteamDownloads.transferFraction(listOf(1f, .5f), 0))
        assertTrue(SteamDownloads.transferFraction(listOf(1f), 0) < 1f)
    }
}
