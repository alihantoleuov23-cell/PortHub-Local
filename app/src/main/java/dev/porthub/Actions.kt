package dev.porthub

import android.content.Context
import android.content.Intent
import android.net.Uri
import dev.porthub.ports.LaunchSpec
import dev.porthub.ports.ApkSource
import dev.porthub.ports.DEFAULT_APK_PATTERN
import dev.porthub.ports.CatalogPort
import dev.porthub.ports.DataSpec
import dev.porthub.ports.Recipe
import dev.porthub.ports.HadesSetup
import dev.porthub.ports.HadesSaves
import dev.porthub.store.LibraryGame
import dev.porthub.store.Store
import dev.porthub.steam.rootMessage
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.launch

/** Asks the UI for a yes/no, with an optional link to read first ([url]); [result] gets the answer. */
class ConfirmRequest(
    val title: String,
    val text: String,
    val confirm: String,
    val url: String? = null,
    val urlLabel: String? = null,
    val result: CompletableDeferred<Boolean>,
)

/** Asks the UI to show the system folder picker; [result] gets the chosen tree, or null. */
class TreeRequest(val initialUri: Uri?, val title: String, val result: CompletableDeferred<Uri?>)

/**
 * The steps of setting up a port. Each step can run on its own (the per-step buttons) or as part
 * of [setUp], which chains them and only pauses where Android needs the user (install
 * confirmation, folder picker).
 */
class Actions(private val ctx: Context) {
    internal val foreground = MutableStateFlow(false)
    private val s get() = PortHubApp.services

    private val _treeRequest = MutableStateFlow<TreeRequest?>(null)
    val treeRequest: StateFlow<TreeRequest?> = _treeRequest

    private val _confirmRequest = MutableStateFlow<ConfirmRequest?>(null)
    val confirmRequest: StateFlow<ConfirmRequest?> = _confirmRequest

    /** Called by the UI when the player answers a [ConfirmRequest]. */
    fun completeConfirmRequest(yes: Boolean) {
        _confirmRequest.value?.result?.complete(yes)
        _confirmRequest.value = null
    }

    fun downloadKey(game: LibraryGame) = "dl:${game.key}"
    fun apkKey(recipe: Recipe) = "apk:${recipe.id}"
    fun dataKey(recipe: Recipe) = "data:${recipe.id}"
    fun setupKey(recipe: Recipe) = "setup:${recipe.id}"
    fun homeKey(recipe: Recipe) = "home:${recipe.id}"
    fun isoKey(recipe: Recipe) = "iso:${recipe.id}"
    fun cloudKey(game: LibraryGame) = "cloud:${game.key}"

    enum class SaveAction { IMPORT, EXPORT, RESTORE }

    private fun hadesSaves() = HadesSaves(ctx, s.unityBuilder.signingCertificate())

    fun transferHades(game: LibraryGame, action: SaveAction) {
        require(game.steamAppId == 1145360)
        val key = cloudKey(game)
        launchJob(key, "Hades saves") {
            if (action == SaveAction.EXPORT) return@launchJob hadesSaves().export()
            val restore = action == SaveAction.RESTORE
            val uri = if (restore) pickFile() ?: return@launchJob "Restore cancelled" else null
            val answer = CompletableDeferred<Boolean>()
            _confirmRequest.value = ConfirmRequest(
                if (restore) "Restore this Hades save?" else "Import Hades saves from Steam Cloud?",
                "Matching slots will be replaced. A backup goes to Files → PortHub Saves first. Steam Cloud stays unchanged.",
                if (restore) "Restore" else "Import", result = answer
            )
            if (!answer.await()) return@launchJob "Cancelled"
            if (uri != null) hadesSaves().restore(uri)
            else hadesSaves().fromSteam(s.cloudSaves, false) { msg -> s.jobs.update(key) { it.copy(message = msg) } }
        }
    }

    /**
     * Downloads the game's Steam Cloud saves (never uploads): into [recipe]'s save folder when it maps them
     * ([Recipe.saves]), else (or with no recipe) mirrored to Internal storage/PortHub/<game>/Steam Cloud.
     */
    fun pullCloudSaves(game: LibraryGame, recipe: Recipe?) {
        val appId = game.steamAppId ?: return
        val folder = game.name.replace(Regex("[^A-Za-z0-9 ._-]"), "").trim().ifEmpty { "Game$appId" }
        val mirror = java.io.File(android.os.Environment.getExternalStorageDirectory(), "PortHub/$folder/Steam Cloud")
        launchJob(cloudKey(game), "Getting Steam Cloud saves") { key ->
            val r = s.cloudSaves.pull(appId, recipe?.saves, mirror) { m -> s.jobs.update(key) { it.copy(message = m) } }
            val where = r.folder.path.removePrefix(android.os.Environment.getExternalStorageDirectory().path).trimStart('/')
            "Copied ${r.copied} Steam Cloud file(s) to Internal storage/$where" +
                (if (r.skipped > 0) ", ${r.skipped} already up to date" else "") +
                (if (r.failed > 0) ", ${r.failed} couldn't be downloaded" else "") +
                (r.backup?.let { ". Replaced files are backed up in ${it.name}" } ?: "")
        }
    }

