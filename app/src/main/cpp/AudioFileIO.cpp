#define DR_WAV_IMPLEMENTATION
#define DR_FLAC_IMPLEMENTATION
#define DR_MP3_IMPLEMENTATION

#include "AudioFileIO.h"
#include "DitherAndLimiter.h"
#include "dr_wav.h"
#include "dr_flac.h"
#include "dr_mp3.h"
#include "FLAC/stream_encoder.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace AudioFileIO {

namespace {
constexpr uint64_t kDecodeChunkFrames = 8192;
constexpr uint64_t kMaxWavDataBytes = 0xFFFFF000ull; // stay safely under 4 GB RIFF limit
constexpr uint64_t kMaxReserveFrames = 48000ull * 60ull * 30ull; // cap initial reserve at 30 min @ 48 kHz

void appendInterleavedToStereo(
    const float* interleaved,
    uint64_t frames,
    int channels,
    AudioBufferStereo& out
) {
    const size_t base = out.left.size();
    const size_t n = static_cast<size_t>(frames);
    out.left.resize(base + n);
    out.right.resize(base + n);
    if (channels == 1) {
        for (size_t i = 0; i < n; ++i) {
            float s = interleaved[i];
            out.left[base + i] = s;
            out.right[base + i] = s;
        }
    } else {
        const size_t ch = static_cast<size_t>(channels);
        for (size_t i = 0; i < n; ++i) {
            out.left[base + i] = interleaved[i * ch];
            out.right[base + i] = interleaved[i * ch + 1];
        }
    }
}
} // namespace

