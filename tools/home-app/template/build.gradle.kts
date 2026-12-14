// PortHub's template for a game's home-screen app. Games that run inside a shared runner (Rotating Art Launcher,
// PortHub's LÖVE build) have no app of their own, and some home screens (the Retroid's) only show apps, not
// shortcuts. PortHub ships this APK in its assets (home/home-template.apk); on the device HomeApps gives it the
// game's package name, title and icon, writes which runner and game to start, and signs it.
plugins { id("com.android.application") }
android {
    namespace = "dev.porthub.homeapp"
    compileSdk = 36
    defaultConfig {
        // Placeholder, replaced per game (HomeApps.TEMPLATE_PACKAGE).
        applicationId = "dev.porthub.home.template"
        minSdk = 26
        targetSdk = 36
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
