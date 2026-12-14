// PortHub's template APK for games run by its macOS runner. PortHub ships it in its assets (macos/macos-template.apk);
// on the device MacBuilder adds the runner library, gives it the game's package name and title, and signs it.
plugins { id("com.android.application") }
android {
    namespace = "dev.porthub.macosrunner"
    compileSdk = 36
    defaultConfig {
        // Placeholder, replaced per game (MacBuilder.TEMPLATE_PACKAGE).
        applicationId = "dev.porthub.macos.template"
        minSdk = 30
        // Up to 28 so READ_EXTERNAL_STORAGE still reads the game's files in Internal storage/PortHub.
        targetSdk = 28
        versionCode = 1
        versionName = "1.0"
    }
    sourceSets["main"].apply {
        manifest.srcFile("AndroidManifest.xml")
        java.srcDirs("java")
        res.srcDirs("res")
    }
    buildTypes { getByName("release") { isMinifyEnabled = false } }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
    lint { abortOnError = false; checkReleaseBuilds = false }
}