    /**
     * Converts the user's own .nsp/.xci (plus an optional update) into exefs/romfs folders in [dest] with
     * hactool and their imported keys, then adds that folder as [game]'s backup. Same job key as ISO
     * extraction, so step 1 shows its progress. Result: the folder's path, or null on failure.
     */
    fun convertSwitch(recipe: Recipe, game: LibraryGame, base: java.io.File, update: java.io.File?, dest: java.io.File): CompletableDeferred<String?> {
        val done = CompletableDeferred<String?>()
        val key = isoKey(recipe)
        if (s.jobs.isRunning(key)) return done.apply { complete(null) }
        val label = "Converting ${base.name}"
        s.jobs.set(key, JobState(label, cancellable = true))
        WorkService.start(ctx, label)
        val job = s.appScope.launch {
            try {
                track(key, label) { k ->
                    val msg = s.switchConvert.convert(base, update, dest) { m -> s.jobs.update(k) { it.copy(progress = null, message = m) } }
                    s.backups.addGameFolderPath(dest.path)
                    if (recipe.backup == null) s.backups.assign(dest.path, game.name, game.meta["system"].orEmpty())
                    "$msg. Your .nsp/.xci is unchanged."
                }
                done.complete(dest.path)
            } catch (t: Throwable) {
                if (t is kotlinx.coroutines.CancellationException) {
                    s.jobs.set(key, JobState(label, null, "Cancelled. Your .nsp/.xci is unchanged.", running = false))
                }
                done.complete(null)
            } finally {
                WorkService.stopIfIdle(ctx)
            }
        }
        s.jobs.attach(key, job)
        return done
    }

    /**
     * Extracts an Xbox / Xbox 360 disc image into [dest] for ports that want the disc's files as a folder,
     * then adds that folder as [game]'s backup. Runs in the app scope (survives leaving the screen); the
     * result is the folder's path, or null if it failed (the error is on the job).
     */
    fun extractIso(recipe: Recipe, game: LibraryGame, iso: java.io.File, dest: java.io.File): CompletableDeferred<String?> {
        val done = CompletableDeferred<String?>()
        val key = isoKey(recipe)
        if (s.jobs.isRunning(key)) return done.apply { complete(null) }
        val label = "Extracting ${iso.name}"
        s.jobs.set(key, JobState(label))
        WorkService.start(ctx, label)
        s.appScope.launch {
            try {
                track(key, label) { k ->
                    val n = kotlinx.coroutines.withContext(kotlinx.coroutines.Dispatchers.IO) {
                        dev.porthub.backup.Xiso.extract(iso, dest) { p, m -> s.jobs.update(k) { it.copy(progress = p, message = m) } }
                    }
                    s.backups.addGameFolderPath(dest.path)
                    s.backups.assign(dest.path, game.name, game.meta["system"].orEmpty())
                    "Extracted $n files to ${dest.path}. Your ISO is unchanged."
                }
                done.complete(dest.path)
            } catch (_: Throwable) {
                done.complete(null)
            } finally {
                WorkService.stopIfIdle(ctx)
            }
        }
        return done
    }

    fun branchFor(recipe: Recipe, game: LibraryGame) = s.recipes.chooseBranch(recipe, game.branches)

    // ------------------------------------------------------------------ one-tap

