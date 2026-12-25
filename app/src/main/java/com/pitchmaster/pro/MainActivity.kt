package com.pitchmaster.pro

import android.os.Build
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.compose.setContent
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.rounded.*
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.scale
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.StrokeJoin
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.drawscope.clipRect
import androidx.compose.ui.graphics.nativeCanvas
import androidx.compose.ui.graphics.toArgb
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.input.pointer.positionChanged
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.lifecycle.viewmodel.compose.viewModel
import kotlin.math.abs
import kotlin.math.cbrt
import kotlin.math.exp
import kotlin.math.floor
import kotlin.math.hypot
import kotlin.math.ln
import kotlin.math.pow
import kotlin.math.roundToInt
import kotlin.math.sign

private val BgDark = Color(0xFF0A0E1A)
private val CardDark = Color(0xFF141B2D)
private val SurfaceInset = Color(0xFF0D1322)
private val BorderSubtle = Color(0xFF232E47)
private val Accent = Color(0xFF38BDF8)       // Pitch / Tempo / primary
private val AccentEngine = Color(0xFF818CF8) // Indigo: DSP engine & formants
private val AccentMod = Color(0xFFA78BFA)    // Violet: Pitch modulation
private val AccentFuture = Color(0xFF22D3EE)  // Cyan: Future reading
private val AccentBeat = Color(0xFFFB923C)    // Orange: Transients / beats
private val AccentFreq = Color(0xFF2DD4BF)   // Teal: Frequency shift (Hz)
private val AccentReverb = Color(0xFFF472B6) // Rose: Stereo reverb
private val AccentGreen = Color(0xFF34D399)  // Emerald: Output & export
private val AccentWarn = Color(0xFFFBBF24)   // Amber: Warnings & bypass
private val AccentRed = Color(0xFFEF4444)    // Red: Recording
private val AccentAi = Color(0xFFEAB308)     // Gold: AI Stem Separation
private val TextMuted = Color(0xFF94A3B8)

class MainActivity : ComponentActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContent {
            MaterialTheme(
                colorScheme = darkColorScheme(
                    primary = Accent,
                    background = BgDark,
                    surface = CardDark,
                    onBackground = Color.White,
                    onSurface = Color.White
                )
            ) {
                Surface(Modifier.fillMaxSize(), color = BgDark) {
                    PitchMasterScreen()
                }
            }
        }
    }
}

@OptIn(ExperimentalMaterial3Api::class)
@Composable
fun PitchMasterScreen(vm: MainViewModel = viewModel()) {
    val ui by vm.ui.collectAsState()
    val snackbarHost = remember { SnackbarHostState() }
    var showExportSheet by remember { mutableStateOf(false) }
    var showExpert by remember { mutableStateOf(false) }
    var showSavePresetDialog by remember { mutableStateOf(false) }
    var editField by remember { mutableStateOf<String?>(null) }
    var selectedCurveNode by remember { mutableIntStateOf(0) }
    var compactMode by remember { mutableStateOf(false) }

    LaunchedEffect(ui.statusMessage) {
        ui.statusMessage?.let {
            snackbarHost.showSnackbar(it)
            vm.clearMessage()
        }
    }

    val openLauncher = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        uri?.let { vm.loadUri(it) }
    }

    val modelLauncher = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        uri?.let { vm.importMdxModel(it) }
    }

    val exportLauncher = rememberLauncherForActivityResult(
        ActivityResultContracts.CreateDocument("*/*")
    ) { uri ->
        uri?.let { vm.startExport(it) }
    }

    val liveSaveLauncher = rememberLauncherForActivityResult(
        ActivityResultContracts.CreateDocument("audio/wav")
    ) { uri ->
        if (uri != null) vm.saveLiveRecordToUri(uri) else vm.dismissPendingLiveSave()
    }

    LaunchedEffect(ui.pendingLiveSaveFileName) {
        ui.pendingLiveSaveFileName?.let { name ->
            liveSaveLauncher.launch(name)
        }
    }

    Scaffold(
        containerColor = BgDark,
        snackbarHost = { SnackbarHost(snackbarHost) },
        topBar = {
            TopAppBar(
                colors = TopAppBarDefaults.topAppBarColors(containerColor = BgDark),
                title = {
                    Column {
                        Text("PitchMaster Pro", fontWeight = FontWeight.Bold, fontSize = 19.sp)
                        Text("32-bit float • оффлайн", fontSize = 11.sp, color = Accent)
                    }
                },
                actions = {
                    IconButton(onClick = { showSavePresetDialog = true }) {
                        Icon(Icons.Rounded.BookmarkAdd, contentDescription = "Запомнить пресет", tint = TextMuted)
                    }
                    val canOpen = !ui.isExporting && !ui.isLoading && !ui.isLiveRecording && !ui.isSeparating
                    IconButton(
                        enabled = canOpen,
                        onClick = { openLauncher.launch(arrayOf("audio/*")) }
                    ) {
                        Icon(Icons.Rounded.FolderOpen, contentDescription = "Открыть", tint = if (canOpen) Accent else TextMuted)
                    }
                    val canExport = ui.track.isLoaded && !ui.isExporting && !ui.isLiveRecording && !ui.isSeparating
                    IconButton(
                        enabled = canExport,
                        onClick = { showExportSheet = true }
                    ) {
                        Icon(
                            Icons.Rounded.Download,
                            contentDescription = "Экспорт",
                            tint = if (canExport) AccentGreen else TextMuted
                        )
                    }
                }
            )
        }
    ) { padding ->
        Column(
            modifier = Modifier
                .fillMaxSize()
                .padding(padding)
                .verticalScroll(rememberScrollState())
                .padding(horizontal = 14.dp, vertical = 8.dp),
            verticalArrangement = Arrangement.spacedBy(12.dp)
        ) {
            if (ui.isLoading) {
                CardBox {
                    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.Center) {
                        CircularProgressIndicator(Modifier.size(22.dp), strokeWidth = 2.dp)
                        Spacer(Modifier.width(12.dp))
                        Text("Загрузка и декодирование в 32-bit float...")
                    }
                }
            } else if (!ui.track.isLoaded) {
                CardBox {
                    Column(Modifier.fillMaxWidth().padding(vertical = 20.dp), horizontalAlignment = Alignment.CenterHorizontally) {
                        Icon(Icons.Rounded.GraphicEq, null, tint = Accent, modifier = Modifier.size(48.dp))
                        Spacer(Modifier.height(8.dp))
                        Text("Откройте аудиофайл", fontWeight = FontWeight.SemiBold, fontSize = 16.sp)
                        Text("WAV (16/24/32f), FLAC, MP3, M4A/AAC, OGG/OPUS", color = TextMuted, fontSize = 12.sp)
                        Spacer(Modifier.height(14.dp))
                        Button(onClick = { openLauncher.launch(arrayOf("audio/*")) }) {
                            Icon(Icons.Rounded.FolderOpen, null)
                            Spacer(Modifier.width(8.dp))
                            Text("Выбрать файл")
                        }
                    }
                }
            } else {
                // Track info + Waveform + Transport + Live Record
                CardBox {
                    Text(ui.track.fileName, fontWeight = FontWeight.SemiBold, maxLines = 1, overflow = TextOverflow.Ellipsis)
                    Text(ui.track.summaryBadge(), color = Accent, fontSize = 12.sp)
                    Spacer(Modifier.height(10.dp))

                    val posFrac = if (ui.track.totalFrames > 0) ui.positionFrame.toFloat() / ui.track.totalFrames else 0f
                    WaveformBar(
                        peaks = ui.waveform,
                        progress = posFrac,
                        loopEnabled = ui.loopEnabled,
                        loopStart = ui.loopStartFrac,
                        loopEnd = ui.loopEndFrac,
                        onSeek = { vm.seekFraction(it) }
                    )

                    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
                        Text(formatTime(ui.positionFrame.toDouble() / ui.track.sampleRate), fontSize = 11.sp, color = TextMuted)
                        Text(formatTime(ui.track.durationSec), fontSize = 11.sp, color = TextMuted)
                    }

                    Spacer(Modifier.height(8.dp))
                    Row(
                        Modifier.fillMaxWidth(),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.SpaceBetween
                    ) {
                        Row(horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                            SmallChip("A") { vm.setLoopA() }
                            SmallChip("B") { vm.setLoopB() }
                            SmallChip("Петля", ui.loopEnabled) { vm.toggleLoop() }
                        }

                        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                            FilledIconButton(
                                enabled = !ui.isExporting && !ui.isLoading,
                                onClick = { vm.togglePlay() },
                                modifier = Modifier.size(48.dp)
                            ) {
                                Icon(if (ui.isPlaying) Icons.Rounded.Pause else Icons.Rounded.PlayArrow, null)
                            }

                            FilledIconButton(
                                enabled = !ui.isExporting && !ui.isLoading,
                                onClick = { vm.toggleLiveRecord() },
                                colors = IconButtonDefaults.filledIconButtonColors(
                                    containerColor = if (ui.isLiveRecording) AccentRed else BgDark,
                                    contentColor = if (ui.isLiveRecording) Color.White else AccentRed
                                ),
                                modifier = Modifier.size(40.dp)
                            ) {
                                Icon(
                                    if (ui.isLiveRecording) Icons.Rounded.Stop else Icons.Rounded.FiberManualRecord,
                                    contentDescription = "Запись",
                                    modifier = Modifier.size(20.dp)
                                )
                            }
                        }

                        SmallChip(
                            label = "Оригинал",
                            selected = ui.dsp.bypass,
                            accent = AccentWarn
                        ) { vm.updateDsp { it.copy(bypass = !it.bypass) } }
                    }

                    if (ui.isLiveRecording) {
                        Spacer(Modifier.height(8.dp))
                        Row(
                            Modifier
                                .fillMaxWidth()
                                .clip(RoundedCornerShape(8.dp))
                                .background(AccentRed.copy(alpha = 0.16f))
                                .padding(horizontal = 10.dp, vertical = 6.dp),
                            verticalAlignment = Alignment.CenterVertically,
                            horizontalArrangement = Arrangement.SpaceBetween
                        ) {
                            Row(verticalAlignment = Alignment.CenterVertically) {
                                Box(Modifier.size(8.dp).clip(CircleShape).background(AccentRed))
                                Spacer(Modifier.width(8.dp))
                                Text("Идёт запись в WAV 32-bit float", fontSize = 12.sp, color = Color.White)
                            }
                            Text(formatTime(ui.liveRecordSeconds), fontSize = 12.sp, fontWeight = FontWeight.Bold, color = AccentRed)
                        }
                    }
                }
            }

            // Quick workspace bar: A/B comparison slots, Undo, Collapse inactive, Reset
            val isModified = ui.dsp.copy(bypass = false) != DspState()
            Row(
                Modifier
                    .fillMaxWidth()
                    .horizontalScroll(rememberScrollState()),
                horizontalArrangement = Arrangement.spacedBy(6.dp),
                verticalAlignment = Alignment.CenterVertically
            ) {
                SlotToggle(
                    activeSlot = ui.activeSlot,
                    hasSlotB = ui.hasSlotB,
                    onSelect = { vm.selectSlot(it) }
                )
                UtilityChip(
                    label = "Назад",
                    icon = Icons.Rounded.Undo,
                    enabled = ui.canUndo,
                    accent = Accent
                ) { vm.undo() }
                UtilityChip(
                    label = if (compactMode) "Все" else "Свернуть",
                    icon = if (compactMode) Icons.Rounded.UnfoldMore else Icons.Rounded.UnfoldLess,
                    enabled = true,
                    active = compactMode,
                    accent = AccentEngine
                ) { compactMode = !compactMode }
                UtilityChip(
                    label = "Сброс",
                    icon = Icons.Rounded.RestartAlt,
                    enabled = isModified || ui.dsp.bypass,
                    accent = AccentWarn
                ) { vm.resetAllDsp() }
            }

            // User-saved presets
            if (ui.userPresets.isNotEmpty()) {
                Row(
                    Modifier.horizontalScroll(rememberScrollState()),
                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Text("Мои:", fontSize = 12.sp, color = TextMuted)
                    ui.userPresets.forEach { preset ->
                        InputChip(
                            selected = false,
                            onClick = { vm.applyUserPreset(preset) },
                            label = { Text(preset.name, fontSize = 12.sp) },
                            trailingIcon = {
                                Icon(
                                    Icons.Rounded.Close,
                                    contentDescription = "Удалить",
                                    modifier = Modifier
                                        .size(14.dp)
                                        .clickable { vm.deleteUserPreset(preset.name) }
                                )
                            }
                        )
                    }
                }
            }

            ProScreenContent(
                ui = ui,
                dsp = ui.dsp,
                spectrum = ui.spectrum,
                vm = vm,
                showExpert = showExpert,
                compactMode = compactMode,
                selectedCurveNode = selectedCurveNode,
                onSelectCurveNode = { selectedCurveNode = it },
                onToggleExpert = { showExpert = !showExpert },
                onEditField = { editField = it },
                onImportModel = { modelLauncher.launch(arrayOf("*/*")) }
            )

            if (ui.isExporting) {
                CardBox {
                    Text("Экспорт... ${(ui.exportProgress * 100).toInt()}%", fontWeight = FontWeight.SemiBold)
                    Spacer(Modifier.height(6.dp))
                    LinearProgressIndicator(progress = { ui.exportProgress }, modifier = Modifier.fillMaxWidth())
                    TextButton(onClick = { vm.cancelExport() }) { Text("Отменить", color = AccentWarn) }
                }
            }

            Spacer(Modifier.height(24.dp))
        }
    }

    // Numeric input dialog
    editField?.let { field ->
        val nodeIdx = field.substringAfter('_', "").toIntOrNull()?.coerceIn(0, 5)
        val node = nodeIdx?.let { ui.dsp.curveNodes.getOrNull(it) }
        var text by remember(field) {
            mutableStateOf(
                when {
                    field == "pitch" -> String.format("%.2f", ui.dsp.pitchSemitones)
                    field == "tempo" -> String.format("%.1f", ui.dsp.tempoPercent)
                    field == "freq" -> formatHzValue(ui.dsp.freqShiftHz, withUnit = false)
                    field == "bandLow" -> String.format("%.1f", ui.dsp.bandLowSt)
                    field == "bandMid" -> String.format("%.1f", ui.dsp.bandMidSt)
                    field == "bandHigh" -> String.format("%.1f", ui.dsp.bandHighSt)
                    field == "hpss" -> "${(ui.dsp.hpssAmount * 100f).roundToInt()}"
                    field.startsWith("cf_") && node != null -> node.freqHz.roundToInt().toString()
                    field.startsWith("cg_") && node != null -> String.format("%.1f", node.gainSt)
                    field.startsWith("cq_") && node != null -> String.format("%.2f", node.q)
                    else -> ""
                }
            )
        }
        val title = when {
            field == "pitch" -> "Тональность (−24..+24 ст)"
            field == "tempo" -> "Темп (25..300%)"
            field == "freq" -> "Сдвиг частот (−60..+60 Гц)"
            field == "bandLow" -> "Низ < 300 Гц (−12..+12 ст)"
            field == "bandMid" -> "Середина 300–3к Гц (−12..+12 ст)"
            field == "bandHigh" -> "Верх > 3 кГц (−12..+12 ст)"
            field == "hpss" -> "Удары / атаки HPSS (−100..+100%)"
            field.startsWith("cf_") && nodeIdx != null -> "Точка 0${nodeIdx + 1}: частота (20..20000 Гц)"
            field.startsWith("cg_") && nodeIdx != null -> "Точка 0${nodeIdx + 1}: сдвиг (−12..+12 ст)"
            field.startsWith("cq_") && nodeIdx != null -> "Точка 0${nodeIdx + 1}: ширина Q (0.15..8.0)"
            else -> ""
        }
        val allowNegative = field == "pitch" || field == "freq" ||
            field == "bandLow" || field == "bandMid" || field == "bandHigh" ||
            field == "hpss" || field.startsWith("cg_")
        AlertDialog(
            onDismissRequest = { editField = null },
            title = { Text(title) },
            text = {
                OutlinedTextField(
                    value = text,
                    onValueChange = { text = it },
                    singleLine = true,
                    keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Decimal),
                    trailingIcon = if (allowNegative) {
                        {
                            TextButton(
                                onClick = {
                                    val t = text.trim().replace('−', '-')
                                    text = when {
                                        t.startsWith("-") -> t.drop(1)
                                        t.startsWith("+") -> "-" + t.drop(1)
                                        else -> "-$t"
                                    }
                                },
                                contentPadding = PaddingValues(horizontal = 8.dp)
                            ) {
                                Text("±", fontWeight = FontWeight.Bold, fontSize = 18.sp, color = Accent)
                            }
                        }
                    } else null
                )
            },
            confirmButton = {
                TextButton(onClick = {
                    val v = text.trim().replace('−', '-').replace(',', '.').toFloatOrNull()
                    if (v != null) {
                        when {
                            field == "pitch" -> vm.setPitch(v)
                            field == "tempo" -> vm.setTempo(v)
                            field == "freq" -> vm.updateDsp { it.copy(freqShiftHz = v.coerceIn(-60f, 60f)) }
                            field == "bandLow" -> vm.updateDsp { it.copy(bandLowSt = v.coerceIn(-12f, 12f)) }
                            field == "bandMid" -> vm.updateDsp { it.copy(bandMidSt = v.coerceIn(-12f, 12f)) }
                            field == "bandHigh" -> vm.updateDsp { it.copy(bandHighSt = v.coerceIn(-12f, 12f)) }
                            field == "hpss" -> vm.updateDsp { it.copy(hpssAmount = (v / 100f).coerceIn(-1f, 1f)) }
                            field.startsWith("cf_") && nodeIdx != null -> vm.updateCurveNode(nodeIdx) { it.copy(freqHz = v) }
                            field.startsWith("cg_") && nodeIdx != null -> vm.updateCurveNode(nodeIdx) { it.copy(gainSt = v) }
                            field.startsWith("cq_") && nodeIdx != null -> vm.updateCurveNode(nodeIdx) { it.copy(q = v) }
                        }
                    }
                    editField = null
                }) { Text("OK") }
            },
            dismissButton = { TextButton(onClick = { editField = null }) { Text("Отмена") } }
        )
    }

    // Save User Preset Dialog
    if (showSavePresetDialog) {
        var presetName by remember { mutableStateOf("") }
        AlertDialog(
            onDismissRequest = { showSavePresetDialog = false },
            title = { Text("Сохранить текущие настройки") },
            text = {
                OutlinedTextField(
                    value = presetName,
                    onValueChange = { presetName = it },
                    singleLine = true,
                    placeholder = { Text("Например: Ночь −12") }
                )
            },
            confirmButton = {
                TextButton(
                    enabled = presetName.isNotBlank(),
                    onClick = {
                        vm.saveCurrentAsPreset(presetName)
                        showSavePresetDialog = false
                    }
                ) { Text("Сохранить") }
            },
            dismissButton = { TextButton(onClick = { showSavePresetDialog = false }) { Text("Отмена") } }
        )
    }

    // Export Modal Sheet
    if (showExportSheet) {
        ExportBottomSheet(
            track = ui.track,
            settings = ui.exportSettings,
            isBypassed = ui.dsp.bypass,
            onUpdate = { vm.updateExportSettings(it) },
            onDismiss = { showExportSheet = false },
            onConfirm = {
                showExportSheet = false
                exportLauncher.launch(vm.suggestedExportFileName())
            }
        )
    }
}

