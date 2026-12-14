package com.aireka.edgesensorhub

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.hardware.*
import android.hardware.camera2.CameraCharacteristics
import android.hardware.camera2.CameraManager
import android.location.LocationListener
import android.location.LocationManager
import android.media.AudioFormat
import android.media.AudioRecord
import android.media.MediaRecorder
import android.util.Base64
import androidx.camera.core.CameraSelector
import androidx.camera.core.ImageCapture
import androidx.camera.core.ImageCaptureException
import androidx.camera.core.ImageProxy
import androidx.camera.lifecycle.ProcessCameraProvider
import androidx.core.content.ContextCompat
import androidx.lifecycle.LifecycleOwner
import kotlinx.coroutines.*
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.update
import java.io.ByteArrayOutputStream
import kotlin.coroutines.resume
import kotlin.math.log10
import kotlin.math.sqrt

class OnePlusHardwareManager(private val context: Context) : SensorEventListener {

    private val sensorManager = context.getSystemService(Context.SENSOR_SERVICE) as SensorManager
    private val locationManager = context.getSystemService(Context.LOCATION_SERVICE) as LocationManager
    private val cameraManager = context.getSystemService(Context.CAMERA_SERVICE) as CameraManager
    private val irManager = context.getSystemService(Context.CONSUMER_IR_SERVICE) as? ConsumerIrManager

    private val _state = MutableStateFlow(
        OnePlusTelemetry(hasIrBlaster = irManager?.hasIrEmitter() == true)
    )
    val state: StateFlow<OnePlusTelemetry> = _state

    private var audioJob: Job? = null
    private var imageCapture: ImageCapture? = null
    private var rearCameraId: String? = null

    private val locationListener = LocationListener { loc ->
        _state.update {
            it.copy(
                lat = loc.latitude,
                lon = loc.longitude,
                altM = loc.altitude,
                speedMps = loc.speed
            )
        }
    }

    init {
        rearCameraId = runCatching {
            cameraManager.cameraIdList.firstOrNull { id ->
                val chars = cameraManager.getCameraCharacteristics(id)
                chars.get(CameraCharacteristics.LENS_FACING) == CameraCharacteristics.LENS_FACING_BACK &&
                    chars.get(CameraCharacteristics.FLASH_INFO_AVAILABLE) == true
            }
        }.getOrNull()
    }

    @SuppressLint("MissingPermission")
    fun startAllSensors(scope: CoroutineScope, lifecycleOwner: LifecycleOwner) {
        val standardTypes = listOf(
            Sensor.TYPE_ACCELEROMETER,
            Sensor.TYPE_GYROSCOPE,
            Sensor.TYPE_MAGNETIC_FIELD,
            Sensor.TYPE_LIGHT,
            Sensor.TYPE_PROXIMITY
        )
        standardTypes.forEach { type ->
            sensorManager.getDefaultSensor(type)?.let { sensor ->
                sensorManager.registerListener(this, sensor, SensorManager.SENSOR_DELAY_UI)
            }
        }

        sensorManager.getSensorList(Sensor.TYPE_ALL).firstOrNull {
            it.name.contains("color", ignoreCase = true) || it.name.contains("cct", ignoreCase = true)
        }?.let { cctSensor ->
            sensorManager.registerListener(this, cctSensor, SensorManager.SENSOR_DELAY_UI)
        }

        runCatching {
            if (locationManager.isProviderEnabled(LocationManager.GPS_PROVIDER)) {
                locationManager.requestLocationUpdates(LocationManager.GPS_PROVIDER, 1500L, 1f, locationListener)
            }
        }

        startMicrophoneMonitor(scope)
        bindCameraCapture(lifecycleOwner)
    }

    fun stopAllSensors() {
        sensorManager.unregisterListener(this)
        runCatching { locationManager.removeUpdates(locationListener) }
        audioJob?.cancel()
    }

