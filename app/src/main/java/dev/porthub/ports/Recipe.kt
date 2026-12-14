package dev.porthub.ports

import android.content.Context
import kotlinx.serialization.Serializable
import kotlinx.serialization.json.Json

/**
 * How to turn an owned Steam game into a working Android port:
 * which depots to fetch, which APK to install, and where the port expects the data.
 */
@Serializable
data class Recipe(
    val id: String,
    val catalogId: String? = null,
    val name: String,
    /** The original game's title, used to match GOG/Epic copies (which have no Steam app id). */
    val game: String? = null,
    /** Other store titles for the same game (GOG/Epic names often add a subtitle or edition). */
    val aliases: List<String> = emptyList(),
    /** Cover art URL, for games without store art (console ports). */
    val cover: String? = null,
    val steamAppIds: List<Int> = emptyList(),
    val steam: SteamSpec = SteamSpec(),
    val apk: ApkSource,
    val data: DataSpec,
    val notes: String = "",
    /**
     * What the player does inside the port to finish a semi-automatic setup, one short step each
     * ("Tap 'Select game files'.", "Pick Internal storage/PortHub/Celeste."). Shown on the game page.
     */
    val portSteps: List<String> = emptyList(),
    /**
     * Overrides where the game page lists this installer: true leads even if semi-automatic (a better
     * port overall), false goes under "Alternative installers" even if automatic. Null: [automatic] decides.
     */
    val primary: Boolean? = null,
    /** Set for ports that run from the user's own console backup instead of a store download. */
    val backup: BackupSpec? = null,
    /** Not yet confirmed to work with the Steam release; shown as a warning badge. */
    val experimental: Boolean = false,
    /**
     * Set up and played end to end on a device by PortHub's makers, or a port they made themselves. Everything
     * else (ports from the wider community, generic installers) shows an "Unverified" badge.
     */
    val verified: Boolean = false,
    /**
     * Why PortHub can't set this port up (no installable APK, or it needs a different release of the game).
     * Shown instead of the setup steps; a hand-written entry also keeps the generic recipe from being offered.
     */
    val unavailable: String? = null,
    /** Where the port keeps the game's Steam Cloud saves (download only for now). */
    val saves: SaveSpec? = null,
    /** How to start the port when it's a runner that needs the game's path; null: its launcher icon. */
    val launch: LaunchSpec? = null,
    /** Set for games PortHub runs on Unity's own Android player: it builds the game's APK on the device. */
    val unity: UnitySpec? = null,
    /** Set for ports that import a game built into their own APK: PortHub adds the game to the port's APK on the device. */
    val embed: EmbedSpec? = null,
    /** Set for macOS games run by PortHub's macOS runner (tools/macos-runner): PortHub builds the game's app on the device. */
    val macos: MacosSpec? = null,
    /** Android audio libraries for the optional Steam Hades runner. */
    val hadesAudio: FmodSpec? = null,
) {
    /** "none" recipes are launchers that fetch the game from Steam themselves. */
    val needsGameFiles: Boolean get() = data.mode != "none"

    /**
     * PortHub sets the game up all the way: the port finds the copied files by itself (PortHub's own
     * fork, or a port that searches a fixed folder), so nothing has to be picked inside the port.
     * A shared-folder port that still lists [portSteps] (a notice to accept, a tap to add the game) isn't.
     */
    val automatic: Boolean get() =
        (data.mode == "shared" || unity != null || embed != null || macos != null) && unavailable == null && portSteps.isEmpty()

    /** The steps to finish inside the port: [portSteps], or generic ones for a staged or picked folder. */
    fun stepsInPort(): List<String> = portSteps.ifEmpty {
        when (data.mode) {
            "stage" -> listOf(
                "Open the port with Launch below.",
                "When it asks for your game files, pick Internal storage/${data.target}.",
            )
            "saf" -> listOf(
                "When PortHub opens the folder picker, choose the port's folder and tap 'Use this folder'.",
                "Then open the port with Launch below.",
            )
            else -> emptyList()
        }
    }
}

/**
 * What a console port's README asks for (assets/console_inputs.json).
 * [pick]: "file", "folder", "either", "manual" (copy files where the port says), "pc" (prepared on a
 * computer first), "none" (needs no game files) or "gone" (the port's GitHub repo no longer exists).
 */
