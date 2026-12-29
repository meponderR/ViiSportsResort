// ViiSports for Meta Quest (standalone, Android arm64, pure Vulkan + OpenXR).
//
// Unlike the reference MKW port (refs/Wiicompiled_VR/android), this is a personal sideload: the
// game library (libmain.so, the WiiCompiled product built from build/generated) travels inside the
// debug APK, and there is no launcher. The extracted disc, Config.toml, NAND saves and the IPL fonts
// are pushed separately with adb (tools/quest_build.ps1) to
// /sdcard/Android/data/org.viisports.quest/files/ViiSportsResort.

plugins {
    id("com.android.application")
}

val repoRoot = rootProject.file("../..").canonicalFile
fun cmakePath(f: File) = f.canonicalPath.replace('\\', '/')

// For tools/quest_kit.py: an empty stand-in for the game, in folders apart from the real build's.
val withoutGame = providers.gradleProperty("vsWithoutGame").isPresent
if (withoutGame) {
    layout.buildDirectory = File(repoRoot, "build/quest-kit/app")
}

// Translator output (build_shards/shards.cmake, data_sections_init*, RuntimeConfig.h).
val generatedDir = providers.gradleProperty("vsGeneratedDir").orNull?.let(::File)
    ?: File(repoRoot, "build/generated")
// Patched Dawn for Android arm64 (tools/build_dawn_quest.ps1).
val questDawnDir = providers.gradleProperty("vsQuestDawnDir").orNull?.let(::File)
    ?: File(repoRoot, "tools/dawn-quest")

// Read-only runtime resources, unpacked by QuestActivity into private storage on first launch;
// MKW_ANDROID_RESOURCES_DIR then stands in for the executable directory.
val runtimeResources = layout.buildDirectory.dir("generated/assets/runtimeResources")
val prepareRuntimeResources by tasks.registering(Copy::class) {
    val assets = File(repoRoot, "src/runtime/assets")
    from(File(assets, "wii")) { into("runtime_resources/wii_bootstrap") }
    from(File(assets, "dsp/dsp_coef.bin")) { into("runtime_resources") }
    from(File(assets, "pipeline/initial_pipeline_cache.db")) { into("runtime_resources") }
    from(File(assets, "certs/cacert.pem")) { into("runtime_resources") }
    from(File(assets, "vr_callouts")) { into("vr_callouts") }
    // IPL ROM fonts (resort_ipl_rom.cpp: looked up next to the executable): Dolphin's freely
    // licensed replacements, staged next to the PC build's ViiSportsResort.exe.
    if (!withoutGame) {
        from(File(repoRoot, "build/out")) {
            include("font_western.bin", "font_japanese.bin")
            into("runtime_resources")
        }
    }
    into(runtimeResources)
}

android {
    namespace = "org.viisports.quest"
    compileSdk = 36
    ndkVersion = "29.0.14206865"

    defaultConfig {
        applicationId = "org.viisports.quest"
        minSdk = 29
        targetSdk = 34
        versionCode = 2
        versionName = "0.1.1"

        ndk {
            abiFilters += "arm64-v8a"
        }
        externalNativeBuild {
            cmake {
                targets += "WiiCompiled"
                arguments += listOf(
                    "-DANDROID_STL=c++_shared",
                    "-DANDROID_PLATFORM=android-29",
                    "-DVS_WITHOUT_GAME=${if (withoutGame) "ON" else "OFF"}",
                    "-DVS_REPO_ROOT=${cmakePath(repoRoot)}",
                    "-DMKW_GENERATED_DIR=${cmakePath(generatedDir)}",
                    "-DVS_QUEST_DAWN_PACKAGE_DIR=${cmakePath(questDawnDir)}",
                    // Quest 2/3/3S/Pro (Snapdragon XR2 and newer).
                    "-DMKW_ANDROID_CPU=cortex-a77",
                    // Each translated file needs gigabytes of memory to compile.
                    "-DMKW_TRANSLATED_COMPILE_JOBS=${providers.gradleProperty("vsJobs").orNull ?: "8"}",
                )
            }
        }
    }

    buildTypes {
        // Translated PowerPC is always compiled Release (src/android/app/src/main/cpp/CMakeLists.txt);
        // the debug build type only means debug signing.
        getByName("debug") {
            isJniDebuggable = false
        }
    }

    externalNativeBuild {
        cmake {
            // aurora-main needs CMake 3.25+; the SDK's CMake 4.1.2 is installed.
            path = file("src/main/cpp/CMakeLists.txt")
            version = "4.1.2"
            if (withoutGame) {
                buildStagingDirectory = File(repoRoot, "build/quest-kit/cxx")
            }
        }
    }

    buildFeatures {
        prefab = true
        buildConfig = true
    }

    sourceSets.named("main") {
        assets.srcDir(runtimeResources)
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
    packaging {
        jniLibs {
            useLegacyPackaging = false
        }
    }
    lint {
        abortOnError = false
        checkReleaseBuilds = false
    }
}

tasks.named("preBuild") {
    dependsOn(prepareRuntimeResources)
}

dependencies {
    // SDLActivity and libSDL3.so (from SDL3-devel-3.4.4-android.zip).
    implementation(files("libs/SDL3-3.4.4.aar"))
}
