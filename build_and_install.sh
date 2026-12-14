#!/usr/bin/env bash
set -euo pipefail

echo "=== Building AIrekaEdgeSensorHub Debug APK ==="
GRADLE_EXTRA_ARGS=()
if [ -x "/data/data/com.termux/files/usr/bin/aapt2" ]; then
    GRADLE_EXTRA_ARGS+=("-Pandroid.aapt2FromMavenOverride=/data/data/com.termux/files/usr/bin/aapt2")
fi

if [ -x "./gradlew" ]; then
    ./gradlew assembleDebug --no-daemon "${GRADLE_EXTRA_ARGS[@]}"
elif command -v gradle >/dev/null 2>&1; then
    gradle wrapper --gradle-version 8.11.1
    ./gradlew assembleDebug --no-daemon "${GRADLE_EXTRA_ARGS[@]}"
else
    echo "Error: Neither ./gradlew nor system 'gradle' found. Install Gradle 8.11.1+ or open this folder in Android Studio."
    exit 1
fi

APK_PATH="app/build/outputs/apk/debug/app-debug.apk"
echo "Built APK: $APK_PATH"

ADB_BIN=""
if command -v adb >/dev/null 2>&1; then
    ADB_BIN="$(command -v adb)"
elif [ -x "$HOME/android-sdk/platform-tools/adb" ]; then
    ADB_BIN="$HOME/android-sdk/platform-tools/adb"
fi

if [ -n "$ADB_BIN" ] && "$ADB_BIN" get-state >/dev/null 2>&1; then
    echo "=== Installing APK on connected Android device via ADB ==="
    "$ADB_BIN" install -r "$APK_PATH"
    "$ADB_BIN" shell am start -n com.aireka.edgesensorhub/.MainActivity
    echo "Launched AIreka Edge Hub on device."
else
    if [ -d "$HOME/storage/downloads" ]; then
        cp -f "$APK_PATH" "$HOME/storage/downloads/AIrekaEdgeSensorHub-debug.apk"
        echo "Copied APK to Downloads: ~/storage/downloads/AIrekaEdgeSensorHub-debug.apk"
    fi
    echo "No active ADB device detected. Install from Downloads or run: adb install -r $APK_PATH"
fi