bool loadAudioFile(
    const std::string& path,
    const std::string& extLower,
    AudioBufferStereo& outBuffer,
    AudioTrackInfo& outInfo,
    std::string& outError
) {
    outBuffer.clear();
    outInfo = AudioTrackInfo{};

    if (extLower == "wav" || extLower == "wave") {
        drwav wav;
        if (!drwav_init_file(&wav, path.c_str(), nullptr)) {
            outError = "Не удалось открыть WAV-файл";
            return false;
        }
        const int ch = static_cast<int>(wav.channels);
        if (ch <= 0 || wav.sampleRate == 0) {
            drwav_uninit(&wav);
            outError = "Некорректный WAV-файл";
            return false;
        }
        if (wav.totalPCMFrameCount > 0) {
            size_t hint = static_cast<size_t>(std::min<uint64_t>(wav.totalPCMFrameCount, kMaxReserveFrames));
            outBuffer.left.reserve(hint);
            outBuffer.right.reserve(hint);
        }
        std::vector<float> chunk(static_cast<size_t>(kDecodeChunkFrames) * static_cast<size_t>(ch));
        while (true) {
            uint64_t got = drwav_read_pcm_frames_f32(&wav, kDecodeChunkFrames, chunk.data());
            if (got == 0) break;
            appendInterleavedToStereo(chunk.data(), got, ch, outBuffer);
        }
        outInfo.sampleRate = static_cast<int>(wav.sampleRate);
        outInfo.channels = ch;
        outInfo.bitsPerSample = static_cast<int>(wav.bitsPerSample);
        outInfo.isFloat = (wav.translatedFormatTag == DR_WAVE_FORMAT_IEEE_FLOAT);
        outInfo.isLossy = false;
        outInfo.totalFrames = outBuffer.frames();
        outInfo.codecName = "WAV";
        drwav_uninit(&wav);

        if (outBuffer.empty()) {
            outError = "Пустой WAV-файл";
            return false;
        }
        outBuffer.sampleRate = outInfo.sampleRate;
        return true;
    }

    if (extLower == "flac") {
        drflac* flac = drflac_open_file(path.c_str(), nullptr);
        if (!flac) {
            outError = "Не удалось открыть FLAC-файл";
            return false;
        }
        const int ch = static_cast<int>(flac->channels);
        if (ch <= 0 || flac->sampleRate == 0) {
            drflac_close(flac);
            outError = "Некорректный FLAC-файл";
            return false;
        }
        if (flac->totalPCMFrameCount > 0) {
            size_t hint = static_cast<size_t>(std::min<uint64_t>(flac->totalPCMFrameCount, kMaxReserveFrames));
            outBuffer.left.reserve(hint);
            outBuffer.right.reserve(hint);
        }
        std::vector<float> chunk(static_cast<size_t>(kDecodeChunkFrames) * static_cast<size_t>(ch));
        while (true) {
            uint64_t got = drflac_read_pcm_frames_f32(flac, kDecodeChunkFrames, chunk.data());
            if (got == 0) break;
            appendInterleavedToStereo(chunk.data(), got, ch, outBuffer);
        }
        outInfo.sampleRate = static_cast<int>(flac->sampleRate);
        outInfo.channels = ch;
        outInfo.bitsPerSample = static_cast<int>(flac->bitsPerSample);
        outInfo.isFloat = false;
        outInfo.isLossy = false;
        outInfo.totalFrames = outBuffer.frames();
        outInfo.codecName = "FLAC";
        drflac_close(flac);

        if (outBuffer.empty()) {
            outError = "Пустой FLAC-файл";
            return false;
        }
        outBuffer.sampleRate = outInfo.sampleRate;
        return true;
    }

    if (extLower == "mp3") {
        drmp3 mp3;
        if (!drmp3_init_file(&mp3, path.c_str(), nullptr)) {
            outError = "Не удалось открыть MP3-файл";
            return false;
        }
        const int ch = static_cast<int>(mp3.channels);
        if (ch <= 0 || mp3.sampleRate == 0) {
            drmp3_uninit(&mp3);
            outError = "Некорректный MP3-файл";
            return false;
        }
        std::vector<float> chunk(static_cast<size_t>(kDecodeChunkFrames) * static_cast<size_t>(ch));
        while (true) {
            uint64_t got = drmp3_read_pcm_frames_f32(&mp3, kDecodeChunkFrames, chunk.data());
            if (got == 0) break;
            appendInterleavedToStereo(chunk.data(), got, ch, outBuffer);
        }
        outInfo.sampleRate = static_cast<int>(mp3.sampleRate);
        outInfo.channels = ch;
        outInfo.bitsPerSample = 0;
        outInfo.isFloat = false;
        outInfo.isLossy = true;
        outInfo.totalFrames = outBuffer.frames();
        outInfo.codecName = "MP3";
        drmp3_uninit(&mp3);

        if (outBuffer.empty()) {
            outError = "Пустой MP3-файл";
            return false;
        }
        outBuffer.sampleRate = outInfo.sampleRate;
        return true;
    }

    outError = "Неподдерживаемый формат для нативного декодера";
    return false;
}

