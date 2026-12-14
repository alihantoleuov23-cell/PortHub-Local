package dev.porthub.ports

import kotlinx.serialization.decodeFromString
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test
import java.io.File

class SetupLevelTest {
    private fun recipe(mode: String, unavailable: String? = null) =
        Recipe(id = "r", name = "r", apk = ApkSource(repo = "x/r"), data = DataSpec(mode = mode), unavailable = unavailable)

    @Test fun storeRecipesFollowTheirDataMode() {
        assertEquals(SetupLevel.ONE_CLICK, SetupLevel.of(recipe("shared")))
        assertEquals(SetupLevel.SEMI_AUTO, SetupLevel.of(recipe("stage")))
        assertEquals(SetupLevel.SEMI_AUTO, SetupLevel.of(recipe("saf")))
        assertNull(SetupLevel.of(recipe("shared", unavailable = "no APK")))
    }

    @Test fun consolePortsFollowWhatTheirReadmeAsksFor() {
        val r = recipe("source")
        assertEquals(SetupLevel.SEMI_AUTO, SetupLevel.of(r, PortInput("file")))
        assertEquals(SetupLevel.SEMI_AUTO, SetupLevel.of(r, PortInput("folder")))
        assertEquals(SetupLevel.MANUAL, SetupLevel.of(r, PortInput("manual")))
        assertEquals(SetupLevel.MANUAL, SetupLevel.of(r, PortInput("pc")))
        assertEquals(SetupLevel.ONE_CLICK, SetupLevel.of(r, PortInput("none")))
        assertNull(SetupLevel.of(r, PortInput("gone")))
        // Streamlining a manual port (PortHub extracts its disc into the folder it reads) moves its label up.
        assertEquals(SetupLevel.ONE_CLICK, SetupLevel.of(r, PortInput("manual", iso = true, extractTo = "MostWanted")))
    }

    @Test fun aSharedFolderPortWithStepsLeftInItIsSemiAuto() {
        val withSteps = recipe("shared").copy(portSteps = listOf("Accept the notice."))
        assertEquals(SetupLevel.SEMI_AUTO, SetupLevel.of(withSteps))
    }

    @Test fun celesteIsOneClickThroughCelesteAndroidWithTheGameInside() {
        // PortHub builds CelesteAndroid with the game embedded; it imports the game by itself on first start.
        val recipes = RecipeRepository.parse(File("src/main/assets/recipes.json").readText())
        val celeste = recipes.filter { 504230 in it.steamAppIds }
        val android = celeste.single { it.id == "celeste-android" }
        assertEquals(SetupLevel.ONE_CLICK, SetupLevel.of(android))
        assertEquals(SetupLevel.SEMI_AUTO, SetupLevel.of(celeste.single { it.id == "rotating-art-celeste" }))
        assertEquals(android, Offers.primaryAndAlternatives(celeste).first.first())
    }

    @Test fun aGameCardShowsItsBestInstaller() {
        assertEquals(SetupLevel.ONE_CLICK, SetupLevel.best(listOf(SetupLevel.MANUAL, null, SetupLevel.ONE_CLICK)))
        assertNull(SetupLevel.best(listOf(null)))
    }

    @Test fun pvzAndTheXboxFolderPortsAreOneClick() {
        val recipes = RecipeRepository.parse(File("src/main/assets/recipes.json").readText())
        assertEquals(SetupLevel.ONE_CLICK, SetupLevel.of(recipes.first { it.id == "pvz-portable" }))
        val inputs: Map<String, PortInput> = PortJson.decodeFromString(File("src/main/assets/console_inputs.json").readText())
        assertEquals(SetupLevel.ONE_CLICK, SetupLevel.of(recipe("source"), inputs.getValue("chizuui/carbon-android")))
    }
}
