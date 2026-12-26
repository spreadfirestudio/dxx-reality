// DXX-Reality: the game app. D1X-Rebirth runs inside SDL2's SDLActivity.
//
// The native libraries (libSDL2.so, libmain.so) and SDL's Java glue are built
// beforehand by quest/scripts/build-native.sh into quest/engine/build-native/;
// this project only packages them with our activity into an APK.
//
// Two builds (release 1.0):
// - debug, the test builds (quest-build.yml): app ID
//   io.github.spreadfirestudio.dxxreality.test, named "DXX-Reality test",
//   signed with quest/debug.keystore so each installs over the last.
// - release (release-build.yml): app ID io.github.spreadfirestudio.dxxreality,
//   named "DXX-Reality", signed only with the release key, which the
//   workflow hands over in DQ_RELEASE_KEYSTORE (a file), DQ_RELEASE_STORE_PASSWORD,
//   DQ_RELEASE_KEY_ALIAS and DQ_RELEASE_KEY_PASSWORD (the store's password if
//   empty). Without them the release APK is left unsigned: it is never signed
//   with the debug key.
// Different IDs, so a test build and the release can be installed side by
// side.

plugins {
    id("com.android.application")
}

val buildNumber: String = System.getenv("GITHUB_RUN_NUMBER") ?: "0"
val buildSha: String = (System.getenv("GITHUB_SHA") ?: "local").take(7)
val goBuild = System.getenv("DQ_VR_PLATFORM") == "go"
val nativeOut = rootProject.file(if (goBuild) "build-native-go" else "build-native")

// The release's version (release-build.yml sets DQ_RELEASE_VERSION, e.g. "1.0").
val releaseVersion: String? = System.getenv("DQ_RELEASE_VERSION")?.takeIf { it.isNotBlank() }
// Its version code: minutes since 2026 began, when it was built, so that each
// release (from this repository or the public one, whose run numbers start
// again) is newer than the last and installs over it.
val releaseVersionCode: Int = ((System.currentTimeMillis() / 1000L - 1767225600L) / 60L).toInt()

val releaseKeystore: String? = System.getenv("DQ_RELEASE_KEYSTORE")?.takeIf { it.isNotBlank() }

android {
    namespace = "io.github.spreadfirestudio.dxxreality"
    compileSdk = 34

    defaultConfig {
        applicationId = "io.github.spreadfirestudio.dxxreality"
        applicationIdSuffix = if (goBuild) ".go" else ""
        minSdk = if (goBuild) 25 else 29
        targetSdk = 32
        versionCode = if (releaseVersion != null) releaseVersionCode else buildNumber.toInt().coerceAtLeast(1)
        versionName = when {
            releaseVersion == null -> "0.1.$buildNumber-$buildSha"
            releaseVersion.count { it == '.' } == 1 -> "$releaseVersion.0"	// "1.0" -> "1.0.0"
            else -> releaseVersion
        }
        manifestPlaceholders["appLabel"] = if (goBuild) "DXX-Reality Go" else "DXX-Reality"
        manifestPlaceholders["supportedDevices"] = if (goBuild) "all" else "quest2|questpro|quest3|quest3s"
        ndk {
            abiFilters += if (goBuild) "armeabi-v7a" else "arm64-v8a"
        }
        buildConfigField("boolean", "GO_BUILD", goBuild.toString())
    }

    buildFeatures {
        buildConfig = true
    }

    signingConfigs {
        // One fixed development key, so each test build installs over the last one.
        getByName("debug") {
            storeFile = rootProject.file("../debug.keystore")
            storePassword = "android"
            keyAlias = "androiddebugkey"
            keyPassword = "android"
        }
        if (releaseKeystore != null) {
            create("release") {
                storeFile = file(releaseKeystore)
                storePassword = System.getenv("DQ_RELEASE_STORE_PASSWORD")
                keyAlias = System.getenv("DQ_RELEASE_KEY_ALIAS")
                keyPassword = System.getenv("DQ_RELEASE_KEY_PASSWORD")?.takeIf { it.isNotEmpty() }
                    ?: System.getenv("DQ_RELEASE_STORE_PASSWORD")
            }
        }
    }

    buildTypes {
        getByName("debug") {
            // The default Go ".go" suffix is prepended automatically.
            applicationIdSuffix = ".test"
            manifestPlaceholders["appLabel"] = if (goBuild) "DXX-Reality Go test" else "DXX-Reality test"
            signingConfig = signingConfigs.getByName("debug")
        }
        getByName("release") {
            isDebuggable = false
            isMinifyEnabled = false
            signingConfig = if (releaseKeystore != null) signingConfigs.getByName("release") else null
        }
    }

    sourceSets {
        getByName("main") {
            java.srcDir(File(nativeOut, "sdl-java"))
            jniLibs.srcDir(File(nativeOut, "jniLibs"))
            // (build 108) the music's SoundFont, read through SDL's files
            assets.srcDir(File(nativeOut, "assets"))
        }
    }

    // (build 108) The SoundFont stored as it is, so that reading it seeks
    // rather than inflating from the start (and it is barely compressible).
    androidResources {
        noCompress += "sf2"
        noCompress += "glb"	// (build 122) the cockpit model, read as it is
    }

    // The native libraries arrive already stripped for a release
    // (build-native.sh, DQ_STRIP); left as they are.
    packaging {
        jniLibs {
            keepDebugSymbols += "**/*.so"
        }
    }

    lint {
        abortOnError = false
        checkReleaseBuilds = false
    }
}