@Serializable
data class PortInput(
    val pick: String,
    val needs: String = "",
    /** The port wants an Xbox / Xbox 360 disc's files as a folder: PortHub can extract them from your ISO. */
    val iso: Boolean = false,
    /** Where the port reads the extracted disc from, relative to internal storage (else next to the ISO). */
    val extractTo: String? = null,
    /**
     * System files the port needs besides the game, dumped from the player's own console: codes of
     * [dev.porthub.backup.SystemFiles.Kind] ("switch-prod-keys", "gba-bios", …). PortHub checks the system files
     * folder for them; it never supplies them.
     */
    val requires: List<String> = emptyList(),
) {
    val picksFile get() = pick == "file" || pick == "either"
    val picksFolder get() = pick == "folder" || pick == "either"
    /** Nothing for PortHub to pick: setup only installs the port. */
    val noPick get() = !picksFile && !picksFolder
}

/** Which backups a console port accepts, and what it wants the file called. */
@Serializable
data class BackupSpec(
    /** "n64", "switch", … */
    val system: String,
    /** N64 header game ids (2 chars at 0x3C, e.g. "SM"); any region matches, the hash says if it's supported. */
    val n64Ids: List<String> = emptyList(),
    /** SHA-1 of dumps the port lists as supported (big-endian .z64 order for N64). */
    val sha1: List<String> = emptyList(),
    /** Switch program ids (16 hex digits). */
    val titleIds: List<String> = emptyList(),
    /** File name the port looks for, if it cares (e.g. "pd.ntsc-final.z64"). */
    val fileName: String? = null,
)

/**
 * Maps a game's Steam Cloud saves into the port: cloud files under [cloud] (e.g. "%GameInstall%Saves/") are copied,
 * keeping their sub-folders, to Internal storage/[target], the port's save folder. Files under any [exclude] prefix
 * (relative to [cloud]) are left out: some games sync more than saves, like NW.js's browser profile.
 */
@Serializable
data class SaveSpec(val cloud: String, val target: String, val exclude: List<String> = emptyList())

@Serializable
data class SteamSpec(
    val os: String = "windows",
    /** First branch that exists on the app is used; falls back to "public". */
    val branches: List<String> = listOf("public"),
    val osArch: String? = "64",
    /**
     * Exact depot ids to download, skipping DepotDownloader's os/arch/language filter (e.g. a
     * game's Linux depot). Empty: every depot that matches [os] and [osArch].
     */
    val depots: List<Int> = emptyList(),
    /**
     * Glob patterns, relative to the game folder, of the only files to download (e.g. a game's 720p assets
     * without its 1080p ones). Empty: every file of the depots.
     */
    val files: List<String> = emptyList(),
)

const val DEFAULT_APK_PATTERN = """\.apk$"""

@Serializable
data class ApkSource(
    /** GitHub "owner/repo". */
    val repo: String? = null,
    /** "latest", or a tag such as "continuous". */
    val tag: String = "latest",
    val assetPattern: String = DEFAULT_APK_PATTERN,
    /** Used when the APK isn't on GitHub releases (e.g. a catalog download URL). */
    val directUrl: String? = null,
    val packageName: String? = null,
    /** Other release assets (regexes) the port needs next to the game files, e.g. a patch file. */
    val extraAssets: List<String> = emptyList(),
)

@Serializable
data class DataSpec(
    /**
     * shared: copy into a fixed folder in shared storage the port reads directly.
     * stage:  copy into a shared folder, then the user picks it inside the port's importer.
     * saf:    the user picks a folder (often the port's own DocumentsProvider) and we copy into it.
     * private: the runner imports from a temporary read grant on the Steam download.
     * none:   nothing to copy; the port downloads or imports the game itself.
     */
    val mode: String,
    val target: String? = null,
    val include: List<String> = listOf("**"),
    val requiredFiles: List<String> = emptyList(),
    val safHint: String? = null,
    /**
     * A file or folder name that marks the game's root inside the download (e.g. "GEODATA"). The
     * shallowest folder holding it becomes the root that [include] and [target] are relative to, so
     * a store build with an extra wrapper folder still lands where the port looks.
     */
    val rootMarker: String? = null,
    /** Pack the matched files into one ZIP of this name in [target] (for ports that import a ZIP). */
    val zipAs: String? = null,
    /** A LÖVE game shipped inside a Windows .exe: write it out as a .love in [target] instead of copying files. */
    val love: LoveSpec? = null,
    /**
     * Move the files out of the download instead of copying them (big games: no second copy while setting up).
     * The download is left without them, so setting up again downloads them again.
     */
    val move: Boolean = false,
)

