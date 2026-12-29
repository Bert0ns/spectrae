// Spectrae Android app: SDLActivity (SDL3 Java sources from the shared dependency cache), a small
// Kotlin capture layer, and the native host built from the repository's root CMakeLists.txt.
plugins {
    id("com.android.application")
}

val sdl3Version = "3.2.30"
// Parallel native compile and link jobs (./x android passes its throttled count).
val nativeJobs: String = providers.gradleProperty("spectrae.jobs").orElse("2").get()
val depsCache: String = providers.gradleProperty("spectrae.depsCache")
    .orElse(providers.environmentVariable("SPECTRAE_DEPS_CACHE"))
    .orElse(System.getProperty("user.home") + "/.cache/spectrae-deps")
    .get()
// The same source tree CMake's FetchContent uses for libSDL3.so, so the Java and native halves of
// SDL always match. ./x android downloads it when it is missing.
val sdl3Java = file("$depsCache/sdl3-$sdl3Version-src/android-project/app/src/main/java")
if (!sdl3Java.isDirectory) {
    throw GradleException("SDL3 $sdl3Version Java sources not found at $sdl3Java; run ./x android")
}

android {
    namespace = "io.github.bert0ns.spectrae"
    compileSdk = 36
    ndkVersion = "27.1.12297006"

    defaultConfig {
        applicationId = "io.github.bert0ns.spectrae"
        minSdk = 28
        targetSdk = 36
        // ./x android --release --tag passes both from the release tag. A debug build gets only the
        // name, from cmake/BuildVersion.cmake.
        val releaseCode = providers.gradleProperty("spectrae.versionCode").orNull
        versionCode = releaseCode?.toInt() ?: 1
        versionName = providers.gradleProperty("spectrae.versionName").orElse("unknown").get()
        ndk {
            abiFilters += "arm64-v8a"
        }
        externalNativeBuild {
            cmake {
                arguments += listOf(
                    "-DANDROID_STL=c++_static",
                    // 16 KB LOAD alignment for Android 15+ devices (NDK 27 still defaults to 4 KB).
                    "-DANDROID_SUPPORT_FLEXIBLE_PAGE_SIZES=ON",
                    "-DSPECTRAE_BUILD_TESTS=OFF",
                    "-DSPECTRAE_ENABLE_PROJECTM=ON",
                    "-DSPECTRAE_ENABLE_HEADLESS_EGL=ON",
                    "-DSPECTRAE_DEPS_CACHE=$depsCache",
                    "-DCMAKE_JOB_POOLS=spectrae=$nativeJobs",
                    "-DCMAKE_JOB_POOL_COMPILE=spectrae",
                    "-DCMAKE_JOB_POOL_LINK=spectrae",
                )
                if (releaseCode != null) {
                    // Not for a debug build, whose name changes with every commit: a new argument
                    // configures CMake again, and the native build finds the same name itself.
                    arguments += "-DSPECTRAE_RELEASE_VERSION=$versionName"
                }
                targets += listOf("spectrae_android", "SDL3-shared", "projectM")
            }
        }
    }

    buildTypes {
        debug {
            // Keep the APK debuggable while optimizing native code like a shipped build, so
            // ./x hw phone measures real performance instead of unoptimized Debug code (#286).
            externalNativeBuild {
                cmake {
                    arguments += "-DCMAKE_BUILD_TYPE=RelWithDebInfo"
                }
            }
        }
        release {
            // SDL and the capture bridge are reached from native code by name.
            isMinifyEnabled = false
            // The app bundle carries these, so Play can symbolize native crash reports.
            ndk {
                debugSymbolLevel = "FULL"
            }
        }
    }

    externalNativeBuild {
        cmake {
            // The root project needs CMake 3.25+; ./x android points cmake.dir in local.properties
            // at a new enough CMake when the SDK only has 3.22.
            path = file("../../../CMakeLists.txt")
        }
    }

    sourceSets {
        getByName("main") {
            java.directories.add(sdl3Java.path)
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    lint {
        abortOnError = false
    }
}
