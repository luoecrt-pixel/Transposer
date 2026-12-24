package com.pitchmaster.pro

import kotlin.math.abs
import kotlin.math.exp
import kotlin.math.ln

enum class AudioEngineType(val id: Int, val label: String, val desc: String) {
    RUBBERBAND_R3(0, "Rubber Band R3", "Высокая точность (2-проходный экспорт)"),
    SIGNALSMITH(2, "Signalsmith", "Мягкий звук, настройка перекрытия и формант"),
    TAPE_SINC(3, "Tape (Sinc)", "Синхронно со скоростью (как плёнка), без фазовых искажений")
}

enum class PitchModMode(val id: Int, val label: String) {
    OFF(0, "Выкл"),
    RANDOM(1, "Случайный"),
    MULTIBAND(2, "3 полосы"),
    CURVE(3, "Кривая")
}

enum class FutureMode(val id: Int, val label: String, val desc: String) {
    OFF(0, "Выкл", "Подсматривает вперёд по треку, чтобы притягивать будущие аккорды или вдыхать перед ударом."),
    SHADOW(1, "Тень", "В настоящее просачивается мягкая размытая тень ещё не прозвучавших нот."),
    BREATH(2, "Вдох", "Перед сильным ударом трек на мгновение проваливается по громкости — как вдох."),
    BOTH(3, "Оба", "Тень будущих аккордов и вдох перед резкими ударами одновременно.")
}

enum class GhostMode(val id: Int, val label: String, val desc: String) {
    OFF(0, "Выкл", "Скрывает удары через HPSS и превращает их энергию в невидимую деформацию тела музыки."),
    PITCH(1, "Тон", "Каждый исчезнувший удар на мгновение прогибает высоту вниз."),
    FREQ(2, "Сдвиг Гц", "Каждый удар даёт короткую негармоническую дрожь сдвига частот."),
    SQUEEZE(3, "Сжатие", "Каждый удар сжимает громкость и пространство реверберации вокруг себя.")
}

enum class CurveFilterType(val id: Int, val label: String, val shortLabel: String) {
    LOW_SHELF(0, "Полка ↓", "Low shelf"),
    BELL(1, "Колокол", "Bell"),
    HIGH_SHELF(2, "Полка ↑", "High shelf");

    fun next(): CurveFilterType = entries[(ordinal + 1) % entries.size]
}

data class PitchCurveNode(
    val enabled: Boolean = true,
    val type: CurveFilterType = CurveFilterType.BELL,
    val freqHz: Float = 500f,
    val gainSt: Float = 0f,
    val q: Float = 0.71f
)

fun defaultPitchCurveNodes(): List<PitchCurveNode> = listOf(
    PitchCurveNode(true, CurveFilterType.LOW_SHELF, 63f, 0f, 0.71f),
    PitchCurveNode(true, CurveFilterType.BELL, 160f, 0f, 0.71f),
    PitchCurveNode(true, CurveFilterType.BELL, 500f, 0f, 0.71f),
    PitchCurveNode(true, CurveFilterType.BELL, 1500f, 0f, 0.71f),
    PitchCurveNode(true, CurveFilterType.BELL, 4000f, 0f, 0.71f),
    PitchCurveNode(true, CurveFilterType.HIGH_SHELF, 10000f, 0f, 0.71f)
)

fun evalSingleCurveNode(freqHz: Double, node: PitchCurveNode): Double {
    if (!node.enabled || abs(node.gainSt) < 1e-5f) return 0.0
    val f = freqHz.coerceAtLeast(1.0)
    val fc = node.freqHz.toDouble().coerceIn(20.0, 20000.0)
    val q = node.q.toDouble().coerceIn(0.15, 8.0)
    val g = node.gainSt.toDouble()
    return when (node.type) {
        CurveFilterType.BELL -> {
            val s = (f / fc - fc / f) * q
            g / (1.0 + s * s)
        }
        CurveFilterType.LOW_SHELF -> {
            val x = (2.8 * q * ln(f / fc)).coerceIn(-40.0, 40.0)
            g / (1.0 + exp(x))
        }
        CurveFilterType.HIGH_SHELF -> {
            val x = (-2.8 * q * ln(f / fc)).coerceIn(-40.0, 40.0)
            g / (1.0 + exp(x))
        }
    }
}

fun evalPitchCurve(freqHz: Double, nodes: List<PitchCurveNode>): Double {
    var sum = 0.0
    for (n in nodes) sum += evalSingleCurveNode(freqHz, n)
    return sum.coerceIn(-24.0, 24.0)
}

enum class DitherOption(val id: Int, val label: String) {
    TPDF(1, "TPDF (рекомендуется)"),
    TPDF_SHAPED(2, "TPDF + Noise Shaping"),
    NONE(0, "Выкл")
}

