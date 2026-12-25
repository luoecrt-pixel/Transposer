package com.pitchmaster.pro

import android.app.Application
import android.content.Context
import android.net.Uri
import android.os.SystemClock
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
    val spectrum: List<Float> = emptyList(),
    val positionFrame: Long = 0L,
    val loopEnabled: Boolean = false,
    val loopStartFrac: Float = 0.0f,
    val loopEndFrac: Float = 1.0f,
    val dsp: DspState = DspState(),
    val activeSlot: Int = 0, // 0 = A, 1 = B
    val hasSlotB: Boolean = false,
    val canUndo: Boolean = false,
    val userPresets: List<UserPreset> = emptyList(),
    val isLiveRecording: Boolean = false,
    val liveRecordSeconds: Double = 0.0,
    val pendingLiveSaveFileName: String? = null,
    val exportSettings: ExportSettings = ExportSettings(),
    val isExporting: Boolean = false,
    val exportProgress: Float = 0f,
    val mdxModels: List<MdxModelInfo> = emptyList(),
    val selectedMdxModelPath: String? = null,
    val isSeparating: Boolean = false,
    val separationProgress: Float = 0f,
    val hasStem: Boolean = false,
    val stemModelName: String? = null,
    val statusMessage: String? = null
)

class MainViewModel(app: Application) : AndroidViewModel(app) {

    private val prefs = app.getSharedPreferences("pitchmaster_prefs", Context.MODE_PRIVATE)
    private val _ui = MutableStateFlow(UiState(userPresets = loadUserPresets()))
    val ui: StateFlow<UiState> = _ui.asStateFlow()

    @Volatile private var recordStopping = false
    @Volatile private var exportCancelRequested = false
    @Volatile private var sepCancelRequested = false
    private val maxLinkedPitchSt = (12.0 * ln(3.0) / ln(2.0)).toFloat()
    private data class UndoEntry(val slot: Int, val dsp: DspState)
    private val undoStack = ArrayDeque<UndoEntry>()
    private var lastUndoPushMs = 0L
    private val slots = arrayOf<DspState?>(null, null)
    private fun liveTempFile(): File = File(getApplication<Application>().cacheDir, "live_rec.wav")

