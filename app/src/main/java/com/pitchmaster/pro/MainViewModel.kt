package com.pitchmaster.pro

import android.app.Application
import android.content.Context
import android.net.Uri
import android.provider.OpenableColumns
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.io.FileOutputStream
import kotlin.math.abs
import kotlin.math.ln
import kotlin.math.pow
import kotlin.math.roundToLong

data class UiState(
    val track: TrackInfo = TrackInfo(),
    val waveform: List<Float> = emptyList(),
    val isLoading: Boolean = false,
    val isPlaying: Boolean = false,
    val positionFrame: Long = 0L,
    val loopEnabled: Boolean = false,
    val loopStartFrac: Float = 0.0f,
    val loopEndFrac: Float = 1.0f,
    val dsp: DspState = DspState(),
    val userPresets: List<UserPreset> = emptyList(),
    val isLiveRecording: Boolean = false,
    val liveRecordSeconds: Double = 0.0,
    val pendingLiveSaveFileName: String? = null,
    val exportSettings: ExportSettings = ExportSettings(),
    val isExporting: Boolean = false,
    val exportProgress: Float = 0f,
    val statusMessage: String? = null
)

class MainViewModel(app: Application) : AndroidViewModel(app) {

    private val prefs = app.getSharedPreferences("pitchmaster_prefs", Context.MODE_PRIVATE)
    private val _ui = MutableStateFlow(UiState(userPresets = loadUserPresets()))
    val ui: StateFlow<UiState> = _ui.asStateFlow()

    private fun liveTempFile(): File = File(getApplication<Application>().cacheDir, "live_rec.wav")

    init {
        NativeAudioBridge.nativeInit()
        pushDsp(_ui.value.dsp)

        viewModelScope.launch {
            while (isActive) {
                val playing = NativeAudioBridge.nativeIsPlaying()
                val pos = NativeAudioBridge.nativeGetPosition()
                val rec = NativeAudioBridge.nativeIsLiveRecording()
                val recSec = if (rec) {
                    val frames = NativeAudioBridge.nativeGetLiveRecordFrames()
                    val sr = NativeAudioBridge.nativeGetLiveRecordSampleRate().coerceAtLeast(8000)
                    frames.toDouble() / sr.toDouble()
                } else 0.0

                _ui.update {
                    if (it.isPlaying != playing ||
                        (playing && it.positionFrame != pos) ||
                        it.isLiveRecording != rec ||
                        (rec && abs(it.liveRecordSeconds - recSec) > 0.08)
                    ) {
                        it.copy(
                            isPlaying = playing,
                            positionFrame = pos,
                            isLiveRecording = rec,
                            liveRecordSeconds = if (rec) recSec else it.liveRecordSeconds
                        )
                    } else it
                }
                delay(50)
            }
        }
    }

    override fun onCleared() {
        super.onCleared()
        NativeAudioBridge.nativeRelease()
    }

    fun clearMessage() {
        _ui.update { it.copy(statusMessage = null) }
    }