@Composable
private fun ProScreenContent(
    ui: UiState,
    dsp: DspState,
    spectrum: List<Float>,
    vm: MainViewModel,
    showExpert: Boolean,
    compactMode: Boolean,
    selectedCurveNode: Int,
    onSelectCurveNode: (Int) -> Unit,
    onToggleExpert: () -> Unit,
    onEditField: (String) -> Unit,
    onImportModel: () -> Unit
) {
    val pitchActive = abs(dsp.pitchSemitones) > 0.005f || abs(dsp.tempoPercent - 100f) > 0.05f
    val engineShort = when (dsp.engine) {
        AudioEngineType.RUBBERBAND_R3 -> "R3"
        AudioEngineType.SIGNALSMITH -> "Signalsmith"
        AudioEngineType.TAPE_SINC -> "Tape"
    }
    val engineActive = dsp.preserveFormants && dsp.engine != AudioEngineType.TAPE_SINC
    val futureActive = dsp.futureMode != FutureMode.OFF && dsp.futureAmount > 0.005f
    val modActive = dsp.pitchModMode != PitchModMode.OFF
    val beatActive = abs(dsp.hpssAmount) > 0.005f ||
        abs(dsp.hpssLow) > 0.005f ||
        abs(dsp.hpssMid) > 0.005f ||
        abs(dsp.hpssHigh) > 0.005f
    val freqActive = abs(dsp.freqShiftHz) > 0.005f
    val reverbActive = dsp.reverbMix > 0.01f
    val outputActive = abs(dsp.gainDb) > 0.05f

    // 1. Pitch & Tempo (Sky Blue)
    ModuleCard(
        title = "Тональность и темп",
        icon = Icons.Rounded.Tune,
        accent = Accent,
        isActive = pitchActive,
        statusText = if (pitchActive) {
            String.format("%+.1f ст • %.0f%%", dsp.pitchSemitones, dsp.tempoPercent)
        } else null,
        collapsible = false,
        onReset = if (pitchActive) {
            { vm.updateDsp(forceUndo = true) { it.copy(pitchSemitones = 0f, tempoPercent = 100f) } }
        } else null
    ) {
        InsetBlock {
            Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween, verticalAlignment = Alignment.CenterVertically) {
                Text("Тональность (полутоны)", fontWeight = FontWeight.Medium, fontSize = 13.sp)
                ValuePill(String.format("%+.2f ст", dsp.pitchSemitones), Accent) { onEditField("pitch") }
            }
            val maxPitch = if (dsp.linkPitchTempo) 19.02f else 24f
            Slider(
                value = dsp.pitchSemitones.coerceIn(-24f, maxPitch),
                onValueChange = { vm.setPitch(it) },
                valueRange = -24f..maxPitch,
                colors = accentSliderColors(Accent)
            )
            Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceEvenly) {
                SmallChip("−1") { vm.setPitch(dsp.pitchSemitones - 1f) }
                SmallChip("−0.1") { vm.setPitch(dsp.pitchSemitones - 0.1f) }
                SmallChip("0") { vm.setPitch(0f) }
                SmallChip("+0.1") { vm.setPitch(dsp.pitchSemitones + 0.1f) }
                SmallChip("+1") { vm.setPitch(dsp.pitchSemitones + 1f) }
            }
        }

        Spacer(Modifier.height(6.dp))
        Row(
            Modifier
                .fillMaxWidth()
                .clip(RoundedCornerShape(10.dp))
                .background(if (dsp.linkPitchTempo) Accent.copy(alpha = 0.12f) else SurfaceInset)
                .border(
                    width = 1.dp,
                    color = if (dsp.linkPitchTempo) Accent.copy(alpha = 0.4f) else BorderSubtle.copy(alpha = 0.6f),
                    shape = RoundedCornerShape(10.dp)
                )
                .padding(horizontal = 10.dp, vertical = 2.dp),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.SpaceBetween
        ) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Icon(Icons.Rounded.Link, null, tint = if (dsp.linkPitchTempo) Accent else TextMuted, modifier = Modifier.size(17.dp))
                Spacer(Modifier.width(7.dp))
                Text("Привязать тональность к темпу", fontSize = 12.5.sp)
            }
            Switch(
                checked = dsp.linkPitchTempo,
                onCheckedChange = { vm.toggleLink(it) },
                colors = accentSwitchColors(Accent),
                modifier = Modifier.scale(0.85f)
            )
        }

        Spacer(Modifier.height(6.dp))
        InsetBlock {
            Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween, verticalAlignment = Alignment.CenterVertically) {
                Text("Темп", fontWeight = FontWeight.Medium, fontSize = 13.sp)
                ValuePill(String.format("%.1f%%", dsp.tempoPercent), Accent) { onEditField("tempo") }
            }
            Slider(
                value = dsp.tempoPercent,
                onValueChange = { vm.setTempo(it) },
                valueRange = 25f..300f,
                colors = accentSliderColors(Accent)
            )
            Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceEvenly) {
                SmallChip("−5%") { vm.setTempo(dsp.tempoPercent - 5f) }
                SmallChip("−1%") { vm.setTempo(dsp.tempoPercent - 1f) }
                SmallChip("100%") { vm.setTempo(100f) }
                SmallChip("+1%") { vm.setTempo(dsp.tempoPercent + 1f) }
                SmallChip("+5%") { vm.setTempo(dsp.tempoPercent + 5f) }
            }
        }
    }

    // 2. DSP Engine & Formants (Indigo)
    ModuleCard(
        title = "DSP-движок",
        icon = Icons.Rounded.Memory,
        accent = AccentEngine,
        isActive = engineActive,
        statusText = if (engineActive) {
            "$engineShort • ф. ${String.format("%+.1f", dsp.formantSemitones)}"
        } else engineShort,
        compactMode = compactMode
    ) {
        Row(
            Modifier.horizontalScroll(rememberScrollState()),
            horizontalArrangement = Arrangement.spacedBy(6.dp)
        ) {
            AudioEngineType.entries.forEach { eng ->
                ModeChip(
                    label = eng.label,
                    selected = dsp.engine == eng,
                    accent = AccentEngine
                ) { vm.selectEngine(eng) }
            }
        }
        Spacer(Modifier.height(6.dp))
        Text(dsp.engine.desc, color = TextMuted, fontSize = 11.sp, lineHeight = 15.sp)

        if (dsp.engine != AudioEngineType.TAPE_SINC) {
            Spacer(Modifier.height(8.dp))
            Row(
                Modifier.fillMaxWidth(),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.SpaceBetween
            ) {
                Text("Сохранять / сдвигать форманты", fontSize = 13.sp)
                Switch(
                    checked = dsp.preserveFormants,
                    onCheckedChange = { v -> vm.updateDsp(forceUndo = true) { it.copy(preserveFormants = v) } },
                    colors = accentSwitchColors(AccentEngine),
                    modifier = Modifier.scale(0.88f)
                )
            }
            if (dsp.preserveFormants) {
                LabeledSlider(
                    label = "Сдвиг формант (от оригинала)",
                    value = dsp.formantSemitones.coerceIn(-30f, 12f),
                    range = -30f..12f,
                    valueText = String.format("%+.1f ст", dsp.formantSemitones),
                    accent = AccentEngine
                ) { v -> vm.updateDsp { it.copy(formantSemitones = v) } }
            }

            Spacer(Modifier.height(2.dp))
            Row(
                Modifier
                    .clip(RoundedCornerShape(8.dp))
                    .clickable { onToggleExpert() }
                    .padding(vertical = 4.dp, horizontal = 2.dp),
                verticalAlignment = Alignment.CenterVertically
            ) {
                Icon(
                    if (showExpert) Icons.Rounded.ExpandLess else Icons.Rounded.ExpandMore,
                    null,
                    tint = AccentEngine,
                    modifier = Modifier.size(18.dp)
                )
                Spacer(Modifier.width(4.dp))
                Text("Экспертные настройки алгоритма", fontSize = 12.sp, color = AccentEngine, fontWeight = FontWeight.Medium)
            }
            if (showExpert) {
                Spacer(Modifier.height(4.dp))
                if (dsp.engine == AudioEngineType.SIGNALSMITH) {
                    OptionRow("Перекрытие", listOf("Default (4×)", "High (8×)", "Fast"), dsp.signalsmithMode, AccentEngine) { v ->
                        vm.updateDsp(forceUndo = true) { it.copy(signalsmithMode = v) }
                    }
                } else {
                    OptionRow("Окно", listOf("Standard", "Short", "Long"), dsp.window, AccentEngine) { v ->
                        vm.updateDsp(forceUndo = true) { it.copy(window = v) }
                    }
                    Spacer(Modifier.height(4.dp))
                    OptionRow("Стерео", listOf("Together", "Apart"), dsp.channelsMode, AccentEngine) { v ->
                        vm.updateDsp(forceUndo = true) { it.copy(channelsMode = v) }
                    }
                }
            }
        }
    }

    // Future Reading (Cyan)
    val futPct = (dsp.futureAmount * 100f).roundToInt()
    val futStatus = when {
        dsp.futureMode == FutureMode.OFF -> "Выкл"
        futPct == 0 -> "${dsp.futureMode.label} 0%"
        else -> "${dsp.futureMode.label} $futPct%"
    }
    ModuleCard(
        title = "Чтение будущего",
        icon = Icons.Rounded.FastForward,
        accent = AccentFuture,
        isActive = futureActive,
        statusText = futStatus,
        compactMode = compactMode,
        onReset = if (dsp.futureMode != FutureMode.OFF) {
            { vm.updateDsp(forceUndo = true) { it.copy(futureMode = FutureMode.OFF, futureAmount = 0f, futureHorizonMs = 350f, futureBrightnessHz = 2400f) } }
        } else null
    ) {
        Text(
            dsp.futureMode.desc,
            fontSize = 11.sp,
            color = TextMuted,
            lineHeight = 15.sp
        )
        Spacer(Modifier.height(6.dp))
        Row(
            Modifier.horizontalScroll(rememberScrollState()),
            horizontalArrangement = Arrangement.spacedBy(5.dp)
        ) {
            FutureMode.entries.forEach { mode ->
                ModeChip(
                    label = mode.label,
                    selected = dsp.futureMode == mode,
                    accent = AccentFuture
                ) {
                    vm.updateDsp(forceUndo = true) { d ->
                        val nextAmt = if (mode != FutureMode.OFF && d.futureAmount < 0.01f) 0.55f else d.futureAmount
                        d.copy(futureMode = mode, futureAmount = nextAmt)
                    }
                }
            }
        }
        if (dsp.futureMode != FutureMode.OFF) {
            Spacer(Modifier.height(8.dp))
            LabeledSlider(
                label = "Сила",
                value = dsp.futureAmount,
                range = 0f..1f,
                valueText = "$futPct%",
                accent = AccentFuture
            ) { v -> vm.updateDsp { it.copy(futureAmount = v) } }
            LabeledSlider(
                label = "Горизонт",
                value = dsp.futureHorizonMs,
                range = 50f..1500f,
                valueText = "${dsp.futureHorizonMs.roundToInt()} мс",
                accent = AccentFuture
            ) { v -> vm.updateDsp { it.copy(futureHorizonMs = v) } }
            if (dsp.futureMode == FutureMode.SHADOW || dsp.futureMode == FutureMode.BOTH) {
                val bMin = ln(300.0)
                val bMax = ln(12000.0)
                val bFrac = ((ln(dsp.futureBrightnessHz.toDouble().coerceIn(300.0, 12000.0)) - bMin) / (bMax - bMin)).toFloat()
                val bHz = dsp.futureBrightnessHz.roundToInt()
                val bLabel = if (bHz >= 1000) String.format("%.1f кГц", bHz / 1000f) else "$bHz Гц"
                LabeledSlider(
                    label = "Яркость тени",
                    value = bFrac,
                    range = 0f..1f,
                    valueText = bLabel,
                    accent = AccentFuture
                ) { u ->
                    val newHz = exp(bMin + u.coerceIn(0f, 1f) * (bMax - bMin)).toFloat()
                    vm.updateDsp { it.copy(futureBrightnessHz = newHz) }
                }
            }
        }
    }

    // 3. Pitch Modulation (Violet)
    ModuleCard(
        title = "Модуляция тона",
        icon = Icons.Rounded.Timeline,
        accent = AccentMod,
        isActive = modActive,
        statusText = if (modActive) dsp.pitchModMode.label else "Выкл",
        compactMode = compactMode,
        onReset = if (modActive) {
            {
                vm.updateDsp(forceUndo = true) {
                    it.copy(
                        pitchModMode = PitchModMode.OFF,
                        bandLowSt = 0f,
                        bandMidSt = 0f,
                        bandHighSt = 0f,
                        curveNodes = defaultPitchCurveNodes(),
                        curveDepth = 1f,
                        curveTopoPhase = 0f,
                        curveTopoMobius = false,
                        topoCurve = defaultTopoCurve()
                    )
                }
            }
        } else null
    ) {
        Text(
            "Случайное плавание высоты во времени, 3 полосы частот или параметрическая кривая.",
            fontSize = 11.sp,
            color = TextMuted,
            lineHeight = 15.sp
        )
        Spacer(Modifier.height(6.dp))
        Row(
            Modifier.horizontalScroll(rememberScrollState()),
            horizontalArrangement = Arrangement.spacedBy(5.dp)
        ) {
            PitchModMode.entries.forEach { mode ->
                ModeChip(
                    label = mode.label,
                    selected = dsp.pitchModMode == mode,
                    accent = AccentMod
                ) { vm.updateDsp(forceUndo = true) { it.copy(pitchModMode = mode) } }
            }
        }
        when (dsp.pitchModMode) {
            PitchModMode.RANDOM -> {
                Spacer(Modifier.height(8.dp))
                EffectSlider(
                    title = "Глубина отклонения",
                    desc = "Максимальный случайный сдвиг тона от текущей настройки.",
                    valueText = String.format("±%.2f ст", dsp.driftDepth),
                    value = dsp.driftDepth,
                    range = 0f..2f,
                    accent = AccentMod,
                    onChange = { v -> vm.updateDsp { it.copy(driftDepth = v) } },
                    onReset = { vm.updateDsp(forceUndo = true) { it.copy(driftDepth = 0.6f) } },
                    showReset = abs(dsp.driftDepth - 0.6f) > 0.01f
                )
                val periodSec = 10.0 * 0.12.pow(dsp.driftSpeed.toDouble())
                EffectSlider(
                    title = "Скорость",
                    desc = "Средний интервал перехода к новому случайному значению.",
                    valueText = String.format("%.1f с", periodSec),
                    value = dsp.driftSpeed,
                    range = 0f..1f,
                    accent = AccentMod,
                    onChange = { v -> vm.updateDsp { it.copy(driftSpeed = v) } },
                    onReset = { vm.updateDsp(forceUndo = true) { it.copy(driftSpeed = 0.45f) } },
                    showReset = abs(dsp.driftSpeed - 0.45f) > 0.01f
                )
            }
            PitchModMode.MULTIBAND -> {
                Spacer(Modifier.height(8.dp))
                EffectSlider(
                    title = "Низ (< 300 Гц)",
                    desc = "Сдвиг низких частот в полутонах.",
                    valueText = String.format("%+.1f ст", dsp.bandLowSt),
                    onValueClick = { onEditField("bandLow") },
                    value = dsp.bandLowSt,
                    range = -12f..12f,
                    accent = AccentMod,
                    onChange = { v -> vm.updateDsp { it.copy(bandLowSt = v) } },
                    onReset = { vm.updateDsp(forceUndo = true) { it.copy(bandLowSt = 0f) } }
                )
                EffectSlider(
                    title = "Середина (300 Гц – 3 кГц)",
                    desc = "Сдвиг средних частот в полутонах.",
                    valueText = String.format("%+.1f ст", dsp.bandMidSt),
                    onValueClick = { onEditField("bandMid") },
                    value = dsp.bandMidSt,
                    range = -12f..12f,
                    accent = AccentMod,
                    onChange = { v -> vm.updateDsp { it.copy(bandMidSt = v) } },
                    onReset = { vm.updateDsp(forceUndo = true) { it.copy(bandMidSt = 0f) } }
                )
                EffectSlider(
                    title = "Верх (> 3 кГц)",
                    desc = "Сдвиг высоких частот в полутонах.",
                    valueText = String.format("%+.1f ст", dsp.bandHighSt),
                    onValueClick = { onEditField("bandHigh") },
                    value = dsp.bandHighSt,
                    range = -12f..12f,
                    accent = AccentMod,
                    onChange = { v -> vm.updateDsp { it.copy(bandHighSt = v) } },
                    onReset = { vm.updateDsp(forceUndo = true) { it.copy(bandHighSt = 0f) } }
                )
            }
            PitchModMode.CURVE -> {
                Spacer(Modifier.height(6.dp))
                LabeledSlider(
                    label = "Глубина (масштаб сдвига)",
                    value = dsp.curveDepth,
                    range = 0f..1f,
                    valueText = "${(dsp.curveDepth * 100f).roundToInt()}%",
                    accent = AccentMod
                ) { v -> vm.updateDsp { it.copy(curveDepth = v) } }
                Row(
                    Modifier.horizontalScroll(rememberScrollState()),
                    horizontalArrangement = Arrangement.spacedBy(6.dp)
                ) {
                    ModeChip(
                        label = "6 точек",
                        selected = !dsp.curveTopoMode,
                        accent = AccentMod
                    ) { vm.updateDsp(forceUndo = true) { it.copy(curveTopoMode = false) } }
                    ModeChip(
                        label = "50 полос (топология)",
                        selected = dsp.curveTopoMode,
                        accent = AccentMod
                    ) { vm.updateDsp(forceUndo = true) { it.copy(curveTopoMode = true) } }
                }
                if (!dsp.curveTopoMode) {
                    PitchCurveEditor(
                        nodes = dsp.curveNodes,
                        spectrum = spectrum,
                        curveDepth = dsp.curveDepth,
                        selectedIndex = selectedCurveNode,
                        onSelect = onSelectCurveNode,
                        onNodeChange = { idx, fn -> vm.updateCurveNode(idx, fn) },
                        onEditField = onEditField,
                        onResetAll = { vm.resetPitchCurve() }
                    )
                } else {
                    TopoCurveEditor(
                        topo = dsp.topoCurve,
                        spectrum = spectrum,
                        curveDepth = dsp.curveDepth,
                        phase = dsp.curveTopoPhase,
                        mobius = dsp.curveTopoMobius,
                        onTopoChange = { vals, force -> vm.updateTopoCurve(vals, force) },
                        onPhaseChange = { ph -> vm.updateDsp { it.copy(curveTopoPhase = ph) } },
                        onToggleMobius = { vm.updateDsp(forceUndo = true) { it.copy(curveTopoMobius = !it.curveTopoMobius) } },
                        onApplyPreset = { vm.applyTopoPreset(it) },
                        onTransform = { vm.transformTopoCurve(it) }
                    )
                }
            }
            PitchModMode.OFF -> Unit
        }
    }

    // AI Stem Separation (MDX-Net ONNX, Gold)
    val selectedModel = ui.mdxModels.firstOrNull { it.path == ui.selectedMdxModelPath }
    val aiActive = ui.hasStem || ui.isSeparating
    val aiStatus = when {
        ui.isSeparating -> "${(ui.separationProgress * 100f).roundToInt()}%"
        ui.hasStem -> "${(dsp.stemPrimaryGain * 100f).roundToInt()}% / ${(dsp.stemResidualGain * 100f).roundToInt()}%"
        ui.mdxModels.isEmpty() -> "Нет моделей"
        else -> "Готов"
    }
    ModuleCard(
        title = "ИИ-разделение (MDX-Net)",
        icon = Icons.Rounded.AutoAwesome,
        accent = AccentAi,
        isActive = aiActive,
        statusText = aiStatus,
        compactMode = compactMode,
        onReset = if (ui.hasStem && !ui.isSeparating) {
            { vm.updateDsp(forceUndo = true) { it.copy(stemPrimaryGain = 1f, stemResidualGain = 1f) } }
        } else null
    ) {
        Text(
            "Локальные модели UVR MDX-Net (.onnx): ударные, вокал, бас, де-реверб. Хранятся в памяти телефона, вне APK.",
            fontSize = 11.sp,
            color = TextMuted,
            lineHeight = 15.sp
        )
        Spacer(Modifier.height(6.dp))
        Row(
            Modifier.horizontalScroll(rememberScrollState()),
            horizontalArrangement = Arrangement.spacedBy(5.dp),
            verticalAlignment = Alignment.CenterVertically
        ) {
            ui.mdxModels.forEach { m ->
                val shortName = m.fileName.removeSuffix(".onnx")
                ModeChip(
                    label = shortName,
                    selected = m.path == ui.selectedMdxModelPath,
                    accent = AccentAi
                ) { vm.selectMdxModel(m.path) }
            }
            SmallChip("+ Модель (.onnx)", selected = false, accent = AccentAi) {
                onImportModel()
            }
        }
        if (selectedModel != null) {
            Spacer(Modifier.height(6.dp))
            val mb = selectedModel.sizeBytes / (1024f * 1024f)
            Row(
                Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Text(
                    String.format("%.1f МБ • %d×%d", mb, selectedModel.dimF, selectedModel.dimT),
                    fontSize = 11.sp,
                    color = TextMuted
                )
                Text(
                    "Удалить",
                    fontSize = 11.sp,
                    color = AccentWarn,
                    modifier = Modifier
                        .clip(RoundedCornerShape(6.dp))
                        .clickable(enabled = !ui.isSeparating) { vm.deleteMdxModel(selectedModel.path) }
                        .padding(horizontal = 6.dp, vertical = 2.dp)
                )
            }
            Spacer(Modifier.height(4.dp))
            Row(
                Modifier.horizontalScroll(rememberScrollState()),
                horizontalArrangement = Arrangement.spacedBy(4.dp),
                verticalAlignment = Alignment.CenterVertically
            ) {
                Text("n_fft:", fontSize = 11.sp, color = TextMuted)
                MdxSeparator.SUPPORTED_N_FFT.forEach { nf ->
                    if (nf / 2 + 1 >= selectedModel.dimF) {
                        SmallChip(
                            label = "$nf",
                            selected = selectedModel.nFft == nf,
                            accent = AccentAi
                        ) { vm.updateSelectedMdxNFft(nf) }
                    }
                }
            }
            Spacer(Modifier.height(8.dp))
            if (ui.isSeparating) {
                Row(
                    Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.SpaceBetween,
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Text(
                        "Разделение... ${(ui.separationProgress * 100f).roundToInt()}%",
                        fontSize = 12.sp,
                        fontWeight = FontWeight.SemiBold,
                        color = AccentAi
                    )
                    Text(
                        "Отменить",
                        fontSize = 11.5.sp,
                        color = AccentWarn,
                        modifier = Modifier
                            .clip(RoundedCornerShape(6.dp))
                            .clickable { vm.cancelSeparation() }
                            .padding(horizontal = 6.dp, vertical = 2.dp)
                    )
                }
                Spacer(Modifier.height(4.dp))
                LinearProgressIndicator(
                    progress = { ui.separationProgress },
                    modifier = Modifier.fillMaxWidth(),
                    color = AccentAi
                )
            } else {
                val canRun = ui.track.isLoaded && !ui.isExporting && !ui.isLoading && !ui.isLiveRecording
                Button(
                    onClick = { vm.startSeparation() },
                    enabled = canRun,
                    modifier = Modifier.fillMaxWidth(),
                    colors = ButtonDefaults.buttonColors(containerColor = AccentAi, contentColor = BgDark)
                ) {
                    Text(if (ui.hasStem) "Разделить заново" else "Разделить трек", fontWeight = FontWeight.SemiBold)
                }
            }
        }
        if (ui.hasStem && !ui.isSeparating) {
            Spacer(Modifier.height(8.dp))
            Row(
                Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Text(
                    "Готово: ${ui.stemModelName ?: "стем"}",
                    fontSize = 11.5.sp,
                    color = AccentAi,
                    fontWeight = FontWeight.Medium,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                    modifier = Modifier.weight(1f)
                )
                Text(
                    "Очистить",
                    fontSize = 11.sp,
                    color = TextMuted,
                    modifier = Modifier
                        .clip(RoundedCornerShape(6.dp))
                        .clickable { vm.clearStem() }
                        .padding(horizontal = 6.dp, vertical = 2.dp)
                )
            }
            Spacer(Modifier.height(4.dp))
            Row(
                Modifier.horizontalScroll(rememberScrollState()),
                horizontalArrangement = Arrangement.spacedBy(5.dp)
            ) {
                val isBoth = dsp.stemPrimaryGain > 0.99f && dsp.stemResidualGain > 0.99f
                val isNoStem = dsp.stemPrimaryGain < 0.01f && dsp.stemResidualGain > 0.99f
                val isOnlyStem = dsp.stemPrimaryGain > 0.99f && dsp.stemResidualGain < 0.01f
                ModeChip("Оба", isBoth, AccentAi) {
                    vm.updateDsp(forceUndo = true) { it.copy(stemPrimaryGain = 1f, stemResidualGain = 1f) }
                }
                ModeChip("Убрать стем", isNoStem, AccentAi) {
                    vm.updateDsp(forceUndo = true) { it.copy(stemPrimaryGain = 0f, stemResidualGain = 1f) }
                }
                ModeChip("Только стем", isOnlyStem, AccentAi) {
                    vm.updateDsp(forceUndo = true) { it.copy(stemPrimaryGain = 1f, stemResidualGain = 0f) }
                }
            }
            Spacer(Modifier.height(6.dp))
            LabeledSlider(
                label = "Стем (выход)",
                value = dsp.stemPrimaryGain,
                range = 0f..1f,
                valueText = "${(dsp.stemPrimaryGain * 100f).roundToInt()}%",
                accent = AccentAi
            ) { v -> vm.updateDsp { it.copy(stemPrimaryGain = v) } }
            LabeledSlider(
                label = "Остальное",
                value = dsp.stemResidualGain,
                range = 0f..1f,
                valueText = "${(dsp.stemResidualGain * 100f).roundToInt()}%",
                accent = AccentAi
            ) { v -> vm.updateDsp { it.copy(stemResidualGain = v) } }
        }
    }

    // 4. Transients / Beats — 3-band multi-window HPSS (Orange)
    var showHpssBands by remember { mutableStateOf(false) }
    val beatPct = (dsp.hpssAmount * 100f).roundToInt()
    val hasBandOffsets = abs(dsp.hpssLow) > 0.005f || abs(dsp.hpssMid) > 0.005f || abs(dsp.hpssHigh) > 0.005f
    val beatStatus = when {
        !beatActive -> "Выкл"
        hasBandOffsets && beatPct == 0 -> "Полосы"
        hasBandOffsets -> "${String.format("%+d%%", beatPct)}*"
        else -> String.format("%+d%%", beatPct)
    }
    ModuleCard(
        title = "Удары / атаки (HPSS)",
        icon = Icons.Rounded.Bolt,
        accent = AccentBeat,
        isActive = beatActive,
        statusText = beatStatus,
        compactMode = compactMode,
        onReset = if (beatActive) {
            {
                vm.updateDsp(forceUndo = true) {
                    it.copy(hpssAmount = 0f, hpssLow = 0f, hpssMid = 0f, hpssHigh = 0f)
                }
            }
        } else null
    ) {
        EffectSlider(
            title = "Выраженность",
            desc = "3-полосное спектральное разделение ударных (окна 165 / 112 / 69 мс). Влево — тише удары, вправо — ярче. На 0% отключено.",
            valueText = if (beatPct == 0) "0%" else String.format("%+d%%", beatPct),
            onValueClick = { onEditField("hpss") },
            value = dsp.hpssAmount,
            range = -1f..1f,
            accent = AccentBeat,
            onChange = { v -> vm.updateDsp { it.copy(hpssAmount = v) } },
            onReset = { vm.updateDsp(forceUndo = true) { it.copy(hpssAmount = 0f) } },
            showReset = false
        )
        if (dsp.engine != AudioEngineType.TAPE_SINC) {
            Spacer(Modifier.height(4.dp))
            Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                ModeChip(
                    label = "До движка (точнее)",
                    selected = dsp.hpssPreEngine,
                    accent = AccentBeat
                ) { vm.updateDsp(forceUndo = true) { it.copy(hpssPreEngine = true) } }
                ModeChip(
                    label = "После (быстрее отклик)",
                    selected = !dsp.hpssPreEngine,
                    accent = AccentBeat
                ) { vm.updateDsp(forceUndo = true) { it.copy(hpssPreEngine = false) } }
            }
        }
        Spacer(Modifier.height(2.dp))
        Row(
            Modifier
                .clip(RoundedCornerShape(8.dp))
                .clickable { showHpssBands = !showHpssBands }
                .padding(vertical = 4.dp, horizontal = 2.dp),
            verticalAlignment = Alignment.CenterVertically
        ) {
            Icon(
                if (showHpssBands) Icons.Rounded.ExpandLess else Icons.Rounded.ExpandMore,
                null,
                tint = AccentBeat,
                modifier = Modifier.size(18.dp)
            )
            Spacer(Modifier.width(4.dp))
            Text("По типам (низ / середина / верх)", fontSize = 12.sp, color = AccentBeat, fontWeight = FontWeight.Medium)
        }
        if (showHpssBands) {
            Spacer(Modifier.height(4.dp))
            val lowPct = (dsp.hpssLow * 100f).roundToInt()
            val midPct = (dsp.hpssMid * 100f).roundToInt()
            val highPct = (dsp.hpssHigh * 100f).roundToInt()
            LabeledSlider(
                label = "Бочка / том (< 250 Гц)",
                value = dsp.hpssLow,
                range = -1f..1f,
                valueText = if (lowPct == 0) "0%" else String.format("%+d%%", lowPct),
                accent = AccentBeat
            ) { v -> vm.updateDsp { it.copy(hpssLow = v) } }
            LabeledSlider(
                label = "Снейр / тело (250–2.8k)",
                value = dsp.hpssMid,
                range = -1f..1f,
                valueText = if (midPct == 0) "0%" else String.format("%+d%%", midPct),
                accent = AccentBeat
            ) { v -> vm.updateDsp { it.copy(hpssMid = v) } }
            LabeledSlider(
                label = "Хэты / щелчки (> 2.8k)",
                value = dsp.hpssHigh,
                range = -1f..1f,
                valueText = if (highPct == 0) "0%" else String.format("%+d%%", highPct),
                accent = AccentBeat
            ) { v -> vm.updateDsp { it.copy(hpssHigh = v) } }
        }
    }

    // 5. Frequency Shift (Teal)
    ModuleCard(
        title = "Сдвиг частот (Гц)",
        icon = Icons.Rounded.Waves,
        accent = AccentFreq,
        isActive = freqActive,
        statusText = if (freqActive) formatHzValue(dsp.freqShiftHz, withUnit = true) else "0 Гц",
        compactMode = compactMode,
        onReset = if (freqActive) {
            { vm.updateDsp(forceUndo = true) { it.copy(freqShiftHz = 0f) } }
        } else null
    ) {
        EffectSlider(
            title = "Смещение спектра",
            desc = "Прибавляет или вычитает одинаковое число герц ко всем частотам (в отличие от тональности).",
            valueText = formatHzValue(dsp.freqShiftHz, withUnit = true),
            onValueClick = { onEditField("freq") },
            value = hzToSlider(dsp.freqShiftHz),
            range = -1f..1f,
            accent = AccentFreq,
            onChange = { u -> vm.updateDsp { it.copy(freqShiftHz = sliderToHz(u)) } },
            onReset = { vm.updateDsp(forceUndo = true) { it.copy(freqShiftHz = 0f) } },
            showReset = false
        )
    }

    // 6. Stereo Reverb (Rose)
    ModuleCard(
        title = "Реверберация",
        icon = Icons.Rounded.BlurOn,
        accent = AccentReverb,
        isActive = reverbActive,
        statusText = if (reverbActive) "${(dsp.reverbMix * 100).toInt()}%" else "Выкл",
        compactMode = compactMode,
        onReset = if (reverbActive) {
            { vm.updateDsp(forceUndo = true) { it.copy(reverbMix = 0f) } }
        } else null
    ) {
        LabeledSlider(
            label = "Стерео-реверберация (Mix)",
            value = dsp.reverbMix,
            range = 0f..1f,
            valueText = "${(dsp.reverbMix * 100).toInt()}%",
            accent = AccentReverb
        ) { v -> vm.updateDsp { it.copy(reverbMix = v) } }
        if (reverbActive) {
            LabeledSlider(
                label = "Размер комнаты",
                value = dsp.reverbRoom,
                range = 0.1f..0.98f,
                valueText = "${(dsp.reverbRoom * 100).toInt()}%",
                accent = AccentReverb
            ) { v -> vm.updateDsp { it.copy(reverbRoom = v) } }
            LabeledSlider(
                label = "Затухание ВЧ",
                value = dsp.reverbDamp,
                range = 0f..1f,
                valueText = "${(dsp.reverbDamp * 100).toInt()}%",
                accent = AccentReverb
            ) { v -> vm.updateDsp { it.copy(reverbDamp = v) } }
        }
    }

    // 7. Output & Limiter (Emerald)
    ModuleCard(
        title = "Выход и защита",
        icon = Icons.Rounded.VolumeUp,
        accent = AccentGreen,
        isActive = outputActive,
        statusText = String.format("%+.1f dB", dsp.gainDb),
        compactMode = compactMode,
        onReset = if (outputActive) {
            { vm.updateDsp(forceUndo = true) { it.copy(gainDb = 0f) } }
        } else null
    ) {
        LabeledSlider(
            label = "Громкость (Gain)",
            value = dsp.gainDb,
            range = -12f..6f,
            valueText = String.format("%+.1f dB", dsp.gainDb),
            accent = AccentGreen
        ) { v -> vm.updateDsp { it.copy(gainDb = v) } }
        Row(
            Modifier.fillMaxWidth(),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.SpaceBetween
        ) {
            Text("Пик-лимитер (защита от клиппинга)", fontSize = 13.sp)
            Switch(
                checked = dsp.limiterEnabled,
                onCheckedChange = { v -> vm.updateDsp(forceUndo = true) { it.copy(limiterEnabled = v) } },
                colors = accentSwitchColors(AccentGreen),
                modifier = Modifier.scale(0.88f)
            )
        }
    }
}