bool writeWavFile(
    const std::string& path,
    const AudioBufferStereo& buffer,
    int sampleRate,
    int bitsPerSample,
    bool isFloat,
    DitherMode dither,
    std::string& outError,
    std::atomic<float>* progress,
    const std::atomic<bool>* cancel
) {
    const uint16_t channels = 2;
    const uint16_t formatTag = isFloat ? 3 : 1;
    const uint16_t bytesPerSample = static_cast<uint16_t>(bitsPerSample / 8);
    const uint16_t blockAlign = channels * bytesPerSample;
    const int64_t frames = buffer.frames();
    if (frames < 0 || bytesPerSample == 0 || sampleRate <= 0) {
        outError = "Некорректные параметры WAV";
        return false;
    }
    const uint64_t dataSize64 = static_cast<uint64_t>(frames) * static_cast<uint64_t>(blockAlign);
    if (dataSize64 > kMaxWavDataBytes) {
        outError = "WAV превышает лимит 4 ГБ — выберите FLAC или уменьшите частоту";
        return false;
    }

    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) {
        outError = "Не удалось создать WAV-файл";
        return false;
    }

    const uint32_t byteRate = static_cast<uint32_t>(sampleRate) * blockAlign;
    const uint32_t dataSize = static_cast<uint32_t>(dataSize64);
    const uint32_t riffSize = 36u + dataSize;
    const uint32_t fmtSize = 16u;
    const uint32_t sr = static_cast<uint32_t>(sampleRate);
    const uint16_t bps = static_cast<uint16_t>(bitsPerSample);

    std::fwrite("RIFF", 1, 4, f);
    std::fwrite(&riffSize, 4, 1, f);
    std::fwrite("WAVE", 1, 4, f);
    std::fwrite("fmt ", 1, 4, f);
    std::fwrite(&fmtSize, 4, 1, f);
    std::fwrite(&formatTag, 2, 1, f);
    std::fwrite(&channels, 2, 1, f);
    std::fwrite(&sr, 4, 1, f);
    std::fwrite(&byteRate, 4, 1, f);
    std::fwrite(&blockAlign, 2, 1, f);
    std::fwrite(&bps, 2, 1, f);
    std::fwrite("data", 1, 4, f);
    std::fwrite(&dataSize, 4, 1, f);

    DitherGenerator ditherL(0xA1B2C3D4u);
    DitherGenerator ditherR(0x5E6F7A8Bu);
    constexpr int64_t kChunk = 4096;

    bool cancelled = false;
    const float invFrames = 1.0f / static_cast<float>(std::max<int64_t>(1, frames));

    if (isFloat) {
        std::vector<float> out(static_cast<size_t>(kChunk * 2));
        for (int64_t i = 0; i < frames; i += kChunk) {
            if (cancel && cancel->load()) { cancelled = true; break; }
            int64_t count = std::min(kChunk, frames - i);
            for (int64_t k = 0; k < count; ++k) {
                out[static_cast<size_t>(k * 2)] = buffer.left[static_cast<size_t>(i + k)];
                out[static_cast<size_t>(k * 2 + 1)] = buffer.right[static_cast<size_t>(i + k)];
            }
            std::fwrite(out.data(), sizeof(float), static_cast<size_t>(count * 2), f);
            if (progress) progress->store(0.80f + 0.19f * (static_cast<float>(i + count) * invFrames));
        }
    } else if (bitsPerSample == 24) {
        std::vector<uint8_t> out(static_cast<size_t>(kChunk * 6));
        for (int64_t i = 0; i < frames; i += kChunk) {
            if (cancel && cancel->load()) { cancelled = true; break; }
            int64_t count = std::min(kChunk, frames - i);
            for (int64_t k = 0; k < count; ++k) {
                int32_t l = ditherL.quantize(buffer.left[static_cast<size_t>(i + k)], 24, dither);
                int32_t r = ditherR.quantize(buffer.right[static_cast<size_t>(i + k)], 24, dither);
                size_t o = static_cast<size_t>(k * 6);
                out[o + 0] = static_cast<uint8_t>(l & 0xFF);
                out[o + 1] = static_cast<uint8_t>((l >> 8) & 0xFF);
                out[o + 2] = static_cast<uint8_t>((l >> 16) & 0xFF);
                out[o + 3] = static_cast<uint8_t>(r & 0xFF);
                out[o + 4] = static_cast<uint8_t>((r >> 8) & 0xFF);
                out[o + 5] = static_cast<uint8_t>((r >> 16) & 0xFF);
            }
            std::fwrite(out.data(), 1, static_cast<size_t>(count * 6), f);
            if (progress) progress->store(0.80f + 0.19f * (static_cast<float>(i + count) * invFrames));
        }
    } else {
        std::vector<int16_t> out(static_cast<size_t>(kChunk * 2));
        for (int64_t i = 0; i < frames; i += kChunk) {
            if (cancel && cancel->load()) { cancelled = true; break; }
            int64_t count = std::min(kChunk, frames - i);
            for (int64_t k = 0; k < count; ++k) {
                out[static_cast<size_t>(k * 2)] = static_cast<int16_t>(
                    ditherL.quantize(buffer.left[static_cast<size_t>(i + k)], 16, dither));
                out[static_cast<size_t>(k * 2 + 1)] = static_cast<int16_t>(
                    ditherR.quantize(buffer.right[static_cast<size_t>(i + k)], 16, dither));
            }
            std::fwrite(out.data(), sizeof(int16_t), static_cast<size_t>(count * 2), f);
            if (progress) progress->store(0.80f + 0.19f * (static_cast<float>(i + count) * invFrames));
        }
    }

    const bool writeOk = (!cancelled && std::ferror(f) == 0);
    std::fclose(f);
    if (!writeOk) {
        std::remove(path.c_str());
        outError = cancelled ? "Отменено" : "Ошибка записи WAV (возможно, недостаточно места)";
        return false;
    }
    return true;
}