/**
 * [exe]: the fused LÖVE executable, relative to the download. [out]: the .love written to the target folder.
 * [patches]: file inside the game -> [from, to] text replacements (e.g. turning off a Steam-only layer).
 * [drop]: path prefixes inside the game to leave out (Windows-only libraries).
 * [glslEs]: path prefixes of shader files to make OpenGL ES compatible ([GlslEs]): LÖVE on Android uses GLES.
 */
@Serializable
data class LoveSpec(
    val exe: String,
    val out: String = "game.love",
    val patches: Map<String, List<List<String>>> = emptyMap(),
    val drop: List<String> = emptyList(),
    val glslEs: List<String> = emptyList(),
)

/**
 * A port that imports a game built into its own APK (CelesteAndroid's "personal APK"): PortHub adds the player's
 * game files to the port's release APK under assets/[assetsDir] and signs it on the device ([EmbedBuilder]).
 */
@Serializable
data class EmbedSpec(
    /** Folder under the APK's assets/ that the port imports from on first start (CelesteAndroid: "game"). */
    val assetsDir: String,
    /** Globs (relative to the game folder) left out of the APK, such as installers the port never reads. */
    val exclude: List<String> = emptyList(),
)

/**
 * Starts the port at [activity] (in its package) with the absolute path of Internal storage/[gamePath] as the
 * "porthub_game_path" extra, for runners that open a game PortHub prepared (PortHub's LÖVE build).
 */
@Serializable
data class LaunchSpec(
    val activity: String,
    val gamePath: String,
    /**
     * On-screen controls for phones, passed as the "porthub_touch" extra: `dpad=arrows;A=Z:Jump;B=X:Attack;...`
     * (Android key names without KEYCODE_, then the button's label). They hide while a controller is used.
     */
    val touch: String? = null,
    /** Name the runner shows for the game ("porthub_title"; PortHub's Butterscotch build). */
    val title: String? = null,
    /** The controller drives the mouse ("porthub_pad_mouse"), for games played with the mouse. */
    val padMouse: Boolean = false,
    /**
     * On-screen controls for PortHub's Butterscotch build ("porthub_layout"): a list of Butterscotch layout
     * elements (Key, AnalogJoystick, Joystick, Menu, FastForward, MouseButton). id, opacity, label and trigger may
     * be left out. Without it the game gets Butterscotch's default arrows + Z/X/C layout.
     */
    val layout: kotlinx.serialization.json.JsonArray? = null,
)

/**
 * A Unity Mono game run on Unity's Android player ([dev.porthub.ports.UnityBuilder]): Linux builds of Unity 2017.4, or
 * Windows builds of Unity 2021 and 2022 with Direct3D 11 shaders ([classLibs], [gles3], [gles3Bundles]). PortHub downloads Unity's Android
 * player from Unity's server ([player]), patches the game with the bundled unity-runner tools and builds and signs an
 * APK for it on the device. Nothing of Unity's or the game's ships with PortHub.
 */