private val CurveNodeColors = listOf(
    Color(0xFFEA580C), // 1 orange-red
    Color(0xFFF59E0B), // 2 amber
    Color(0xFF14B8A6), // 3 teal
    Color(0xFF22C55E), // 4 green
    Color(0xFF06B6D4), // 5 cyan
    Color(0xFF3B82F6)  // 6 blue
)

private val GraphBg = Color(0xFF080D16)
private val GraphGrid = Color(0xFF1E293B)
private val CurvePosFill = Color(0x55F59E0B)
private val CurvePosStroke = Color(0xFFFBBF24)
private val CurveNegFill = Color(0x550EA5E9)
private val CurveNegStroke = Color(0xFF38BDF8)

private val kLogFMin = ln(20.0)
private val kLogFMax = ln(20000.0)
private val kLogQMin = ln(0.15)
private val kLogQMax = ln(8.0)

private fun freqToXFrac(freqHz: Double): Float =
    ((ln(freqHz.coerceIn(20.0, 20000.0)) - kLogFMin) / (kLogFMax - kLogFMin)).toFloat()

private fun xFracToFreq(frac: Float): Float =
    exp(kLogFMin + frac.coerceIn(0f, 1f) * (kLogFMax - kLogFMin)).toFloat()

private fun stToYFrac(st: Double): Float =
    (0.5 - st.coerceIn(-12.0, 12.0) / 24.0).toFloat()

