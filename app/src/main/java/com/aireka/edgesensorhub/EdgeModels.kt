package com.aireka.edgesensorhub

import org.json.JSONArray
import org.json.JSONObject
import java.util.Locale

data class OnePlusTelemetry(
    val accelMps2: FloatArray = floatArrayOf(0f, 0f, 9.81f),
    val gyroDps: FloatArray = floatArrayOf(0f, 0f, 0f),
    val magUt: FloatArray = floatArrayOf(0f, 0f, 0f),
    val lux: Float = 0f,
    val colorTempK: Float = 0f,
    val proximityCm: Float = 5f,
    val micRmsDb: Float = -60f,
    val lat: Double = 0.0,
    val lon: Double = 0.0,
    val altM: Double = 0.0,
    val speedMps: Float = 0f,
    val torchOn: Boolean = false,
    val hasIrBlaster: Boolean = false,
    val latestFrameB64: String? = null
) {
    fun toJson(includeFrame: Boolean = false): JSONObject = JSONObject().apply {
        put("imu", JSONObject().apply {
            put("accel_mps2", JSONArray(accelMps2.map { String.format(Locale.US, "%.3f", it).toDouble() }))
            put("gyro_dps", JSONArray(gyroDps.map { String.format(Locale.US, "%.3f", it).toDouble() }))
            put("mag_ut", JSONArray(magUt.map { String.format(Locale.US, "%.2f", it).toDouble() }))
        })
        put("environment", JSONObject().apply {
            put("lux", lux)
            put("color_temp_k", colorTempK)
            put("proximity_cm", proximityCm)
            put("mic_rms_db", micRmsDb)
        })
        put("gnss", JSONObject().apply {
            put("lat", lat); put("lon", lon); put("alt_m", altM); put("speed_mps", speedMps)
        })
        put("torch_on", torchOn)
        put("ir_available", hasIrBlaster)
        if (includeFrame && latestFrameB64 != null) {
            put("latest_frame_b64", latestFrameB64)
        }
    }
}

data class Fda2Telemetry(
    val connected: Boolean = false,
    val linkMode: String = "Disconnected",
    val humanPresence: Boolean = false,
    val fallDetected: Boolean = false,
    val ambientLux: Float = 0f,
    val lastUpdatedMs: Long = 0L
) {
    fun toJson(): JSONObject = JSONObject().apply {
        put("connected", connected)
        put("link_mode", linkMode)
        put("human_presence", humanPresence)
        put("fall_detected", fallDetected)
        put("ambient_lux", ambientLux)
    }
}

data class AiCamDetection(
    val label: String,
    val score: Float,
    val bbox: List<Float>
)

data class AiCamTelemetry(
    val connected: Boolean = false,
    val firmware: String = "AIcam",
    val inferenceFps: Float = 0f,
    val detections: List<AiCamDetection> = emptyList(),
    val rotaryPosition: Int = 0,
    val micRmsDb: Float = -60f,
    val fillLightOn: Boolean = false,
    val latestFrameB64: String? = null,
    val statusNote: String = "Idle"
) {
    fun toJson(includeFrame: Boolean = false): JSONObject = JSONObject().apply {
        put("connected", connected)
        put("firmware", firmware)
        put("inference_fps", inferenceFps)
        put("rotary_position", rotaryPosition)
        put("mic_rms_db", micRmsDb)
        put("fill_light_on", fillLightOn)
        put("detections", JSONArray().apply {
            detections.forEach { d ->
                put(JSONObject().apply {
                    put("label", d.label)
                    put("score", d.score)
                    put("bbox", JSONArray(d.bbox))
                })
            }
        })
        if (includeFrame && latestFrameB64 != null) {
            put("latest_frame_b64", latestFrameB64)
        }
    }
}

data class ChatTurn(
    val role: String,
    val content: String
)