    @SuppressLint("MissingPermission")
    private fun startMicrophoneMonitor(scope: CoroutineScope) {
        audioJob?.cancel()
        audioJob = scope.launch(Dispatchers.IO) {
            val sampleRate = 16000
            val minBuf = AudioRecord.getMinBufferSize(
                sampleRate,
                AudioFormat.CHANNEL_IN_MONO,
                AudioFormat.ENCODING_PCM_16BIT
            )
            if (minBuf <= 0) return@launch
            val recorder = runCatching {
                AudioRecord(
                    MediaRecorder.AudioSource.MIC,
                    sampleRate,
                    AudioFormat.CHANNEL_IN_MONO,
                    AudioFormat.ENCODING_PCM_16BIT,
                    minBuf
                )
            }.getOrNull() ?: return@launch

            val buffer = ShortArray(minBuf / 2)
            runCatching { recorder.startRecording() }
            try {
                while (isActive) {
                    val read = recorder.read(buffer, 0, buffer.size)
                    if (read > 0) {
                        var sum = 0.0
                        for (i in 0 until read) {
                            val sample = buffer[i] / 32768.0
                            sum += sample * sample
                        }
                        val rms = sqrt(sum / read)
                        val db = if (rms > 1e-6) (20.0 * log10(rms)).toFloat() else -60f
                        _state.update { it.copy(micRmsDb = db) }
                    }
                    delay(200)
                }
            } finally {
                runCatching { recorder.stop(); recorder.release() }
            }
        }
    }

    private fun bindCameraCapture(lifecycleOwner: LifecycleOwner) {
        val future = ProcessCameraProvider.getInstance(context)
        future.addListener({
            val provider = runCatching { future.get() }.getOrNull() ?: return@addListener
            val capture = ImageCapture.Builder()
                .setCaptureMode(ImageCapture.CAPTURE_MODE_MINIMIZE_LATENCY)
                .build()
            runCatching {
                provider.unbindAll()
                provider.bindToLifecycle(lifecycleOwner, CameraSelector.DEFAULT_BACK_CAMERA, capture)
                imageCapture = capture
            }
        }, ContextCompat.getMainExecutor(context))
    }

    suspend fun captureJpegBase64(): String? = suspendCancellableCoroutine { cont ->
        val cap = imageCapture ?: run {
            cont.resume(null)
            return@suspendCancellableCoroutine
        }
        cap.takePicture(
            ContextCompat.getMainExecutor(context),
            object : ImageCapture.OnImageCapturedCallback() {
                override fun onCaptureSuccess(image: ImageProxy) {
                    val b64 = imageProxyToCompressedB64(image)
                    image.close()
                    _state.update { it.copy(latestFrameB64 = b64) }
                    cont.resume(b64)
                }

                override fun onError(exception: ImageCaptureException) {
                    cont.resume(null)
                }
            }
        )
    }

    private fun imageProxyToCompressedB64(image: ImageProxy): String? {
        val buffer = image.planes[0].buffer
        val bytes = ByteArray(buffer.remaining())
        buffer.get(bytes)
        val bmp = BitmapFactory.decodeByteArray(bytes, 0, bytes.size) ?: return null
        val scaled = Bitmap.createScaledBitmap(bmp, 640, 480, true)
        val out = ByteArrayOutputStream()
        scaled.compress(Bitmap.CompressFormat.JPEG, 72, out)
        return Base64.encodeToString(out.toByteArray(), Base64.NO_WRAP)
    }

    fun setTorch(enabled: Boolean): Boolean {
        val id = rearCameraId ?: return false
        return runCatching {
            cameraManager.setTorchMode(id, enabled)
            _state.update { it.copy(torchOn = enabled) }
            true
        }.getOrDefault(false)
    }

    fun transmitIr(carrierHz: Int = 38000, pattern: IntArray = intArrayOf(9000, 4500, 560, 560, 560, 1690)): Boolean {
        val ir = irManager ?: return false
        if (!ir.hasIrEmitter()) return false
        return runCatching {
            ir.transmit(carrierHz, pattern)
            true
        }.getOrDefault(false)
    }

    override fun onSensorChanged(event: SensorEvent) {
        when (event.sensor.type) {
            Sensor.TYPE_ACCELEROMETER -> _state.update { it.copy(accelMps2 = event.values.copyOf(3)) }
            Sensor.TYPE_GYROSCOPE -> _state.update { it.copy(gyroDps = event.values.copyOf(3)) }
            Sensor.TYPE_MAGNETIC_FIELD -> _state.update { it.copy(magUt = event.values.copyOf(3)) }
            Sensor.TYPE_LIGHT -> _state.update { it.copy(lux = event.values[0]) }
            Sensor.TYPE_PROXIMITY -> _state.update { it.copy(proximityCm = event.values[0]) }
            else -> if (event.values.isNotEmpty()) {
                _state.update { it.copy(colorTempK = event.values[0]) }
            }
        }
    }

    override fun onAccuracyChanged(sensor: Sensor?, accuracy: Int) = Unit
}
