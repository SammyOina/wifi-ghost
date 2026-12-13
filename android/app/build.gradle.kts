plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
}

android {
    namespace = "com.sammyoina.wifighost"
    compileSdk = 35

    defaultConfig {
        applicationId = "com.sammyoina.wifighost"
        minSdk = 26
        targetSdk = 35
        versionCode = 1
        versionName = "0.1.0"
    }
}
