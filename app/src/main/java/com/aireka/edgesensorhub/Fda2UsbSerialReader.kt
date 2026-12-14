package com.aireka.edgesensorhub

import android.app.PendingIntent
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.hardware.usb.UsbConstants
import android.hardware.usb.UsbDevice
import android.hardware.usb.UsbManager
import androidx.core.content.ContextCompat
import kotlinx.coroutines.*
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.update
import okhttp3.*
import org.json.JSONObject
import java.io.ByteArrayOutputStream

class Fda2UsbSerialReader(private val context: Context) {

    private val usbManager = context.getSystemService(Context.USB_SERVICE) as UsbManager
    private val _state = MutableStateFlow(Fda2Telemetry())
    val state: StateFlow<Fda2Telemetry> = _state

    private var usbJob: Job? = null
    private var ws: WebSocket? = null
    private val okHttp = OkHttpClient()

    fun connectUsbOtg(scope: CoroutineScope) {
        usbJob?.cancel()
        val device: UsbDevice? = usbManager.deviceList.values.firstOrNull { dev ->
            dev.vendorId == 12346 || dev.vendorId == 6790 || dev.vendorId == 4292
        }
        if (device == null) {
            _state.update { it.copy(connected = false, linkMode = "No USB-OTG radar found") }
            return
        }

        if (!usbManager.hasPermission(device)) {
            val action = "com.aireka.edgesensorhub.USB_PERMISSION"
            val receiver = object : BroadcastReceiver() {
                override fun onReceive(ctx: Context?, intent: Intent?) {
                    runCatching { context.unregisterReceiver(this) }
                    if (usbManager.hasPermission(device)) {
                        connectUsbOtg(scope)
                    } else {
                        _state.update { it.copy(connected = false, linkMode = "USB permission denied") }
                    }
                }
            }
            ContextCompat.registerReceiver(
                context,
                receiver,
                IntentFilter(action),
                ContextCompat.RECEIVER_NOT_EXPORTED
            )
            val pi = PendingIntent.getBroadcast(
                context,
                0,
                Intent(action).setPackage(context.packageName),
                PendingIntent.FLAG_MUTABLE or PendingIntent.FLAG_UPDATE_CURRENT
            )
            usbManager.requestPermission(device, pi)
            _state.update { it.copy(linkMode = "Awaiting USB permission...") }
            return
        }

        usbJob = scope.launch(Dispatchers.IO) {
            val connection = usbManager.openDevice(device) ?: return@launch
            val commInterface = (0 until device.interfaceCount)
                .map { device.getInterface(it) }
                .firstOrNull { it.interfaceClass == UsbConstants.USB_CLASS_COMM }
            val dataInterface = (0 until device.interfaceCount)
                .map { device.getInterface(it) }
                .firstOrNull { it.interfaceClass == UsbConstants.USB_CLASS_CDC_DATA }
                ?: (0 until device.interfaceCount)
                    .map { device.getInterface(it) }
                    .firstOrNull { it.endpointCount >= 2 }
                ?: return@launch

            commInterface?.let { connection.claimInterface(it, true) }
            connection.claimInterface(dataInterface, true)

            val ctrlIfId = commInterface?.id ?: dataInterface.id
            val lineCoding = byteArrayOf(0x00, 0xC2.toByte(), 0x01, 0x00, 0x00, 0x00, 0x08)
            connection.controlTransfer(0x21, 0x20, 0, ctrlIfId, lineCoding, lineCoding.size, 1000)
            connection.controlTransfer(0x21, 0x22, 0x03, ctrlIfId, null, 0, 1000)

            val inEndpoint = (0 until dataInterface.endpointCount)
                .map { dataInterface.getEndpoint(it) }
                .firstOrNull { it.direction == UsbConstants.USB_DIR_IN }
                ?: return@launch

            _state.update { it.copy(connected = true, linkMode = "USB-OTG 115200bps") }

            val readBuf = ByteArray(256)
            val streamBuf = ByteArrayOutputStream()

            try {
                while (isActive) {
                    val n = connection.bulkTransfer(inEndpoint, readBuf, readBuf.size, 100)
                    if (n > 0) {
                        streamBuf.write(readBuf, 0, n)
                        parseFda2Frames(streamBuf)
                    }
                }
            } finally {
                connection.releaseInterface(dataInterface)
                commInterface?.let { connection.releaseInterface(it) }
                connection.close()
                _state.update { it.copy(connected = false, linkMode = "USB Disconnected") }
            }
        }
    }

    fun connectWebSocket(wsUrl: String) {
        ws?.cancel()
        val req = Request.Builder().url(wsUrl).build()
        ws = okHttp.newWebSocket(req, object : WebSocketListener() {
            override fun onOpen(webSocket: WebSocket, response: Response) {
                _state.update { it.copy(connected = true, linkMode = "Wi-Fi WS") }
            }

            override fun onMessage(webSocket: WebSocket, text: String) {
                runCatching {
                    val obj = JSONObject(text)
                    _state.update {
                        it.copy(
                            humanPresence = obj.optBoolean("human_presence", it.humanPresence),
                            fallDetected = obj.optBoolean("fall_detected", it.fallDetected),
                            ambientLux = obj.optDouble("ambient_lux", it.ambientLux.toDouble()).toFloat(),
                            lastUpdatedMs = System.currentTimeMillis()
                        )
                    }
                }
            }

            override fun onFailure(webSocket: WebSocket, t: Throwable, response: Response?) {
                _state.update { it.copy(connected = false, linkMode = "WS Error: ${t.message}") }
            }
        })
    }

    private fun parseFda2Frames(buffer: ByteArrayOutputStream) {
        val bytes = buffer.toByteArray()
        var idx = 0
        while (idx + 9 <= bytes.size) {
            if (bytes[idx] == 0x53.toByte() && bytes[idx + 1] == 0x59.toByte()) {
                val ctrl = bytes[idx + 2].toInt() and 0xFF
                val cmd = bytes[idx + 3].toInt() and 0xFF
                val dataLen = ((bytes[idx + 4].toInt() and 0xFF) shl 8) or (bytes[idx + 5].toInt() and 0xFF)
                val frameLen = 6 + dataLen + 3
                if (idx + frameLen > bytes.size) break

                when {
                    ctrl == 0x80 && cmd == 0x01 && dataLen >= 1 -> {
                        val present = (bytes[idx + 6].toInt() and 0xFF) != 0
                        _state.update { it.copy(humanPresence = present, lastUpdatedMs = System.currentTimeMillis()) }
                    }
                    ctrl == 0x83 && cmd == 0x01 && dataLen >= 1 -> {
                        val fall = (bytes[idx + 6].toInt() and 0xFF) != 0
                        _state.update { it.copy(fallDetected = fall, lastUpdatedMs = System.currentTimeMillis()) }
                    }
                    ctrl == 0x84 && cmd == 0x01 && dataLen >= 2 -> {
                        val lux = (((bytes[idx + 6].toInt() and 0xFF) shl 8) or (bytes[idx + 7].toInt() and 0xFF)).toFloat()
                        _state.update { it.copy(ambientLux = lux, lastUpdatedMs = System.currentTimeMillis()) }
                    }
                }
                idx += frameLen
            } else {
                idx++
            }
        }
        buffer.reset()
        if (idx < bytes.size) {
            buffer.write(bytes, idx, bytes.size - idx)
        }
    }
}
