package com.aireka.edgesensorhub

import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import okhttp3.MediaType.Companion.toMediaType
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.RequestBody.Companion.toRequestBody
import org.json.JSONArray
import org.json.JSONObject
import java.util.concurrent.TimeUnit

class StandardLlmAgent(
    private val onePlus: OnePlusHardwareManager,
    private val fda2: Fda2UsbSerialReader,
    private val aiCam: AiCamClient
) {
    private val client = OkHttpClient.Builder()
        .connectTimeout(15, TimeUnit.SECONDS)
        .readTimeout(90, TimeUnit.SECONDS)
        .build()

    private fun buildToolSchemas(): JSONArray = JSONArray().apply {
        put(JSONObject().apply {
            put("type", "function")
            put("function", JSONObject().apply {
                put("name", "get_all_sensor_telemetry")
                put("description", "Read live telemetry from OnePlus 15R (IMU, GNSS, light, color temp, proximity, mic), MR60FDA2 60GHz mmWave radar (human presence, fall detection, BH1750 lux), and ESP32-P4-EYE running AIcam firmware (detections, FPS, rotary encoder, audio).")
                put("parameters", JSONObject().apply {
                    put("type", "object")
                    put("properties", JSONObject().apply {
                        put("device", JSONObject().apply {
                            put("type", "string")
                            put("enum", JSONArray(listOf("all", "oneplus_15r", "mmwave_fda2", "esp32_p4_eye")))
                        })
                    })
                    put("required", JSONArray(listOf("device")))
                })
            })
        })
        put(JSONObject().apply {
            put("type", "function")
            put("function", JSONObject().apply {
                put("name", "trigger_hardware_actuator")
                put("description", "Control physical actuators on connected hardware: AIcam fill light, AIcam model switch, OnePlus rear LED torch, or OnePlus IR blaster.")
                put("parameters", JSONObject().apply {
                    put("type", "object")
                    put("properties", JSONObject().apply {
                        put("device", JSONObject().apply {
                            put("type", "string")
                            put("enum", JSONArray(listOf("oneplus_15r", "esp32_p4_eye")))
                        })
                        put("command", JSONObject().apply {
                            put("type", "string")
                            put("enum", JSONArray(listOf("set_fill_light", "set_aicam_model", "set_torch", "ir_send")))
                        })
                        put("value", JSONObject().apply {
                            put("type", "string")
                            put("description", "Boolean ('true'/'false') for lights/torch, or model name for AIcam")
                        })
                    })
                    put("required", JSONArray(listOf("device", "command")))
                })
            })
        })
    }

    private suspend fun executeTool(name: String, args: JSONObject): String {
        return when (name) {
            "get_all_sensor_telemetry" -> {
                when (args.optString("device", "all")) {
                    "oneplus_15r" -> onePlus.state.value.toJson(includeFrame = false).toString()
                    "mmwave_fda2" -> fda2.state.value.toJson().toString()
                    "esp32_p4_eye" -> aiCam.state.value.toJson(includeFrame = false).toString()
                    else -> JSONObject().apply {
                        put("oneplus_15r", onePlus.state.value.toJson(includeFrame = false))
                        put("mmwave_fda2", fda2.state.value.toJson())
                        put("esp32_p4_eye_aicam", aiCam.state.value.toJson(includeFrame = false))
                    }.toString()
                }
            }
            "trigger_hardware_actuator" -> {
                val dev = args.optString("device")
                val cmd = args.optString("command")
                val valStr = args.optString("value", "true")
                val ok = when {
                    dev == "esp32_p4_eye" && cmd == "set_fill_light" -> aiCam.setFillLight(valStr.toBoolean())
                    dev == "esp32_p4_eye" && cmd == "set_aicam_model" -> aiCam.switchModel(valStr)
                    dev == "oneplus_15r" && cmd == "set_torch" -> onePlus.setTorch(valStr.toBoolean())
                    dev == "oneplus_15r" && cmd == "ir_send" -> onePlus.transmitIr()
                    else -> false
                }
                JSONObject().put("status", if (ok) "executed" else "failed").toString()
            }
            else -> JSONObject().put("error", "Unknown tool").toString()
        }
    }

    suspend fun ask(
        prompt: String,
        baseUrl: String,
        apiKey: String,
        model: String,
        includeVisionFrames: Boolean
    ): List<ChatTurn> = withContext(Dispatchers.IO) {
        val trace = mutableListOf<ChatTurn>()
        val messages = JSONArray().apply {
            put(JSONObject().apply {
                put("role", "system")
                put("content", "You are an embodied edge AI running on a OnePlus 15R with tool access to OnePlus sensors, a 60GHz MR60FDA2 mmWave radar, and an ESP32-P4-EYE running AIcam firmware.")
            })

            val userMsg = JSONObject().put("role", "user")
            if (includeVisionFrames) {
                val phoneFrame = onePlus.captureJpegBase64()
                val aiCamFrame = aiCam.state.value.latestFrameB64
                val contentBlocks = JSONArray().apply {
                    put(JSONObject().put("type", "text").put("text", prompt))
                    if (aiCamFrame != null) {
                        put(JSONObject().put("type", "image_url").put("image_url", JSONObject().put("url", "data:image/jpeg;base64,$aiCamFrame")))
                    }
                    if (phoneFrame != null) {
                        put(JSONObject().put("type", "image_url").put("image_url", JSONObject().put("url", "data:image/jpeg;base64,$phoneFrame")))
                    }
                }
                userMsg.put("content", contentBlocks)
            } else {
                userMsg.put("content", prompt)
            }
            put(userMsg)
        }

        val endpoint = "${baseUrl.trimEnd('/')}/chat/completions"

        repeat(4) {
            val payload = JSONObject().apply {
                put("model", model)
                put("messages", messages)
                put("tools", buildToolSchemas())
                put("tool_choice", "auto")
            }

            val req = Request.Builder()
                .url(endpoint)
                .addHeader("Authorization", "Bearer $apiKey")
                .post(payload.toString().toRequestBody("application/json".toMediaType()))
                .build()

            val responseJson = runCatching {
                client.newCall(req).execute().use { resp ->
                    val raw = resp.body?.string().orEmpty()
                    if (!resp.isSuccessful) error("HTTP ${resp.code}: $raw")
                    JSONObject(raw)
                }
            }.getOrElse { err ->
                trace.add(ChatTurn("assistant", "LLM Connection Error: ${err.message}"))
                return@withContext trace
            }

            val assistantMsg = responseJson.getJSONArray("choices").getJSONObject(0).getJSONObject("message")
            messages.put(assistantMsg)

            val toolCalls = assistantMsg.optJSONArray("tool_calls")
            if (toolCalls == null || toolCalls.length() == 0) {
                trace.add(ChatTurn("assistant", assistantMsg.optString("content", "(No response)")))
                return@withContext trace
            }

            for (i in 0 until toolCalls.length()) {
                val tc = toolCalls.getJSONObject(i)
                val fn = tc.getJSONObject("function")
                val fnName = fn.getString("name")
                val fnArgs = runCatching { JSONObject(fn.optString("arguments", "{}")) }.getOrDefault(JSONObject())
                val toolResult = executeTool(fnName, fnArgs)

                trace.add(ChatTurn("tool", "$fnName($fnArgs) -> $toolResult"))
                messages.put(JSONObject().apply {
                    put("role", "tool")
                    put("tool_call_id", tc.getString("id"))
                    put("content", toolResult)
                })
            }
        }

        trace
    }
}