private fun yFracToSt(frac: Float): Float =
    ((0.5f - frac.coerceIn(0f, 1f)) * 24f).coerceIn(-12f, 12f)

private fun formatCurveFreq(hz: Float): String {
    val r = hz.roundToInt()
    return if (r >= 1000) String.format("%.1fk", r / 1000f) else "$r"
}

@Composable
private fun TopoCurveEditor(
    topo: List<Float>,
    spectrum: List<Float>,
    curveDepth: Float,
    phase: Float,
    mobius: Boolean,
    onTopoChange: (List<Float>, Boolean) -> Unit,
    onPhaseChange: (Float) -> Unit,
    onToggleMobius: () -> Unit,
    onApplyPreset: (TopoPreset) -> Unit,
    onTransform: (String) -> Unit
) {
    var wideBrush by remember { mutableStateOf(true) }
    val latestTopo by rememberUpdatedState(topo)
    val latestPhase by rememberUpdatedState(phase)
    val latestMobius by rememberUpdatedState(mobius)
    val latestWide by rememberUpdatedState(wideBrush)
    val latestOnChange by rememberUpdatedState(onTopoChange)

    val density = LocalDensity.current
    val padLeft = with(density) { 8.dp.toPx() }
    val padRight = with(density) { 26.dp.toPx() }
    val padTop = with(density) { 10.dp.toPx() }
    val padBottom = with(density) { 20.dp.toPx() }

    val labelPaint = remember(density) {
        android.graphics.Paint().apply {
            isAntiAlias = true
            color = TextMuted.toArgb()
            textSize = with(density) { 9.sp.toPx() }
            textAlign = android.graphics.Paint.Align.CENTER
        }
    }
    val yLabelPaint = remember(density) {
        android.graphics.Paint().apply {
            isAntiAlias = true
            color = TextMuted.toArgb()
            textSize = with(density) { 9.sp.toPx() }
            textAlign = android.graphics.Paint.Align.RIGHT
        }
    }

    fun paintPoint(arr: MutableList<Float>, screenIdx: Int, st: Float) {
        val n = TOPO_POINT_COUNT
        val ph = latestPhase
        val mob = latestMobius
        val radius = if (latestWide) 2 else 0
        for (d in -radius..radius) {
            val sIdx = screenIdx + d
            if (sIdx !in 0 until n) continue
            val w = if (radius == 0) 1f else exp(-(d * d) / 2.2f)
            val u = (sIdx.toFloat() / n.toFloat()) - ph
            val wraps = floor(u.toDouble()).toInt()
            val uw = u - wraps.toFloat()
            val tIdx = (floor((uw * n).toDouble()).toInt() % n + n) % n
            val sgn = if (mob && (wraps and 1) != 0) -1f else 1f
            val target = (st * sgn).coerceIn(-12f, 12f)
            arr[tIdx] = (arr[tIdx] * (1f - w) + target * w).coerceIn(-12f, 12f)
        }
    }

    Spacer(Modifier.height(6.dp))

    // Wild curve templates row
    Row(
        Modifier.horizontalScroll(rememberScrollState()),
        horizontalArrangement = Arrangement.spacedBy(5.dp),
        verticalAlignment = Alignment.CenterVertically
    ) {
        Text("Шаблоны:", fontSize = 11.sp, color = TextMuted)
        TopoPreset.entries.forEach { preset ->
            SmallChip(preset.label, selected = false, accent = AccentMod) {
                onApplyPreset(preset)
            }
        }
    }

    Spacer(Modifier.height(6.dp))

    // Interactive 50-band freehand canvas
    Canvas(
        modifier = Modifier
            .fillMaxWidth()
            .height(210.dp)
            .clip(RoundedCornerShape(10.dp))
            .background(GraphBg)
            .border(1.dp, GraphGrid, RoundedCornerShape(10.dp))
            .pointerInput(Unit) {
                awaitEachGesture {
                    val down = awaitFirstDown(requireUnconsumed = false)
                    val plotW = (size.width - padLeft - padRight).coerceAtLeast(1f)
                    val plotH = (size.height - padTop - padBottom).coerceAtLeast(1f)
                    down.consume()

                    val work = if (latestTopo.size == TOPO_POINT_COUNT) {
                        latestTopo.toMutableList()
                    } else {
                        defaultTopoCurve().toMutableList()
                    }

                    fun toIdx(x: Float): Int {
                        val fx = ((x - padLeft) / plotW).coerceIn(0f, 0.9999f)
                        return (fx * TOPO_POINT_COUNT).toInt().coerceIn(0, TOPO_POINT_COUNT - 1)
                    }
                    fun toSt(y: Float): Float {
                        val fy = ((y - padTop) / plotH).coerceIn(0f, 1f)
                        val v = yFracToSt(fy)
                        return if (abs(v) < 0.2f) 0f else v
                    }

                    var prevIdx = toIdx(down.position.x)
                    var prevSt = toSt(down.position.y)
                    paintPoint(work, prevIdx, prevSt)
                    latestOnChange(work.toList(), true)

                    val dragId = down.id
                    while (true) {
                        val event = awaitPointerEvent()
                        val change = event.changes.firstOrNull { it.id == dragId } ?: break
                        if (!change.pressed) break
                        if (change.positionChanged()) {
                            change.consume()
                            val curIdx = toIdx(change.position.x)
                            val curSt = toSt(change.position.y)
                            val steps = abs(curIdx - prevIdx).coerceAtLeast(1)
                            for (s in 1..steps) {
                                val t = s.toFloat() / steps.toFloat()
                                val ix = (prevIdx + (curIdx - prevIdx) * t).roundToInt()
                                val sv = prevSt + (curSt - prevSt) * t
                                paintPoint(work, ix, sv)
                            }
                            prevIdx = curIdx
                            prevSt = curSt
                            latestOnChange(work.toList(), false)
                        }
                    }
                }
            }
    ) {
        val plotW = (size.width - padLeft - padRight).coerceAtLeast(1f)
        val plotH = (size.height - padTop - padBottom).coerceAtLeast(1f)
        val zeroY = padTop + plotH * 0.5f

        // Live background spectrum
        if (spectrum.size >= 2) {
            val specLine = Path()
            val specFill = Path()
            val bottomY = padTop + plotH
            val last = spectrum.size - 1
            for (i in 0..last) {
                val frac = i.toFloat() / last.toFloat()
                val x = padLeft + frac * plotW
                val amp = spectrum[i].coerceIn(0f, 1f)
                val y = bottomY - amp * plotH * 0.92f
                if (i == 0) {
                    specLine.moveTo(x, y)
                    specFill.moveTo(x, bottomY)
                    specFill.lineTo(x, y)
                } else {
                    specLine.lineTo(x, y)
                    specFill.lineTo(x, y)
                }
            }
            specFill.lineTo(padLeft + plotW, bottomY)
            specFill.close()
            clipRect(left = padLeft, top = padTop, right = padLeft + plotW, bottom = bottomY) {
                drawPath(specFill, AccentMod.copy(alpha = 0.16f))
                drawPath(specLine, AccentMod.copy(alpha = 0.36f), style = Stroke(width = 1.2f))
            }
        }

        // Frequency grid
        val vFreqs = listOf(31 to "31", 63 to "63", 125 to "125", 250 to "250", 500 to "500", 1000 to "1k", 2000 to "2k", 4000 to "4k", 8000 to "8k", 16000 to "16k")
        vFreqs.forEach { (hz, lbl) ->
            val x = padLeft + freqToXFrac(hz.toDouble()) * plotW
            drawLine(GraphGrid, Offset(x, padTop), Offset(x, padTop + plotH), strokeWidth = 1f)
            drawContext.canvas.nativeCanvas.drawText(lbl, x, size.height - 5f, labelPaint)
        }

        // Semitone grid
        val hSteps = listOf(12 to "+12", 6 to "+6", 0 to "0", -6 to "−6", -12 to "−12")
        hSteps.forEach { (st, lbl) ->
            val y = padTop + stToYFrac(st.toDouble()) * plotH
            drawLine(
                color = if (st == 0) TextMuted.copy(alpha = 0.55f) else GraphGrid,
                start = Offset(padLeft, y),
                end = Offset(padLeft + plotW, y),
                strokeWidth = if (st == 0) 1.5f else 1f
            )
            drawContext.canvas.nativeCanvas.drawText(lbl, size.width - 3f, y + 3f, yLabelPaint)
        }

        // Subtle vertical seam marker when rotated on torus / Mobius strip
        if (phase > 0.005f && phase < 0.995f) {
            val sx = padLeft + phase * plotW
            drawLine(
                color = if (mobius) AccentReverb.copy(alpha = 0.55f) else AccentMod.copy(alpha = 0.45f),
                start = Offset(sx, padTop),
                end = Offset(sx, padTop + plotH),
                strokeWidth = 1.6f
            )
        }

        // Draw 50 subtle vertical band stems + smooth curve
        val depthD = curveDepth.toDouble().coerceIn(0.0, 1.0)
        val showGuide = depthD < 0.995
        val linePath = Path()
        val fillPath = Path()
        val guidePath = Path()
        val samples = 150
        for (i in 0..samples) {
            val frac = i.toFloat() / samples.toFloat()
            val x = padLeft + frac * plotW
            val rawSt = evalTopoCurve(frac, topo, phase, mobius)
            val st = (rawSt * depthD).coerceIn(-12.0, 12.0)
            val y = padTop + stToYFrac(st) * plotH
            if (i == 0) {
                linePath.moveTo(x, y)
                fillPath.moveTo(x, zeroY)
                fillPath.lineTo(x, y)
                if (showGuide) guidePath.moveTo(x, padTop + stToYFrac(rawSt) * plotH)
            } else {
                linePath.lineTo(x, y)
                fillPath.lineTo(x, y)
                if (showGuide) guidePath.lineTo(x, padTop + stToYFrac(rawSt) * plotH)
            }
        }
        fillPath.lineTo(padLeft + plotW, zeroY)
        fillPath.close()

        for (b in 0 until TOPO_POINT_COUNT) {
            val frac = (b + 0.5f) / TOPO_POINT_COUNT.toFloat()
            val x = padLeft + frac * plotW
            val st = (evalTopoCurve(frac, topo, phase, mobius) * depthD).coerceIn(-12.0, 12.0)
            val y = padTop + stToYFrac(st) * plotH
            val col = if (st >= 0.0) CurvePosStroke else CurveNegStroke
            drawLine(col.copy(alpha = 0.26f), Offset(x, zeroY), Offset(x, y), strokeWidth = 1.4f)
            drawCircle(col.copy(alpha = 0.75f), radius = 1.9f, center = Offset(x, y))
        }

        if (showGuide) {
            clipRect(left = padLeft, top = padTop, right = padLeft + plotW, bottom = padTop + plotH) {
                drawPath(guidePath, Color.White.copy(alpha = 0.20f), style = Stroke(width = 1.2f))
            }
        }
        clipRect(left = padLeft, top = padTop, right = padLeft + plotW, bottom = zeroY) {
            drawPath(fillPath, CurvePosFill)
            drawPath(linePath, CurvePosStroke, style = Stroke(width = 2.4f, cap = StrokeCap.Round, join = StrokeJoin.Round))
        }
        clipRect(left = padLeft, top = zeroY, right = padLeft + plotW, bottom = padTop + plotH) {
            drawPath(fillPath, CurveNegFill)
            drawPath(linePath, CurveNegStroke, style = Stroke(width = 2.4f, cap = StrokeCap.Round, join = StrokeJoin.Round))
        }
    }

    Spacer(Modifier.height(6.dp))

    // Topological phase rotation slider (torus / Mobius strip)
    LabeledSlider(
        label = if (mobius) "Вращение (Мёбиус)" else "Вращение (тор)",
        value = phase,
        range = 0f..1f,
        valueText = "${(phase * 360f).roundToInt()}°",
        accent = if (mobius) AccentReverb else AccentMod
    ) { onPhaseChange(it) }

    // Topological actions & brush width
    Row(
        Modifier.horizontalScroll(rememberScrollState()),
        horizontalArrangement = Arrangement.spacedBy(5.dp),
        verticalAlignment = Alignment.CenterVertically
    ) {
        ModeChip(
            label = "Мёбиус",
            selected = mobius,
            accent = AccentReverb
        ) { onToggleMobius() }
        SmallChip(if (wideBrush) "Кисть: плавная" else "Кисть: точная", selected = false, accent = AccentMod) {
            wideBrush = !wideBrush
        }
        SmallChip("Инверсия") { onTransform("invert") }
        SmallChip("Зеркало") { onTransform("mirror") }
        SmallChip("Сгладить") { onTransform("smooth") }
        SmallChip("Сброс", selected = false, accent = AccentWarn) { onTransform("reset") }
    }

    Spacer(Modifier.height(4.dp))
    Text(
        "Рисуйте пальцем прямо по графику (50 полос). Вращение сдвигает кривую по кругу; «Мёбиус» переворачивает знак на стыке.",
        fontSize = 10.sp,
        color = TextMuted,
        lineHeight = 14.sp
    )
}

