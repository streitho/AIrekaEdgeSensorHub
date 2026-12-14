package com.aireka.edgesensorhub

import android.app.Application
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.LifecycleOwner
import androidx.lifecycle.viewModelScope
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.launch

class EdgeHubViewModel(app: Application) : AndroidViewModel(app) {
    val onePlusManager = OnePlusHardwareManager(app)
    val fda2Reader = Fda2UsbSerialReader(app)
    val aiCamClient = AiCamClient()
    private val llmAgent = StandardLlmAgent(onePlusManager, fda2Reader, aiCamClient)

    private val _chatHistory = MutableStateFlow<List<ChatTurn>>(emptyList())
    val chatHistory: StateFlow<List<ChatTurn>> = _chatHistory.asStateFlow()

    private val _isQuerying = MutableStateFlow(false)
    val isQuerying: StateFlow<Boolean> = _isQuerying.asStateFlow()

    fun startHardware(lifecycleOwner: LifecycleOwner, aiCamUrl: String) {
        onePlusManager.startAllSensors(viewModelScope, lifecycleOwner)
        fda2Reader.connectUsbOtg(viewModelScope)
        aiCamClient.startPolling(viewModelScope, aiCamUrl)
    }

    fun reconnectFda2Usb() = fda2Reader.connectUsbOtg(viewModelScope)
    fun connectFda2Ws(url: String) = fda2Reader.connectWebSocket(url)
    fun reconnectAiCam(url: String) = aiCamClient.startPolling(viewModelScope, url)
    fun toggleTorch(on: Boolean) { onePlusManager.setTorch(on) }
    fun toggleAiCamLight(on: Boolean) { viewModelScope.launch { aiCamClient.setFillLight(on) } }

    fun sendPromptToLlm(
        prompt: String,
        llmBaseUrl: String,
        apiKey: String,
        model: String,
        includeVision: Boolean
    ) {
        if (prompt.isBlank() || _isQuerying.value) return
        _chatHistory.value = _chatHistory.value + ChatTurn("user", prompt)
        _isQuerying.value = true

        viewModelScope.launch {
            val turns = llmAgent.ask(prompt, llmBaseUrl, apiKey, model, includeVision)
            _chatHistory.value = _chatHistory.value + turns
            _isQuerying.value = false
        }
    }

    override fun onCleared() {
        onePlusManager.stopAllSensors()
        aiCamClient.stopPolling()
        super.onCleared()
    }
}
