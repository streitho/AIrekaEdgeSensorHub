# AIreka Edge Sensor & LLM Hub (Android)

Android Jetpack Compose project built for the **OnePlus 15R** integrating:
- **OnePlus 15R Local Sensors & Actuators**: Accelerometer, Gyroscope, Magnetometer, Ambient Light, Color Temperature, Proximity, GNSS, Microphone RMS dB, CameraX snapshot capture, Rear LED Torch, and Consumer IR Blaster.
- **Sipeed / Seeed MR60FDA2 60 GHz mmWave Radar**: Native USB-OTG CDC-ACM serial binary parser (`0x53 0x59` protocol) and WebSocket client for human presence, fall detection, and BH1750 lux.
- **ESP32-P4-EYE (`AIcam` firmware)**: HTTP polling client for `/api/detections` and `/capture`, plus `/control` LED fill-light and `/api/model` switching.
- **Standard-LLM Tool-Calling Client**: OpenAI-compatible `v1/chat/completions` loop supporting `get_all_sensor_telemetry`, `trigger_hardware_actuator`, and multimodal VLM image attachments.

## Building the APK

### Option 1: Command Line + ADB (Linux / macOS / Termux)
Requires JDK 17, Android SDK (`ANDROID_HOME` set with `platforms;android-36` and `build-tools;35.0.0`), and Gradle 8.11.1+:
```bash
chmod +x build_and_install.sh
./build_and_install.sh
```
The compiled debug APK is written to `app/build/outputs/apk/debug/app-debug.apk`.

### Option 2: Zero-Setup Cloud APK Build (GitHub Actions)
Push this folder to a GitHub repository. The included `.github/workflows/build-apk.yml` workflow automatically compiles `app-debug.apk` on Ubuntu with JDK 17 + Gradle 8.11.1 and publishes `AIrekaEdgeSensorHub-debug-apk` under **Actions -> Artifacts**.

### Option 3: Android Studio
1. Extract `AIrekaEdgeSensorHub-buildable.zip` and open the `AIrekaEdgeSensorHub` directory in **Android Studio**.
2. Let Gradle sync complete, select your OnePlus 15R target, and click **Run** (or **Build -> Build Bundle(s) / APK(s) -> Build APK(s)**).