@Composable
private fun PitchCurveEditor(
    nodes: List<PitchCurveNode>,
    spectrum: List<Float>,
    curveDepth: Float = 1f,
    selectedIndex: Int,
    onSelect: (Int) -> Unit,
    onNodeChange: (Int, (PitchCurveNode) -> PitchCurveNode) -> Unit,
    onEditField: (String) -> Unit,
    onResetAll: () -> Unit
) {
    val latestNodes by rememberUpdatedState(nodes)
    val latestOnSelect by rememberUpdatedState(onSelect)
    val latestOnNodeChange by rememberUpdatedState(onNodeChange)
    val density = LocalDensity.current
    val grabRadiusPx = with(density) { 40.dp.toPx() }
    val tapRadiusPx = with(density) { 64.dp.toPx() }
    val padLeft = with(density) { 8.dp.toPx() }
    val padRight = with(density) { 26.dp.toPx() }
    val padTop = with(density) { 10.dp.toPx() }
    val padBottom = with(density) { 20.dp.toPx() }
    val nodeRadiusPx = with(density) { 10.dp.toPx() }
    val selRadiusPx = with(density) { 12.dp.toPx() }

    val labelPaint = remember(density) {
        android.graphics.Paint().apply {
            isAntiAlias = true
            color = TextMuted.toArgb()
            textSize = with(density) { 9.sp.toPx() }
            textAlign = android.graphics.Paint.Align.CENTER
        }
    }
    val yLabelPaint = remember(density) {
        android.graphics.Paint().apply {
            isAntiAlias = true
            color = TextMuted.toArgb()
            textSize = with(density) { 9.sp.toPx() }
            textAlign = android.graphics.Paint.Align.RIGHT
        }
    }
    val numPaint = remember(density) {
        android.graphics.Paint().apply {
            isAntiAlias = true
            color = android.graphics.Color.WHITE
            textSize = with(density) { 10.sp.toPx() }
            isFakeBoldText = true
            textAlign = android.graphics.Paint.Align.CENTER
        }
    }

    Spacer(Modifier.height(6.dp))

    // Interactive Toneboosters-style graph
    Canvas(
        modifier = Modifier
            .fillMaxWidth()
            .height(210.dp)
            .clip(RoundedCornerShape(10.dp))
            .background(GraphBg)
            .border(1.dp, GraphGrid, RoundedCornerShape(10.dp))
            .pointerInput(Unit) {
                awaitEachGesture {
                    val down = awaitFirstDown(requireUnconsumed = false)
                    val plotW = (size.width - padLeft - padRight).coerceAtLeast(1f)
                    val plotH = (size.height - padTop - padBottom).coerceAtLeast(1f)
                    val cur = latestNodes
                    var bestIdx = -1
                    var bestDist = Float.MAX_VALUE
                    cur.forEachIndexed { idx, n ->
                        val nx = padLeft + freqToXFrac(n.freqHz.toDouble()) * plotW
                        val ny = padTop + stToYFrac(n.gainSt.toDouble()) * plotH
                        val d = hypot(down.position.x - nx, down.position.y - ny)
                        if (d < bestDist) {
                            bestDist = d
                            bestIdx = idx
                        }
                    }

                    if (bestIdx >= 0 && bestDist <= grabRadiusPx) {
                        down.consume()
                        latestOnSelect(bestIdx)
                        val dragId = down.id
                        while (true) {
                            val event = awaitPointerEvent()
                            val change = event.changes.firstOrNull { it.id == dragId } ?: break
                            if (!change.pressed) break
                            if (change.positionChanged()) {
                                change.consume()
                                val fx = ((change.position.x - padLeft) / plotW).coerceIn(0f, 1f)
                                val fy = ((change.position.y - padTop) / plotH).coerceIn(0f, 1f)
                                val newF = xFracToFreq(fx)
                                var newG = yFracToSt(fy)
                                if (abs(newG) < 0.25f) newG = 0f
                                latestOnNodeChange(bestIdx) { it.copy(freqHz = newF, gainSt = newG, enabled = true) }
                            }
                        }
                    } else if (bestIdx >= 0 && bestDist <= tapRadiusPx) {
                        val up = awaitPointerEvent()
                        val ch = up.changes.firstOrNull { it.id == down.id }
                        if (ch != null && !ch.pressed && hypot(ch.position.x - down.position.x, ch.position.y - down.position.y) < 16f) {
                            latestOnSelect(bestIdx)
                        }
                    }
                }
            }
    ) {
        val plotW = (size.width - padLeft - padRight).coerceAtLeast(1f)
        val plotH = (size.height - padTop - padBottom).coerceAtLeast(1f)
        val zeroY = padTop + plotH * 0.5f

        // Live background spectrum (64 log-spaced bands, 20 Hz .. 20 kHz)
        if (spectrum.size >= 2) {
            val specLine = Path()
            val specFill = Path()
            val bottomY = padTop + plotH
            val last = spectrum.size - 1
            for (i in 0..last) {
                val frac = i.toFloat() / last.toFloat()
                val x = padLeft + frac * plotW
                val amp = spectrum[i].coerceIn(0f, 1f)
                val y = bottomY - amp * plotH * 0.92f
                if (i == 0) {
                    specLine.moveTo(x, y)
                    specFill.moveTo(x, bottomY)
                    specFill.lineTo(x, y)
                } else {
                    specLine.lineTo(x, y)
                    specFill.lineTo(x, y)
                }
            }
            specFill.lineTo(padLeft + plotW, bottomY)
            specFill.close()
            clipRect(left = padLeft, top = padTop, right = padLeft + plotW, bottom = bottomY) {
                drawPath(specFill, AccentMod.copy(alpha = 0.16f))
                drawPath(specLine, AccentMod.copy(alpha = 0.36f), style = Stroke(width = 1.2f))
            }
        }

        // Vertical frequency grid (log scale)
        val vFreqs = listOf(31 to "31", 63 to "63", 125 to "125", 250 to "250", 500 to "500", 1000 to "1k", 2000 to "2k", 4000 to "4k", 8000 to "8k", 16000 to "16k")
        vFreqs.forEach { (hz, lbl) ->
            val x = padLeft + freqToXFrac(hz.toDouble()) * plotW
            drawLine(GraphGrid, Offset(x, padTop), Offset(x, padTop + plotH), strokeWidth = 1f)
            drawContext.canvas.nativeCanvas.drawText(lbl, x, size.height - 5f, labelPaint)
        }

        // Horizontal semitone grid
        val hSteps = listOf(12 to "+12", 6 to "+6", 0 to "0", -6 to "−6", -12 to "−12")
        hSteps.forEach { (st, lbl) ->
            val y = padTop + stToYFrac(st.toDouble()) * plotH
            drawLine(
                color = if (st == 0) TextMuted.copy(alpha = 0.55f) else GraphGrid,
                start = Offset(padLeft, y),
                end = Offset(padLeft + plotW, y),
                strokeWidth = if (st == 0) 1.5f else 1f
            )
            drawContext.canvas.nativeCanvas.drawText(lbl, size.width - 3f, y + 3f, yLabelPaint)
        }

        // Sample combined curve (scaled by curveDepth) + optional unscaled guide & selected individual curve
        val samples = 140
        val depthD = curveDepth.toDouble().coerceIn(0.0, 1.0)
        val showGuide = depthD < 0.995
        val linePath = Path()
        val fillPath = Path()
        val guidePath = Path()
        val selNode = nodes.getOrNull(selectedIndex)
        val selPath = Path()
        val hasSelCurve = selNode != null && selNode.enabled && abs(selNode.gainSt) > 0.01f

        for (i in 0..samples) {
            val frac = i.toFloat() / samples
            val hz = xFracToFreq(frac).toDouble()
            val x = padLeft + frac * plotW
            val rawSt = evalPitchCurve(hz, nodes).coerceIn(-12.0, 12.0)
            val st = (rawSt * depthD).coerceIn(-12.0, 12.0)
            val y = padTop + stToYFrac(st) * plotH
            if (i == 0) {
                linePath.moveTo(x, y)
                fillPath.moveTo(x, zeroY)
                fillPath.lineTo(x, y)
                if (showGuide) guidePath.moveTo(x, padTop + stToYFrac(rawSt) * plotH)
            } else {
                linePath.lineTo(x, y)
                fillPath.lineTo(x, y)
                if (showGuide) guidePath.lineTo(x, padTop + stToYFrac(rawSt) * plotH)
            }
            if (hasSelCurve && selNode != null) {
                val sst = (evalSingleCurveNode(hz, selNode) * depthD).coerceIn(-12.0, 12.0)
                val sy = padTop + stToYFrac(sst) * plotH
                if (i == 0) selPath.moveTo(x, sy) else selPath.lineTo(x, sy)
            }
        }
        fillPath.lineTo(padLeft + plotW, zeroY)
        fillPath.close()

        if (showGuide) {
            clipRect(left = padLeft, top = padTop, right = padLeft + plotW, bottom = padTop + plotH) {
                drawPath(guidePath, Color.White.copy(alpha = 0.20f), style = Stroke(width = 1.2f))
            }
        }

        // Amber fill/stroke above 0, cyan-blue below 0
        clipRect(left = padLeft, top = padTop, right = padLeft + plotW, bottom = zeroY) {
            drawPath(fillPath, CurvePosFill)
            drawPath(linePath, CurvePosStroke, style = Stroke(width = 2.6f, cap = StrokeCap.Round, join = StrokeJoin.Round))
        }
        clipRect(left = padLeft, top = zeroY, right = padLeft + plotW, bottom = padTop + plotH) {
            drawPath(fillPath, CurveNegFill)
            drawPath(linePath, CurveNegStroke, style = Stroke(width = 2.6f, cap = StrokeCap.Round, join = StrokeJoin.Round))
        }

        if (hasSelCurve) {
            clipRect(left = padLeft, top = padTop, right = padLeft + plotW, bottom = padTop + plotH) {
                drawPath(selPath, Color.White.copy(alpha = 0.28f), style = Stroke(width = 1.4f))
            }
        }

        // Draw numbered nodes
        nodes.forEachIndexed { idx, n ->
            val nx = padLeft + freqToXFrac(n.freqHz.toDouble()) * plotW
            val ny = padTop + stToYFrac(n.gainSt.toDouble()) * plotH
            val isSel = idx == selectedIndex
            val col = CurveNodeColors[idx % CurveNodeColors.size]
            val r = if (isSel) selRadiusPx else nodeRadiusPx

            if (isSel) {
                drawCircle(Color.White, radius = r + 2.5f, center = Offset(nx, ny))
            }
            drawCircle(
                color = if (n.enabled) col else GraphBg,
                radius = r,
                center = Offset(nx, ny)
            )
            if (!n.enabled) {
                drawCircle(col.copy(alpha = 0.5f), radius = r, center = Offset(nx, ny), style = Stroke(width = 1.8f))
            }
            numPaint.alpha = if (n.enabled) 255 else 130
            drawContext.canvas.nativeCanvas.drawText("${idx + 1}", nx, ny + numPaint.textSize * 0.35f, numPaint)
        }
    }

    Spacer(Modifier.height(6.dp))

    if (nodes.isEmpty()) return

    // Selected-node quick inspector (Toneboosters-style) + Q slider
    val selIdx = selectedIndex.coerceIn(0, nodes.size - 1)
    val sel = nodes[selIdx]
    val selCol = CurveNodeColors[selIdx % CurveNodeColors.size]
    Column(
        Modifier
            .fillMaxWidth()
            .clip(RoundedCornerShape(10.dp))
            .background(BgDark)
            .padding(horizontal = 10.dp, vertical = 8.dp),
        verticalArrangement = Arrangement.spacedBy(4.dp)
    ) {
        Row(
            Modifier.fillMaxWidth(),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.SpaceBetween
        ) {
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                Box(Modifier.size(10.dp).clip(CircleShape).background(selCol))
                Text("Точка 0${selIdx + 1}", fontWeight = FontWeight.SemiBold, fontSize = 12.sp)
                SmallChip(sel.type.label, false) {
                    onNodeChange(selIdx) { it.copy(type = it.type.next()) }
                }
            }
            Text(
                "Сбросить всё",
                fontSize = 11.sp,
                color = AccentWarn,
                modifier = Modifier
                    .clip(RoundedCornerShape(6.dp))
                    .clickable { onResetAll() }
                    .padding(horizontal = 6.dp, vertical = 3.dp)
            )
        }
        val qFrac = ((ln(sel.q.toDouble().coerceIn(0.15, 8.0)) - kLogQMin) / (kLogQMax - kLogQMin)).toFloat()
        Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            Text("Q (ширина)", fontSize = 11.sp, color = TextMuted)
            Slider(
                value = qFrac,
                onValueChange = { u ->
                    val newQ = exp(kLogQMin + u.coerceIn(0f, 1f) * (kLogQMax - kLogQMin)).toFloat()
                    onNodeChange(selIdx) { it.copy(q = newQ) }
                },
                modifier = Modifier.weight(1f).height(28.dp)
            )
            ValuePill(String.format("%.2f", sel.q)) { onEditField("cq_$selIdx") }
        }
    }

    Spacer(Modifier.height(6.dp))

    // Compact 6-row table (01..06) like Toneboosters
    Column(verticalArrangement = Arrangement.spacedBy(3.dp)) {
        Row(Modifier.fillMaxWidth().padding(horizontal = 6.dp), verticalAlignment = Alignment.CenterVertically) {
            Text("#", fontSize = 10.sp, color = TextMuted, modifier = Modifier.width(24.dp))
            Text("Вкл", fontSize = 10.sp, color = TextMuted, modifier = Modifier.width(42.dp))
            Text("Тип", fontSize = 10.sp, color = TextMuted, modifier = Modifier.weight(1.2f))
            Text("Гц", fontSize = 10.sp, color = TextMuted, modifier = Modifier.width(52.dp))
            Text("Сдвиг", fontSize = 10.sp, color = TextMuted, modifier = Modifier.width(50.dp))
            Text("Q", fontSize = 10.sp, color = TextMuted, modifier = Modifier.width(38.dp))
        }
        nodes.forEachIndexed { idx, n ->
            val isSel = idx == selIdx
            val col = CurveNodeColors[idx % CurveNodeColors.size]
            Row(
                Modifier
                    .fillMaxWidth()
                    .clip(RoundedCornerShape(8.dp))
                    .background(if (isSel) BgDark else Color.Transparent)
                    .border(
                        width = if (isSel) 1.dp else 0.dp,
                        color = if (isSel) col.copy(alpha = 0.6f) else Color.Transparent,
                        shape = RoundedCornerShape(8.dp)
                    )
                    .clickable { onSelect(idx) }
                    .padding(horizontal = 6.dp, vertical = 2.dp),
                verticalAlignment = Alignment.CenterVertically
            ) {
                Text(
                    "0${idx + 1}",
                    fontSize = 12.sp,
                    fontWeight = FontWeight.Bold,
                    color = col,
                    modifier = Modifier.width(24.dp)
                )
                Box(Modifier.width(42.dp).height(30.dp), contentAlignment = Alignment.Center) {
                    Switch(
                        checked = n.enabled,
                        onCheckedChange = { en -> onNodeChange(idx) { it.copy(enabled = en) } },
                        modifier = Modifier.scale(0.66f)
                    )
                }
                Text(
                    n.type.label,
                    fontSize = 11.sp,
                    color = if (n.enabled) Color.White else TextMuted,
                    modifier = Modifier
                        .weight(1.2f)
                        .clickable {
                            onSelect(idx)
                            onNodeChange(idx) { it.copy(type = it.type.next()) }
                        }
                        .padding(vertical = 4.dp)
                )
                Text(
                    formatCurveFreq(n.freqHz),
                    fontSize = 11.sp,
                    color = if (n.enabled) Accent else TextMuted,
                    modifier = Modifier
                        .width(52.dp)
                        .clickable {
                            onSelect(idx)
                            onEditField("cf_$idx")
                        }
                        .padding(vertical = 4.dp)
                )
                val gCol = when {
                    !n.enabled -> TextMuted
                    n.gainSt > 0.05f -> CurvePosStroke
                    n.gainSt < -0.05f -> CurveNegStroke
                    else -> Color.White
                }
                Text(
                    String.format("%+.1f", n.gainSt),
                    fontSize = 11.sp,
                    color = gCol,
                    fontWeight = if (abs(n.gainSt) > 0.05f) FontWeight.SemiBold else FontWeight.Normal,
                    modifier = Modifier
                        .width(50.dp)
                        .clickable {
                            onSelect(idx)
                            onEditField("cg_$idx")
                        }
                        .padding(vertical = 4.dp)
                )
                Text(
                    String.format("%.2f", n.q),
                    fontSize = 11.sp,
                    color = if (n.enabled) TextMuted else TextMuted.copy(alpha = 0.5f),
                    modifier = Modifier
                        .width(38.dp)
                        .clickable {
                            onSelect(idx)
                            onEditField("cq_$idx")
                        }
                        .padding(vertical = 4.dp)
                )
            }
        }
    }
    Spacer(Modifier.height(4.dp))
    Text(
        "Тяните точки на графике (влево/вправо — частота, вверх/вниз — полутона) или нажмите на значение в таблице.",
        fontSize = 10.sp,
        color = TextMuted,
        lineHeight = 14.sp
    )
}