    init {
        NativeAudioBridge.nativeInit()
        pushDsp(_ui.value.dsp)
        refreshMdxModelsFromCache()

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

                val wantSpec = playing && _ui.value.dsp.pitchModMode == PitchModMode.CURVE && !_ui.value.dsp.bypass
                val spec = if (wantSpec) NativeAudioBridge.nativeGetSpectrum().toList() else null
                _ui.update {
                    val needClearSpec = !wantSpec && it.spectrum.isNotEmpty()
                    if (it.isPlaying != playing ||
                        (playing && it.positionFrame != pos) ||
                        it.isLiveRecording != rec ||
                        (rec && abs(it.liveRecordSeconds - recSec) > 0.08) ||
                        spec != null ||
                        needClearSpec
                    ) {
                        it.copy(
                            isPlaying = playing,
                            positionFrame = pos,
                            isLiveRecording = rec,
                            liveRecordSeconds = if (rec) recSec else it.liveRecordSeconds,
                            spectrum = spec ?: if (needClearSpec) emptyList() else it.spectrum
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
        if (_ui.value.isExporting || _ui.value.isLoading || _ui.value.isLiveRecording || _ui.value.isSeparating || recordStopping) return
        val ctx = getApplication<Application>()
        val fileName = runCatching { queryDisplayName(uri) }.getOrNull() ?: "audio"
        val ext = fileName.substringAfterLast('.', "").lowercase()
        val safeExt = ext.filter { it.isLetterOrDigit() }.ifEmpty { "bin" }
        if (safeExt in UNSUPPORTED_EXTS) {
            val msg = when (safeExt) {
                "dsf", "dff" -> "Формат DSD (.$safeExt) не поддерживается"
                "ape" -> "Формат Monkey's Audio (.ape) не поддерживается"
                else -> "Формат .$safeExt не поддерживается (нужен WAV, FLAC, MP3, M4A, OGG или OPUS)"
            }
            _ui.update { it.copy(statusMessage = msg) }
            return
        }
        NativeAudioBridge.nativeSetPlaying(false)
        _ui.update { it.copy(isLoading = true, statusMessage = null, isPlaying = false, isLiveRecording = false, spectrum = emptyList()) }
        viewModelScope.launch(Dispatchers.IO) {
            var rawFile: File? = null
            var decodedWav: File? = null
            var nativeAttempted = false
            try {
                ctx.cacheDir.listFiles()?.forEach { f ->
                    if (f.name.startsWith("src_input.") || f.name == "src_decoded.wav") {
                        f.delete()
                    }
                }
                val inFile = File(ctx.cacheDir, "src_input.$safeExt")
                rawFile = inFile
                ctx.contentResolver.openInputStream(uri)?.use { input ->
                    FileOutputStream(inFile).use { output -> input.copyTo(output) }
                } ?: error("Не удалось прочитать файл")

                val loadFile: File
                val loadExt: String
                var overrideCodec = ""
                var overrideLossy = false

                if (safeExt in listOf("wav", "wave", "flac", "mp3")) {
                    loadFile = inFile
                    loadExt = safeExt
                } else {
                    val decFile = File(ctx.cacheDir, "src_decoded.wav")
                    decodedWav = decFile
                    val info = AndroidCodecHelper.decodeToFloatWav(inFile, decFile)
                    loadFile = decFile
                    loadExt = "wav"
                    overrideCodec = info.codecLabel
                    overrideLossy = info.isLossy
                }

                nativeAttempted = true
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

                val resetDsp = _ui.value.dsp.copy(stemPrimaryGain = 1f, stemResidualGain = 1f)
                slots[_ui.value.activeSlot] = resetDsp
                _ui.update {
                    it.copy(
                        track = track,
                        waveform = peaks,
                        isLoading = false,
                        positionFrame = 0L,
                        loopEnabled = false,
                        loopStartFrac = 0f,
                        loopEndFrac = 1f,
                        hasStem = false,
                        stemModelName = null,
                        dsp = resetDsp,
                        exportSettings = it.exportSettings.copy(format = defaultFmt, targetSampleRate = 0)
                    )
                }
                pushDsp(resetDsp)
            } catch (e: Exception) {
                _ui.update {
                    if (nativeAttempted) {
                        it.copy(
                            track = TrackInfo(),
                            waveform = emptyList(),
                            isLoading = false,
                            isPlaying = false,
                            positionFrame = 0L,
                            loopEnabled = false,
                            loopStartFrac = 0f,
                            loopEndFrac = 1f,
                            hasStem = false,
                            stemModelName = null,
                            statusMessage = "Ошибка загрузки: ${e.message}"
                        )
                    } else {
                        it.copy(isLoading = false, statusMessage = "Ошибка загрузки: ${e.message}")
                    }
                }
            } finally {
                rawFile?.delete()
                decodedWav?.delete()
            }
        }
    }

    fun togglePlay() {
        if (_ui.value.isSeparating) return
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

    private fun minLoopFrac(): Float {
        val t = _ui.value.track
        val total = t.totalFrames.coerceAtLeast(1)
        val sr = t.sampleRate.coerceAtLeast(8000)
        return (0.5f * sr / total.toFloat()).coerceIn(0.001f, 0.25f)
    }

    fun setLoopA() {
        val total = _ui.value.track.totalFrames.coerceAtLeast(1)
        val minF = minLoopFrac()
        val frac = (_ui.value.positionFrame.toFloat() / total).coerceIn(0f, 1f - minF)
        val end = _ui.value.loopEndFrac.coerceAtLeast(frac + minF).coerceAtMost(1f)
        updateLoop(_ui.value.loopEnabled, frac, end)
    }

    fun setLoopB() {
        val total = _ui.value.track.totalFrames.coerceAtLeast(1)
        val minF = minLoopFrac()
        val frac = (_ui.value.positionFrame.toFloat() / total).coerceIn(minF, 1f)
        val start = _ui.value.loopStartFrac.coerceAtMost(frac - minF).coerceAtLeast(0f)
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
        updateDsp { d ->
            if (d.linkPitchTempo) {
                val clamped = semitones.coerceIn(-24f, maxLinkedPitchSt)
                val tempo = (2.0.pow(clamped / 12.0) * 100.0).toFloat().coerceIn(25f, 300f)
                d.copy(pitchSemitones = clamped, tempoPercent = tempo)
            } else {
                d.copy(pitchSemitones = semitones.coerceIn(-24f, 24f))
            }
        }
    }

    fun setTempo(percent: Float) {
        val clamped = percent.coerceIn(25f, 300f)
        updateDsp { d ->
            if (d.linkPitchTempo) {
                val pitch = (12.0 * ln(clamped / 100.0) / ln(2.0)).toFloat().coerceIn(-24f, 24f)
                d.copy(tempoPercent = clamped, pitchSemitones = pitch)
            } else {
                d.copy(tempoPercent = clamped)
            }
        }
    }

    fun toggleLink(linked: Boolean) {
        updateDsp(forceUndo = true) { d ->
            if (linked) {
                val pitch = d.pitchSemitones.coerceIn(-24f, maxLinkedPitchSt)
                val tempo = (2.0.pow(pitch / 12.0) * 100.0).toFloat().coerceIn(25f, 300f)
                d.copy(linkPitchTempo = true, pitchSemitones = pitch, tempoPercent = tempo)
            } else {
                d.copy(
                    linkPitchTempo = false,
                    engine = if (d.engine == AudioEngineType.TAPE_SINC) AudioEngineType.RUBBERBAND_R3 else d.engine
                )
            }
        }
    }

    fun selectEngine(eng: AudioEngineType) {
        updateDsp(forceUndo = true) { d ->
            when {
                eng == AudioEngineType.TAPE_SINC -> {
                    val pitch = d.pitchSemitones.coerceIn(-24f, maxLinkedPitchSt)
                    val tempo = (2.0.pow(pitch / 12.0) * 100.0).toFloat().coerceIn(25f, 300f)
                    d.copy(engine = eng, linkPitchTempo = true, pitchSemitones = pitch, tempoPercent = tempo)
                }
                d.engine == AudioEngineType.TAPE_SINC -> {
                    d.copy(engine = eng, linkPitchTempo = false)
                }
                else -> d.copy(engine = eng)
            }
        }
    }

    private fun recordUndo(prev: DspState, force: Boolean = false, slot: Int = _ui.value.activeSlot) {
        val now = SystemClock.elapsedRealtime()
        val entry = UndoEntry(slot, prev)
        if (force || now - lastUndoPushMs > 650L) {
            if (undoStack.lastOrNull() != entry) {
                if (undoStack.size >= 25) undoStack.removeFirst()
                undoStack.addLast(entry)
            }
        }
        lastUndoPushMs = if (force) 0L else now
    }

    fun updateDsp(forceUndo: Boolean = false, transform: (DspState) -> DspState) {
        val state = _ui.value
        val cur = state.dsp
        val next = transform(cur)
        if (next == cur) return
        if (cur.copy(bypass = next.bypass) != next) {
            recordUndo(cur, force = forceUndo, slot = state.activeSlot)
        }
        slots[state.activeSlot] = next
        _ui.update { it.copy(dsp = next, canUndo = undoStack.isNotEmpty()) }
        pushDsp(next)
    }

    fun undo() {
        if (undoStack.isEmpty()) return
        val state = _ui.value
        val entry = undoStack.removeLast()
        val restored = entry.dsp.copy(bypass = state.dsp.bypass)
        lastUndoPushMs = 0L
        if (entry.slot == state.activeSlot) {
            slots[entry.slot] = restored
            _ui.update { it.copy(dsp = restored, canUndo = undoStack.isNotEmpty()) }
        } else {
            slots[state.activeSlot] = state.dsp
            slots[entry.slot] = restored
            _ui.update { it.copy(dsp = restored, activeSlot = entry.slot, canUndo = undoStack.isNotEmpty()) }
        }
        pushDsp(restored)
    }

    fun resetAllDsp() {
        val cur = _ui.value.dsp
        val fresh = DspState(bypass = false)
        if (cur == fresh) return
        val slot = _ui.value.activeSlot
        recordUndo(cur, force = true, slot = slot)
        slots[slot] = fresh
        _ui.update { it.copy(dsp = fresh, canUndo = undoStack.isNotEmpty()) }
        pushDsp(fresh)
    }

    fun selectSlot(targetSlot: Int) {
        val target = targetSlot.coerceIn(0, 1)
        val state = _ui.value
        if (target == state.activeSlot) return
        val cur = state.dsp
        slots[state.activeSlot] = cur
        val firstInitB = (target == 1 && slots[1] == null)
        val loaded = (slots[target] ?: cur).copy(bypass = cur.bypass)
        slots[target] = loaded
        recordUndo(cur, force = true, slot = state.activeSlot)
        _ui.update {
            it.copy(
                dsp = loaded,
                activeSlot = target,
                hasSlotB = it.hasSlotB || target == 1,
                canUndo = undoStack.isNotEmpty(),
                statusMessage = if (firstInitB) "Слот B скопирован из A — меняйте и сравнивайте" else it.statusMessage
            )
        }
        pushDsp(loaded)
    }

    fun updateCurveNode(index: Int, transform: (PitchCurveNode) -> PitchCurveNode) {
        updateDsp { d ->
            if (index !in d.curveNodes.indices) return@updateDsp d
            val list = d.curveNodes.toMutableList()
            val updated = transform(list[index])
            list[index] = updated.copy(
                freqHz = updated.freqHz.coerceIn(20f, 20000f),
                gainSt = updated.gainSt.coerceIn(-12f, 12f),
                q = updated.q.coerceIn(0.15f, 8.0f)
            )
            d.copy(curveNodes = list)
        }
    }

    fun resetPitchCurve() {
        updateDsp(forceUndo = true) { it.copy(curveNodes = defaultPitchCurveNodes()) }
    }

    fun updateTopoCurve(values: List<Float>, forceUndo: Boolean = false) {
        if (values.size != TOPO_POINT_COUNT) return
        updateDsp(forceUndo = forceUndo) { it.copy(topoCurve = values) }
    }

    fun applyTopoPreset(preset: TopoPreset) {
        updateDsp(forceUndo = true) {
            it.copy(
                pitchModMode = PitchModMode.CURVE,
                curveTopoMode = true,
                topoCurve = buildTopoPreset(preset),
                curveTopoPhase = 0f
            )
        }
    }

    fun transformTopoCurve(op: String) {
        updateDsp(forceUndo = true) { d ->
            val cur = if (d.topoCurve.size == TOPO_POINT_COUNT) d.topoCurve else defaultTopoCurve()
            val n = TOPO_POINT_COUNT
            val next = when (op) {
                "invert" -> cur.map { (-it).coerceIn(-12f, 12f) }
                "mirror" -> cur.reversed()
                "smooth" -> List(n) { i ->
                    val prev = if (i == 0) (if (d.curveTopoMobius) -cur[n - 1] else cur[n - 1]) else cur[i - 1]
                    val nextV = if (i == n - 1) (if (d.curveTopoMobius) -cur[0] else cur[0]) else cur[i + 1]
                    (prev * 0.25f + cur[i] * 0.5f + nextV * 0.25f).coerceIn(-12f, 12f)
                }
                "reset" -> defaultTopoCurve()
                else -> cur
            }
            d.copy(topoCurve = next, curveTopoPhase = if (op == "reset") 0f else d.curveTopoPhase)
        }
    }

    fun applyUserPreset(preset: UserPreset) {
        val cur = _ui.value.dsp
        if (cur != preset.state) {
            recordUndo(cur, force = true)
        }
        _ui.update { it.copy(dsp = preset.state, canUndo = undoStack.isNotEmpty()) }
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
        val state = _ui.value
        if (!state.track.isLoaded || state.isExporting || state.isLoading || state.isSeparating || recordStopping) return
        if (state.isLiveRecording) {
            recordStopping = true
            viewModelScope.launch(Dispatchers.IO) {
                try {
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
                            f.delete()
                            _ui.update {
                                it.copy(
                                    isLiveRecording = false,
                                    liveRecordSeconds = 0.0,
                                    statusMessage = "Запись пуста (включите воспроизведение во время записи)"
                                )
                            }
                        }
                    }
                } finally {
                    recordStopping = false
                }
            }
        } else {
            if (state.pendingLiveSaveFileName != null) return
            val f = liveTempFile()
            val err = NativeAudioBridge.nativeStartLiveRecord(f.absolutePath)
            if (err.isNotEmpty()) {
                _ui.update { it.copy(statusMessage = "Ошибка записи: $err") }
            } else {
                if (!state.isPlaying) {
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
        val ext = _ui.value.exportSettings.format.ext
        if (_ui.value.dsp.bypass) return "${base}_orig.$ext"
        val p = String.format("%+.2f", _ui.value.dsp.pitchSemitones)
        return "${base}_${p}st.$ext"
    }

    fun startExport(destUri: Uri) {
        val ctx = getApplication<Application>()
        val cfg = _ui.value.exportSettings
        val track = _ui.value.track
        if (!track.isLoaded || _ui.value.isExporting || _ui.value.isLiveRecording || _ui.value.isSeparating || recordStopping) return

        exportCancelRequested = false
        _ui.update { it.copy(isExporting = true, exportProgress = 0f, statusMessage = null) }

        val poller = viewModelScope.launch {
            while (isActive) {
                val p = NativeAudioBridge.nativeGetExportProgress()
                _ui.update { it.copy(exportProgress = if (cfg.format.isLossy) p * 0.85f else p) }
                delay(100)
            }
        }

        viewModelScope.launch(Dispatchers.IO) {
            var tempNativeOut: File? = null
            var tempEncodedOut: File? = null
            try {
                val isCompressed = cfg.format.isLossy
                val rawTargetSr = if (cfg.targetSampleRate > 0) cfg.targetSampleRate else track.sampleRate
                val effectiveSr = resolveExportSampleRate(cfg.format, rawTargetSr)

                val nativeFile = File(ctx.cacheDir, if (isCompressed) "export_tmp.wav" else "export_tmp.${cfg.format.ext}")
                tempNativeOut = nativeFile
                val err = NativeAudioBridge.nativeExport(
                    nativeFile.absolutePath,
                    cfg.format.nativeContainerId,
                    if (effectiveSr == track.sampleRate) 0 else effectiveSr,
                    cfg.dither.id,
                    cfg.normalize,
                    cfg.ceilingDb,
                    5
                )
                if (err.isNotEmpty()) error(err)
                if (exportCancelRequested) error("Отменено")

                val finalFile = if (isCompressed) {
                    _ui.update { it.copy(exportProgress = 0.90f) }
                    val encoded = File(ctx.cacheDir, "export_tmp.${cfg.format.ext}")
                    tempEncodedOut = encoded
                    AndroidCodecHelper.encodeWav16ToCompressed(
                        nativeFile, encoded, cfg.format, effectiveSr, cfg.bitrateKbps,
                        isCancelled = { exportCancelRequested }
                    )
                    if (exportCancelRequested) error("Отменено")
                    encoded
                } else nativeFile

                ctx.contentResolver.openOutputStream(destUri)?.use { out ->
                    finalFile.inputStream().use { inp ->
                        val buf = ByteArray(65536)
                        while (true) {
                            if (exportCancelRequested) error("Отменено")
                            val r = inp.read(buf)
                            if (r <= 0) break
                            out.write(buf, 0, r)
                        }
                    }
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
                tempNativeOut?.delete()
                tempEncodedOut?.delete()
            }
        }
    }

    fun cancelExport() {
        exportCancelRequested = true
        NativeAudioBridge.nativeCancelExport()
    }

    // ---- AI Stem Separation (MDX-Net ONNX) ----

    private fun refreshMdxModelsFromCache() {
        val ctx = getApplication<Application>()
        val dir = MdxSeparator.modelsDir(ctx)
        val raw = prefs.getString("mdx_models_v1", null)
        val cached = mutableMapOf<String, MdxModelInfo>()
        if (raw != null) {
            runCatching {
                val arr = JSONArray(raw)
                for (i in 0 until arr.length()) {
                    val o = arr.getJSONObject(i)
                    val fn = o.getString("fileName")
                    cached[fn] = MdxModelInfo(
                        fileName = fn,
                        path = File(dir, fn).absolutePath,
                        sizeBytes = o.optLong("sizeBytes", 0L),
                        nFft = o.optInt("nFft", 7680),
                        dimF = o.optInt("dimF", 3072),
                        dimT = o.optInt("dimT", 256),
                        compensate = o.optDouble("compensate", 1.035).toFloat()
                    )
                }
            }
        }
        val existing = dir.listFiles { f -> f.isFile && f.name.endsWith(".onnx", ignoreCase = true) }
            ?.sortedBy { it.name.lowercase() }
            .orEmpty()
        val list = existing.mapNotNull { f ->
            val c = cached[f.name]
            if (c != null && c.sizeBytes == f.length()) c else null
        }
        _ui.update {
            it.copy(
                mdxModels = list,
                selectedMdxModelPath = it.selectedMdxModelPath?.takeIf { p -> list.any { m -> m.path == p } }
                    ?: list.firstOrNull()?.path
            )
        }
    }

    private fun persistMdxModels(list: List<MdxModelInfo>) {
        val arr = JSONArray()
        list.forEach { m ->
            arr.put(JSONObject().apply {
                put("fileName", m.fileName)
                put("sizeBytes", m.sizeBytes)
                put("nFft", m.nFft)
                put("dimF", m.dimF)
                put("dimT", m.dimT)
                put("compensate", m.compensate.toDouble())
            })
        }
        prefs.edit().putString("mdx_models_v1", arr.toString()).apply()
    }

    fun importMdxModel(uri: Uri) {
        if (_ui.value.isSeparating) return
        val ctx = getApplication<Application>()
        val rawName = runCatching { queryDisplayName(uri) }.getOrNull() ?: "model.onnx"
        if (!rawName.endsWith(".onnx", ignoreCase = true)) {
            _ui.update { it.copy(statusMessage = "Нужен файл формата .onnx (архитектура MDX-Net)") }
            return
        }
        val safeName = rawName.replace(Regex("[^A-Za-z0-9._-]"), "_")
        _ui.update { it.copy(isLoading = true, statusMessage = null) }
        viewModelScope.launch(Dispatchers.IO) {
            val dest = File(MdxSeparator.modelsDir(ctx), safeName)
            val tmp = File(MdxSeparator.modelsDir(ctx), "$safeName.tmp")
            try {
                ctx.contentResolver.openInputStream(uri)?.use { inp ->
                    FileOutputStream(tmp).use { out -> inp.copyTo(out, 65536) }
                } ?: error("Не удалось прочитать файл модели")
                if (dest.exists()) dest.delete()
                if (!tmp.renameTo(dest)) {
                    tmp.copyTo(dest, overwrite = true)
                    tmp.delete()
                }
                val info = MdxSeparator.inspectModel(dest)
                val updated = (_ui.value.mdxModels.filterNot { it.fileName == info.fileName } + info)
                    .sortedBy { it.fileName.lowercase() }
                persistMdxModels(updated)
                withContext(Dispatchers.Main) {
                    _ui.update {
                        it.copy(
                            isLoading = false,
                            mdxModels = updated,
                            selectedMdxModelPath = info.path,
                            statusMessage = "Модель добавлена: ${info.fileName} (${info.dimF}×${info.dimT}, n_fft=${info.nFft})"
                        )
                    }
                }
            } catch (e: Exception) {
                runCatching { tmp.delete() }
                runCatching { dest.delete() }
                withContext(Dispatchers.Main) {
                    _ui.update { it.copy(isLoading = false, statusMessage = "Ошибка модели: ${e.message}") }
                }
            }
        }
    }

    fun selectMdxModel(path: String) {
        if (_ui.value.isSeparating) return
        _ui.update { it.copy(selectedMdxModelPath = path) }
    }

    fun updateSelectedMdxNFft(nFft: Int) {
        if (_ui.value.isSeparating) return
        val selPath = _ui.value.selectedMdxModelPath ?: return
        val updated = _ui.value.mdxModels.map { m ->
            if (m.path == selPath && nFft / 2 + 1 >= m.dimF) m.copy(nFft = nFft) else m
        }
        persistMdxModels(updated)
        _ui.update { it.copy(mdxModels = updated) }
    }

    fun deleteMdxModel(path: String) {
        if (_ui.value.isSeparating) return
        val target = _ui.value.mdxModels.firstOrNull { it.path == path } ?: return
        runCatching { File(target.path).delete() }
        val updated = _ui.value.mdxModels.filterNot { it.path == path }
        persistMdxModels(updated)
        _ui.update {
            it.copy(
                mdxModels = updated,
                selectedMdxModelPath = if (it.selectedMdxModelPath == path) updated.firstOrNull()?.path else it.selectedMdxModelPath,
                statusMessage = "Модель удалена: ${target.fileName}"
            )
        }
    }

    fun startSeparation() {
        val state = _ui.value
        if (!state.track.isLoaded || state.isSeparating || state.isExporting || state.isLoading || state.isLiveRecording || recordStopping) return
        val model = state.mdxModels.firstOrNull { it.path == state.selectedMdxModelPath } ?: run {
            _ui.update { it.copy(statusMessage = "Сначала добавьте модель .onnx") }
            return
        }
        val ctx = getApplication<Application>()
        NativeAudioBridge.nativeSetPlaying(false)
        sepCancelRequested = false
        _ui.update { it.copy(isPlaying = false, isSeparating = true, separationProgress = 0f, statusMessage = null) }

        viewModelScope.launch(Dispatchers.IO) {
            val inWav = File(ctx.cacheDir, "mdx_in.wav")
            val outWav = File(ctx.cacheDir, "mdx_out.wav")
            try {
                _ui.update { it.copy(separationProgress = 0.02f) }
                val expErr = NativeAudioBridge.nativeExportForSeparation(inWav.absolutePath)
                if (expErr.isNotEmpty()) error(expErr)
                if (sepCancelRequested) error("Отменено")

                MdxSeparator.separateWav(
                    model = model,
                    inWav = inWav,
                    outWav = outWav,
                    onProgress = { p -> _ui.update { it.copy(separationProgress = 0.04f + p * 0.90f) } },
                    isCancelled = { sepCancelRequested }
                )
                if (sepCancelRequested) error("Отменено")

                _ui.update { it.copy(separationProgress = 0.96f) }
                val loadErr = NativeAudioBridge.nativeLoadStem(outWav.absolutePath)
                if (loadErr.isNotEmpty()) error(loadErr)

                withContext(Dispatchers.Main) {
                    val curState = _ui.value
                    val nextDsp = curState.dsp.copy(stemPrimaryGain = 0f, stemResidualGain = 1f)
                    slots[curState.activeSlot] = nextDsp
                    _ui.update {
                        it.copy(
                            isSeparating = false,
                            separationProgress = 1f,
                            hasStem = true,
                            stemModelName = model.fileName.removeSuffix(".onnx"),
                            dsp = nextDsp,
                            statusMessage = "Разделено: ${model.fileName.removeSuffix(".onnx")}"
                        )
                    }
                    pushDsp(nextDsp)
                }
            } catch (e: Exception) {
                withContext(Dispatchers.Main) {
                    _ui.update { it.copy(isSeparating = false, separationProgress = 0f, statusMessage = "Разделение: ${e.message}") }
                }
            } finally {
                runCatching { inWav.delete() }
                runCatching { outWav.delete() }
            }
        }
    }

    fun cancelSeparation() {
        sepCancelRequested = true
    }

    fun clearStem() {
        if (_ui.value.isSeparating) return
        NativeAudioBridge.nativeClearStem()
        val state = _ui.value
        val nextDsp = state.dsp.copy(stemPrimaryGain = 1f, stemResidualGain = 1f)
        slots[state.activeSlot] = nextDsp
        _ui.update { it.copy(hasStem = false, stemModelName = null, dsp = nextDsp) }
        pushDsp(nextDsp)
    }

    private fun pushDsp(d: DspState) {
        NativeAudioBridge.nativeUpdateParams(
            engine = d.engine.id,
            pitch = d.pitchSemitones,
            tempo = d.tempoPercent / 100f,
            preserveFormants = d.preserveFormants,
            formantShift = d.formantSemitones,
            window = d.window,
            channelsMode = d.channelsMode,
            ssMode = d.signalsmithMode,
            revMix = d.reverbMix,
            revRoom = d.reverbRoom,
            revDamp = d.reverbDamp,
            gainDb = d.gainDb,
            limiterEnabled = d.limiterEnabled,
            ceilingDb = d.limiterCeilingDb,
            bypass = d.bypass,
            freqShiftHz = d.freqShiftHz,
            pitchModMode = d.pitchModMode.id,
            driftDepth = d.driftDepth,
            driftSpeed = d.driftSpeed,
            bandLowSt = d.bandLowSt,
            bandMidSt = d.bandMidSt,
            bandHighSt = d.bandHighSt,
            hpssAmount = d.hpssAmount,
            hpssLow = d.hpssLow,
            hpssMid = d.hpssMid,
            hpssHigh = d.hpssHigh,
            hpssPreEngine = d.hpssPreEngine,
            curveDepth = d.curveDepth,
            curveTopoMode = d.curveTopoMode,
            curveTopoPhase = d.curveTopoPhase,
            curveTopoMobius = d.curveTopoMobius,
            futureMode = d.futureMode.id,
            futureAmount = d.futureAmount,
            futureHorizonMs = d.futureHorizonMs,
            futureBrightnessHz = d.futureBrightnessHz,
            stemPrimaryGain = d.stemPrimaryGain,
            stemResidualGain = d.stemResidualGain
        )
        val packed = FloatArray(6 * 5)
        for (i in 0 until 6) {
            val n = d.curveNodes.getOrElse(i) { defaultPitchCurveNodes()[i] }
            val b = i * 5
            packed[b + 0] = if (n.enabled) 1f else 0f
            packed[b + 1] = n.type.id.toFloat()
            packed[b + 2] = n.freqHz
            packed[b + 3] = n.gainSt
            packed[b + 4] = n.q
        }
        NativeAudioBridge.nativeUpdatePitchCurve(packed)
        val topoArr = FloatArray(TOPO_POINT_COUNT) { i -> d.topoCurve.getOrElse(i) { 0f } }
        NativeAudioBridge.nativeUpdateTopoCurve(topoArr)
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
                put("window", s.window)
                put("channelsMode", s.channelsMode)
                put("ssMode", s.signalsmithMode)
                put("revMix", s.reverbMix.toDouble())
                put("revRoom", s.reverbRoom.toDouble())
                put("revDamp", s.reverbDamp.toDouble())
                put("gainDb", s.gainDb.toDouble())
                put("limiter", s.limiterEnabled)
                put("ceilingDb", s.limiterCeilingDb.toDouble())
                put("freqShiftHz", s.freqShiftHz.toDouble())
                put("pitchModMode", s.pitchModMode.id)
                put("driftDepth", s.driftDepth.toDouble())
                put("driftSpeed", s.driftSpeed.toDouble())
                put("bandLowSt", s.bandLowSt.toDouble())
                put("bandMidSt", s.bandMidSt.toDouble())
                put("bandHighSt", s.bandHighSt.toDouble())
                put("hpssAmount", s.hpssAmount.toDouble())
                put("hpssLow", s.hpssLow.toDouble())
                put("hpssMid", s.hpssMid.toDouble())
                put("hpssHigh", s.hpssHigh.toDouble())
                put("hpssPreEngine", s.hpssPreEngine)
                put("curveDepth", s.curveDepth.toDouble())
                put("curveTopoMode", s.curveTopoMode)
                put("curveTopoPhase", s.curveTopoPhase.toDouble())
                put("curveTopoMobius", s.curveTopoMobius)
                if (s.topoCurve.any { abs(it) > 0.005f }) {
                    val tArr = JSONArray()
                    s.topoCurve.forEach { tArr.put(it.toDouble()) }
                    put("topoCurve", tArr)
                }
                put("futureMode", s.futureMode.id)
                put("futureAmount", s.futureAmount.toDouble())
                put("futureHorizonMs", s.futureHorizonMs.toDouble())
                put("futureBrightnessHz", s.futureBrightnessHz.toDouble())
                val cArr = JSONArray()
                s.curveNodes.forEach { n ->
                    cArr.put(JSONObject().apply {
                        put("en", n.enabled)
                        put("t", n.type.id)
                        put("f", n.freqHz.toDouble())
                        put("g", n.gainSt.toDouble())
                        put("q", n.q.toDouble())
                    })
                }
                put("curveNodes", cArr)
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
                    val legacyDrift = o.optDouble("drift", 0.0).toFloat()
                    val modMode = if (o.has("pitchModMode")) {
                        val mId = o.optInt("pitchModMode", 0)
                        if (mId == 2 && o.has("curveNodes") && !o.has("bandLowSt")) {
                            PitchModMode.CURVE
                        } else {
                            PitchModMode.entries.firstOrNull { it.id == mId } ?: PitchModMode.OFF
                        }
                    } else if (legacyDrift > 0.01f) {
                        PitchModMode.RANDOM
                    } else {
                        PitchModMode.OFF
                    }
                    val driftDepth = if (o.has("driftDepth")) {
                        o.optDouble("driftDepth", 0.6).toFloat().coerceIn(0f, 2f)
                    } else if (legacyDrift > 0.01f) {
                        (legacyDrift * 0.6f).coerceIn(0f, 2f)
                    } else 0.6f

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
                                window = o.optInt("window", 0),
                                channelsMode = o.optInt("channelsMode", 0),
                                signalsmithMode = o.optInt("ssMode", 0),
                                reverbMix = o.optDouble("revMix", 0.0).toFloat(),
                                reverbRoom = o.optDouble("revRoom", 0.65).toFloat(),
                                reverbDamp = o.optDouble("revDamp", 0.45).toFloat(),
                                gainDb = o.optDouble("gainDb", 0.0).toFloat(),
                                limiterEnabled = o.optBoolean("limiter", true),
                                limiterCeilingDb = o.optDouble("ceilingDb", -0.3).toFloat(),
                                freqShiftHz = o.optDouble("freqShiftHz", 0.0).toFloat(),
                                pitchModMode = modMode,
                                driftDepth = driftDepth,
                                driftSpeed = o.optDouble("driftSpeed", 0.45).toFloat().coerceIn(0f, 1f),
                                bandLowSt = o.optDouble("bandLowSt", 0.0).toFloat().coerceIn(-12f, 12f),
                                bandMidSt = o.optDouble("bandMidSt", 0.0).toFloat().coerceIn(-12f, 12f),
                                bandHighSt = o.optDouble("bandHighSt", 0.0).toFloat().coerceIn(-12f, 12f),
                                curveNodes = parseCurveNodes(o.optJSONArray("curveNodes")),
                                curveDepth = o.optDouble("curveDepth", 1.0).toFloat().coerceIn(0f, 1f),
                                curveTopoMode = o.optBoolean("curveTopoMode", false),
                                curveTopoPhase = o.optDouble("curveTopoPhase", 0.0).toFloat().coerceIn(0f, 1f),
                                curveTopoMobius = o.optBoolean("curveTopoMobius", false),
                                topoCurve = parseTopoCurve(o.optJSONArray("topoCurve")),
                                hpssAmount = when {
                                    o.has("hpssAmount") -> o.optDouble("hpssAmount", 0.0).toFloat()
                                    o.optInt("transientMode", 0) == 3 -> o.optDouble("transientAmount", 0.0).toFloat()
                                    else -> 0f
                                }.coerceIn(-1f, 1f),
                                hpssLow = o.optDouble("hpssLow", 0.0).toFloat().coerceIn(-1f, 1f),
                                hpssMid = o.optDouble("hpssMid", 0.0).toFloat().coerceIn(-1f, 1f),
                                hpssHigh = o.optDouble("hpssHigh", 0.0).toFloat().coerceIn(-1f, 1f),
                                hpssPreEngine = o.optBoolean("hpssPreEngine", true),
                                futureMode = if (o.has("futureMode")) {
                                    FutureMode.entries.firstOrNull { it.id == o.optInt("futureMode", 0) } ?: FutureMode.OFF
                                } else {
                                    when (o.optInt("timeFabricMode", 0)) {
                                        1 -> FutureMode.SHADOW
                                        3 -> FutureMode.BREATH
                                        4 -> FutureMode.BOTH
                                        else -> FutureMode.OFF
                                    }
                                },
                                futureAmount = o.optDouble(
                                    if (o.has("futureAmount")) "futureAmount" else "timeFabricAmount", 0.0
                                ).toFloat().coerceIn(0f, 1f),
                                futureHorizonMs = o.optDouble(
                                    if (o.has("futureHorizonMs")) "futureHorizonMs" else "timeFabricHorizonMs", 350.0
                                ).toFloat().coerceIn(50f, 1500f),
                                futureBrightnessHz = o.optDouble(
                                    if (o.has("futureBrightnessHz")) "futureBrightnessHz" else "timeFabricBrightnessHz", 2400.0
                                ).toFloat().coerceIn(300f, 12000f)
                            )
                        )
                    )
                }
            }
        } catch (_: Exception) {
            emptyList()
        }
    }

