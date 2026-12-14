package dev.porthub.ports

import org.junit.Assert.assertEquals
import org.junit.Test

class BranchChoiceTest {
    private val repo = RecipeRepository(emptyList())
    private val celeste = Recipe(
        id = "c", name = "c", apk = ApkSource(repo = "x/c"), data = DataSpec(mode = "stage"),
        steam = SteamSpec(branches = listOf("opengl", "fna")),
    )

    @Test fun picksTheFirstBranchTheGameHas() {
        assertEquals("fna", repo.chooseBranch(celeste, listOf("public", "fna")))
        assertEquals("public", repo.chooseBranch(celeste, listOf("public")))
    }

    @Test fun unknownBranchesTryTheRecipesPreferredOne() {
        // Games Steam named only through its owned-games list have no branch list yet.
        assertEquals("opengl", repo.chooseBranch(celeste, emptyList()))
        assertEquals("public", repo.chooseBranch(celeste.copy(steam = SteamSpec()), emptyList()))
    }
}
