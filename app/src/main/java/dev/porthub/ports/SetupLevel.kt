package dev.porthub.ports

/**
 * How much of a port's setup PortHub does, shown as a label on game cards and installers. It's worked out
 * from how the port is set up (its recipe's data mode, and what the port's README asks for), never stored, so
 * streamlining a port (a PortHub fork, an `extractTo` folder, a new recipe) moves its label by itself.
 */
enum class SetupLevel(val label: String) {
    /** PortHub gets the game files, installs the port and puts them where the port finds them; nothing to pick. */
    ONE_CLICK("1-Click Setup"),
    /** PortHub does the copying and installing; a step or two is left inside the port (pick a folder, sign in). */
    SEMI_AUTO("Semi-auto"),
    /** The player copies the files into place by hand, or prepares them on a computer first. */
    MANUAL("Manual Install");

    companion object {
        /** [input]: what the port's README asks for (console ports), if PortHub has checked it. Null: can't be set up. */
        fun of(recipe: Recipe, input: PortInput? = null): SetupLevel? = when {
            recipe.unavailable != null || input?.pick == "gone" -> null
            recipe.automatic -> ONE_CLICK
            // Ports that read a fixed folder: PortHub extracts the disc image into it.
            input != null && input.iso && input.extractTo != null -> ONE_CLICK
            // Needs no game files at all: setup just installs the port.
            input?.pick == "none" -> ONE_CLICK
            input?.pick == "manual" || input?.pick == "pc" -> MANUAL
            else -> SEMI_AUTO
        }

        /** The best level among a game's installers (what its library card shows). */
        fun best(levels: List<SetupLevel?>): SetupLevel? = levels.filterNotNull().minOrNull()
    }
}
