#!/usr/bin/env bash
set -euo pipefail

echo "=== Building AIrekaEdgeSensorHub Debug APK ==="
if [ -x "./gradlew" ]; then
    ./gradlew assembleDebug --no-daemon
elif command -v gradle >/dev/null 2>&1; then
    gradle wrapper --gradle-version 8.11.1
    ./gradlew assembleDebug --no-daemon
else
    echo "Error: Neither ./gradlew nor system 'gradle' found. Install Gradle 8.11.1+ or open this folder in Android Studio."
    exit 1
fi

APK_PATH="app/build/outputs/apk/debug/app-debug.apk"
echo "Built APK: $APK_PATH"

if command -v adb >/dev/null 2>&1 && adb get-state >/dev/null 2>&1; then
    echo "=== Installing APK on connected Android device via ADB ==="
    adb install -r "$APK_PATH"
    adb shell am start -n com.aireka.edgesensorhub/.MainActivity
    echo "Launched AIreka Edge Hub on device."
else
    echo "No active ADB device detected. Install manually with: adb install -r $APK_PATH"
fi
