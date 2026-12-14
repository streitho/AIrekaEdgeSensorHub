package com.aireka.edgesensorhub

import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import java.util.Locale

@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun EdgeDashboardScreen(vm: EdgeHubViewModel) {
    val phone by vm.onePlusManager.state.collectAsStateWithLifecycle()
    val fda2 by vm.fda2Reader.state.collectAsStateWithLifecycle()
    val aiCam by vm.aiCamClient.state.collectAsStateWithLifecycle()
    val chat by vm.chatHistory.collectAsStateWithLifecycle()
    val busy by vm.isQuerying.collectAsStateWithLifecycle()

    var fda2WsUrl by remember { mutableStateOf("ws://192.168.4.1/ws") }
    var aiCamHost by remember { mutableStateOf("http://192.168.1.61") }
    var llmBaseUrl by remember { mutableStateOf("http://100.64.0.10:8080/v1") }
    var llmApiKey by remember { mutableStateOf("sk-local") }
    var llmModel by remember { mutableStateOf("default") }
    var promptText by remember { mutableStateOf("Fuse OnePlus 15R, 60GHz radar, and AIcam telemetry. If presence is detected in low light, turn on AIcam fill light.") }
    var attachVision by remember { mutableStateOf(false) }

    Scaffold(
        topBar = {
            TopAppBar(
                title = { Text("AIreka Edge Sensor & LLM Hub", fontWeight = FontWeight.Bold) }
            )
        }
    ) { padding ->
        LazyColumn(
            modifier = Modifier
                .fillMaxSize()
                .padding(padding)
                .padding(horizontal = 14.dp),
            verticalArrangement = Arrangement.spacedBy(12.dp)
        ) {
            item {
                ElevatedCard(modifier = Modifier.fillMaxWidth()) {
                    Column(Modifier.padding(14.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
                        Row(verticalAlignment = Alignment.CenterVertically) {
                            Text("OnePlus 15R Sensors", style = MaterialTheme.typography.titleMedium, modifier = Modifier.weight(1f))
                            FilterChip(
                                selected = phone.torchOn,
                                onClick = { vm.toggleTorch(!phone.torchOn) },
                                label = { Text(if (phone.torchOn) "Torch ON" else "Torch OFF") }
                            )
                        }
                        Text(
                            String.format(
                                Locale.US,
                                "Accel: [%.2f, %.2f, %.2f] m/s2 | Gyro: [%.2f, %.2f, %.2f] dps",
                                phone.accelMps2[0], phone.accelMps2[1], phone.accelMps2[2],
                                phone.gyroDps[0], phone.gyroDps[1], phone.gyroDps[2]
                            ),
                            fontFamily = FontFamily.Monospace,
                            style = MaterialTheme.typography.bodySmall
                        )
                        Text(
                            String.format(
                                Locale.US,
                                "Light: %.1f lx | CCT: %.0f K | Prox: %.1f cm | Mic: %.1f dB",
                                phone.lux, phone.colorTempK, phone.proximityCm, phone.micRmsDb
                            ),
                            fontFamily = FontFamily.Monospace,
                            style = MaterialTheme.typography.bodySmall
                        )
                        Text(
                            String.format(
                                Locale.US,
                                "GNSS: %.5f, %.5f (%.1fm) | IR Blaster: %s",
                                phone.lat, phone.lon, phone.altM,
                                if (phone.hasIrBlaster) "Ready" else "N/A"
                            ),
                            fontFamily = FontFamily.Monospace,
                            style = MaterialTheme.typography.bodySmall
                        )
                    }
                }
            }

            item {
                ElevatedCard(modifier = Modifier.fillMaxWidth()) {
                    Column(Modifier.padding(14.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
                        Row(verticalAlignment = Alignment.CenterVertically) {
                            Text("MR60FDA2 60GHz Radar", style = MaterialTheme.typography.titleMedium, modifier = Modifier.weight(1f))
                            OutlinedButton(onClick = { vm.reconnectFda2Usb() }) {
                                Text("USB-OTG")
                            }
                        }
                        Row(horizontalArrangement = Arrangement.spacedBy(8.dp), verticalAlignment = Alignment.CenterVertically) {
                            OutlinedTextField(
                                value = fda2WsUrl,
                                onValueChange = { fda2WsUrl = it },
                                label = { Text("Radar Wi-Fi WebSocket") },
                                singleLine = true,
                                modifier = Modifier.weight(1f)
                            )
                            Button(onClick = { vm.connectFda2Ws(fda2WsUrl) }) {
                                Text("WS")
                            }
                        }
                        Text("Link: ${fda2.linkMode}", style = MaterialTheme.typography.labelMedium)
                        Text(
                            String.format(
                                Locale.US,
                                "Presence: %s | Fall Alert: %s | Lux: %.0f",
                                if (fda2.humanPresence) "DETECTED" else "Clear",
                                if (fda2.fallDetected) "FALL!" else "Normal",
                                fda2.ambientLux
                            ),
                            fontFamily = FontFamily.Monospace,
                            style = MaterialTheme.typography.bodySmall
                        )
                    }
                }
            }

            item {
                ElevatedCard(modifier = Modifier.fillMaxWidth()) {
                    Column(Modifier.padding(14.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                        Row(verticalAlignment = Alignment.CenterVertically) {
                            Text("ESP32-P4-EYE (AIcam)", style = MaterialTheme.typography.titleMedium, modifier = Modifier.weight(1f))
                            FilterChip(
                                selected = aiCam.fillLightOn,
                                onClick = { vm.toggleAiCamLight(!aiCam.fillLightOn) },
                                label = { Text(if (aiCam.fillLightOn) "LED ON" else "LED OFF") }
                            )
                        }
                        Row(horizontalArrangement = Arrangement.spacedBy(8.dp), verticalAlignment = Alignment.CenterVertically) {
                            OutlinedTextField(
                                value = aiCamHost,
                                onValueChange = { aiCamHost = it },
                                label = { Text("AIcam Endpoint") },
                                singleLine = true,
                                modifier = Modifier.weight(1f)
                            )
                            Button(onClick = { vm.reconnectAiCam(aiCamHost) }) {
                                Text("Connect")
                            }
                        }
                        Text(
                            String.format(
                                Locale.US,
                                "%s | %.1f FPS | Rotary: %d | Detections: %d",
                                aiCam.statusNote, aiCam.inferenceFps, aiCam.rotaryPosition, aiCam.detections.size
                            ),
                            fontFamily = FontFamily.Monospace,
                            style = MaterialTheme.typography.bodySmall
                        )
                    }
                }
            }

            item {
                ElevatedCard(modifier = Modifier.fillMaxWidth()) {
                    Column(Modifier.padding(14.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                        Text("Standard-LLM Endpoint (OpenAI Compatible)", style = MaterialTheme.typography.titleMedium)
                        OutlinedTextField(
                            value = llmBaseUrl,
                            onValueChange = { llmBaseUrl = it },
                            label = { Text("Base URL (e.g. Tailscale llama.cpp / vLLM)") },
                            singleLine = true,
                            modifier = Modifier.fillMaxWidth()
                        )
                        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                            OutlinedTextField(
                                value = llmModel,
                                onValueChange = { llmModel = it },
                                label = { Text("Model") },
                                singleLine = true,
                                modifier = Modifier.weight(1f)
                            )
                            OutlinedTextField(
                                value = llmApiKey,
                                onValueChange = { llmApiKey = it },
                                label = { Text("API Key") },
                                singleLine = true,
                                modifier = Modifier.weight(1f)
                            )
                        }
                        OutlinedTextField(
                            value = promptText,
                            onValueChange = { promptText = it },
                            label = { Text("Prompt / Sensor Fusion Query") },
                            modifier = Modifier.fillMaxWidth(),
                            minLines = 2
                        )
                        Row(verticalAlignment = Alignment.CenterVertically) {
                            Checkbox(checked = attachVision, onCheckedChange = { attachVision = it })
                            Text("Attach Camera Frames (VLM)", style = MaterialTheme.typography.bodySmall, modifier = Modifier.weight(1f))
                            Button(
                                enabled = !busy,
                                onClick = {
                                    vm.sendPromptToLlm(promptText, llmBaseUrl, llmApiKey, llmModel, attachVision)
                                }
                            ) {
                                Text(if (busy) "Running..." else "Ask LLM")
                            }
                        }
                    }
                }
            }

            items(chat) { turn ->
                Surface(
                    tonalElevation = if (turn.role == "tool") 2.dp else 6.dp,
                    shape = MaterialTheme.shapes.medium,
                    modifier = Modifier.fillMaxWidth()
                ) {
                    Column(Modifier.padding(12.dp)) {
                        Text(turn.role.uppercase(), style = MaterialTheme.typography.labelSmall, color = MaterialTheme.colorScheme.primary)
                        Spacer(Modifier.height(4.dp))
                        Text(turn.content, style = MaterialTheme.typography.bodySmall)
                    }
                }
            }
        }
    }
}