    /** Download → install (if needed) → copy → launch. */
    fun setUp(game: LibraryGame, recipe: Recipe, refreshSteam: Boolean = false) {
        val key = setupKey(recipe)
        launchJob(key, "Setting up ${recipe.name}") {
            val firstHadesInstall = recipe.hadesAudio != null && !s.installer.isInstalled(HadesSetup.PACKAGE)
            var localPlan: dev.porthub.ports.DataPlacer.Plan? = null
            if (recipe.hadesAudio != null) {
                check(game.steamAppId == 1145360)
                (recipe.unavailable ?: HadesSetup.incompatibility(ctx))?.let { error(it) }
                s.jobs.update(key) { it.copy(message = "Looking for downloaded files") }
                if (!refreshSteam && s.files.isDownloaded(game) &&
                    s.files.downloadedBranch(game) == branchFor(recipe, game)) {
                    val plan = s.placer.plan(s.files.dir(game), recipe.data)
                    if (HadesSetup.canReuse(ctx, plan)) localPlan = plan
                    else s.files.markStarted(game) // Force chunk checks instead of trusting Steam's install record.
                }
            }
            if (recipe.needsGameFiles && localPlan == null) {
                val step1 = if (game.store == Store.BACKUP) "importing your backup" else "downloading from ${game.store.label}"
                val steps = if (recipe.unity != null || recipe.embed != null) 2 else 3
                val message = if (recipe.hadesAudio != null) "Checking the Steam file list" else "Step 1 of $steps: $step1"
                s.jobs.update(key) { it.copy(message = message) }
                track(downloadKey(game), "Downloading ${game.name}") { doDownload(game, recipe, it) }
            }
            if (recipe.macos != null) {
                // macOS games: the files go to shared storage, then PortHub builds the game's app, which runs them there.
                s.jobs.update(key) { it.copy(message = "Step 2 of 3: putting the game files in place") }
                track(dataKey(recipe), "Moving game files") { doPlaceMac(game, recipe, it) }
                s.jobs.update(key) { it.copy(message = "Step 3 of 3: building ${game.name} for Android") }
                track(apkKey(recipe), "Building ${game.name}") { doMacBuild(game, recipe, it) }
            } else if (recipe.unity != null) {
                // Unity games: PortHub builds the game's own app on the device (and copies its bundles).
                s.jobs.update(key) { it.copy(message = "Step 2 of 2: building ${game.name} for Android") }
                track(apkKey(recipe), "Building ${game.name}") { doUnityBuild(game, recipe, it) }
            } else if (recipe.hadesAudio != null) {
                s.jobs.update(key) { it.copy(message = "Preparing Hades", setupStep = 1) }
                track(apkKey(recipe), "Preparing Hades") { k ->
                    val root = s.files.dir(game)
                    val plan = localPlan ?: s.placer.plan(root, recipe.data)
                    val apk = HadesSetup.build(ctx, recipe, root, plan, s.embedBuilder) { p, m ->
                        s.jobs.update(k) { it.copy(progress = p, message = m) }
                    }
                    try {
                        s.jobs.update(k) { it.copy(progress = null, message = "Confirm installation in Android") }
                        s.jobs.update(key) { it.copy(message = "Confirm installation in Android", setupStep = 2, cancellable = false) }
                        check(s.installer.install(apk) == HadesSetup.PACKAGE)
                    } finally {
                        apk.delete()
                    }
                    "Installed Hades"
                }
            } else if (recipe.embed != null) {
                // Ports that import a game built into their APK: the game goes into the port's app, nothing is copied.
                s.jobs.update(key) { it.copy(message = "Step 2 of 2: adding ${game.name} to the port's app") }
                track(apkKey(recipe), "Building ${recipe.name}") { doEmbedBuild(game, recipe, it) }
            } else if (!s.installer.isInstalled(s.installer.knownPackage(recipe))) {
                s.jobs.update(key) { it.copy(message = "Step 2 of 3: installing the port") }
                track(apkKey(recipe), "Installing ${recipe.name}") { doInstall(recipe, it) }
            }
            if (recipe.needsGameFiles && recipe.unity == null && recipe.embed == null && recipe.macos == null) {
                s.jobs.update(key) { it.copy(message = "Step 3 of 3: copying game files") }
                track(dataKey(recipe), "Copying game files") { doPlace(game, recipe, it) }
            }
            // Games played inside a shared runner get an app of their own, so they show on the home screen.
            // Declining Android's install dialog only skips that; the game page offers it again.
            if (recipe.launch != null && !hasHomeApp(recipe)) {
                s.jobs.update(key) { it.copy(message = "Adding ${game.name} to the home screen") }
                runCatching { track(homeKey(recipe), "Adding ${game.name} to the home screen") { doHomeApp(game, recipe, it) } }
            }
            if (recipe.hadesAudio != null) {
                if (firstHadesInstall) {
                    s.jobs.update(key) { it.copy(message = "Checking Steam Cloud saves", setupStep = 3) }
                    val saveStatus = try {
                        kotlinx.coroutines.withTimeoutOrNull(30_000) {
                            hadesSaves().fromSteam(s.cloudSaves, true) { msg -> s.jobs.update(key) { it.copy(message = msg) } }
                        }
                    } catch (e: kotlinx.coroutines.CancellationException) {
                        throw e
                    } catch (_: Exception) { null } ?: "Cloud import unavailable. Retry from the cloud menu."
                    s.jobs.set(cloudKey(game), JobState("Hades saves", message = saveStatus, running = false))
                }
                s.jobs.update(key) { it.copy(setupStep = 3, message = if (foreground.value) "Opening Hades" else "Return to PortHub to open Hades") }
                foreground.first { it }
            }
            val launched = launchPort(recipe, game)
            if (recipe.hadesAudio != null) check(launched) { "Could not launch the signed Hades runner" }
            "Ready" + when {
                recipe.hadesAudio != null -> ""
                recipe.embed != null -> " — the port imports the game the first time it opens"
                recipe.data.mode == "stage" -> " — now follow the steps under \"Finish in the port\""
                recipe.data.mode == "source" -> " — pick ${game.meta["path"]} when the port asks for your game"
                else -> ""
            }
        }
    }

