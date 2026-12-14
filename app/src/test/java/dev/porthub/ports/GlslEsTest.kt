package dev.porthub.ports

import org.junit.Assert.assertEquals
import org.junit.Assume.assumeTrue
import org.junit.Test
import java.io.File

class GlslEsTest {
    @Test fun dropsFloatSuffixes() {
        assertEquals("vec2(hsv.r+.01, 1.225-hsv.b) * 2.0", GlslEs.fix("vec2(hsv.r+.01f, 1.225f-hsv.b) * 2f"))
    }

    @Test fun wholeNumbersBecomeFloatsOutsideIntCode() {
        assertEquals("float a = 1.0 - x * 0.5;", GlslEs.fix("float a = 1 - x * 0.5;"))
        assertEquals("vec4 c = vec4(0.0,0.0,0.0,raw.a);", GlslEs.fix("vec4 c = vec4(0,0,0,raw.a);"))
        // Exponents, names, array indices and int lines stay as they are.
        assertEquals("float e = 1.0e-10; vec3 tex2 = colors[5];", GlslEs.fix("float e = 1.0e-10; vec3 tex2 = colors[5];"))
        assertEquals("int shift = 3;", GlslEs.fix("int shift = 3;"))
        assertEquals("for (int i = 0; i < 6; i++)", GlslEs.fix("for (int i = 0; i < 6; i++)"))
    }

    @Test fun uniformDefaultsAndBoolFactors() {
        assertEquals("extern float    cellDensity;", GlslEs.fix("extern float    cellDensity = 25;"))
        assertEquals("color += float(raw == base) * c;", GlslEs.fix("color += int(raw == base) * c;"))
    }

    /**
     * End to end on the developer's own copy, when it's on this PC: runs the Gravity Circuit recipe's LÖVE step and
     * leaves the result in app/build for trying on a device. Skipped everywhere else.
     */
    @Test fun gravityCircuitRecipeOnARealCopy() {
        val exe = File(System.getenv("GRAVITY_CIRCUIT_EXE") ?: "B:/SteamLibrary/steamapps/common/Gravity Circuit/win64_steam/GravityCircuit.exe")
        assumeTrue(exe.isFile)
        val recipe = RecipeRepository.parse(File("src/main/assets/recipes.json").readText()).first { it.id == "gravity-circuit-love" }
        val out = File("build/porthub-test/game.love")
        val files = LoveArchive.extract(exe, out, recipe.data.love!!)
        assertEquals(true, files > 2000)
    }
}
