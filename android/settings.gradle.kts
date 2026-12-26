// The LAS Recomp Android app (android/app). Build: android/deps/build_deps.sh once, then ./gradlew assembleDebug here.
// Google's copy of Maven Central comes first: Central itself often answers GitHub's runners with 429 (too many
// requests). Anything the copy lacks still comes from Central.
pluginManagement {
    repositories {
        google()
        maven("https://maven-central.storage-download.googleapis.com/maven2")
        mavenCentral()
        gradlePluginPortal()
    }
}

dependencyResolutionManagement {
    repositories {
        google()
        maven("https://maven-central.storage-download.googleapis.com/maven2")
        mavenCentral()
    }
}

rootProject.name = "LASRecomp"
include(":app")