    fun loadUri(uri: Uri) {
        val ctx = getApplication<Application>()
        _ui.update { it.copy(isLoading = true, statusMessage = null, isPlaying = false, isLiveRecording = false) }
        viewModelScope.launch(Dispatchers.IO) {
            try {
                val fileName = queryDisplayName(uri) ?: "audio"
                val ext = fileName.substringAfterLast('.', "").lowercase()
                val rawFile = File(ctx.cacheDir, "src_input.${ext.ifEmpty { "bin" }}")
                ctx.contentResolver.openInputStream(uri)?.use { input ->
                    FileOutputStream(rawFile).use { output -> input.copyTo(output) }
                } ?: error("Не удалось прочитать файл")

                val loadFile: File
                val loadExt: String
                var overrideCodec = ""
                var overrideLossy = false

                if (ext in listOf("wav", "wave", "flac", "mp3")) {
                    loadFile = rawFile
                    loadExt = ext
                } else {
                    val decodedWav = File(ctx.cacheDir, "src_decoded.wav")
                    val info = AndroidCodecHelper.decodeToFloatWav(rawFile, decodedWav)
                    loadFile = decodedWav
                    loadExt = "wav"
                    overrideCodec = info.codecLabel
                    overrideLossy = info.isLossy
                }

                val err = NativeAudioBridge.nativeLoadFile(
                    loadFile.absolutePath, loadExt, overrideCodec, overrideLossy
                )
                if (err.isNotEmpty()) error(err)

                val meta = NativeAudioBridge.nativeGetTrackMeta()
                val codec = NativeAudioBridge.nativeGetCodecName()
                val peaks = NativeAudioBridge.nativeGetWaveform(180).toList()

                val track = TrackInfo(
                    fileName = fileName,
                    codec = codec,
                    sampleRate = meta[0].toInt(),
                    channels = meta[1].toInt(),
                    bitsPerSample = meta[2].toInt(),
                    isFloat = (meta[3] and 1L) != 0L,
                    isLossy = (meta[3] and 2L) != 0L,
                    totalFrames = meta[4]
                )

                val defaultFmt = when {
                    track.isFloat -> ExportFormat.WAV_32F
                    !track.isLossy && track.bitsPerSample >= 24 -> ExportFormat.FLAC_24
                    else -> ExportFormat.FLAC_16
                }

                _ui.update {
                    it.copy(
                        track = track,
                        waveform = peaks,
                        isLoading = false,
                        positionFrame = 0L,
                        loopEnabled = false,
                        loopStartFrac = 0f,
                        loopEndFrac = 1f,
                        exportSettings = it.exportSettings.copy(format = defaultFmt, targetSampleRate = 0)
                    )
                }
            } catch (e: Exception) {
                _ui.update { it.copy(isLoading = false, statusMessage = "Ошибка загрузки: ${e.message}") }
            }
        }
    }

    fun togglePlay() {
        val next = !_ui.value.isPlaying
        NativeAudioBridge.nativeSetPlaying(next)
        _ui.update { it.copy(isPlaying = next) }
    }

    fun seekFraction(frac: Float) {
        val total = _ui.value.track.totalFrames
        if (total <= 0) return
        val frame = (frac.coerceIn(0f, 1f) * total).roundToLong()
        NativeAudioBridge.nativeSeek(frame)
        _ui.update { it.copy(positionFrame = frame) }
    }

    fun setLoopA() {
        val total = _ui.value.track.totalFrames.coerceAtLeast(1)
        val frac = (_ui.value.positionFrame.toFloat() / total).coerceIn(0f, 0.98f)
        val end = _ui.value.loopEndFrac.coerceAtLeast(frac + 0.02f).coerceAtMost(1f)
        updateLoop(_ui.value.loopEnabled, frac, end)
    }

    fun setLoopB() {
        val total = _ui.value.track.totalFrames.coerceAtLeast(1)
        val frac = (_ui.value.positionFrame.toFloat() / total).coerceIn(0.02f, 1f)
        val start = _ui.value.loopStartFrac.coerceAtMost(frac - 0.02f).coerceAtLeast(0f)
        updateLoop(true, start, frac)
    }

    fun toggleLoop() {
        val s = _ui.value
        updateLoop(!s.loopEnabled, s.loopStartFrac, s.loopEndFrac)
    }

    private fun updateLoop(enabled: Boolean, startFrac: Float, endFrac: Float) {
        val total = _ui.value.track.totalFrames.coerceAtLeast(1)
        NativeAudioBridge.nativeSetLoop(enabled, (startFrac * total).toLong(), (endFrac * total).toLong())
        _ui.update { it.copy(loopEnabled = enabled, loopStartFrac = startFrac, loopEndFrac = endFrac) }
    }

