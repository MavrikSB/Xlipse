// SPDX-License-Identifier: GPL-3.0-or-later

plugins {
    id("com.android.library")
}

layout.buildDirectory = rootDir.resolve("build/gradle/hidden-api")

android {
    namespace = "dev.idroid.hiddenapi"
    compileSdk = 37
    defaultConfig { minSdk = 26 }
    enableKotlin = false
    sourceSets.named("main") { java.directories.add(".") }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_1_8
        targetCompatibility = JavaVersion.VERSION_1_8
    }
}
