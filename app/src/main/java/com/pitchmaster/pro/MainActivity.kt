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

private val BgDark = Color(0xFF0B1020)
private val CardDark = Color(0xFF151C32)
private val Accent = Color(0xFF38BDF8)
private val AccentGreen = Color(0xFF34D399)
private val AccentWarn = Color(0xFFFBBF24)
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
    var editField by remember { mutableStateOf<String?>(null) } // "pitch" or "tempo"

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

    Scaffold(
        containerColor = BgDark,
        snackbarHost = { SnackbarHost(snackbarHost) },
        topBar = {
            TopAppBar(
                colors = TopAppBarDefaults.topAppBarColors(containerColor = BgDark),
                title = {
                    Column {
                        Text("PitchMaster Pro", fontWeight = FontWeight.Bold, fontSize = 19.sp)
                        Text("32-bit float DSP • оффлайн", fontSize = 11.sp, color = Accent)
                    }
                },
                actions = {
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
                    Row(
                        Modifier.fillMaxWidth(),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.Center
                    ) {
                        CircularProgressIndicator(Modifier.size(22.dp), strokeWidth = 2.dp)
                        Spacer(Modifier.width(12.dp))
                        Text("Загрузка и декодирование в 32-bit float...")
                    }
                }
            } else if (!ui.track.isLoaded) {
                CardBox {
                    Column(
                        Modifier.fillMaxWidth().padding(vertical = 20.dp),
                        horizontalAlignment = Alignment.CenterHorizontally
                    ) {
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
                // Track info + Waveform + Transport
                CardBox {
                    Text(ui.track.fileName, fontWeight = FontWeight.SemiBold, maxLines = 1, overflow = TextOverflow.Ellipsis)
                    Text(ui.track.summaryBadge(), color = Accent, fontSize = 12.sp)
                    Spacer(Modifier.height(10.dp))

                    val posFrac = if (ui.track.totalFrames > 0) {
                        ui.positionFrame.toFloat() / ui.track.totalFrames
                    } else 0f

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

                    Spacer(Modifier.height(6.dp))
                    Row(
                        Modifier.fillMaxWidth(),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.SpaceBetween
                    ) {
                        Row(horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                            SmallChip("A", false) { vm.setLoopA() }
                            SmallChip("B", false) { vm.setLoopB() }
                            SmallChip("Петля", ui.loopEnabled) { vm.toggleLoop() }
                        }
                        FilledIconButton(
                            onClick = { vm.togglePlay() },
                            modifier = Modifier.size(48.dp)
                        ) {
                            Icon(if (ui.isPlaying) Icons.Rounded.Pause else Icons.Rounded.PlayArrow, null)
                        }
                        SmallChip(
                            label = if (ui.dsp.bypass) "Оригинал" else "A/B",
                            selected = ui.dsp.bypass
                        ) {
                            vm.updateDsp { it.copy(bypass = !it.bypass) }
                        }
                    }
                }
            }

            // Presets
            Row(Modifier.horizontalScroll(rememberScrollState()), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                PresetChip("Сброс") { vm.applyPreset("reset") }
                PresetChip("−1 ст") { vm.applyPreset("minus1") }
                PresetChip("432 Hz") { vm.applyPreset("432hz") }
                PresetChip("Slowed + Reverb") { vm.applyPreset("slowed") }
                PresetChip("Nightcore") { vm.applyPreset("nightcore") }
                PresetChip("Вокал") { vm.applyPreset("vocal") }
            }

            // Pitch & Tempo Card
            CardBox {
                // Pitch
                Row(
                    Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.SpaceBetween,
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Text("Тональность (полутоны)", fontWeight = FontWeight.Medium)
                    Text(
                        String.format("%+.2f ст", ui.dsp.pitchSemitones),
                        color = Accent,
                        fontWeight = FontWeight.Bold,
                        modifier = Modifier
                            .clip(RoundedCornerShape(6.dp))
                            .background(BgDark)
                            .clickable { editField = "pitch" }
                            .padding(horizontal = 10.dp, vertical = 4.dp)
                    )
                }
                Slider(
                    value = ui.dsp.pitchSemitones,
                    onValueChange = { vm.setPitch(it) },
                    valueRange = -24f..24f
                )
                Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceEvenly) {
                    SmallChip("−1") { vm.setPitch(ui.dsp.pitchSemitones - 1f) }
                    SmallChip("−0.1") { vm.setPitch(ui.dsp.pitchSemitones - 0.1f) }
                    SmallChip("0") { vm.setPitch(0f) }
                    SmallChip("+0.1") { vm.setPitch(ui.dsp.pitchSemitones + 0.1f) }
                    SmallChip("+1") { vm.setPitch(ui.dsp.pitchSemitones + 1f) }
                }

                Spacer(Modifier.height(10.dp))
                Row(
                    Modifier.fillMaxWidth(),
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.SpaceBetween
                ) {
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        Icon(
                            Icons.Rounded.Link,
                            null,
                            tint = if (ui.dsp.linkPitchTempo) Accent else TextMuted,
                            modifier = Modifier.size(18.dp)
                        )
                        Spacer(Modifier.width(6.dp))
                        Text("Привязать тональность к темпу", fontSize = 13.sp)
                    }
                    Switch(checked = ui.dsp.linkPitchTempo, onCheckedChange = { vm.toggleLink(it) })
                }

                Spacer(Modifier.height(8.dp))
                // Tempo
                Row(
                    Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.SpaceBetween,
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Text("Темп", fontWeight = FontWeight.Medium)
                    Text(
                        String.format("%.1f%%", ui.dsp.tempoPercent),
                        color = Accent,
                        fontWeight = FontWeight.Bold,
                        modifier = Modifier
                            .clip(RoundedCornerShape(6.dp))
                            .background(BgDark)
                            .clickable { editField = "tempo" }
                            .padding(horizontal = 10.dp, vertical = 4.dp)
                    )
                }
                Slider(
                    value = ui.dsp.tempoPercent,
                    onValueChange = { vm.setTempo(it) },
                    valueRange = 25f..300f
                )
                Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceEvenly) {
                    SmallChip("−5%") { vm.setTempo(ui.dsp.tempoPercent - 5f) }
                    SmallChip("−1%") { vm.setTempo(ui.dsp.tempoPercent - 1f) }
                    SmallChip("100%") { vm.setTempo(100f) }
                    SmallChip("+1%") { vm.setTempo(ui.dsp.tempoPercent + 1f) }
                    SmallChip("+5%") { vm.setTempo(ui.dsp.tempoPercent + 5f) }
                }
            }

            // Engine & Formants Card
            CardBox {
                Text("DSP-движок", fontWeight = FontWeight.SemiBold)
                Spacer(Modifier.height(6.dp))
                Row(Modifier.horizontalScroll(rememberScrollState()), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    AudioEngineType.entries.forEach { eng ->
                        FilterChip(
                            selected = ui.dsp.engine == eng,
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
                Text(ui.dsp.engine.desc, color = TextMuted, fontSize = 11.sp)
                if (ui.dsp.engine != AudioEngineType.TAPE_SINC) {
                    Spacer(Modifier.height(8.dp))
                    Row(
                        Modifier.fillMaxWidth(),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.SpaceBetween
                    ) {
                        Text("Сохранять форманты (голос)", fontSize = 13.sp)
                        Switch(
                            checked = ui.dsp.preserveFormants,
                            onCheckedChange = { v -> vm.updateDsp { it.copy(preserveFormants = v) } }
                        )
                    }
                    if (ui.dsp.preserveFormants) {
                        LabeledSlider(
                            "Сдвиг формант",
                            ui.dsp.formantSemitones,
                            -12f..12f,
                            String.format("%+.1f ст", ui.dsp.formantSemitones)
                        ) { v -> vm.updateDsp { it.copy(formantSemitones = v) } }
                    }
                    Spacer(Modifier.height(4.dp))
                    TextButton(onClick = { showExpert = !showExpert }, contentPadding = PaddingValues(0.dp)) {
                        Icon(if (showExpert) Icons.Rounded.ExpandLess else Icons.Rounded.ExpandMore, null)
                        Text("Экспертные настройки алгоритма")
                    }
                    if (showExpert) {
                        if (ui.dsp.engine == AudioEngineType.SIGNALSMITH) {
                            OptionRow("Перекрытие", listOf("Default (4×)", "High (8×)", "Fast"), ui.dsp.signalsmithMode) { v ->
                                vm.updateDsp { it.copy(signalsmithMode = v) }
                            }
                        } else {
                            if (ui.dsp.engine == AudioEngineType.RUBBERBAND_R3) {
                                Text("В режиме R3 атаки/фаза/детектор управляются автоматически.", fontSize = 11.sp, color = TextMuted)
                            }
                            OptionRow("Окно", listOf("Standard", "Short", "Long"), ui.dsp.window) { v ->
                                vm.updateDsp { it.copy(window = v) }
                            }
                            OptionRow("Стерео", listOf("Together", "Apart"), ui.dsp.channelsMode) { v ->
                                vm.updateDsp { it.copy(channelsMode = v) }
                            }
                            if (ui.dsp.engine == AudioEngineType.RUBBERBAND_R2) {
                                OptionRow("Атаки", listOf("Crisp", "Mixed", "Smooth"), ui.dsp.transients) { v ->
                                    vm.updateDsp { it.copy(transients = v) }
                                }
                                OptionRow("Фаза", listOf("Laminar", "Independent"), ui.dsp.phase) { v ->
                                    vm.updateDsp { it.copy(phase = v) }
                                }
                                OptionRow("Детектор", listOf("Compound", "Percussive", "Soft"), ui.dsp.detector) { v ->
                                    vm.updateDsp { it.copy(detector = v) }
                                }
                            }
                        }
                    }
                }
            }

            // Effects & Limiter Card
            CardBox {
                Text("Эффекты и выход", fontWeight = FontWeight.SemiBold)
                LabeledSlider("Реверберация (Mix)", ui.dsp.reverbMix, 0f..1f, "${(ui.dsp.reverbMix * 100).toInt()}%") { v ->
                    vm.updateDsp { it.copy(reverbMix = v) }
                }
                if (ui.dsp.reverbMix > 0.01f) {
                    LabeledSlider("Размер комнаты", ui.dsp.reverbRoom, 0.1f..0.98f, "${(ui.dsp.reverbRoom * 100).toInt()}%") { v ->
                        vm.updateDsp { it.copy(reverbRoom = v) }
                    }
                    LabeledSlider("Затухание ВЧ", ui.dsp.reverbDamp, 0f..1f, "${(ui.dsp.reverbDamp * 100).toInt()}%") { v ->
                        vm.updateDsp { it.copy(reverbDamp = v) }
                    }
                }
                LabeledSlider("Громкость (Gain)", ui.dsp.gainDb, -12f..6f, String.format("%+.1f dB", ui.dsp.gainDb)) { v ->
                    vm.updateDsp { it.copy(gainDb = v) }
                }
                Row(
                    Modifier.fillMaxWidth(),
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.SpaceBetween
                ) {
                    Text("Пик-лимитер (защита от клиппинга)", fontSize = 13.sp)
                    Switch(
                        checked = ui.dsp.limiterEnabled,
                        onCheckedChange = { v -> vm.updateDsp { it.copy(limiterEnabled = v) } }
                    )
                }
            }

            if (ui.isExporting) {
                CardBox {
                    Text("Экспорт... ${(ui.exportProgress * 100).toInt()}%", fontWeight = FontWeight.SemiBold)
                    Spacer(Modifier.height(6.dp))
                    LinearProgressIndicator(progress = { ui.exportProgress }, modifier = Modifier.fillMaxWidth())
                    TextButton(onClick = { vm.cancelExport() }) {
                        Text("Отменить", color = AccentWarn)
                    }
                }
            }
            Spacer(Modifier.height(24.dp))
        }
    }

    // Numeric input dialog
    editField?.let { field ->
        var text by remember {
            mutableStateOf(
                if (field == "pitch") String.format("%.2f", ui.dsp.pitchSemitones)
                else String.format("%.1f", ui.dsp.tempoPercent)
            )
        }
        AlertDialog(
            onDismissRequest = { editField = null },
            title = { Text(if (field == "pitch") "Тональность (−24..+24)" else "Темп (25..300%)") },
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
                        if (field == "pitch") vm.setPitch(v) else vm.setTempo(v)
                    }
                    editField = null
                }) {
                    Text("OK")
                }
            },
            dismissButton = {
                TextButton(onClick = { editField = null }) {
                    Text("Отмена")
                }
            }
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
            Row(
                Modifier.fillMaxWidth(),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.SpaceBetween
            ) {
                Text("Нормализовать пики до потолка", fontSize = 13.sp)
                Switch(checked = settings.normalize, onCheckedChange = { v -> onUpdate { it.copy(normalize = v) } })
            }

            // Quality guard notices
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
        Text(
            label,
            fontSize = 12.sp,
            color = if (selected) BgDark else Color.White,
            fontWeight = FontWeight.Medium
        )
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
private fun OptionRow(
    title: String,
    options: List<String>,
    selectedIndex: Int,
    onSelect: (Int) -> Unit
) {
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

private fun formatTime(sec: Double): String {
    val s = sec.toInt().coerceAtLeast(0)
    return String.format("%d:%02d", s / 60, s % 60)
}