@Serializable
data class UnitySpec(
    val player: UnityPlayerSpec,
    /** The game's data folder inside the download, e.g. "EtG_Data". */
    val dataDir: String,
    /** Package of the game's APK; one per game. */
    val packageName: String,
    /** Desktop-only native libraries whose calls become stubs (patcher argument). */
    val stubLibs: List<String> = emptyList(),
    /** Route Wwise calls to PortHub's own sound player. */
    val akplayer: Boolean = false,
    /** Settings edits ("field=value", "AudioManager.field=value", "BuildSettings.field=value"). */
    val settings: List<String> = emptyList(),
    /** Files from the download copied next to the bundles: download path -> path under StreamingAssets. */
    val streamingExtras: Map<String, String> = emptyMap(),
    /** Folders under StreamingAssets left out of the copy, e.g. "Audio" while the game's sound isn't supported. */
    val streamingSkip: List<String> = emptyList(),
    /** Windows builds of Unity 2018+: the Linux Mono class libraries, from Unity's Linux Editor. */
    val classLibs: UnityClassLibsSpec? = null,
    /** Serialized files (under the data folder) whose Direct3D 11-only shaders get OpenGL ES 3 programs; "*" matches within a name ("level*"). */
    val gles3: List<String> = emptyList(),
    /**
     * The asset bundles in StreamingAssets get the same treatment once copied to shared storage (GLES3 programs,
     * instancing off, Android build target): for games whose shaders live in bundles (Bomb Rush Cyberfunk).
     */
    val gles3Bundles: Boolean = false,
    /** boot.config keys removed from the game's boot.config, e.g. "gfx-enable-gfx-jobs". */
    val bootConfigRemove: List<String> = emptyList(),
    /** Unity command-line options for the player, e.g. "-force-gles30". */
    val unityArgs: String = "",
    /** Gamepads for desktop builds of the Input System package (PortHub.AndroidInput, tools/unity-runner/androidinput). */
    val androidInput: Boolean = false,
    /** PortHub's own assemblies (app assets unity/<name>) that replace the game's of the same name (patcher PATCH_REPLACE). */
    val replace: List<String> = emptyList(),
    /**
     * Unity 5 games too big for an APK (over 4 GB): the data goes to uncompressed zips in Internal
     * storage/PortHub/<game>/Data, which the player mounts (porthub.properties "data="), instead of into the APK.
     */
    val dataZips: Boolean = false,
    /** Copy the game's StreamingAssets to shared storage. Off for games whose StreamingAssets the player can't use. */
    val streaming: Boolean = true,
    /**
     * Application.dataPath and the working folder become Internal storage/PortHub/<folder>, for games that write
     * there (Risk of Rain 2 keeps its user profiles, mods list and config in it).
     */
    val dataPathInShared: Boolean = false,
    /**
     * Drop the keys Android adds for gamepad buttons an app doesn't take (Start and A become Enter, Select becomes
     * Menu). The game still sees the buttons themselves. For games where Enter does something unwanted: Risk of Rain
     * 2 opens its chat box, and with it the on-screen keyboard.
     */
    val noPadFallbackKeys: Boolean = false,
    /**
     * Unity PlayerPrefs integers set the first time the game starts (keys the game hasn't saved yet), for settings
     * that suit the device better than the game's own defaults. TUNIC: SSAO and depth of field off, which keeps
     * 1080p at 60 fps on the Retroid. Players can still change them in the game's options.
     */
    val playerPrefs: Map<String, Int> = emptyMap(),
    /**
     * Environment variables set before Unity's player starts, as "NAME=value". Risk of Rain 2 sets
     * GC_FREE_SPACE_DIVISOR=1: Mono's collector (incremental mode crashes it) then pauses the game a third as often.
     */
    val env: List<String> = emptyList(),
    /**
     * Game mods PortHub ships for the game's own mod loader: folders under assets/unity/mods, copied to the saves
     * folder's Mods/ (e.g. "porthub_touch", tools/unity-runner/mods/stacklands-touch).
     */
    val mods: List<String> = emptyList(),
    /**
     * Windows IL2CPP builds: the game's code (GameAssembly.dll) runs translated on Unity's arm64 IL2CPP player through
     * PortHub's IL2CPP loader (tools/unity-runner/il2cpp) instead of being patched for Mono.
     */
    val il2cpp: Il2cppSpec? = null,
)

/**
 * How PortHub's IL2CPP loader runs the game. The game's code and il2cpp_data go to Internal storage/PortHub/<game>/Game,
 * its data to uncompressed zips in Data, FMOD banks (StreamingAssets) to StreamingAssets, saves to Saves.
 */
@Serializable
data class Il2cppSpec(
    /** Gamepad face buttons: "gamepad" (A is buttonSouth) or "incontrol" (rotated for games that read InControl's actions). */
    val pad: String = "gamepad",
    /** The Retroid's D-pad reports a hat axis: also send it as D-pad keys (GameActivity hatDpad=on). */
    val hatDpad: Boolean = true,
    /** FMOD's arm64 libraries, for games that use FMOD (fetched on the device, pinned). */
    val fmod: FmodSpec? = null,
    /**
     * Give the Steam stand-in the signed-in account's SteamID64 (loader steamid=), for games that name their save folder
     * after it, so Steam Cloud downloads land where the game looks.
     */
    val steamId: Boolean = false,
    /** Loader computeBuffers=: "cpu" keeps ComputeBuffers in memory and draws indirect instancing from a texture (GLES 3.0). */
    val computeBuffers: String? = null,
    /** Loader patch=: byte patches to GameAssembly.dll ("rva:old hex:new hex;..."), applied only where the old bytes match. */
    val patch: String? = null,
    /**
     * Move the data into zips in Internal storage/PortHub/<game>/Data that the loader mounts (needed past the APK's 4 GB).
     * Off: the data stays in the APK. The loader finds the mount function in Unity 2020's engine only.
     */
    val dataZips: Boolean = true,
)

/** FMOD's Android libraries inside a public zip ([url]): entry -> SHA-256. Read by HTTP range requests, not downloaded whole. */
@Serializable
data class FmodSpec(val url: String, val files: Map<String, String>)

