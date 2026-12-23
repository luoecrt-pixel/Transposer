package com.pitchmaster.pro

import android.os.Build
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.compose.setContent
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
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
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.lifecycle.viewmodel.compose.viewModel
import kotlin.math.abs
import kotlin.math.cbrt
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
    var editField by remember { mutableStateOf<String?>(null) } // "pitch", "tempo", "freq"
    var isMacroMode by remember { mutableStateOf(true) }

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
        ActivityResultContracts.CreateDocument(ui.exportSettings.format.mime)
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
                    IconButton(onClick = { openLauncher.launch(arrayOf("audio/*")) }) {
                        Icon(Icons.Rounded.FolderOpen, contentDescription = "Открыть", tint = Accent)
                    }
                    IconButton(
                        enabled = ui.track.isLoaded && !ui.isExporting,
                        onClick = { showExportSheet = true }
                    ) {
                        Icon(
                            Icons.Rounded.Download,
                            contentDescription = "Экспорт",
                            tint = if (ui.track.isLoaded) AccentGreen else TextMuted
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
                                onClick = { vm.togglePlay() },
                                modifier = Modifier.size(48.dp)
                            ) {
                                Icon(if (ui.isPlaying) Icons.Rounded.Pause else Icons.Rounded.PlayArrow, null)
                            }

                            FilledIconButton(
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

            // Mode Switcher: Макро / Точно
            Row(
                Modifier
                    .fillMaxWidth()
                    .clip(RoundedCornerShape(12.dp))
                    .background(CardDark)
                    .padding(4.dp)
            ) {
                ModeTab("Макро", isMacroMode, Modifier.weight(1f)) { isMacroMode = true }
                ModeTab("Точно", !isMacroMode, Modifier.weight(1f)) { isMacroMode = false }
            }

            // Built-in presets
            Row(Modifier.horizontalScroll(rememberScrollState()), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                PresetChip("Сброс") { vm.applyPreset("reset") }
                PresetChip("Призрак (−12 ф)") { vm.applyPreset("ghost") }
                PresetChip("Глубокий фон") { vm.applyPreset("deep_blur") }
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

            if (isMacroMode) {
                MacroScreenContent(
                    dsp = ui.dsp,
                    vm = vm,
                    onEditPitch = { editField = "pitch" },
                    onEditFreq = { editField = "freq" }
                )
            } else {
                ProScreenContent(
                    dsp = ui.dsp,
                    vm = vm,
                    showExpert = showExpert,
                    onToggleExpert = { showExpert = !showExpert },
                    onEditPitch = { editField = "pitch" },
                    onEditTempo = { editField = "tempo" },
                    onEditFreq = { editField = "freq" }
                )
            }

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
        var text by remember {
            mutableStateOf(
                when (field) {
                    "pitch" -> String.format("%.2f", ui.dsp.pitchSemitones)
                    "tempo" -> String.format("%.1f", ui.dsp.tempoPercent)
                    else -> formatHzValue(ui.dsp.freqShiftHz, withUnit = false)
                }
            )
        }
        AlertDialog(
            onDismissRequest = { editField = null },
            title = {
                Text(
                    when (field) {
                        "pitch" -> "Тональность (−24..+24 ст)"
                        "tempo" -> "Темп (25..300%)"
                        else -> "Сдвиг частот (−60..+60 Гц)"
                    }
                )
            },
            text = {
                OutlinedTextField(
                    value = text,
                    onValueChange = { text = it },
                    singleLine = true,
                    keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Decimal)
                )
            },
            confirmButton = {
                TextButton(onClick = {
                    val v = text.replace(',', '.').toFloatOrNull()
                    if (v != null) {
                        when (field) {
                            "pitch" -> vm.setPitch(v)
                            "tempo" -> vm.setTempo(v)
                            else -> vm.updateDsp { it.copy(freqShiftHz = v.coerceIn(-60f, 60f)) }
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
private fun MacroScreenContent(
    dsp: DspState,
    vm: MainViewModel,
    onEditPitch: () -> Unit,
    onEditFreq: () -> Unit
) {
    CardBox {
        MacroSlider(
            title = "Тональность",
            desc = "Сдвигает высоту всех нот в полутонах. С привязкой меняет и скорость, как на плёнке (без искажений).",
            valueText = String.format("%+.2f ст", dsp.pitchSemitones),
            onValueClick = onEditPitch,
            value = dsp.pitchSemitones,
            range = -24f..24f,
            onChange = { vm.setPitch(it) },
            onReset = { vm.setPitch(0f) }
        )
        Row(
            Modifier.fillMaxWidth().padding(bottom = 6.dp),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.SpaceBetween
        ) {
            Text("Менять вместе со скоростью", fontSize = 12.sp, color = TextMuted)
            Switch(checked = dsp.linkPitchTempo, onCheckedChange = { vm.toggleLink(it) })
        }

        HorizontalDivider(color = BgDark, thickness = 1.dp, modifier = Modifier.padding(vertical = 8.dp))

        val formantVal = if (dsp.preserveFormants) dsp.formantSemitones else 0f
        MacroSlider(
            title = "Глубина тембра",
            desc = "Сдвигает форманты, не меняя высоту нот. Вниз — звук массивнее и глубже, вверх — тоньше.",
            valueText = String.format("%+.1f ст", formantVal),
            value = formantVal,
            range = -12f..12f,
            onChange = { vm.setMacroFormant(it) },
            onReset = { vm.setMacroFormant(0f) }
        )

        HorizontalDivider(color = BgDark, thickness = 1.dp, modifier = Modifier.padding(vertical = 8.dp))

        MacroSlider(
            title = "Размытие",
            desc = "Смягчает резкие атаки, слегка приглушает верха и добавляет длинный стерео-хвост (реверберация).",
            valueText = "${(dsp.smear * 100).toInt()}%",
            value = dsp.smear,
            range = 0f..1f,
            onChange = { v -> vm.updateDsp { it.copy(smear = v) } },
            onReset = { vm.updateDsp { it.copy(smear = 0f) } }
        )

        HorizontalDivider(color = BgDark, thickness = 1.dp, modifier = Modifier.padding(vertical = 8.dp))

        val freqSliderPos = hzToSlider(dsp.freqShiftHz)
        MacroSlider(
            title = "Сдвиг частот",
            desc = "Прибавляет или вычитает одинаковое число герц ко всем частотам. На ±0,5–3 Гц даёт лёгкое движение, выше — меняет гармонию.",
            valueText = formatHzValue(dsp.freqShiftHz, withUnit = true),
            onValueClick = onEditFreq,
            value = freqSliderPos,
            range = -1f..1f,
            onChange = { u -> vm.updateDsp { it.copy(freqShiftHz = sliderToHz(u)) } },
            onReset = { vm.updateDsp { it.copy(freqShiftHz = 0f) } }
        )

        HorizontalDivider(color = BgDark, thickness = 1.dp, modifier = Modifier.padding(vertical = 8.dp))

        MacroSlider(
            title = "Авто-дрейф",
            desc = "Плавное неповторяющееся отклонение тона (до ±0,25 ст) и стереобаланса во времени.",
            valueText = "${(dsp.drift * 100).toInt()}%",
            value = dsp.drift,
            range = 0f..1f,
            onChange = { v -> vm.updateDsp { it.copy(drift = v) } },
            onReset = { vm.updateDsp { it.copy(drift = 0f) } }
        )
    }

    CardBox {
        LabeledSlider("Громкость", dsp.gainDb, -12f..6f, String.format("%+.1f dB", dsp.gainDb)) { v ->
            vm.updateDsp { it.copy(gainDb = v) }
        }
        Text(
            "Нажмите красную кнопку в плеере, чтобы записать живые переходы в WAV 32-bit float без потерь.",
            fontSize = 11.sp,
            color = TextMuted
        )
    }
}

@Composable
private fun ProScreenContent(
    dsp: DspState,
    vm: MainViewModel,
    showExpert: Boolean,
    onToggleExpert: () -> Unit,
    onEditPitch: () -> Unit,
    onEditTempo: () -> Unit,
    onEditFreq: () -> Unit
) {
    // Pitch & Tempo Card
    CardBox {
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween, verticalAlignment = Alignment.CenterVertically) {
            Text("Тональность (полутоны)", fontWeight = FontWeight.Medium)
            ValuePill(String.format("%+.2f ст", dsp.pitchSemitones), onEditPitch)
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
            ValuePill(String.format("%.1f%%", dsp.tempoPercent), onEditTempo)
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
                    onClick = {
                        if (eng == AudioEngineType.TAPE_SINC) {
                            vm.toggleLink(true)
                        }
                        vm.updateDsp { it.copy(engine = eng) }
                    },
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
                    if (dsp.engine == AudioEngineType.RUBBERBAND_R3) {
                        Text("В режиме R3 атаки/фаза/детектор управляются автоматически.", fontSize = 11.sp, color = TextMuted)
                    }
                    OptionRow("Окно", listOf("Standard", "Short", "Long"), dsp.window) { v ->
                        vm.updateDsp { it.copy(window = v) }
                    }
                    OptionRow("Стерео", listOf("Together", "Apart"), dsp.channelsMode) { v ->
                        vm.updateDsp { it.copy(channelsMode = v) }
                    }
                    if (dsp.engine == AudioEngineType.RUBBERBAND_R2) {
                        OptionRow("Атаки", listOf("Crisp", "Mixed", "Smooth"), dsp.transients) { v ->
                            vm.updateDsp { it.copy(transients = v) }
                        }
                        OptionRow("Фаза", listOf("Laminar", "Independent"), dsp.phase) { v ->
                            vm.updateDsp { it.copy(phase = v) }
                        }
                        OptionRow("Детектор", listOf("Compound", "Percussive", "Soft"), dsp.detector) { v ->
                            vm.updateDsp { it.copy(detector = v) }
                        }
                    }
                }
            }
        }
    }

    // Effects & Output
    CardBox {
        Text("Эффекты и выход", fontWeight = FontWeight.SemiBold)
        Spacer(Modifier.height(4.dp))
        LabeledSlider("Размытие (диффузия + ВЧ + хвост)", dsp.smear, 0f..1f, "${(dsp.smear * 100).toInt()}%") { v ->
            vm.updateDsp { it.copy(smear = v) }
        }
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween, verticalAlignment = Alignment.CenterVertically) {
            Text("Сдвиг частот (Гц)", fontSize = 13.sp)
            ValuePill(formatHzValue(dsp.freqShiftHz, withUnit = true), onEditFreq)
        }
        Slider(
            value = hzToSlider(dsp.freqShiftHz),
            onValueChange = { u -> vm.updateDsp { it.copy(freqShiftHz = sliderToHz(u)) } },
            valueRange = -1f..1f
        )
        LabeledSlider("Авто-дрейф", dsp.drift, 0f..1f, "${(dsp.drift * 100).toInt()}%") { v ->
            vm.updateDsp { it.copy(drift = v) }
        }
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

@Composable
private fun MacroSlider(
    title: String,
    desc: String,
    valueText: String,
    value: Float,
    range: ClosedFloatingPointRange<Float>,
    onChange: (Float) -> Unit,
    onReset: () -> Unit,
    onValueClick: (() -> Unit)? = null
) {
    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween, verticalAlignment = Alignment.CenterVertically) {
        Text(title, fontWeight = FontWeight.SemiBold, fontSize = 15.sp)
        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(6.dp)) {
            ValuePill(valueText, onValueClick ?: onReset)
            if (abs(value) > 0.005f) {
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
private fun ModeTab(label: String, selected: Boolean, modifier: Modifier = Modifier, onClick: () -> Unit) {
    Box(
        modifier = modifier
            .clip(RoundedCornerShape(9.dp))
            .background(if (selected) Accent else Color.Transparent)
            .clickable { onClick() }
            .padding(vertical = 8.dp),
        contentAlignment = Alignment.Center
    ) {
        Text(
            label,
            fontSize = 13.sp,
            fontWeight = FontWeight.SemiBold,
            color = if (selected) BgDark else TextMuted
        )
    }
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