enum class ExportFormat(
    val label: String,
    val ext: String,
    val mime: String,
    val isLossy: Boolean,
    val bitDepth: Int,
    val isFloat: Boolean,
    val nativeContainerId: Int
) {
    WAV_32F("WAV 32-bit float", "wav", "audio/wav", false, 32, true, 2),
    WAV_24("WAV 24-bit PCM", "wav", "audio/wav", false, 24, false, 1),
    WAV_16("WAV 16-bit PCM", "wav", "audio/wav", false, 16, false, 0),
    FLAC_24("FLAC 24-bit", "flac", "audio/flac", false, 24, false, 4),
    FLAC_16("FLAC 16-bit", "flac", "audio/flac", false, 16, false, 3),
    M4A_AAC("M4A (AAC-LC)", "m4a", "audio/mp4", true, 16, false, 0),
    OGG_OPUS("OGG (Opus)", "ogg", "audio/ogg", true, 16, false, 0)
}

data class TrackInfo(
    val fileName: String = "",
    val codec: String = "",
    val sampleRate: Int = 0,
    val channels: Int = 0,
    val bitsPerSample: Int = 0,
    val isFloat: Boolean = false,
    val isLossy: Boolean = false,
    val totalFrames: Long = 0
) {
    val isLoaded: Boolean get() = totalFrames > 0 && sampleRate > 0
    val durationSec: Double get() = if (sampleRate > 0) totalFrames.toDouble() / sampleRate else 0.0

    fun summaryBadge(): String {
        if (!isLoaded) return ""
        val srKhz = if (sampleRate % 1000 == 0) "${sampleRate / 1000} kHz" else String.format("%.1f kHz", sampleRate / 1000.0)
        val depth = when {
            isLossy -> "lossy"
            isFloat -> "32-bit float"
            bitsPerSample > 0 -> "$bitsPerSample-bit"
            else -> ""
        }
        val ch = if (channels == 1) "Mono" else "Stereo"
        val previewTag = if (sampleRate > 48000) {
            if (sampleRate % 44100 == 0) "превью 44.1 kHz" else "превью 48 kHz"
        } else ""
        return listOf(codec, depth, srKhz, ch, previewTag).filter { it.isNotEmpty() }.joinToString(" • ")
    }
}

data class DspState(
    val engine: AudioEngineType = AudioEngineType.RUBBERBAND_R3,
    val pitchSemitones: Float = 0f,
    val tempoPercent: Float = 100f,
    val linkPitchTempo: Boolean = false,
    val preserveFormants: Boolean = false,
    val formantSemitones: Float = 0f,
    // Expert R3
    val window: Int = 0,
    val channelsMode: Int = 0,
    // Expert Signalsmith
    val signalsmithMode: Int = 0,
    // FX
    val reverbMix: Float = 0f,
    val reverbRoom: Float = 0.65f,
    val reverbDamp: Float = 0.45f,
    val gainDb: Float = 0f,
    val limiterEnabled: Boolean = true,
    val limiterCeilingDb: Float = -0.3f,
    val bypass: Boolean = false,
    // Frequency shift & Pitch modulation
    val freqShiftHz: Float = 0f,
    val pitchModMode: PitchModMode = PitchModMode.OFF,
    val driftDepth: Float = 0.6f,
    val driftSpeed: Float = 0.45f,
    val bandLowSt: Float = 0f,
    val bandMidSt: Float = 0f,
    val bandHighSt: Float = 0f,
    val curveNodes: List<PitchCurveNode> = defaultPitchCurveNodes(),
    val curveDepth: Float = 1f, // 0f..1f scale factor for pitch curve shifts
    // HPSS percussive / beat balance (-1f..+1f; 0 = bypassed)
    val hpssAmount: Float = 0f,
    // Future reading
    val futureMode: FutureMode = FutureMode.OFF,
    val futureAmount: Float = 0f,
    val futureHorizonMs: Float = 350f,
    // Spectral gravity
    val gravityAmount: Float = 0f,
    val gravityCenters: Int = 8,
    // Ghost drummer
    val ghostMode: GhostMode = GhostMode.OFF,
    val ghostAmount: Float = 0f,
    val ghostMuteDrums: Boolean = true
)

data class UserPreset(
    val name: String,
    val state: DspState
)

data class ExportSettings(
    val format: ExportFormat = ExportFormat.FLAC_24,
    val targetSampleRate: Int = 0, // 0 = original
    val bitrateKbps: Int = 256,
    val dither: DitherOption = DitherOption.TPDF,
    val normalize: Boolean = false,
    val ceilingDb: Float = -0.3f
)

enum class WarningLevel { OK, INFO, WARN }
data class QualityNotice(val level: WarningLevel, val text: String)