/** Unity's Android Support package for one Unity version (the macOS .pkg: xar + gzip cpio). */
@Serializable
data class UnityPlayerSpec(
    val version: String,
    val url: String,
    val sha256: String,
    val size: Long,
    /** The engine's native libraries, as paths in the package; they go to the APK's lib/armeabi-v7a. */
    val libs: List<String> = listOf(
        "Variations/mono/Release/Libs/armeabi-v7a/libmain.so",
        "Variations/mono/Release/MonoLibs/armeabi-v7a/libmono.so",
        "Variations/mono/Release/Libs/armeabi-v7a/libunity.so",
    ),
    /** Apply the unity-runner's libunity.so patches (Unity 2017.4.27f1's player only). */
    val patchLibunity: Boolean = true,
    /** The player's Java classes in the package (the IL2CPP player's are under Variations/il2cpp). */
    val classes: String = "Variations/mono/Release/Classes/classes.jar",
    /** The APK folder the engine libraries go to: armeabi-v7a (Mono players) or arm64-v8a (IL2CPP). */
    val abi: String = "armeabi-v7a",
)

/**
 * Where Unity keeps the Linux Mono class libraries for one Unity version: [folder] inside the Linux Editor's tar.xz
 * ([url]). [digest] is [dev.porthub.ports.UnityClassLibs.digest] of the folder; [download] is about how much of the
 * archive is read before the folder is complete (for progress).
 */
@Serializable
data class UnityClassLibsSpec(
    val version: String,
    val url: String,
    val folder: String,
    val digest: String,
    val download: Long,
)

@Serializable
private data class RecipeFile(val version: Int, val recipes: List<Recipe>)

val PortJson = Json { ignoreUnknownKeys = true; isLenient = true; coerceInputValues = true }

class RecipeRepository(val all: List<Recipe>) {
    constructor(context: Context) : this(buildList {
        addAll(context.assets.open("recipes.json").use { parse(it.readBytes().decodeToString()) })
        if (context.assets.list("hades")?.contains("runner.apk") == true) {
            val recipe = context.assets.open("hades/recipe.json").use { parse(it.readBytes().decodeToString()).single() }
            add(recipe.copy(unavailable = recipe.unavailable ?: HadesSetup.incompatibility(context)))
        }
    })

    companion object {
        /** Reads a recipes.json file. */
        fun parse(text: String): List<Recipe> = PortJson.decodeFromString(RecipeFile.serializer(), text).recipes
    }

    fun forApp(appId: Int): List<Recipe> = all.filter { appId in it.steamAppIds }

    /** Steam games match by app id; GOG/Epic games by title against [Recipe.game]. */
    fun forGame(g: dev.porthub.store.LibraryGame): List<Recipe> = all.filter { r ->
        val appId = g.steamAppId
        if (r.hadesAudio != null) g.store == dev.porthub.store.Store.STEAM && appId == 1145360
        else if (g.store == dev.porthub.store.Store.BACKUP) {
            // The scanner already matched the dump by hash / header id / title id.
            r.id in g.meta["recipes"].orEmpty().split(',')
        } else if (r.backup != null) false
        else if (appId != null) appId in r.steamAppIds
        // Launcher-only recipes with Steam app ids fetch the game from Steam themselves, so they only fit Steam
        // copies; one without (a launcher that signs in to GOG, say) matches GOG/Epic copies by title.
        else (r.needsGameFiles || r.steamAppIds.isEmpty()) && (listOfNotNull(r.game) + r.aliases).any { Catalog.sameGame(g.name, it) }
    }

    /**
     * The first of the recipe's branches the game has. When the game's branches aren't known (Steam named it only
     * through its owned-games list), the recipe's preferred branch is tried as is.
     */
    fun chooseBranch(recipe: Recipe, available: List<String>): String =
        if (available.isEmpty()) recipe.steam.branches.firstOrNull() ?: "public"
        else recipe.steam.branches.firstOrNull { it in available } ?: "public"
}

/**
 * A macOS (arm64) build run by PortHub's macOS runner, libporthub_macos.so: the game's own executable and dylibs,
 * loaded on Android stand-ins for macOS's libraries (tools/macos-runner). The game files go to [DataSpec.target];
 * PortHub builds a small app for the game on the device (MacBuilder) that runs them from there.
 */
@Serializable
data class MacosSpec(
    /** Package of the game's app; one per game. */
    val packageName: String,
    /** The folder holding the game's .app, relative to shared storage, e.g. "PortHub/Hades II/Game". */
    val root: String,
    /** The executable, relative to [root], e.g. "Hades II.app/Contents/MacOS/Hades II". */
    val exe: String,
    /** The game's home folder (its saves and settings), relative to shared storage. */
    val home: String,
)