    /** Starts the port; [game], when known, is remembered as played for the library's Continue row and sorting. */
    fun launchPort(recipe: Recipe, game: LibraryGame? = null): Boolean {
        val pkg = s.installer.knownPackage(recipe) ?: return false
        // Runners (PortHub's LÖVE build) are started with the path of the game PortHub prepared.
        val intent = recipe.launch?.let { l ->
            Intent().setClassName(pkg, l.activity)
                .apply { launchExtras(recipe, l).forEach { (k, v) -> putExtra(k, v) } }
                .apply { launchFlags(l).forEach { (k, v) -> putExtra(k, v) } }
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
        } ?: s.installer.launchIntent(pkg)?.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK) ?: return false
        if (recipe.hadesAudio != null) {
            val cert = s.unityBuilder.signingCertificate() ?: return false
            if (pkg != HadesSetup.PACKAGE || android.os.Build.VERSION.SDK_INT < 30 ||
                !ctx.packageManager.hasSigningCertificate(pkg, cert, android.content.pm.PackageManager.CERT_INPUT_RAW_X509)) return false
            if (game?.steamAppId == 1145360) {
                val root = HadesSetup.sourceUri(ctx, s.files.dir(game))
                intent.clipData = android.content.ClipData.newRawUri("Hades", root)
                intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION or Intent.FLAG_GRANT_PREFIX_URI_PERMISSION)
            }
        }
        ctx.startActivity(intent)
        game?.let { s.history.played(it.key) }
        // Semi-automatic: float the steps left to do inside the port over it (when the player turned that on).
        if (!recipe.automatic) StepOverlay.show(ctx, recipe.name, StepOverlay.overlaySteps(recipe.stepsInPort()))
        return true
    }

    /** What a runner is started with: the path of the game PortHub prepared, and on-screen controls. */
    private fun launchExtras(recipe: Recipe, l: LaunchSpec): Map<String, String> = buildMap {
        put("porthub_game_path", java.io.File(s.placer.sharedRoot(), l.gamePath).path)
        l.touch?.let { put("porthub_touch", it) }
        l.title?.let { put("porthub_title", it) }
        l.layout?.let { put("porthub_layout", it.toString()) }
        // The port's save folder, and the SteamID64 for games that keep saves under it (as Steam Cloud does).
        recipe.saves?.let { put("porthub_saves_path", java.io.File(s.placer.sharedRoot(), it.target).path) }
        runCatching { s.steam.client.steamID?.convertToUInt64() }.getOrNull()?.takeIf { it != 0L }
            ?.let { put("porthub_steam_id", it.toString()) }
    }

    /** A runner's boolean extras (Butterscotch reads "porthub_pad_mouse" with getBooleanExtra). */
    private fun launchFlags(l: LaunchSpec): Map<String, Boolean> = buildMap {
        if (l.padMouse) put("porthub_pad_mouse", true)
    }

    /** True when [recipe] is played in a shared runner and its home-screen app is installed. */
    fun hasHomeApp(recipe: Recipe) = recipe.launch != null && s.installer.isInstalled(s.homeApps.packageName(recipe))

    /** Makes and installs the home-screen app for a game played in a shared runner ([HomeApps]). */
    fun addToHomeScreen(game: LibraryGame, recipe: Recipe) =
        launchJob(homeKey(recipe), "Adding ${game.name} to the home screen") { doHomeApp(game, recipe, it) }

    private suspend fun doHomeApp(game: LibraryGame, recipe: Recipe, key: String): String {
        val launch = requireNotNull(recipe.launch) { "${recipe.name} has its own app" }
        val runner = s.installer.knownPackage(recipe) ?: error("Install ${recipe.name} first")
        s.jobs.update(key) { it.copy(progress = null, message = "Making the ${game.name} app") }
        val apk = s.homeApps.build(recipe, game.name, runner, launch, launchExtras(recipe, launch), launchFlags(launch))
        try {
            val pkg = s.homeApps.packageName(recipe)
            // Made by an earlier PortHub install (another signing key): Android only replaces it after an uninstall.
            val cert = s.unityBuilder.signingCertificate()
            if (cert != null && s.installer.signedByOtherKey(pkg, cert)) check(s.installer.uninstall(pkg)) {
                "The old ${game.name} home-screen app wasn't uninstalled"
            }
            s.jobs.update(key) { it.copy(message = "Confirm the install in Android's dialog…") }
            s.installer.install(apk)
        } finally {
            apk.delete()
        }
        return "${game.name} is on the home screen"
    }

    // ------------------------------------------------------------- single steps

    fun downloadGame(game: LibraryGame, recipe: Recipe) =
        launchJob(downloadKey(game), "Downloading ${game.name}") { doDownload(game, recipe, it) }

    fun buildUnity(game: LibraryGame, recipe: Recipe) =
        launchJob(apkKey(recipe), "Building ${game.name}") { doUnityBuild(game, recipe, it) }

    /** The game page's Build button: puts the downloaded files in place first if they aren't yet. */
    fun buildMac(game: LibraryGame, recipe: Recipe) =
        launchJob(apkKey(recipe), "Building ${game.name}") { key ->
            check(!s.jobs.isRunning(setupKey(recipe)) && !s.jobs.isRunning(dataKey(recipe))) {
                "Set up is still putting the game files in place; it builds the app when that's done"
            }
            if (!s.macBuilder.isPlaced(requireNotNull(recipe.macos))) {
                s.jobs.update(key) { it.copy(progress = null, message = "Moving the game files into place") }
                doPlaceMac(game, recipe, key)
            }
            doMacBuild(game, recipe, key)
        }

    fun installApk(recipe: Recipe) =
        launchJob(apkKey(recipe), "Installing ${recipe.name}") { doInstall(recipe, it) }

    fun placeData(game: LibraryGame, recipe: Recipe) =
        launchJob(dataKey(recipe), "Copying game files") { doPlace(game, recipe, it) }

    private val _fileRequest = MutableStateFlow<CompletableDeferred<Uri?>?>(null)
    val fileRequest: StateFlow<CompletableDeferred<Uri?>?> = _fileRequest

    /** Shows the system file picker and waits for the user's choice. */
    suspend fun pickFile(): Uri? {
        val request = CompletableDeferred<Uri?>()
        _fileRequest.value = request
        return request.await()
    }

    fun completeFileRequest(uri: Uri?) {
        _fileRequest.value?.complete(uri)
        _fileRequest.value = null
    }

    /** Shows the system folder picker and waits for the user's choice. */
    suspend fun pickFolder(title: String, initial: Uri? = null): Uri? {
        val request = TreeRequest(initial, title, CompletableDeferred())
        _treeRequest.value = request
        return request.result.await()
    }

    /** Called by the UI when the folder picker returns. */
    fun completeTreeRequest(uri: Uri?) {
        _treeRequest.value?.result?.complete(uri)
        _treeRequest.value = null
    }

    // ------------------------------------------------------------------- bodies

    private suspend fun doDownload(game: LibraryGame, recipe: Recipe, key: String): String {
        val dir = s.files.dir(game)
        val progress: (Float, String) -> Unit = { p, msg -> s.jobs.update(key) { it.copy(progress = p, message = msg) } }
        // Read before markStarted clears it: a finished download of the same branch keeps Steam's install record.
        val completed = s.files.isDownloaded(game)
        val completedBranch = s.files.downloadedBranch(game)
        if (game.store != Store.STEAM) s.files.markStarted(game)
        return when (game.store) {
            Store.STEAM -> {
                val localRoot = java.io.File(android.os.Environment.getExternalStorageDirectory(), "PortHub/LocalPC")
                val srcDir = java.io.File(localRoot, recipe.game).takeIf { it.isDirectory } ?: localRoot
                if (!srcDir.isDirectory || (srcDir.listFiles()?.isEmpty() != false)) {
                    throw IllegalStateException("Положите файлы игры в папку: ${srcDir.absolutePath}")
                }
                s.files.markStarted(game)
                progress(0.1f, "Копирование локальных файлов из ${srcDir.name}…")
                srcDir.copyRecursively(dir, overwrite = true)
                s.files.markDone(game, "local")
                "Локальные файлы скопированы из ${srcDir.absolutePath}"
            }
            Store.GOG -> { s.gog.download(game, dir, progress); s.files.markDone(game); "Downloaded and verified from GOG" }
            Store.EPIC -> { s.epic.download(game, dir, progress); s.files.markDone(game); "Downloaded and verified from Epic" }
            Store.BACKUP -> { val msg = s.backups.import(game, recipe, dir, progress); s.files.markDone(game); msg }
        }
    }

    /**
     * Builds a Unity game's app on the device from its download ([dev.porthub.ports.UnityBuilder]) and installs it.
     * The first time, Unity's player is downloaded from Unity, after the player agrees to Unity's terms.
     */
    private suspend fun doUnityBuild(game: LibraryGame, recipe: Recipe, key: String): String {
        val spec = requireNotNull(recipe.unity)
        val needsLibs = spec.classLibs?.let { !s.unityClassLibs.isReady(it) } ?: false
        if (!s.unityPlayer.termsAccepted && (!s.unityPlayer.isReady(spec.player) || needsLibs)) {
            s.jobs.update(key) { it.copy(progress = null, message = "Waiting for you to agree to Unity's terms…") }
            val answer = CompletableDeferred<Boolean>()
            _confirmRequest.value = ConfirmRequest(
                title = "Unity's player",
                text = "${game.name} runs on Unity's Android player. PortHub downloads it once from Unity " +
                    "(about ${spec.player.size / (1024 * 1024)} MB) and keeps it on this device only. " +
                    (spec.classLibs?.let {
                        "It also needs Mono's libraries from Unity's Editor: PortHub reads about ${it.download / (1024 * 1024)} MB " +
                            "of the Editor download and keeps 44 MB. "
                    } ?: "") + "It's covered by Unity's terms.",
                confirm = "Agree and download",
                url = "https://unity.com/legal/terms-of-service",
                urlLabel = "Read Unity's terms",
                result = answer,
            )
            check(answer.await()) { "Unity's terms weren't agreed to, so Unity's player wasn't downloaded" }
            s.unityPlayer.termsAccepted = true
        }
        val progress: (Float?, String) -> Unit = { p, m -> s.jobs.update(key) { it.copy(progress = p, message = m) } }
        val apk = s.unityBuilder.build(recipe, s.files.dir(game), folderName(game), progress)
        installGameApp(game, recipe, spec.packageName, apk, key)
        return "Installed ${game.name}. Its bundles and saves are in Internal storage/PortHub/${folderName(game)}"
    }

    /** Moves a macOS game's files into place, marking them complete only once all are there. */
    private suspend fun doPlaceMac(game: LibraryGame, recipe: Recipe, key: String): String {
        val spec = requireNotNull(recipe.macos)
        s.macBuilder.setPlaced(spec, false)
        val msg = doPlace(game, recipe, key)
        s.macBuilder.setPlaced(spec, true)
        return msg
    }

    /** Builds a macOS game's app ([dev.porthub.ports.MacBuilder]) and installs it; the game files are already in place. */
    private suspend fun doMacBuild(game: LibraryGame, recipe: Recipe, key: String): String {
        val spec = requireNotNull(recipe.macos)
        val progress: (Float?, String) -> Unit = { p, m -> s.jobs.update(key) { it.copy(progress = p, message = m) } }
        val apk = s.macBuilder.build(recipe, progress)
        installGameApp(game, recipe, spec.packageName, apk, key)
        return "Installed ${game.name}. Its files are in Internal storage/${spec.root}, saves in Internal storage/${spec.home}"
    }

    /** Installs a game app PortHub built and signed ([apk], deleted afterwards), replacing one signed by an earlier install. */
    private suspend fun installGameApp(game: LibraryGame, recipe: Recipe, packageName: String, apk: java.io.File, key: String) {
        try {
        // The signing key lives in this device's keystore, so a reinstalled PortHub (or one restored to a new device)
        // signs with a new key, and Android won't update the game app signed with the old one. It has to be
        // uninstalled first. Saves are in shared storage, so they're kept.
        val cert = s.unityBuilder.signingCertificate()
        if (cert != null && s.installer.signedByOtherKey(packageName, cert)) {
            s.jobs.update(key) { it.copy(progress = null, message = "Waiting for you to remove the old ${game.name} app…") }
            val answer = CompletableDeferred<Boolean>()
            _confirmRequest.value = ConfirmRequest(
                title = "Replace the old ${game.name} app",
                text = "The ${game.name} app on this device was built by an earlier PortHub install, so Android won't " +
                    "update it. Uninstall it, then PortHub installs the new one. Saves in " +
                    "Internal storage/PortHub/${folderName(game)} are kept.",
                confirm = "Uninstall the old app",
                result = answer,
            )
            check(answer.await()) { "The old ${game.name} app is still installed, so the new one couldn't be installed" }
            check(s.installer.uninstall(packageName)) { "The old ${game.name} app wasn't uninstalled" }
        }
        s.jobs.update(key) { it.copy(progress = null, message = "Confirm the install in Android's dialog…") }
        val pkg = s.installer.install(apk)
        s.installer.rememberPackage(recipe.id, pkg)
        } finally {
            // Hundreds of MB; Set up again builds a fresh one.
            apk.delete()
        }
    }

    // ------------------------------------------------------------ embedded game

    fun slimKey(recipe: Recipe) = "slim:${recipe.id}"
    private val embedPrefs get() = ctx.getSharedPreferences("embedded", android.content.Context.MODE_PRIVATE)

    /** Bytes of game inside [recipe]'s installed port app (PortHub's build with the game embedded), or 0. */
    fun embeddedBytes(recipe: Recipe): Long {
        if (recipe.embed == null) return 0
        val pkg = s.installer.knownPackage(recipe) ?: return 0
        val cert = s.unityBuilder.signingCertificate() ?: return 0
        if (!s.installer.isInstalled(pkg) || s.installer.signedByOtherKey(pkg, cert)) return 0
        return embedPrefs.getLong(recipe.id, 0)
    }

    /** Replaces the port app with the same app minus the embedded game ([dev.porthub.ports.EmbedBuilder]); its data stays. */
    fun removeEmbeddedCopy(recipe: Recipe) =
        launchJob(slimKey(recipe), "Freeing space in ${recipe.name}") { key ->
            val progress: (Float?, String) -> Unit = { p, m -> s.jobs.update(key) { it.copy(progress = p, message = m) } }
            if (!s.embedBuilder.baseApk(recipe).isFile) downloadBaseApk(recipe, key)
            val apk = s.embedBuilder.build(recipe, emptyList(), progress)
            try {
                s.jobs.update(key) { it.copy(progress = null, message = "Confirm the update in Android's dialog…") }
                s.installer.install(apk)
            } finally {
                apk.delete()
            }
            embedPrefs.edit().remove(recipe.id).apply()
            "Removed the game copy inside ${recipe.name}; the game it imported and your saves are kept"
        }

    private suspend fun downloadBaseApk(recipe: Recipe, key: String) {
        val apk = s.installer.resolve(recipe.apk)
        s.jobs.update(key) { it.copy(progress = null, message = "Downloading ${apk.fileName} ${apk.version}") }
        val file = s.installer.download(apk) { p -> s.jobs.update(key) { it.copy(progress = p) } }
        val base = s.embedBuilder.baseApk(recipe)
        file.copyTo(base, overwrite = true)
        file.delete()
    }

    /**
     * Builds [recipe]'s port app with [game] inside ([dev.porthub.ports.EmbedBuilder]) and installs it; the port
     * imports the game the first time it opens. An install of the port signed by someone else (its own release)
     * has to be uninstalled first, which deletes its data, so the player is asked.
     */
    private suspend fun doEmbedBuild(game: LibraryGame, recipe: Recipe, key: String): String {
        val spec = requireNotNull(recipe.embed)
        val plan = s.placer.plan(s.files.dir(game), recipe.data)
        check(plan.missing.isEmpty()) { "Missing ${plan.missing.joinToString()}. Is the download complete?" }
        val files = s.embedBuilder.embedded(plan, spec)
        val bytes = files.sumOf { it.first.length() }
        // The unsigned build and the signed copy exist together for a moment.
        val free = ctx.cacheDir.usableSpace
        check(free > bytes * 2 + (200L shl 20)) {
            "Needs about ${(bytes * 2) shr 30} GB free to build ${recipe.name}; there's ${free shr 30} GB"
        }
        downloadBaseApk(recipe, key)
        val pkg = requireNotNull(s.installer.packageNameOf(s.embedBuilder.baseApk(recipe))) { "Not a valid APK" }
        val progress: (Float?, String) -> Unit = { p, m -> s.jobs.update(key) { it.copy(progress = p, message = m) } }
        val apk = s.embedBuilder.build(recipe, files, progress)
        try {
            val cert = s.unityBuilder.signingCertificate()
            if (cert != null && s.installer.signedByOtherKey(pkg, cert)) {
                s.jobs.update(key) { it.copy(progress = null, message = "Waiting for you to replace ${recipe.name}…") }
                val answer = CompletableDeferred<Boolean>()
                _confirmRequest.value = ConfirmRequest(
                    title = "Replace ${recipe.name}",
                    text = "${recipe.name} is already installed from its own release, so Android won't let PortHub's " +
                        "build replace it until it's uninstalled. Uninstalling deletes its saves: if you've played, " +
                        "cancel, open it and use Backup saves first, then Import PC saves after setup.",
                    confirm = "Uninstall and continue",
                    result = answer,
                )
                check(answer.await()) { "${recipe.name} is still installed, so PortHub's build couldn't be installed" }
                check(s.installer.uninstall(pkg)) { "${recipe.name} wasn't uninstalled" }
            }
            s.jobs.update(key) { it.copy(progress = null, message = "Confirm the install in Android's dialog…") }
            s.installer.install(apk)
            s.installer.rememberPackage(recipe.id, pkg)
            embedPrefs.edit().putLong(recipe.id, bytes).apply()
        } finally {
            apk.delete()
        }
        return "Installed ${recipe.name} with ${game.name} inside; it imports the game the first time it opens" + afterPlaced(game)
    }

    fun folderName(game: LibraryGame) =
        game.name.replace(Regex("[^A-Za-z0-9 ._-]"), "").trim().ifEmpty { "Game${game.id}" }

    private suspend fun doInstall(recipe: Recipe, key: String): String {
        val apk = s.installer.resolve(recipe.apk)
        s.jobs.update(key) { it.copy(message = "Downloading ${apk.fileName} ${apk.version}") }
        val file = s.installer.download(apk) { p -> s.jobs.update(key) { it.copy(progress = p) } }
        s.jobs.update(key) { it.copy(progress = null, message = "Confirm the install in Android's dialog…") }
        val pkg = s.installer.install(file)
        s.installer.rememberPackage(recipe.id, pkg)
        file.delete()
        return "Installed $pkg"
    }

    private suspend fun doPlace(game: LibraryGame, recipe: Recipe, key: String): String {
        if (recipe.data.mode == "source") {
            // Big console dumps (Switch) are used where they are; the port's own importer reads them.
            return "Nothing to copy: pick ${game.meta["path"]} when the port asks"
        }
        val plan = s.placer.plan(s.files.dir(game), recipe.data)
        check(plan.files.isNotEmpty()) { "No files matched ${recipe.data.include}. Is the download complete?" }

        if (recipe.data.mode == "saf") {
            s.jobs.update(key) { it.copy(progress = null, message = "Choose 'Use this folder' in the picker…") }
            val request = TreeRequest(
                initialUri = recipe.data.safHint?.let(Uri::parse),
                title = recipe.name,
                result = CompletableDeferred(),
            )
            _treeRequest.value = request
            val tree = request.result.await() ?: error("No folder chosen")
            runCatching {
                ctx.contentResolver.takePersistableUriPermission(
                    tree, Intent.FLAG_GRANT_READ_URI_PERMISSION or Intent.FLAG_GRANT_WRITE_URI_PERMISSION,
                )
            }
            s.placer.copyToTree(plan, tree) { p, f -> s.jobs.update(key) { it.copy(progress = p, message = f) } }
            return warn(plan.missing) + "Copied ${plan.files.size} files" + afterPlaced(game)
        }

        val dest = s.placer.copyToShared(plan, recipe.data) { p, f ->
            s.jobs.update(key) { it.copy(progress = p, message = f) }
        }
        val extras = s.installer.resolveExtras(recipe.apk)
        for (extra in extras) {
            s.jobs.update(key) { it.copy(progress = null, message = "Downloading ${extra.fileName}") }
            s.installer.download(extra, destDir = dest) { p -> s.jobs.update(key) { it.copy(progress = p) } }
        }
        val extraNote = if (extras.isEmpty()) "" else " plus ${extras.joinToString { it.fileName }}"
        return warn(plan.missing) + "Copied ${plan.files.size} files$extraNote to ${dest.path}" + afterPlaced(game)
    }

    /**
     * The port now has its own copy, so PortHub's download is only needed to set up again: remember that,
     * and delete it at once when the player asked for that (Accounts screen).
     */
    private fun afterPlaced(game: LibraryGame): String {
        s.files.markPlaced(game)
        if (!s.files.deleteAfterSetup) return ""
        s.files.delete(game)
        return ". Deleted PortHub's download to free space"
    }

    private fun warn(missing: List<String>) =
        if (missing.isEmpty()) "" else "Missing ${missing.joinToString()}. "

    // ------------------------------------------------------------------ plumbing

    /** Runs [block] as a tracked job in the app scope (survives leaving the screen). */
    private fun launchJob(key: String, label: String, block: suspend (String) -> String) {
        if (s.jobs.isRunning(key)) return
        s.jobs.set(key, JobState(label, cancellable = true))
        WorkService.start(ctx, label)
        val job = s.appScope.launch {
            try {
                track(key, label, block)
            } catch (_: Throwable) {
                // already recorded on the job by track()
            } finally {
                WorkService.stopIfIdle(ctx)
            }
        }
        s.jobs.attach(key, job)
    }

    /**
     * Stops whatever is running for [recipe]: Set up, or a single download or build. What was downloaded so far
     * stays, so setting up again carries on from there, or the player can delete it to free the space.
     */
    fun cancel(game: LibraryGame, recipe: Recipe) {
        listOf(setupKey(recipe), downloadKey(game), apkKey(recipe), dataKey(recipe)).forEach(s.jobs::cancel)
    }

    /** Runs [block] inline, recording progress/result/error on [key]. Rethrows so chains stop. */
    private suspend fun track(key: String, label: String, block: suspend (String) -> String) {
        if (s.jobs.state.value[key]?.running != true) s.jobs.set(key, JobState(label))
        try {
            val msg = block(key)
            s.jobs.set(key, JobState(label, 1f, msg, running = false))
        } catch (t: Throwable) {
            // Steam timeouts are CancellationExceptions too, but those are retried below this and reach here
            // as other errors; a cancellation that gets this far is the player pressing Cancel.
            val cancelled = t is kotlinx.coroutines.CancellationException
            s.jobs.set(key, JobState(label, null, if (cancelled) CANCELLED else "", running = false,
                error = if (cancelled) null else t.rootMessage()))
            throw t
        }
    }

    companion object {
        const val CANCELLED = "Cancelled"

        /**
         * A best-effort recipe for a catalog port we have no hand-written recipe for:
         * install its APK and stage the full game folder for the port's own importer.
         */
        fun genericRecipe(port: CatalogPort, game: LibraryGame): Recipe? {
            // The catalog's own APK link, or else the latest release of the port's GitHub repo.
            val apk = port.apkUrl?.let { ApkSource(directUrl = it) }
                // "newest": many ports only publish pre-releases, which GitHub's "latest" skips.
                ?: port.githubRepo?.let { ApkSource(repo = it, tag = "newest", assetPattern = port.apkPattern ?: DEFAULT_APK_PATTERN) }
                ?: return null
            val folder = game.name.replace(Regex("[^A-Za-z0-9 ._-]"), "").trim().ifEmpty { "Game${game.id}" }
            val backup = game.store == Store.BACKUP
            // Switch dumps and disc images (often many GB) are used where they are.
            val inPlace = backup && (game.meta["kind"]?.startsWith("switch") == true || game.meta["kind"] == "dir" ||
                (game.meta["kind"] != "n64" && dev.porthub.store.Systems.isDisc(game.meta["system"])))
            return Recipe(
                id = "catalog-${port.id}",
                catalogId = port.id,
                name = port.title,
                game = game.name,
                steamAppIds = listOfNotNull(game.steamAppId),
                apk = apk,
                data = if (inPlace) DataSpec(mode = "source") else DataSpec(mode = "stage", target = "PortHub/$folder"),
                notes = when {
                    inPlace -> "Installs the port. Your dump stays " +
                        (game.meta["path"]?.let { "at $it" } ?: "where it is") + "; pick it when the port asks."
                    backup -> "Installs the port and copies your dump to Internal storage/PortHub/$folder. Pick it when the port asks."
                    else -> "Downloads the Windows version, installs the port and copies the game to " +
                        "Internal storage/PortHub/$folder. See the port's README for where it wants the files."
                },
            )
        }
    }
}
