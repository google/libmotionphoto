# Motion Photo Sample Application

This project is a sample Android application demonstrating the usage of `libmotionphoto` library to build, validate, and extract Google Motion Photos, with support for 3P formats (via C++ Metadata Engine and plugins).

## Prerequisites

To build the project, you need:

- Android SDK (installed with Android Studio)
- Android NDK (version 25.1.8937393 or compatible)
- CMake (version 3.22.1 or compatible)

## Build Instructions

Before building the Android app, you must build the pre-requisite native dependencies (Abseil and Protobuf) for Android.

### 1. Build Native Dependencies

Set the `ANDROID_NDK_HOME` environment variable to your Android NDK path, and run the dependency build script (relative to this directory):

```bash
export ANDROID_NDK_HOME=/path/to/your/Android/Sdk/ndk/25.1.8937393
../external/build_deps_android.sh
```

This will build Abseil and Protobuf for `arm64-v8a` and install them under `external/install_arm64-v8a/`.

For read-only Lite builds, also build the size-optimized dependencies
(`-Oz`, ThinLTO, hidden visibility) into `external/install_lite_arm64-v8a/`:

```bash
../external/build_deps_android.sh lite
```

Full builds always use the default dependencies under `external/install_arm64-v8a/`.
The Lite archives contain ThinLTO bitcode, so build them with an NDK no newer
than the `ndkVersion` in `lib/android/build.gradle` (26.1.10909125).
The same Lite archives link cleanly with both `ANDROID_STL=c++_static` and
`ANDROID_STL=c++_shared` (in `c++_shared` builds, CMake automatically omits the
static `libc++abi` `__cxa_demangle` stub). You can override defaults via
`ANDROID_ABI`, `ANDROID_MIN_SDK`, and `ANDROID_STL` environment variables.

### 2. Build the Android App

You can build the app using Gradle from the command line or import the `android/` directory into Android Studio.

To build from the command line (from the `android/` directory):

```bash
cd ..
./gradlew assembleDebug
```

This will compile the JNI library (using the prebuilt dependencies) and package the APK under `android/app/build/outputs/apk/debug/app-debug.apk`.

To build the read-only Lite JNI variant (`LIBMOTIONPHOTO_JNI_LITE=ON`, detection + metadata/offset/AGTM extraction + validation only):

```bash
./gradlew assembleRelease -Plibmotionphoto.jniLite=true
```

Lite Gradle builds automatically use `external/install_lite_arm64-v8a/` when present and otherwise fall back to `external/install_arm64-v8a/`.

### 3. Install the App

Install the APK to your connected device using `adb`:

```bash
adb install -r android/app/build/outputs/apk/debug/app-debug.apk
```

## Running the Demo

The app contains three main workflows:

1.  **Capture Demo**: Demonstrates live simultaneous camera capture with
    dual-surface rendering (TextureView preview + MediaCodec HEVC video
    encoder + AudioRecord AAC audio encoder). Maintains a pre-allocated reusable
    memory buffer pool (`ByteArrayPool`) to buffer $[T-3\text{s}, T+3\text{s}]$
    video and audio packets with zero GC allocation during continuous capture.
2.  **Creator Flow**: Allows you to combine a JPEG photo and an MP4 video into a
    valid Google Motion Photo. You can select your own files or use the "Use
    Default" buttons (which use assets packaged in the app).
3.  **Extractor Flow**: Allows you to parse and extract files from a Motion
    Photo.
    *   **3P Support Switch**: Turn "Disable 3P Plugins" OFF to enable the `Example.Oem` plugin, which detects and extracts video from 3P format files (e.g. `sample.jpg` renamed to `example.oem`).
    *   Clicking on parsed metadata blocks in the "Metadata" tab will show the decoded JSON representation of the block payload.
