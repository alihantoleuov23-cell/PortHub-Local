// Compile-only stub of Unity's UnityPlayer for the template (see UnityPlayer.java). An Android library so it can see
// the Android classes it extends; nothing from it is packaged.
plugins { id("com.android.library") }
android {
    namespace = "com.unity3d.player.stub"
    compileSdk = 36
    defaultConfig { minSdk = 26 }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
}
