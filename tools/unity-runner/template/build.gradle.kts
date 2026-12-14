// PortHub's template APK for games run on Unity's Android player. PortHub ships it in its assets
// (unity/unity-template.apk); on the device UnityBuilder adds Unity's player and the game's data, renames the
// package and title, and signs the result. Nothing in it comes from Unity: UnityPlayer is compiled against a stub.
plugins { id("com.android.application") }
android {
    namespace = "dev.porthub.unityrunner"
    compileSdk = 36
    defaultConfig {
        // Placeholder, replaced per game (UnityBuilder.TEMPLATE_PACKAGE).
        applicationId = "dev.porthub.unity.template"
        minSdk = 26
        // Up to 28 so READ_EXTERNAL_STORAGE still reads the game's bundles in Internal storage/PortHub.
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
dependencies { compileOnly(project(":unity-template-stubs")) }