    private fun parseCurveNodes(arr: JSONArray?): List<PitchCurveNode> {
        val defaults = defaultPitchCurveNodes()
        if (arr == null || arr.length() == 0) return defaults
        return List(6) { i ->
            if (i < arr.length()) {
                val n = arr.optJSONObject(i) ?: return@List defaults[i]
                val tid = n.optInt("t", defaults[i].type.id)
                val typ = CurveFilterType.entries.firstOrNull { it.id == tid } ?: defaults[i].type
                PitchCurveNode(
                    enabled = n.optBoolean("en", true),
                    type = typ,
                    freqHz = n.optDouble("f", defaults[i].freqHz.toDouble()).toFloat().coerceIn(20f, 20000f),
                    gainSt = n.optDouble("g", 0.0).toFloat().coerceIn(-12f, 12f),
                    q = n.optDouble("q", 0.71).toFloat().coerceIn(0.15f, 8.0f)
                )
            } else defaults[i]
        }
    }

    private fun parseTopoCurve(arr: JSONArray?): List<Float> {
        if (arr == null || arr.length() == 0) return defaultTopoCurve()
        return List(TOPO_POINT_COUNT) { i ->
            if (i < arr.length()) arr.optDouble(i, 0.0).toFloat().coerceIn(-12f, 12f) else 0f
        }
    }

    private fun queryDisplayName(uri: Uri): String? {
        getApplication<Application>().contentResolver.query(uri, null, null, null, null)?.use { c ->
            val idx = c.getColumnIndex(OpenableColumns.DISPLAY_NAME)
            if (idx >= 0 && c.moveToFirst()) return c.getString(idx)
        }
        return uri.lastPathSegment
    }

    companion object {
        private val UNSUPPORTED_EXTS = setOf(
            "ape", "dsf", "dff", "wv", "cue", "iso", "sacd",
            "tta", "tak", "mpc", "shn", "mid", "midi", "m3u", "m3u8"
        )
    }
}