    fun setPitch(semitones: Float) {
        val clamped = semitones.coerceIn(-24f, 24f)
        updateDsp { d ->
            if (d.linkPitchTempo) {
                val tempo = (2.0.pow(clamped / 12.0) * 100.0).toFloat().coerceIn(25f, 300f)
                d.copy(
                    pitchSemitones = clamped,
                    tempoPercent = tempo,
                    engine = if (d.autoTapeWhenLinked) AudioEngineType.TAPE_SINC else d.engine
                )
            } else {
                d.copy(pitchSemitones = clamped)
            }
        }
    }

    fun setTempo(percent: Float) {
        val clamped = percent.coerceIn(25f, 300f)
        updateDsp { d ->
            if (d.linkPitchTempo) {
                val pitch = (12.0 * ln(clamped / 100.0) / ln(2.0)).toFloat().coerceIn(-24f, 24f)
                d.copy(
                    tempoPercent = clamped,
                    pitchSemitones = pitch,
                    engine = if (d.autoTapeWhenLinked) AudioEngineType.TAPE_SINC else d.engine
                )
            } else {
                d.copy(tempoPercent = clamped)
            }
        }
    }

    fun toggleLink(linked: Boolean) {
        updateDsp { d ->
            if (linked) {
                val tempo = (2.0.pow(d.pitchSemitones / 12.0) * 100.0).toFloat().coerceIn(25f, 300f)
                d.copy(
                    linkPitchTempo = true,
                    tempoPercent = tempo,
                    engine = if (d.autoTapeWhenLinked) AudioEngineType.TAPE_SINC else d.engine
                )
            } else {
                d.copy(
                    linkPitchTempo = false,
                    engine = if (d.engine == AudioEngineType.TAPE_SINC) AudioEngineType.RUBBERBAND_R3 else d.engine
                )
            }
        }
    }

    fun setMacroFormant(semitones: Float) {
        val clamped = semitones.coerceIn(-12f, 12f)
        updateDsp { d ->
            val active = abs(clamped) > 0.05f
            val nextEngine = if (active && d.engine == AudioEngineType.TAPE_SINC) {
                AudioEngineType.SIGNALSMITH
            } else d.engine
            d.copy(
                engine = nextEngine,
                linkPitchTempo = if (active && d.engine == AudioEngineType.TAPE_SINC) false else d.linkPitchTempo,
                preserveFormants = active,
                formantSemitones = if (active) clamped else 0f
            )
        }
    }

    fun updateDsp(transform: (DspState) -> DspState) {
        val next = transform(_ui.value.dsp)
        _ui.update { it.copy(dsp = next) }
        pushDsp(next)
    }

    fun applyPreset(name: String) {
        val next = when (name) {
            "reset" -> DspState()
            "ghost" -> DspState(
                engine = AudioEngineType.SIGNALSMITH,
                signalsmithMode = 2, // Fast
                preserveFormants = true,
                formantSemitones = -12f
            )
            "deep_blur" -> DspState(
                engine = AudioEngineType.SIGNALSMITH,
                signalsmithMode = 0,
                pitchSemitones = -5f,
                preserveFormants = true,
                formantSemitones = -4f,
                smear = 0.55f,
                drift = 0.35f
            )
            "detune_hz" -> DspState(
                engine = AudioEngineType.RUBBERBAND_R3,
                freqShiftHz = 1.8f,
                smear = 0.25f,
                drift = 0.45f
            )
            "slowed" -> DspState(
                engine = AudioEngineType.TAPE_SINC,
                pitchSemitones = -3.0f,
                tempoPercent = (2.0.pow(-3.0 / 12.0) * 100.0).toFloat(),
                linkPitchTempo = true,
                reverbMix = 0.35f,
                reverbRoom = 0.78f,
                reverbDamp = 0.40f
            )
            "432hz" -> DspState(pitchSemitones = -0.3177f)
            "vocal" -> DspState(
                engine = AudioEngineType.RUBBERBAND_R3,
                preserveFormants = true
            )
            else -> _ui.value.dsp
        }
        _ui.update { it.copy(dsp = next) }
        pushDsp(next)
    }

