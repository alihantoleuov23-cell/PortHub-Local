plugins { id("com.android.application") }
android {
    namespace = "dev.porthub.unitytest"
    compileSdk = 36
    defaultConfig {
        // -PappId=... -PappLabel=... give each game its own install on the device
        applicationId = (project.findProperty("appId") as String?) ?: "dev.porthub.unitytest"
        manifestPlaceholders["appLabel"] = (project.findProperty("appLabel") as String?) ?: "Unity test"
        // Unity command-line options, e.g. -PunityArgs=-force-gles30
        manifestPlaceholders["unityArgs"] = (project.findProperty("unityArgs") as String?) ?: " "
        // Shared-storage saves folder, the same path as the patcher's PATCH_PERSISTENT, e.g.
        // -PsavesDir=/storage/emulated/0/PortHub/Stacklands/Saves
        manifestPlaceholders["savesDir"] = (project.findProperty("savesDir") as String?) ?: " "
        // Unity 2017's res/ has drawable/app_icon, later versions mipmap-*/app_icon
        val mipmapIcon = file("src/main/res").listFiles()?.any { it.name.startsWith("mipmap") && it.listFiles()?.any { f -> f.name.startsWith("app_icon.") } == true } == true
        manifestPlaceholders["appIcon"] = if (mipmapIcon) "@mipmap/app_icon" else "@drawable/app_icon"
        minSdk = 26
        targetSdk = 28
        versionCode = 1
        versionName = "0.1"
        ndk { abiFilters += "armeabi-v7a" }
    }
    sourceSets { getByName("main") { java.srcDir("src/porthub/java") } }
    androidResources { noCompress += listOf(".unity3d", ".ress", ".resource", ".obb", ".resS", ".assets", ".dll", ".bnk", "") }
    packaging { jniLibs { useLegacyPackaging = true } }
    buildTypes { getByName("debug") { isMinifyEnabled = false } }
    lint { abortOnError = false; checkReleaseBuilds = false }
}
dependencies { implementation(files("libs/unity-classes.jar")) }