@Composable
private fun EffectSlider(
    title: String,
    desc: String,
    valueText: String,
    value: Float,
    range: ClosedFloatingPointRange<Float>,
    onChange: (Float) -> Unit,
    onReset: () -> Unit,
    onValueClick: (() -> Unit)? = null,
    showReset: Boolean = abs(value) > 0.005f,
    accent: Color = Accent
) {
    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween, verticalAlignment = Alignment.CenterVertically) {
        Text(title, fontWeight = FontWeight.Medium, fontSize = 13.sp)
        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(6.dp)) {
            ValuePill(valueText, accent, onValueClick ?: onReset)
            if (showReset) {
                Text(
                    "↺",
                    color = TextMuted,
                    fontSize = 15.sp,
                    modifier = Modifier
                        .clip(RoundedCornerShape(6.dp))
                        .clickable { onReset() }
                        .padding(horizontal = 4.dp, vertical = 2.dp)
                )
            }
        }
    }
    Text(desc, fontSize = 11.sp, color = TextMuted, lineHeight = 15.sp)
    Slider(
        value = value,
        onValueChange = onChange,
        valueRange = range,
        colors = accentSliderColors(accent)
    )
}

@Composable
private fun ValuePill(text: String, accent: Color = Accent, onClick: () -> Unit) {
    Text(
        text,
        color = accent,
        fontWeight = FontWeight.Bold,
        fontSize = 12.sp,
        modifier = Modifier
            .clip(RoundedCornerShape(6.dp))
            .background(SurfaceInset)
            .border(1.dp, accent.copy(alpha = 0.25f), RoundedCornerShape(6.dp))
            .clickable { onClick() }
            .padding(horizontal = 9.dp, vertical = 3.dp)
    )
}