    fun applyUserPreset(preset: UserPreset) {
        _ui.update { it.copy(dsp = preset.state) }
        pushDsp(preset.state)
    }

    fun saveCurrentAsPreset(rawName: String) {
        val name = rawName.trim()
        if (name.isEmpty()) return
        val current = _ui.value.dsp
        val updated = (_ui.value.userPresets.filterNot { it.name.equals(name, ignoreCase = true) } +
            UserPreset(name, current))
        persistUserPresets(updated)
        _ui.update { it.copy(userPresets = updated, statusMessage = "Пресет «$name» сохранён") }
    }

    fun deleteUserPreset(name: String) {
        val updated = _ui.value.userPresets.filterNot { it.name == name }
        persistUserPresets(updated)
        _ui.update { it.copy(userPresets = updated) }
    }

    fun toggleLiveRecord() {
        if (!_ui.value.track.isLoaded) return
        if (_ui.value.isLiveRecording) {
            viewModelScope.launch(Dispatchers.IO) {
                NativeAudioBridge.nativeStopLiveRecord()
                val frames = NativeAudioBridge.nativeGetLiveRecordFrames()
                val f = liveTempFile()
                withContext(Dispatchers.Main) {
                    if (frames > 0 && f.exists()) {
                        val base = _ui.value.track.fileName.substringBeforeLast('.').ifEmpty { "recording" }
                        val stamp = (System.currentTimeMillis() / 1000L) % 10000L
                        _ui.update {
                            it.copy(
                                isLiveRecording = false,
                                pendingLiveSaveFileName = "${base}_live_${stamp}.wav"
                            )
                        }
                    } else {
                        _ui.update {
                            it.copy(
                                isLiveRecording = false,
                                liveRecordSeconds = 0.0,
                                statusMessage = "Запись пуста (включите воспроизведение во время записи)"
                            )
                        }
                    }
                }
            }
        } else {
            val f = liveTempFile()
            val err = NativeAudioBridge.nativeStartLiveRecord(f.absolutePath)
            if (err.isNotEmpty()) {
                _ui.update { it.copy(statusMessage = "Ошибка записи: $err") }
            } else {
                if (!_ui.value.isPlaying) {
                    NativeAudioBridge.nativeSetPlaying(true)
                }
                _ui.update { it.copy(isLiveRecording = true, isPlaying = true, liveRecordSeconds = 0.0) }
            }
        }
    }

    fun saveLiveRecordToUri(destUri: Uri) {
        val ctx = getApplication<Application>()
        _ui.update { it.copy(pendingLiveSaveFileName = null) }
        viewModelScope.launch(Dispatchers.IO) {
            try {
                val src = liveTempFile()
                require(src.exists()) { "Временный файл записи не найден" }
                ctx.contentResolver.openOutputStream(destUri)?.use { out ->
                    src.inputStream().use { inp -> inp.copyTo(out) }
                } ?: error("Не удалось сохранить файл")
                src.delete()
                withContext(Dispatchers.Main) {
                    _ui.update { it.copy(liveRecordSeconds = 0.0, statusMessage = "Запись сохранена (WAV 32-bit float)") }
                }
            } catch (e: Exception) {
                withContext(Dispatchers.Main) {
                    _ui.update { it.copy(statusMessage = "Ошибка сохранения записи: ${e.message}") }
                }
            }
        }
    }

    fun dismissPendingLiveSave() {
        liveTempFile().delete()
        _ui.update { it.copy(pendingLiveSaveFileName = null, liveRecordSeconds = 0.0) }
    }

    fun updateExportSettings(transform: (ExportSettings) -> ExportSettings) {
        _ui.update { state ->
            var next = transform(state.exportSettings)
            if (next.format.isLossy && !state.exportSettings.format.isLossy && next.ceilingDb > -0.8f) {
                next = next.copy(ceilingDb = -1.0f)
            }
            state.copy(exportSettings = next)
        }
    }

