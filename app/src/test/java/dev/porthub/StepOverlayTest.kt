package dev.porthub

import org.junit.Assert.assertEquals
import org.junit.Test

class StepOverlayTest {
    @Test fun openingStepsAreLeftOutAndTheLaunchPhraseDropped() {
        val steps = StepOverlay.overlaySteps(
            listOf(
                "Open CelesteAndroid with Launch below.",
                "Tap 'Select game files'.",
                "Open PvZ Portable with Launch below; it opens its import screen.",
                "Open 2 Ship 2 Harkinian with Launch below and allow file access.",
            )
        )
        assertEquals(
            listOf(
                "Tap 'Select game files'.",
                "Open PvZ Portable; it opens its import screen.",
                "Open 2 Ship 2 Harkinian and allow file access.",
            ),
            steps,
        )
    }
}