@OptIn(ExperimentalMaterial3Api::class)
@Composable
private fun ExportBottomSheet(
    track: TrackInfo,
    settings: ExportSettings,
    isBypassed: Boolean,
    onUpdate: ((ExportSettings) -> ExportSettings) -> Unit,
    onDismiss: () -> Unit,
    onConfirm: () -> Unit
) {
    val notices = remember(track, settings, isBypassed) { QualityAnalyzer.analyze(track, settings, isBypassed) }

    ModalBottomSheet(onDismissRequest = onDismiss, containerColor = CardDark) {
        Column(
            Modifier
                .fillMaxWidth()
                .verticalScroll(rememberScrollState())
                .padding(horizontal = 16.dp, vertical = 8.dp),
            verticalArrangement = Arrangement.spacedBy(10.dp)
        ) {
            Text("Экспорт аудио", fontWeight = FontWeight.Bold, fontSize = 18.sp)
            Text("Исходник: ${track.summaryBadge()}", color = TextMuted, fontSize = 12.sp)

            Text("Формат и разрядность", fontWeight = FontWeight.Medium, fontSize = 13.sp)
            Row(Modifier.horizontalScroll(rememberScrollState()), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                ExportFormat.entries.forEach { fmt ->
                    val enabled = !(fmt == ExportFormat.OGG_OPUS && Build.VERSION.SDK_INT < Build.VERSION_CODES.Q)
                    FilterChip(
                        selected = settings.format == fmt,
                        enabled = enabled,
                        onClick = { onUpdate { it.copy(format = fmt) } },
                        label = { Text(fmt.label, fontSize = 12.sp) }
                    )
                }
            }

            if (settings.format.isLossy) {
                OptionRow(
                    "Битрейт",
                    listOf("128k", "192k", "256k", "320k"),
                    listOf(128, 192, 256, 320).indexOf(settings.bitrateKbps).let { if (it >= 0) it else 2 }
                ) { idx ->
                    val br = listOf(128, 192, 256, 320)[idx]
                    onUpdate { it.copy(bitrateKbps = br) }
                }
            }

            val srOpts = listOf(0 to "Оригинал", 44100 to "44.1 kHz", 48000 to "48 kHz", 96000 to "96 kHz")
            OptionRow(
                "Частота",
                srOpts.map { it.second },
                srOpts.indexOfFirst { it.first == settings.targetSampleRate }.coerceAtLeast(0)
            ) { idx ->
                onUpdate { it.copy(targetSampleRate = srOpts[idx].first) }
            }

            if (!settings.format.isFloat) {
                OptionRow(
                    "Дизеринг",
                    DitherOption.entries.map { it.label },
                    DitherOption.entries.indexOf(settings.dither)
                ) { idx ->
                    onUpdate { it.copy(dither = DitherOption.entries[idx]) }
                }
            }

            val ceilOpts = listOf(0.0f to "0.0 dB", -0.3f to "−0.3 dB", -1.0f to "−1.0 dB")
            OptionRow(
                "Потолок лимитера",
                ceilOpts.map { it.second },
                ceilOpts.indexOfFirst { abs(it.first - settings.ceilingDb) < 0.01f }.let { if (it >= 0) it else 1 }
            ) { idx ->
                onUpdate { it.copy(ceilingDb = ceilOpts[idx].first) }
            }

            Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.SpaceBetween) {
                Text("Нормализовать пики до потолка", fontSize = 13.sp)
                Switch(checked = settings.normalize, onCheckedChange = { v -> onUpdate { it.copy(normalize = v) } })
            }

            Column(
                Modifier
                    .fillMaxWidth()
                    .clip(RoundedCornerShape(10.dp))
                    .background(BgDark)
                    .padding(10.dp),
                verticalArrangement = Arrangement.spacedBy(6.dp)
            ) {
                Text("Контроль качества", fontWeight = FontWeight.SemiBold, fontSize = 12.sp, color = Accent)
                notices.forEach { n ->
                    val col = when (n.level) {
                        WarningLevel.OK -> AccentGreen
                        WarningLevel.INFO -> Color(0xFF93C5FD)
                        WarningLevel.WARN -> AccentWarn
                    }
                    Text("• ${n.text}", color = col, fontSize = 12.sp, lineHeight = 16.sp)
                }
            }

            Button(
                onClick = onConfirm,
                modifier = Modifier.fillMaxWidth().height(48.dp)
            ) {
                Icon(Icons.Rounded.Save, null)
                Spacer(Modifier.width(8.dp))
                Text("Сохранить ${settings.format.label}")
            }
            Spacer(Modifier.height(20.dp))
        }
    }
}

