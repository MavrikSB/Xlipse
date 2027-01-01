// SPDX-License-Identifier: GPL-3.0-or-later

import com.android.build.api.artifact.ScopedArtifact
import com.android.build.api.variant.ScopedArtifacts
import java.util.Properties
import org.jetbrains.kotlin.gradle.dsl.JvmTarget

plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.plugin.compose")
}

val prepared = rootDir.resolve("build/apk")
val version = Properties().apply {
    providers.fileContents(layout.file(provider { prepared.resolve("version.properties") })).asText.orNull
        ?.let { load(it.reader()) }
}

layout.buildDirectory = rootDir.resolve("build/gradle/app")

android {
    namespace = "dev.idroid.panel"
    compileSdk {
        version = release(37) { minorApiLevel = 2 }
    }

    defaultConfig {
        applicationId = "dev.xlipse.panel"
        minSdk = 26
        targetSdk = 37
        versionName = version.getProperty("name", "0.0-unknown")
        versionCode = version.getProperty("code", "1").toInt()
    }

    sourceSets.named("main") {
        manifest.srcFile("AndroidManifest.xml")
        java.directories.add("src")
        kotlin.directories.add("src")
        res.directories.add("res")
        assets.directories.add("$prepared/assets")
        jniLibs.directories.add("$prepared/lib")
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_1_8
        targetCompatibility = JavaVersion.VERSION_11
    }
    buildFeatures {
        compose = true
    }

    signingConfigs.named("debug") {
        storeFile = rootDir.resolve("build/xlipse.keystore")
        storePassword = "android"
        keyAlias = "xlipse"
        keyPassword = "android"
        enableV1Signing = true
        enableV2Signing = true
        enableV3Signing = true
    }

    buildTypes.named("release") {
        signingConfig = signingConfigs["debug"]
        vcsInfo.include = false
        isMinifyEnabled = true
        proguardFiles(getDefaultProguardFile("proguard-android-optimize.txt"), "proguard.pro")
    }
    lint {
        checkOnly += "NewApi"
        fatal += "NewApi"
        lintConfig = file("lint.xml")
    }
    dependenciesInfo {
        includeInApk = false
    }

    androidResources.ignoreAssetsPattern = "!.DS_Store"

    packaging {
        jniLibs {
            useLegacyPackaging = true
            keepDebugSymbols += "**/*.so"
        }
    }
}

kotlin {
    compilerOptions.jvmTarget = JvmTarget.JVM_11
}

dependencies {
    compileOnly(project(":hidden-api"))
    implementation(fileTree("libs/runtime") { include("*.jar"); exclude("androidx-annotation-*.jar") })
    implementation(platform("androidx.compose:compose-bom:2026.12.00"))
    implementation("androidx.compose.foundation:foundation")
    implementation("androidx.activity:activity-compose:1.13.1")
    implementation("io.github.kyant0:backdrop:2.0.2")
}

abstract class HostClasses : DefaultTask() {
    @get:Classpath
    abstract val jars: ListProperty<RegularFile>

    @get:Classpath
    abstract val directories: ListProperty<Directory>

    @get:OutputDirectory
    abstract val classes: DirectoryProperty

    @get:Inject
    abstract val files: FileSystemOperations

    @get:Inject
    abstract val archives: ArchiveOperations

    @TaskAction
    fun copy() {
        files.sync {
            from(directories)
            from(jars.map { all -> all.map { archives.zipTree(it) } })
            into(classes)
        }
    }
}

androidComponents.onVariants(androidComponents.selector().withBuildType("release")) { variant ->
    val hostClasses = tasks.register<HostClasses>("hostClasses") {
        classes = prepared.resolve("classes")
    }
    variant.artifacts.forScope(ScopedArtifacts.Scope.PROJECT).use(hostClasses)
        .toGet(ScopedArtifact.CLASSES, HostClasses::jars, HostClasses::directories)
}
