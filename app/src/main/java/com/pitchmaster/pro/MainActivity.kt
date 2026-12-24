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
import kotlin.math.hypot
import kotlin.math.ln
import kotlin.math.pow
import kotlin.math.roundToInt
import kotlin.math.sign

private val BgDark = Color(0xFF0B1020)
private val CardDark = Color(0xFF151C32)
private val Accent = Color(0xFF38BDF8)
private val AccentGreen = Color(0xFF34D399)
private val AccentWarn = Color(0xFFFBBF24)
private val AccentRed = Color(0xFFEF4444)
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

    LaunchedEffect(ui.statusMessage) {
        ui.statusMessage?.let {
            snackbarHost.showSnackbar(it)
            vm.clearMessage()
        }
    }

    val openLauncher = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        uri?.let { vm.loadUri(it) }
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
                    val canOpen = !ui.isExporting && !ui.isLoading && !ui.isLiveRecording
                    IconButton(
                        enabled = canOpen,
                        onClick = { openLauncher.launch(arrayOf("audio/*")) }
                    ) {
                        Icon(Icons.Rounded.FolderOpen, contentDescription = "Открыть", tint = if (canOpen) Accent else TextMuted)
                    }
                    val canExport = ui.track.isLoaded && !ui.isExporting && !ui.isLiveRecording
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
                            label = if (ui.dsp.bypass) "Оригинал" else "A/B",
                            selected = ui.dsp.bypass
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

            // Built-in presets
            Row(Modifier.horizontalScroll(rememberScrollState()), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                PresetChip("Сброс") { vm.applyPreset("reset") }
                PresetChip("Сдвиг +1,8 Гц") { vm.applyPreset("detune_hz") }
                PresetChip("Slowed + Reverb") { vm.applyPreset("slowed") }
                PresetChip("432 Hz") { vm.applyPreset("432hz") }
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
                dsp = ui.dsp,
                vm = vm,
                showExpert = showExpert,
                selectedCurveNode = selectedCurveNode,
                onSelectCurveNode = { selectedCurveNode = it },
                onToggleExpert = { showExpert = !showExpert },
                onEditField = { editField = it }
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
                    field == "transient" -> "${(ui.dsp.transientAmount * 100f).roundToInt()}"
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
            field == "transient" -> "Удары / атаки (−100..+100%)"
            field.startsWith("cf_") && nodeIdx != null -> "Точка 0${nodeIdx + 1}: частота (20..20000 Гц)"
            field.startsWith("cg_") && nodeIdx != null -> "Точка 0${nodeIdx + 1}: сдвиг (−12..+12 ст)"
            field.startsWith("cq_") && nodeIdx != null -> "Точка 0${nodeIdx + 1}: ширина Q (0.15..8.0)"
            else -> ""
        }
        val allowNegative = field == "pitch" || field == "freq" ||
            field == "bandLow" || field == "bandMid" || field == "bandHigh" ||
            field == "transient" || field.startsWith("cg_")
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
                            field == "transient" -> vm.updateDsp { it.copy(transientAmount = (v / 100f).coerceIn(-1f, 1f)) }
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
    dsp: DspState,
    vm: MainViewModel,
    showExpert: Boolean,
    selectedCurveNode: Int,
    onSelectCurveNode: (Int) -> Unit,
    onToggleExpert: () -> Unit,
    onEditField: (String) -> Unit
) {
    // Pitch & Tempo Card
    CardBox {
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween, verticalAlignment = Alignment.CenterVertically) {
            Text("Тональность (полутоны)", fontWeight = FontWeight.Medium)
            ValuePill(String.format("%+.2f ст", dsp.pitchSemitones), { onEditField("pitch") })
        }
        Slider(
            value = dsp.pitchSemitones,
            onValueChange = { vm.setPitch(it) },
            valueRange = -24f..24f
        )
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceEvenly) {
            SmallChip("−1") { vm.setPitch(dsp.pitchSemitones - 1f) }
            SmallChip("−0.1") { vm.setPitch(dsp.pitchSemitones - 0.1f) }
            SmallChip("0") { vm.setPitch(0f) }
            SmallChip("+0.1") { vm.setPitch(dsp.pitchSemitones + 0.1f) }
            SmallChip("+1") { vm.setPitch(dsp.pitchSemitones + 1f) }
        }

        Spacer(Modifier.height(10.dp))
        Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.SpaceBetween) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Icon(Icons.Rounded.Link, null, tint = if (dsp.linkPitchTempo) Accent else TextMuted, modifier = Modifier.size(18.dp))
                Spacer(Modifier.width(6.dp))
                Text("Привязать тональность к темпу", fontSize = 13.sp)
            }
            Switch(checked = dsp.linkPitchTempo, onCheckedChange = { vm.toggleLink(it) })
        }

        Spacer(Modifier.height(8.dp))
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween, verticalAlignment = Alignment.CenterVertically) {
            Text("Темп", fontWeight = FontWeight.Medium)
            ValuePill(String.format("%.1f%%", dsp.tempoPercent), { onEditField("tempo") })
        }
        Slider(
            value = dsp.tempoPercent,
            onValueChange = { vm.setTempo(it) },
            valueRange = 25f..300f
        )
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceEvenly) {
            SmallChip("−5%") { vm.setTempo(dsp.tempoPercent - 5f) }
            SmallChip("−1%") { vm.setTempo(dsp.tempoPercent - 1f) }
            SmallChip("100%") { vm.setTempo(100f) }
            SmallChip("+1%") { vm.setTempo(dsp.tempoPercent + 1f) }
            SmallChip("+5%") { vm.setTempo(dsp.tempoPercent + 5f) }
        }
    }

    // Engine & Formants
    CardBox {
        Text("DSP-движок", fontWeight = FontWeight.SemiBold)
        Spacer(Modifier.height(6.dp))
        Row(Modifier.horizontalScroll(rememberScrollState()), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            AudioEngineType.entries.forEach { eng ->
                FilterChip(
                    selected = dsp.engine == eng,
                    onClick = { vm.selectEngine(eng) },
                    label = { Text(eng.label, fontSize = 12.sp) }
                )
            }
        }
        Text(dsp.engine.desc, color = TextMuted, fontSize = 11.sp)

        if (dsp.engine != AudioEngineType.TAPE_SINC) {
            Spacer(Modifier.height(8.dp))
            Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.SpaceBetween) {
                Text("Сохранять / сдвигать форманты", fontSize = 13.sp)
                Switch(checked = dsp.preserveFormants, onCheckedChange = { v ->
                    vm.updateDsp { it.copy(preserveFormants = v) }
                })
            }
            if (dsp.preserveFormants) {
                LabeledSlider("Сдвиг формант", dsp.formantSemitones, -12f..12f, String.format("%+.1f ст", dsp.formantSemitones)) { v ->
                    vm.updateDsp { it.copy(formantSemitones = v) }
                }
            }

            Spacer(Modifier.height(4.dp))
            TextButton(onClick = onToggleExpert, contentPadding = PaddingValues(0.dp)) {
                Icon(if (showExpert) Icons.Rounded.ExpandLess else Icons.Rounded.ExpandMore, null)
                Text("Экспертные настройки алгоритма")
            }
            if (showExpert) {
                if (dsp.engine == AudioEngineType.SIGNALSMITH) {
                    OptionRow("Перекрытие", listOf("Default (4×)", "High (8×)", "Fast"), dsp.signalsmithMode) { v ->
                        vm.updateDsp { it.copy(signalsmithMode = v) }
                    }
                } else {
                    OptionRow("Окно", listOf("Standard", "Short", "Long"), dsp.window) { v ->
                        vm.updateDsp { it.copy(window = v) }
                    }
                    OptionRow("Стерео", listOf("Together", "Apart"), dsp.channelsMode) { v ->
                        vm.updateDsp { it.copy(channelsMode = v) }
                    }
                }
            }
        }
    }

    // Effects & Output
    CardBox {
        Text("Эффекты и выход", fontWeight = FontWeight.SemiBold)
        Spacer(Modifier.height(4.dp))
        Text("Модуляция тона", fontWeight = FontWeight.Medium, fontSize = 13.sp)
        Text(
            "Случайное плавание высоты во времени, 3 полосы частот или параметрическая кривая.",
            fontSize = 11.sp,
            color = TextMuted,
            lineHeight = 15.sp
        )
        Spacer(Modifier.height(4.dp))
        Row(
            Modifier.horizontalScroll(rememberScrollState()),
            horizontalArrangement = Arrangement.spacedBy(5.dp)
        ) {
            PitchModMode.entries.forEach { mode ->
                FilterChip(
                    selected = dsp.pitchModMode == mode,
                    onClick = { vm.updateDsp { it.copy(pitchModMode = mode) } },
                    label = { Text(mode.label, fontSize = 11.5.sp, maxLines = 1) }
                )
            }
        }
        when (dsp.pitchModMode) {
            PitchModMode.RANDOM -> {
                EffectSlider(
                    title = "Глубина отклонения",
                    desc = "Максимальный случайный сдвиг тона от текущей настройки.",
                    valueText = String.format("±%.2f ст", dsp.driftDepth),
                    value = dsp.driftDepth,
                    range = 0f..2f,
                    onChange = { v -> vm.updateDsp { it.copy(driftDepth = v) } },
                    onReset = { vm.updateDsp { it.copy(driftDepth = 0.6f) } },
                    showReset = abs(dsp.driftDepth - 0.6f) > 0.01f
                )
                val periodSec = 10.0 * 0.12.pow(dsp.driftSpeed.toDouble())
                EffectSlider(
                    title = "Скорость",
                    desc = "Средний интервал перехода к новому случайному значению.",
                    valueText = String.format("%.1f с", periodSec),
                    value = dsp.driftSpeed,
                    range = 0f..1f,
                    onChange = { v -> vm.updateDsp { it.copy(driftSpeed = v) } },
                    onReset = { vm.updateDsp { it.copy(driftSpeed = 0.45f) } },
                    showReset = abs(dsp.driftSpeed - 0.45f) > 0.01f
                )
            }
            PitchModMode.MULTIBAND -> {
                EffectSlider(
                    title = "Низ (< 300 Гц)",
                    desc = "Сдвиг низких частот в полутонах.",
                    valueText = String.format("%+.1f ст", dsp.bandLowSt),
                    onValueClick = { onEditField("bandLow") },
                    value = dsp.bandLowSt,
                    range = -12f..12f,
                    onChange = { v -> vm.updateDsp { it.copy(bandLowSt = v) } },
                    onReset = { vm.updateDsp { it.copy(bandLowSt = 0f) } }
                )
                EffectSlider(
                    title = "Середина (300 Гц – 3 кГц)",
                    desc = "Сдвиг средних частот в полутонах.",
                    valueText = String.format("%+.1f ст", dsp.bandMidSt),
                    onValueClick = { onEditField("bandMid") },
                    value = dsp.bandMidSt,
                    range = -12f..12f,
                    onChange = { v -> vm.updateDsp { it.copy(bandMidSt = v) } },
                    onReset = { vm.updateDsp { it.copy(bandMidSt = 0f) } }
                )
                EffectSlider(
                    title = "Верх (> 3 кГц)",
                    desc = "Сдвиг высоких частот в полутонах.",
                    valueText = String.format("%+.1f ст", dsp.bandHighSt),
                    onValueClick = { onEditField("bandHigh") },
                    value = dsp.bandHighSt,
                    range = -12f..12f,
                    onChange = { v -> vm.updateDsp { it.copy(bandHighSt = v) } },
                    onReset = { vm.updateDsp { it.copy(bandHighSt = 0f) } }
                )
            }
            PitchModMode.CURVE -> {
                PitchCurveEditor(
                    nodes = dsp.curveNodes,
                    selectedIndex = selectedCurveNode,
                    onSelect = onSelectCurveNode,
                    onNodeChange = { idx, fn -> vm.updateCurveNode(idx, fn) },
                    onEditField = onEditField,
                    onResetAll = { vm.resetPitchCurve() }
                )
            }
            PitchModMode.OFF -> Unit
        }
        HorizontalDivider(color = BgDark, thickness = 1.dp, modifier = Modifier.padding(vertical = 6.dp))
        Text("Удары / атаки", fontWeight = FontWeight.Medium, fontSize = 13.sp)
        Text(
            dsp.transientMode.desc,
            fontSize = 11.sp,
            color = TextMuted,
            lineHeight = 15.sp
        )
        Spacer(Modifier.height(4.dp))
        Row(
            Modifier.horizontalScroll(rememberScrollState()),
            horizontalArrangement = Arrangement.spacedBy(5.dp)
        ) {
            TransientMode.entries.forEach { mode ->
                FilterChip(
                    selected = dsp.transientMode == mode,
                    onClick = { vm.updateDsp { it.copy(transientMode = mode) } },
                    label = { Text(mode.label, fontSize = 11.5.sp, maxLines = 1) }
                )
            }
        }
        if (dsp.transientMode != TransientMode.OFF) {
            val pct = (dsp.transientAmount * 100f).roundToInt()
            EffectSlider(
                title = "Выраженность",
                desc = "Влево — мягче и тише удары, вправо — резче и острее.",
                valueText = if (pct == 0) "0%" else String.format("%+d%%", pct),
                onValueClick = { onEditField("transient") },
                value = dsp.transientAmount,
                range = -1f..1f,
                onChange = { v -> vm.updateDsp { it.copy(transientAmount = v) } },
                onReset = { vm.updateDsp { it.copy(transientAmount = 0f) } }
            )
        }
        HorizontalDivider(color = BgDark, thickness = 1.dp, modifier = Modifier.padding(vertical = 6.dp))
        EffectSlider(
            title = "Сдвиг частот (Гц)",
            desc = "Прибавляет или вычитает одинаковое число герц ко всем частотам (в отличие от тональности).",
            valueText = formatHzValue(dsp.freqShiftHz, withUnit = true),
            onValueClick = { onEditField("freq") },
            value = hzToSlider(dsp.freqShiftHz),
            range = -1f..1f,
            onChange = { u -> vm.updateDsp { it.copy(freqShiftHz = sliderToHz(u)) } },
            onReset = { vm.updateDsp { it.copy(freqShiftHz = 0f) } }
        )
        HorizontalDivider(color = BgDark, thickness = 1.dp, modifier = Modifier.padding(vertical = 6.dp))
        LabeledSlider("Стерео-реверберация (Mix)", dsp.reverbMix, 0f..1f, "${(dsp.reverbMix * 100).toInt()}%") { v ->
            vm.updateDsp { it.copy(reverbMix = v) }
        }
        if (dsp.reverbMix > 0.01f) {
            LabeledSlider("Размер комнаты", dsp.reverbRoom, 0.1f..0.98f, "${(dsp.reverbRoom * 100).toInt()}%") { v ->
                vm.updateDsp { it.copy(reverbRoom = v) }
            }
            LabeledSlider("Затухание ВЧ", dsp.reverbDamp, 0f..1f, "${(dsp.reverbDamp * 100).toInt()}%") { v ->
                vm.updateDsp { it.copy(reverbDamp = v) }
            }
        }
        LabeledSlider("Громкость (Gain)", dsp.gainDb, -12f..6f, String.format("%+.1f dB", dsp.gainDb)) { v ->
            vm.updateDsp { it.copy(gainDb = v) }
        }
        Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.SpaceBetween) {
            Text("Пик-лимитер (защита от клиппинга)", fontSize = 13.sp)
            Switch(checked = dsp.limiterEnabled, onCheckedChange = { v ->
                vm.updateDsp { it.copy(limiterEnabled = v) }
            })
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
private fun PitchCurveEditor(
    nodes: List<PitchCurveNode>,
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

        // Sample combined curve + selected individual curve
        val samples = 140
        val linePath = Path()
        val fillPath = Path()
        val selNode = nodes.getOrNull(selectedIndex)
        val selPath = Path()
        val hasSelCurve = selNode != null && selNode.enabled && abs(selNode.gainSt) > 0.01f

        for (i in 0..samples) {
            val frac = i.toFloat() / samples
            val hz = xFracToFreq(frac).toDouble()
            val x = padLeft + frac * plotW
            val st = evalPitchCurve(hz, nodes).coerceIn(-12.0, 12.0)
            val y = padTop + stToYFrac(st) * plotH
            if (i == 0) {
                linePath.moveTo(x, y)
                fillPath.moveTo(x, zeroY)
                fillPath.lineTo(x, y)
            } else {
                linePath.lineTo(x, y)
                fillPath.lineTo(x, y)
            }
            if (hasSelCurve && selNode != null) {
                val sst = evalSingleCurveNode(hz, selNode).coerceIn(-12.0, 12.0)
                val sy = padTop + stToYFrac(sst) * plotH
                if (i == 0) selPath.moveTo(x, sy) else selPath.lineTo(x, sy)
            }
        }
        fillPath.lineTo(padLeft + plotW, zeroY)
        fillPath.close()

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
    showReset: Boolean = abs(value) > 0.005f
) {
    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween, verticalAlignment = Alignment.CenterVertically) {
        Text(title, fontWeight = FontWeight.Medium, fontSize = 13.sp)
        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(6.dp)) {
            ValuePill(valueText, onValueClick ?: onReset)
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
    Slider(value = value, onValueChange = onChange, valueRange = range)
}

@Composable
private fun ValuePill(text: String, onClick: () -> Unit) {
    Text(
        text,
        color = Accent,
        fontWeight = FontWeight.Bold,
        fontSize = 12.sp,
        modifier = Modifier
            .clip(RoundedCornerShape(6.dp))
            .background(BgDark)
            .clickable { onClick() }
            .padding(horizontal = 10.dp, vertical = 4.dp)
    )
}

@OptIn(ExperimentalMaterial3Api::class)
@Composable
private fun ExportBottomSheet(
    track: TrackInfo,
    settings: ExportSettings,
    onUpdate: ((ExportSettings) -> ExportSettings) -> Unit,
    onDismiss: () -> Unit,
    onConfirm: () -> Unit
) {
    val notices = remember(track, settings) { QualityAnalyzer.analyze(track, settings) }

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
                    listOf(128, 192, 256, 320).indexOf(settings.bitrateKbps).coerceAtLeast(2)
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
                ceilOpts.indexOfFirst { it.first == settings.ceilingDb }.coerceAtLeast(1)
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
private fun CardBox(content: @Composable ColumnScope.() -> Unit) {
    Column(
        modifier = Modifier
            .fillMaxWidth()
            .clip(RoundedCornerShape(14.dp))
            .background(CardDark)
            .padding(14.dp),
        content = content
    )
}

@Composable
private fun SmallChip(label: String, selected: Boolean = false, onClick: () -> Unit) {
    Box(
        modifier = Modifier
            .clip(RoundedCornerShape(8.dp))
            .background(if (selected) Accent else BgDark)
            .clickable { onClick() }
            .padding(horizontal = 10.dp, vertical = 6.dp)
    ) {
        Text(label, fontSize = 12.sp, color = if (selected) BgDark else Color.White, fontWeight = FontWeight.Medium)
    }
}

@Composable
private fun PresetChip(label: String, onClick: () -> Unit) {
    AssistChip(onClick = onClick, label = { Text(label, fontSize = 12.sp) })
}

@Composable
private fun LabeledSlider(
    label: String,
    value: Float,
    range: ClosedFloatingPointRange<Float>,
    valueText: String,
    onChange: (Float) -> Unit
) {
    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
        Text(label, fontSize = 13.sp)
        Text(valueText, fontSize = 12.sp, color = Accent)
    }
    Slider(value = value, onValueChange = onChange, valueRange = range)
}

@Composable
private fun OptionRow(title: String, options: List<String>, selectedIndex: Int, onSelect: (Int) -> Unit) {
    Text(title, fontSize = 12.sp, color = TextMuted)
    Row(Modifier.horizontalScroll(rememberScrollState()), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
        options.forEachIndexed { idx, label ->
            FilterChip(
                selected = idx == selectedIndex,
                onClick = { onSelect(idx) },
                label = { Text(label, fontSize = 11.sp) }
            )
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
