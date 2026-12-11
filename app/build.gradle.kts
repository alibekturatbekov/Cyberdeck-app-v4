plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
}

android {
    namespace = "com.cyberdeck.bridge"
    compileSdk = 34

    defaultConfig {
        applicationId = "com.cyberdeck.bridge"
        minSdk = 26
        targetSdk = 34
        versionCode = 1
        versionName = "1.0"
    }

    buildTypes {
        release {
            isMinifyEnabled = false
            // подпись отладочным ключом, чтобы release-APK можно было сразу поставить на телефон
            signingConfig = signingConfigs.getByName("debug")
        }
    }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
    kotlinOptions {
        jvmTarget = "17"
    }
}
// Внешних библиотек нет намеренно: только API самой Android — меньше причин для сбоев сборки и работы.