@Composable
private fun WaveformBar(
    peaks: List<Float>,
    progress: Float,
    loopEnabled: Boolean,
    loopStart: Float,
    loopEnd: Float,
    onSeek: (Float) -> Unit
) {
    Canvas(
        modifier = Modifier
            .fillMaxWidth()
            .height(64.dp)
            .clip(RoundedCornerShape(8.dp))
            .background(BgDark)
            .pointerInput(Unit) {
                detectTapGestures { offset ->
                    if (size.width > 0) onSeek(offset.x / size.width)
                }
            }
    ) {
        if (loopEnabled) {
            val sx = loopStart * size.width
            val ex = loopEnd * size.width
            drawRect(
                color = Accent.copy(alpha = 0.16f),
                topLeft = Offset(sx, 0f),
                size = androidx.compose.ui.geometry.Size((ex - sx).coerceAtLeast(2f), size.height)
            )
        }
        val n = peaks.size.coerceAtLeast(1)
        val barW = size.width / n
        val midY = size.height / 2f
        peaks.forEachIndexed { i, peak ->
            val x = i * barW + barW / 2f
            val h = (peak.coerceIn(0.03f, 1f) * midY * 0.9f)
            val played = (i.toFloat() / n) <= progress
            drawLine(
                color = if (played) Accent else TextMuted.copy(alpha = 0.45f),
                start = Offset(x, midY - h),
                end = Offset(x, midY + h),
                strokeWidth = (barW * 0.65f).coerceAtLeast(1.5f)
            )
        }
    }
}

@Composable
private fun accentSliderColors(accent: Color) = SliderDefaults.colors(
    thumbColor = accent,
    activeTrackColor = accent,
    inactiveTrackColor = SurfaceInset,
    activeTickColor = BgDark,
    inactiveTickColor = BorderSubtle
)

@Composable
private fun accentSwitchColors(accent: Color) = SwitchDefaults.colors(
    checkedThumbColor = BgDark,
    checkedTrackColor = accent,
    uncheckedThumbColor = TextMuted,
    uncheckedTrackColor = SurfaceInset,
    uncheckedBorderColor = BorderSubtle
)

@Composable
private fun CardBox(content: @Composable ColumnScope.() -> Unit) {
    Column(
        modifier = Modifier
            .fillMaxWidth()
            .clip(RoundedCornerShape(14.dp))
            .background(CardDark)
            .border(1.dp, BorderSubtle, RoundedCornerShape(14.dp))
            .padding(14.dp),
        content = content
    )
}

@Composable
private fun InsetBlock(content: @Composable ColumnScope.() -> Unit) {
    Column(
        modifier = Modifier
            .fillMaxWidth()
            .clip(RoundedCornerShape(10.dp))
            .background(SurfaceInset)
            .padding(horizontal = 10.dp, vertical = 8.dp),
        content = content
    )
}

@Composable
private fun ModuleCard(
    title: String,
    icon: ImageVector,
    accent: Color,
    isActive: Boolean,
    statusText: String? = null,
    collapsible: Boolean = true,
    compactMode: Boolean = false,
    onReset: (() -> Unit)? = null,
    content: @Composable ColumnScope.() -> Unit
) {
    var expanded by remember { mutableStateOf(true) }
    LaunchedEffect(compactMode) {
        if (collapsible) {
            expanded = !compactMode || isActive
        }
    }

    val shape = RoundedCornerShape(14.dp)
    val borderColor = if (isActive) accent.copy(alpha = 0.55f) else BorderSubtle
    val headerBg = if (isActive) accent.copy(alpha = 0.08f) else Color.Transparent

    Column(
        modifier = Modifier
            .fillMaxWidth()
            .clip(shape)
            .background(CardDark)
            .border(1.dp, borderColor, shape)
    ) {
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .background(headerBg)
                .then(if (collapsible) Modifier.clickable { expanded = !expanded } else Modifier)
                .padding(horizontal = 12.dp, vertical = 10.dp),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.SpaceBetween
        ) {
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                Box(
                    Modifier
                        .width(3.dp)
                        .height(16.dp)
                        .clip(RoundedCornerShape(2.dp))
                        .background(if (isActive) accent else accent.copy(alpha = 0.4f))
                )
                Icon(
                    imageVector = icon,
                    contentDescription = null,
                    tint = if (isActive) accent else accent.copy(alpha = 0.7f),
                    modifier = Modifier.size(17.dp)
                )
                Text(
                    text = title,
                    fontWeight = FontWeight.SemiBold,
                    fontSize = 14.sp,
                    color = if (isActive) Color.White else Color.White.copy(alpha = 0.88f)
                )
            }
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                if (statusText != null) {
                    Text(
                        text = statusText,
                        fontSize = 11.sp,
                        fontWeight = if (isActive) FontWeight.SemiBold else FontWeight.Normal,
                        color = if (isActive) accent else TextMuted,
                        modifier = Modifier
                            .clip(RoundedCornerShape(6.dp))
                            .background(if (isActive) accent.copy(alpha = 0.16f) else SurfaceInset)
                            .padding(horizontal = 7.dp, vertical = 2.dp)
                    )
                }
                if (onReset != null) {
                    Icon(
                        imageVector = Icons.Rounded.RestartAlt,
                        contentDescription = "Сбросить блок",
                        tint = TextMuted,
                        modifier = Modifier
                            .size(18.dp)
                            .clip(CircleShape)
                            .clickable { onReset() }
                    )
                }
                if (collapsible) {
                    Icon(
                        imageVector = if (expanded) Icons.Rounded.ExpandLess else Icons.Rounded.ExpandMore,
                        contentDescription = null,
                        tint = TextMuted,
                        modifier = Modifier.size(18.dp)
                    )
                }
            }
        }
        if (expanded || !collapsible) {
            Column(
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(start = 12.dp, end = 12.dp, top = 4.dp, bottom = 12.dp),
                content = content
            )
        }
    }
}

@Composable
private fun ModeChip(
    label: String,
    selected: Boolean,
    accent: Color,
    onClick: () -> Unit
) {
    val shape = RoundedCornerShape(9.dp)
    Box(
        modifier = Modifier
            .clip(shape)
            .background(if (selected) accent.copy(alpha = 0.22f) else SurfaceInset)
            .border(1.dp, if (selected) accent else BorderSubtle, shape)
            .clickable { onClick() }
            .padding(horizontal = 10.dp, vertical = 6.dp),
        contentAlignment = Alignment.Center
    ) {
        Text(
            text = label,
            fontSize = 11.5.sp,
            fontWeight = if (selected) FontWeight.SemiBold else FontWeight.Normal,
            color = if (selected) accent else Color.White.copy(alpha = 0.85f),
            maxLines = 1
        )
    }
}

@Composable
private fun SlotToggle(
    activeSlot: Int,
    hasSlotB: Boolean,
    onSelect: (Int) -> Unit
) {
    val shape = RoundedCornerShape(10.dp)
    Row(
        modifier = Modifier
            .clip(shape)
            .background(CardDark)
            .border(1.dp, BorderSubtle, shape)
            .padding(2.dp),
        verticalAlignment = Alignment.CenterVertically
    ) {
        listOf(0 to "A", 1 to "B").forEach { (idx, lbl) ->
            val sel = activeSlot == idx
            val col = if (idx == 0) Accent else AccentReverb
            val itemShape = RoundedCornerShape(8.dp)
            Box(
                modifier = Modifier
                    .clip(itemShape)
                    .background(if (sel) col.copy(alpha = 0.24f) else Color.Transparent)
                    .border(
                        width = if (sel) 1.dp else 0.dp,
                        color = if (sel) col.copy(alpha = 0.7f) else Color.Transparent,
                        shape = itemShape
                    )
                    .clickable { onSelect(idx) }
                    .padding(horizontal = 11.dp, vertical = 6.dp),
                contentAlignment = Alignment.Center
            ) {
                Text(
                    text = lbl,
                    fontSize = 12.sp,
                    fontWeight = if (sel) FontWeight.Bold else FontWeight.Medium,
                    color = when {
                        sel -> col
                        idx == 1 && !hasSlotB -> TextMuted.copy(alpha = 0.65f)
                        else -> Color.White.copy(alpha = 0.8f)
                    }
                )
            }
        }
    }
}

@Composable
private fun UtilityChip(
    label: String,
    icon: ImageVector,
    enabled: Boolean,
    active: Boolean = false,
    accent: Color = Accent,
    onClick: () -> Unit
) {
    val shape = RoundedCornerShape(10.dp)
    val contentColor = when {
        !enabled -> TextMuted.copy(alpha = 0.45f)
        active -> accent
        else -> Color.White.copy(alpha = 0.9f)
    }
    Row(
        modifier = Modifier
            .clip(shape)
            .background(if (active && enabled) accent.copy(alpha = 0.16f) else CardDark)
            .border(1.dp, if (active && enabled) accent.copy(alpha = 0.6f) else BorderSubtle, shape)
            .then(if (enabled) Modifier.clickable { onClick() } else Modifier)
            .padding(horizontal = 10.dp, vertical = 7.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(5.dp)
    ) {
        Icon(
            imageVector = icon,
            contentDescription = label,
            tint = if (enabled && !active) accent.copy(alpha = 0.85f) else contentColor,
            modifier = Modifier.size(15.dp)
        )
        Text(
            text = label,
            fontSize = 11.5.sp,
            fontWeight = if (active) FontWeight.SemiBold else FontWeight.Medium,
            color = contentColor,
            maxLines = 1
        )
    }
}

@Composable
private fun SmallChip(label: String, selected: Boolean = false, accent: Color = Accent, onClick: () -> Unit) {
    val shape = RoundedCornerShape(8.dp)
    Box(
        modifier = Modifier
            .clip(shape)
            .background(if (selected) accent else SurfaceInset)
            .border(1.dp, if (selected) accent else BorderSubtle.copy(alpha = 0.7f), shape)
            .clickable { onClick() }
            .padding(horizontal = 10.dp, vertical = 5.dp)
    ) {
        Text(label, fontSize = 12.sp, color = if (selected) BgDark else Color.White, fontWeight = FontWeight.Medium)
    }
}

@Composable
private fun LabeledSlider(
    label: String,
    value: Float,
    range: ClosedFloatingPointRange<Float>,
    valueText: String,
    accent: Color = Accent,
    steps: Int = 0,
    onChange: (Float) -> Unit
) {
    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween, verticalAlignment = Alignment.CenterVertically) {
        Text(label, fontSize = 13.sp)
        Text(valueText, fontSize = 12.sp, color = accent, fontWeight = FontWeight.SemiBold)
    }
    Slider(
        value = value,
        onValueChange = onChange,
        valueRange = range,
        steps = steps,
        colors = accentSliderColors(accent)
    )
}

@Composable
private fun OptionRow(
    title: String,
    options: List<String>,
    selectedIndex: Int,
    accent: Color = Accent,
    onSelect: (Int) -> Unit
) {
    Text(title, fontSize = 12.sp, color = TextMuted)
    Spacer(Modifier.height(4.dp))
    Row(Modifier.horizontalScroll(rememberScrollState()), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
        options.forEachIndexed { idx, label ->
            ModeChip(
                label = label,
                selected = idx == selectedIndex,
                accent = accent
            ) { onSelect(idx) }
        }
    }
}

private fun sliderToHz(u: Float): Float = (u * u * u * 60f).coerceIn(-60f, 60f)

private fun hzToSlider(hz: Float): Float {
    val c = (hz / 60f).coerceIn(-1f, 1f)
    return sign(c) * cbrt(abs(c))
}

private fun formatHzValue(hz: Float, withUnit: Boolean): String {
    val body = if (abs(hz) < 10f) String.format("%+.2f", hz) else String.format("%+.1f", hz)
    return if (withUnit) "$body Гц" else body
}

private fun formatTime(sec: Double): String {
    val s = sec.toInt().coerceAtLeast(0)
    return String.format("%d:%02d", s / 60, s % 60)
}
