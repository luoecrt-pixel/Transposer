package com.pitchmaster.pro

import kotlin.math.abs

enum class AudioEngineType(val id: Int, val label: String, val desc: String) {
    RUBBERBAND_R3(0, "Rubber Band R3", "Высокая точность (2-проходный экспорт)"),
    RUBBERBAND_R2(1, "Rubber Band R2", "Классический, ручные настройки фазы и атак"),
    SIGNALSMITH(2, "Signalsmith", "Мягкий звук, настройка перекрытия и формант"),
    TAPE_SINC(3, "Tape (Sinc)", "Синхронно со скоростью (как плёнка), без фазовых искажений")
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
        return listOf(codec, depth, srKhz, ch).filter { it.isNotEmpty() }.joinToString(" • ")
    }
}

data class DspState(
    val engine: AudioEngineType = AudioEngineType.RUBBERBAND_R3,
    val pitchSemitones: Float = 0f,
    val tempoPercent: Float = 100f,
    val linkPitchTempo: Boolean = false,
    val autoTapeWhenLinked: Boolean = true,
    val preserveFormants: Boolean = false,
    val formantSemitones: Float = 0f,
    // Expert RB
    val transients: Int = 0,
    val phase: Int = 0,
    val window: Int = 0,
    val channelsMode: Int = 0,
    val detector: Int = 0,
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
    // Creative macro parameters
    val smear: Float = 0f,
    val freqShiftHz: Float = 0f,
    val drift: Float = 0f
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

object QualityAnalyzer {
    fun analyze(source: TrackInfo, settings: ExportSettings): List<QualityNotice> {
        val list = mutableListOf<QualityNotice>()
        val fmt = settings.format
        val effSr = when {
            fmt == ExportFormat.OGG_OPUS && (if (settings.targetSampleRate == 0) source.sampleRate else settings.targetSampleRate) !in listOf(8000, 12000, 16000, 24000, 48000) -> 48000
            settings.targetSampleRate > 0 -> settings.targetSampleRate
            else -> source.sampleRate
        }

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
            if (fmt == ExportFormat.OGG_OPUS && settings.targetSampleRate == 0) {
                list.add(QualityNotice(WarningLevel.INFO, "Opus требует 48 kHz: будет выполнена передискретизация ${source.sampleRate} → 48000 Hz (Kaiser-Sinc 128-tap)."))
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