fun resolveExportSampleRate(format: ExportFormat, targetOrSourceSr: Int): Int {
    if (targetOrSourceSr <= 0) return targetOrSourceSr
    return when (format) {
        ExportFormat.OGG_OPUS -> {
            if (targetOrSourceSr in listOf(8000, 12000, 16000, 24000, 48000)) targetOrSourceSr else 48000
        }
        ExportFormat.M4A_AAC -> {
            if (targetOrSourceSr > 48000) {
                if (targetOrSourceSr % 44100 == 0) 44100 else 48000
            } else targetOrSourceSr
        }
        else -> targetOrSourceSr
    }
}

object QualityAnalyzer {
    fun analyze(source: TrackInfo, settings: ExportSettings): List<QualityNotice> {
        val list = mutableListOf<QualityNotice>()
        val fmt = settings.format
        val rawSr = if (settings.targetSampleRate > 0) settings.targetSampleRate else source.sampleRate
        val effSr = resolveExportSampleRate(fmt, rawSr)

        when {
            source.isLossy && fmt.isLossy -> list.add(
                QualityNotice(WarningLevel.WARN, "Повторное сжатие с потерями (${source.codec} → ${fmt.label}). Чтобы не терять качество дважды, выберите WAV или FLAC.")
            )
            !source.isLossy && fmt.isLossy -> list.add(
                QualityNotice(WarningLevel.INFO, "Переход из lossless в lossy (${fmt.label}). Для защиты от межсэмплового клиппинга рекомендуется потолок −1.0 dBFS.")
            )
            source.isLossy && !fmt.isLossy -> list.add(
                QualityNotice(WarningLevel.INFO, "Исходник ${source.codec} уже сжат с потерями. Экспорт в ${fmt.label} сохранит обработку без новых потерь, но не восстановит утраченные ранее детали.")
            )
            else -> list.add(
                QualityNotice(WarningLevel.OK, "Цепочка без сжатия с потерями (${source.codec} → 32-bit float → ${fmt.label}).")
            )
        }

        if (fmt.isFloat) {
            list.add(QualityNotice(WarningLevel.OK, "32-bit float сохраняет полный динамический диапазон DSP-обработки. Дизеринг не требуется."))
        } else {
            if (settings.dither == DitherOption.NONE) {
                list.add(QualityNotice(WarningLevel.WARN, "Снижение разрядности 32-bit float → ${fmt.bitDepth}-bit с выключенным дизерингом может добавить искажения квантования в тихих местах."))
            } else {
                list.add(QualityNotice(WarningLevel.OK, "Снижение разрядности 32-bit float → ${fmt.bitDepth}-bit: включён дизеринг (${settings.dither.label})."))
            }
            if (!source.isLossy && source.bitsPerSample >= 24 && fmt.bitDepth == 16) {
                list.add(QualityNotice(WarningLevel.INFO, "Исходник 24/32-bit, экспорт в 16-bit. Для архивного качества лучше выбрать 24-bit."))
            }
        }

        if (source.sampleRate > 0 && effSr != source.sampleRate) {
            if (fmt == ExportFormat.OGG_OPUS && effSr != rawSr) {
                list.add(QualityNotice(WarningLevel.INFO, "Opus не поддерживает $rawSr Hz: будет выполнена передискретизация ${source.sampleRate} → $effSr Hz (Kaiser-Sinc 128-tap)."))
            } else if (fmt == ExportFormat.M4A_AAC && effSr != rawSr) {
                list.add(QualityNotice(WarningLevel.INFO, "AAC-LC на Android ограничен 48 kHz: будет выполнена передискретизация ${source.sampleRate} → $effSr Hz (Kaiser-Sinc 128-tap)."))
            } else if (effSr > source.sampleRate) {
                list.add(QualityNotice(WarningLevel.INFO, "Повышение частоты (${source.sampleRate} → $effSr Hz) не добавит новых деталей, только увеличит размер файла. Лучше оставить «Оригинал»."))
            } else {
                list.add(QualityNotice(WarningLevel.WARN, "Понижение частоты (${source.sampleRate} → $effSr Hz) обрежет частоты выше ${effSr / 2000} кГц (применён антиалиасинг Kaiser-Sinc 128-tap)."))
            }
        } else if (source.sampleRate > 0) {
            list.add(QualityNotice(WarningLevel.OK, "Частота дискретизации сохраняется без изменений (${source.sampleRate} Hz)."))
        }

        if (fmt.isLossy && abs(settings.ceilingDb) < 0.8f) {
            list.add(QualityNotice(WarningLevel.WARN, "Для ${fmt.label} рекомендуется потолок лимитера −1.0 dBFS, чтобы избежать клиппинга при декодировании."))
        }

        return list
    }
}