bool writeFlacFile(
    const std::string& path,
    const AudioBufferStereo& buffer,
    int sampleRate,
    int bitsPerSample,
    int compressionLevel,
    DitherMode dither,
    std::atomic<float>& progress,
    std::string& outError,
    const std::atomic<bool>* cancel
) {
    FLAC__StreamEncoder* enc = FLAC__stream_encoder_new();
    if (!enc) {
        outError = "Не удалось создать FLAC-кодировщик";
        return false;
    }

    const int64_t frames = buffer.frames();
    FLAC__stream_encoder_set_verify(enc, false);
    FLAC__stream_encoder_set_compression_level(enc, static_cast<unsigned>(std::clamp(compressionLevel, 0, 8)));
    FLAC__stream_encoder_set_channels(enc, 2);
    FLAC__stream_encoder_set_bits_per_sample(enc, static_cast<unsigned>(bitsPerSample));
    FLAC__stream_encoder_set_sample_rate(enc, static_cast<unsigned>(sampleRate));
    FLAC__stream_encoder_set_total_samples_estimate(enc, static_cast<FLAC__uint64>(frames));

    if (FLAC__stream_encoder_init_file(enc, path.c_str(), nullptr, nullptr) != FLAC__STREAM_ENCODER_INIT_STATUS_OK) {
        outError = "Ошибка инициализации FLAC-файла";
        FLAC__stream_encoder_delete(enc);
        return false;
    }

    DitherGenerator ditherL(0x13579BDFu);
    DitherGenerator ditherR(0x2468ACE0u);
    constexpr int64_t kChunk = 4096;
    std::vector<FLAC__int32> pcm(static_cast<size_t>(kChunk * 2));
    bool ok = true;
    bool cancelled = false;

    for (int64_t i = 0; i < frames; i += kChunk) {
        if (cancel && cancel->load()) {
            cancelled = true;
            ok = false;
            outError = "Отменено";
            break;
        }
        int64_t count = std::min(kChunk, frames - i);
        for (int64_t k = 0; k < count; ++k) {
            pcm[static_cast<size_t>(k * 2)] = ditherL.quantize(
                buffer.left[static_cast<size_t>(i + k)], bitsPerSample, dither);
            pcm[static_cast<size_t>(k * 2 + 1)] = ditherR.quantize(
                buffer.right[static_cast<size_t>(i + k)], bitsPerSample, dither);
        }
        if (!FLAC__stream_encoder_process_interleaved(enc, pcm.data(), static_cast<unsigned>(count))) {
            ok = false;
            outError = "Ошибка записи блока FLAC";
            break;
        }
        progress.store(0.80f + 0.19f * (static_cast<float>(i + count) / std::max<int64_t>(1, frames)));
    }

    FLAC__stream_encoder_finish(enc);
    FLAC__stream_encoder_delete(enc);
    if (!ok || cancelled) {
        std::remove(path.c_str());
    }
    return ok;
}

} // namespace AudioFileIO
