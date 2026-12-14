package dev.porthub.store

/**
 * Consoles PortHub lists ports for. [code] is stored in a backup's meta["system"]; [catalogNames] are the
 * OpenPortsGames `originalSystems` values that map to it. [disc] systems use images that can be many GB,
 * so dumps are used where they are instead of being copied.
 */
data class ConsoleSystem(
    val code: String,
    val label: String,
    val color: Long,
    val catalogNames: List<String>,
    val extensions: List<String> = emptyList(),
    val disc: Boolean = false,
)

object Systems {
    val all = listOf(
        ConsoleSystem("nes", "NES", 0xFF8B1E1E, listOf("Nintendo Entertainment System", "Family Computer Disk System"), listOf("nes", "fds")),
        ConsoleSystem("snes", "SNES", 0xFF4B3C8C, listOf("Super Nintendo"), listOf("sfc", "smc")),
        ConsoleSystem("n64", "N64", 0xFF1E3A5F, listOf("Nintendo 64"), listOf("z64", "v64", "n64")),
        ConsoleSystem("gc", "GameCube", 0xFF4A3A8A, listOf("GameCube", "Nintendo GameCube"), listOf("rvz", "gcm"), disc = true),
        ConsoleSystem("wii", "Wii", 0xFF5A6A78, listOf("Wii"), listOf("wbfs", "wad"), disc = true),
        ConsoleSystem("wiiu", "Wii U", 0xFF1F6E8C, listOf("Wii U"), listOf("wua", "wux", "rpx"), disc = true),
        ConsoleSystem("switch", "Switch", 0xFF7A1F2B, listOf("Nintendo Switch", "Nintendo Switch 2"), listOf("nsp", "xci"), disc = true),
        ConsoleSystem("gb", "Game Boy", 0xFF5C6B2E, listOf("Game Boy"), listOf("gb")),
        ConsoleSystem("gbc", "GBC", 0xFF6A3A7A, listOf("Game Boy Color"), listOf("gbc")),
        ConsoleSystem("gba", "GBA", 0xFF3A3F8C, listOf("Game Boy Advance"), listOf("gba")),
        ConsoleSystem("nds", "DS", 0xFF4A4F57, listOf("Nintendo DS", "Nintendo DSi"), listOf("nds")),
        ConsoleSystem("3ds", "3DS", 0xFF8C2A2A, listOf("Nintendo 3DS"), listOf("3ds", "cci", "cia")),
        ConsoleSystem("ps1", "PS1", 0xFF3E4A59, listOf("PlayStation"), listOf("cue", "pbp"), disc = true),
        ConsoleSystem("ps2", "PS2", 0xFF1E2F6E, listOf("PlayStation 2"), disc = true),
        ConsoleSystem("psp", "PSP", 0xFF2E2E2E, listOf("PlayStation Portable"), listOf("cso"), disc = true),
        ConsoleSystem("vita", "PS Vita", 0xFF1F3A6E, listOf("PlayStation Vita"), listOf("vpk"), disc = true),
        ConsoleSystem("ps4", "PS4", 0xFF14306B, listOf("PlayStation 4"), listOf("pkg"), disc = true),
        ConsoleSystem("xbox", "Xbox", 0xFF2F5E1E, listOf("Xbox"), listOf("xbe"), disc = true),
        ConsoleSystem("x360", "Xbox 360", 0xFF3C7A1E, listOf("Xbox 360"), listOf("xex"), disc = true),
        ConsoleSystem("md", "Mega Drive", 0xFF2A2A6E, listOf("Sega Mega Drive / Genesis"), listOf("md", "gen", "smd")),
        ConsoleSystem("32x", "32X", 0xFF6E2A2A, listOf("Sega 32X"), listOf("32x")),
        ConsoleSystem("segacd", "Sega CD", 0xFF2A4A6E, listOf("Sega CD / Mega-CD"), disc = true),
        ConsoleSystem("saturn", "Saturn", 0xFF3A3A3A, listOf("Sega Saturn"), disc = true),
        ConsoleSystem("dc", "Dreamcast", 0xFFB0561E, listOf("Dreamcast"), listOf("gdi", "cdi"), disc = true),
        ConsoleSystem("arcade", "Arcade", 0xFF6E1E5A, listOf("Arcade")),
    )
    private val byCode = all.associateBy { it.code }
    private val byCatalog = all.flatMap { s -> s.catalogNames.map { it to s } }.toMap()
    private val byExt = all.flatMap { s -> s.extensions.map { it to s } }.toMap()

    fun get(code: String?): ConsoleSystem? = code?.let { byCode[it] }
    fun forCatalog(name: String): ConsoleSystem? = byCatalog[name]
    fun forExtension(ext: String): ConsoleSystem? = byExt[ext.lowercase()]
    fun label(code: String?): String = get(code)?.label ?: "Backup"
    fun isDisc(code: String?): Boolean = get(code)?.disc == true
}