    fun suggestedExportFileName(): String {
        val base = _ui.value.track.fileName.substringBeforeLast('.').ifEmpty { "output" }
        val p = String.format("%+.2f", _ui.value.dsp.pitchSemitones)
        val ext = _ui.value.exportSettings.format.ext
        return "${base}_${p}st.$ext"
    }

    fun startExport(destUri: Uri) {
        val ctx = getApplication<Application>()
        val cfg = _ui.value.exportSettings
        val track = _ui.value.track
        if (!track.isLoaded) return

        _ui.update { it.copy(isExporting = true, exportProgress = 0f, statusMessage = null) }

        val poller = viewModelScope.launch {
            while (isActive) {
                val p = NativeAudioBridge.nativeGetExportProgress()
                _ui.update { it.copy(exportProgress = if (cfg.format.isLossy) p * 0.85f else p) }
                delay(100)
            }
        }

        viewModelScope.launch(Dispatchers.IO) {
            try {
                val isCompressed = cfg.format.isLossy
                val rawTargetSr = if (cfg.targetSampleRate > 0) cfg.targetSampleRate else track.sampleRate
                val effectiveSr = if (cfg.format == ExportFormat.OGG_OPUS && rawTargetSr !in listOf(8000, 12000, 16000, 24000, 48000)) {
                    48000
                } else rawTargetSr

                val tempNativeOut = File(ctx.cacheDir, if (isCompressed) "export_tmp.wav" else "export_tmp.${cfg.format.ext}")
                val err = NativeAudioBridge.nativeExport(
                    tempNativeOut.absolutePath,
                    cfg.format.nativeContainerId,
                    if (effectiveSr == track.sampleRate) 0 else effectiveSr,
                    cfg.dither.id,
                    cfg.normalize,
                    cfg.ceilingDb,
                    5
                )
                if (err.isNotEmpty()) error(err)

                val finalFile = if (isCompressed) {
                    _ui.update { it.copy(exportProgress = 0.90f) }
                    val encoded = File(ctx.cacheDir, "export_tmp.${cfg.format.ext}")
                    AndroidCodecHelper.encodeWav16ToCompressed(
                        tempNativeOut, encoded, cfg.format, effectiveSr, cfg.bitrateKbps
                    )
                    encoded
                } else tempNativeOut

                ctx.contentResolver.openOutputStream(destUri)?.use { out ->
                    finalFile.inputStream().use { inp -> inp.copyTo(out) }
                } ?: error("Не удалось сохранить файл")

                withContext(Dispatchers.Main) {
                    _ui.update { it.copy(isExporting = false, exportProgress = 1f, statusMessage = "Файл успешно сохранён!") }
                }
            } catch (e: Exception) {
                withContext(Dispatchers.Main) {
                    _ui.update { it.copy(isExporting = false, statusMessage = "Ошибка экспорта: ${e.message}") }
                }
            } finally {
                poller.cancel()
            }
        }
    }

    fun cancelExport() {
        NativeAudioBridge.nativeCancelExport()
    }

    private fun pushDsp(d: DspState) {
        NativeAudioBridge.nativeUpdateParams(
            engine = d.engine.id,
            pitch = d.pitchSemitones,
            tempo = d.tempoPercent / 100f,
            preserveFormants = d.preserveFormants,
            formantShift = d.formantSemitones,
            transients = d.transients,
            phase = d.phase,
            window = d.window,
            channelsMode = d.channelsMode,
            detector = d.detector,
            ssMode = d.signalsmithMode,
            revMix = d.reverbMix,
            revRoom = d.reverbRoom,
            revDamp = d.reverbDamp,
            gainDb = d.gainDb,
            limiterEnabled = d.limiterEnabled,
            ceilingDb = d.limiterCeilingDb,
            bypass = d.bypass,
            smear = d.smear,
            freqShiftHz = d.freqShiftHz,
            drift = d.drift
        )
    }

