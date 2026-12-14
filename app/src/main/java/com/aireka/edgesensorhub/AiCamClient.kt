package com.aireka.edgesensorhub

import android.util.Base64
import kotlinx.coroutines.*
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.update
import okhttp3.MediaType.Companion.toMediaType
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.RequestBody.Companion.toRequestBody
import org.json.JSONObject
import java.util.concurrent.TimeUnit

class AiCamClient {

    private val http = OkHttpClient.Builder()
        .connectTimeout(2, TimeUnit.SECONDS)
        .readTimeout(3, TimeUnit.SECONDS)
        .build()

    private val _state = MutableStateFlow(AiCamTelemetry())
    val state: StateFlow<AiCamTelemetry> = _state

    private var pollJob: Job? = null
    private var baseUrl: String = "http://192.168.1.61"

    fun startPolling(scope: CoroutineScope, hostUrl: String) {
        baseUrl = hostUrl.trimEnd('/')
        pollJob?.cancel()
        pollJob = scope.launch(Dispatchers.IO) {
            while (isActive) {
                fetchOnce()
                delay(350L)
            }
        }
    }

    fun stopPolling() {
        pollJob?.cancel()
        _state.update { it.copy(connected = false, statusNote = "Stopped") }
    }

    private fun fetchOnce() {
        runCatching {
            val detReq = Request.Builder().url("$baseUrl/api/detections").get().build()
            val detJson = http.newCall(detReq).execute().use { resp ->
                if (!resp.isSuccessful) error("HTTP ${resp.code}")
                JSONObject(resp.body?.string().orEmpty())
            }

            val imgReq = Request.Builder().url("$baseUrl/capture").get().build()
            val jpegB64 = runCatching {
                http.newCall(imgReq).execute().use { resp ->
                    if (resp.isSuccessful) {
                        resp.body?.bytes()?.let { Base64.encodeToString(it, Base64.NO_WRAP) }
                    } else null
                }
            }.getOrNull()

            val detArray = detJson.optJSONArray("detections")
                ?: detJson.optJSONArray("objects")
                ?: detJson.optJSONArray("results")

            val parsedDets = buildList {
                if (detArray != null) {
                    for (i in 0 until detArray.length()) {
                        val obj = detArray.getJSONObject(i)
                        val label = obj.optString("label", obj.optString("class", "object"))
                        val score = obj.optDouble("score", obj.optDouble("confidence", 0.0)).toFloat()
                        val boxArr = obj.optJSONArray("bbox") ?: obj.optJSONArray("box")
                        val box = buildList {
                            if (boxArr != null) {
                                for (j in 0 until boxArr.length()) add(boxArr.optDouble(j, 0.0).toFloat())
                            }
                        }
                        add(AiCamDetection(label = label, score = score, bbox = box))
                    }
                }
            }

            _state.update {
                it.copy(
                    connected = true,
                    firmware = "AIcam",
                    inferenceFps = detJson.optDouble("fps", detJson.optDouble("inference_fps", 0.0)).toFloat(),
                    detections = parsedDets,
                    rotaryPosition = detJson.optInt("rotary_position", detJson.optInt("encoder", it.rotaryPosition)),
                    micRmsDb = detJson.optDouble("mic_rms_db", detJson.optDouble("audio_db", it.micRmsDb.toDouble())).toFloat(),
                    fillLightOn = detJson.optBoolean("fill_light_on", detJson.optBoolean("led", it.fillLightOn)),
                    latestFrameB64 = jpegB64 ?: it.latestFrameB64,
                    statusNote = "AIcam Online"
                )
            }
        }.onFailure { err ->
            _state.update { it.copy(connected = false, statusNote = "AIcam Offline: ${err.message}") }
        }
    }

    suspend fun setFillLight(on: Boolean): Boolean = withContext(Dispatchers.IO) {
        val intensity = if (on) 255 else 0
        val req = Request.Builder()
            .url("$baseUrl/control?var=led_intensity&val=$intensity")
            .get()
            .build()
        runCatching {
            http.newCall(req).execute().use { resp ->
                if (resp.isSuccessful) {
                    _state.update { it.copy(fillLightOn = on) }
                    true
                } else false
            }
        }.getOrDefault(false)
    }

    suspend fun switchModel(modelName: String): Boolean = withContext(Dispatchers.IO) {
        val body = JSONObject().put("model", modelName).toString()
            .toRequestBody("application/json".toMediaType())
        val req = Request.Builder().url("$baseUrl/api/model").post(body).build()
        runCatching { http.newCall(req).execute().use { it.isSuccessful } }.getOrDefault(false)
    }
}
