plugins { id("com.android.application") version "8.7.3" }
android {
    namespace = "com.libertyrecomp"
    compileSdk = 35
    defaultConfig {
        applicationId = "com.libertyrecomp.onyxgpulab"
        minSdk = 29
        targetSdk = 35
        versionCode = 1
        versionName = "0.1"
        ndk { abiFilters += "arm64-v8a" }
    }
    packaging { jniLibs { useLegacyPackaging = true } }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
}