    private fun persistUserPresets(list: List<UserPreset>) {
        val arr = JSONArray()
        list.forEach { p ->
            val s = p.state
            arr.put(JSONObject().apply {
                put("name", p.name)
                put("engine", s.engine.id)
                put("pitch", s.pitchSemitones.toDouble())
                put("tempo", s.tempoPercent.toDouble())
                put("link", s.linkPitchTempo)
                put("preserveFormants", s.preserveFormants)
                put("formant", s.formantSemitones.toDouble())
                put("transients", s.transients)
                put("phase", s.phase)
                put("window", s.window)
                put("channelsMode", s.channelsMode)
                put("detector", s.detector)
                put("ssMode", s.signalsmithMode)
                put("revMix", s.reverbMix.toDouble())
                put("revRoom", s.reverbRoom.toDouble())
                put("revDamp", s.reverbDamp.toDouble())
                put("gainDb", s.gainDb.toDouble())
                put("limiter", s.limiterEnabled)
                put("ceilingDb", s.limiterCeilingDb.toDouble())
                put("smear", s.smear.toDouble())
                put("freqShiftHz", s.freqShiftHz.toDouble())
                put("drift", s.drift.toDouble())
            })
        }
        prefs.edit().putString("user_presets_v1", arr.toString()).apply()
    }

    private fun loadUserPresets(): List<UserPreset> {
        val raw = prefs.getString("user_presets_v1", null) ?: return emptyList()
        return try {
            val arr = JSONArray(raw)
            buildList {
                for (i in 0 until arr.length()) {
                    val o = arr.getJSONObject(i)
                    val engId = o.optInt("engine", 0)
                    val eng = AudioEngineType.entries.firstOrNull { it.id == engId } ?: AudioEngineType.RUBBERBAND_R3
                    add(
                        UserPreset(
                            name = o.getString("name"),
                            state = DspState(
                                engine = eng,
                                pitchSemitones = o.optDouble("pitch", 0.0).toFloat(),
                                tempoPercent = o.optDouble("tempo", 100.0).toFloat(),
                                linkPitchTempo = o.optBoolean("link", false),
                                preserveFormants = o.optBoolean("preserveFormants", false),
                                formantSemitones = o.optDouble("formant", 0.0).toFloat(),
                                transients = o.optInt("transients", 0),
                                phase = o.optInt("phase", 0),
                                window = o.optInt("window", 0),
                                channelsMode = o.optInt("channelsMode", 0),
                                detector = o.optInt("detector", 0),
                                signalsmithMode = o.optInt("ssMode", 0),
                                reverbMix = o.optDouble("revMix", 0.0).toFloat(),
                                reverbRoom = o.optDouble("revRoom", 0.65).toFloat(),
                                reverbDamp = o.optDouble("revDamp", 0.45).toFloat(),
                                gainDb = o.optDouble("gainDb", 0.0).toFloat(),
                                limiterEnabled = o.optBoolean("limiter", true),
                                limiterCeilingDb = o.optDouble("ceilingDb", -0.3).toFloat(),
                                smear = o.optDouble("smear", 0.0).toFloat(),
                                freqShiftHz = o.optDouble("freqShiftHz", 0.0).toFloat(),
                                drift = o.optDouble("drift", 0.0).toFloat()
                            )
                        )
                    )
                }
            }
        } catch (_: Exception) {
            emptyList()
        }
    }

    private fun queryDisplayName(uri: Uri): String? {
        getApplication<Application>().contentResolver.query(uri, null, null, null, null)?.use { c ->
            val idx = c.getColumnIndex(OpenableColumns.DISPLAY_NAME)
            if (idx >= 0 && c.moveToFirst()) return c.getString(idx)
        }
        return uri.lastPathSegment
    }
}
