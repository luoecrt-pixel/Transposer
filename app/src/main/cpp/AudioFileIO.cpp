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
#include <cstdio>
#include <cstring>
#include <vector>

namespace AudioFileIO {

static void deinterleaveToStereo(
    const float* interleaved,
    int64_t frames,
    int channels,
    AudioBufferStereo& out
) {
    out.left.resize(static_cast<size_t>(frames));
    out.right.resize(static_cast<size_t>(frames));
    if (channels == 1) {
        for (int64_t i = 0; i < frames; ++i) {
            float s = interleaved[i];
            out.left[static_cast<size_t>(i)] = s;
            out.right[static_cast<size_t>(i)] = s;
        }
    } else {
        for (int64_t i = 0; i < frames; ++i) {
            out.left[static_cast<size_t>(i)] = interleaved[i * channels];
            out.right[static_cast<size_t>(i)] = interleaved[i * channels + 1];
        }
    }
}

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
        int64_t total = static_cast<int64_t>(wav.totalPCMFrameCount);
        int ch = static_cast<int>(wav.channels);
        if (total <= 0 || ch <= 0) {
            drwav_uninit(&wav);
            outError = "Пустой WAV-файл";
            return false;
        }
        std::vector<float> raw(static_cast<size_t>(total * ch));
        uint64_t read = drwav_read_pcm_frames_f32(&wav, wav.totalPCMFrameCount, raw.data());
        outInfo.sampleRate = static_cast<int>(wav.sampleRate);
        outInfo.channels = ch;
        outInfo.bitsPerSample = static_cast<int>(wav.bitsPerSample);
        outInfo.isFloat = (wav.translatedFormatTag == DR_WAVE_FORMAT_IEEE_FLOAT);
        outInfo.isLossy = false;
        outInfo.totalFrames = static_cast<int64_t>(read);
        outInfo.codecName = "WAV";
        drwav_uninit(&wav);
        outBuffer.sampleRate = outInfo.sampleRate;
        deinterleaveToStereo(raw.data(), static_cast<int64_t>(read), ch, outBuffer);
        return true;
    }

    if (extLower == "flac") {
        drflac* flac = drflac_open_file(path.c_str(), nullptr);
        if (!flac) {
            outError = "Не удалось открыть FLAC-файл";
            return false;
        }
        int64_t total = static_cast<int64_t>(flac->totalPCMFrameCount);
        int ch = static_cast<int>(flac->channels);
        if (total <= 0 || ch <= 0) {
            drflac_close(flac);
            outError = "Пустой FLAC-файл";
            return false;
        }
        std::vector<float> raw(static_cast<size_t>(total * ch));
        uint64_t read = drflac_read_pcm_frames_f32(flac, flac->totalPCMFrameCount, raw.data());
        outInfo.sampleRate = static_cast<int>(flac->sampleRate);
        outInfo.channels = ch;
        outInfo.bitsPerSample = static_cast<int>(flac->bitsPerSample);
        outInfo.isFloat = false;
        outInfo.isLossy = false;
        outInfo.totalFrames = static_cast<int64_t>(read);
        outInfo.codecName = "FLAC";
        drflac_close(flac);
        outBuffer.sampleRate = outInfo.sampleRate;
        deinterleaveToStereo(raw.data(), static_cast<int64_t>(read), ch, outBuffer);
        return true;
    }

    if (extLower == "mp3") {
        drmp3 mp3;
        if (!drmp3_init_file(&mp3, path.c_str(), nullptr)) {
            outError = "Не удалось открыть MP3-файл";
            return false;
        }
        uint64_t total = drmp3_get_pcm_frame_count(&mp3);
        int ch = static_cast<int>(mp3.channels);
        if (total == 0 || ch <= 0) {
            drmp3_uninit(&mp3);
            outError = "Пустой MP3-файл";
            return false;
        }
        std::vector<float> raw(static_cast<size_t>(total * ch));
        uint64_t read = drmp3_read_pcm_frames_f32(&mp3, total, raw.data());
        outInfo.sampleRate = static_cast<int>(mp3.sampleRate);
        outInfo.channels = ch;
        outInfo.bitsPerSample = 0;
        outInfo.isFloat = false;
        outInfo.isLossy = true;
        outInfo.totalFrames = static_cast<int64_t>(read);
        outInfo.codecName = "MP3";
        drmp3_uninit(&mp3);
        outBuffer.sampleRate = outInfo.sampleRate;
        deinterleaveToStereo(raw.data(), static_cast<int64_t>(read), ch, outBuffer);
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
    std::string& outError
) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) {
        outError = "Не удалось создать WAV-файл";
        return false;
    }

    const uint16_t channels = 2;
    const uint16_t formatTag = isFloat ? 3 : 1;
    const uint16_t bytesPerSample = static_cast<uint16_t>(bitsPerSample / 8);
    const uint16_t blockAlign = channels * bytesPerSample;
    const uint32_t byteRate = static_cast<uint32_t>(sampleRate) * blockAlign;
    const int64_t frames = buffer.frames();
    const uint32_t dataSize = static_cast<uint32_t>(frames * blockAlign);
    const uint32_t riffSize = 36 + dataSize;
    const uint32_t fmtSize = 16;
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

    if (isFloat) {
        std::vector<float> out(static_cast<size_t>(kChunk * 2));
        for (int64_t i = 0; i < frames; i += kChunk) {
            int64_t count = std::min(kChunk, frames - i);
            for (int64_t k = 0; k < count; ++k) {
                out[static_cast<size_t>(k * 2)] = buffer.left[static_cast<size_t>(i + k)];
                out[static_cast<size_t>(k * 2 + 1)] = buffer.right[static_cast<size_t>(i + k)];
            }
            std::fwrite(out.data(), sizeof(float), static_cast<size_t>(count * 2), f);
        }
    } else if (bitsPerSample == 24) {
        std::vector<uint8_t> out(static_cast<size_t>(kChunk * 6));
        for (int64_t i = 0; i < frames; i += kChunk) {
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
        }
    } else {
        std::vector<int16_t> out(static_cast<size_t>(kChunk * 2));
        for (int64_t i = 0; i < frames; i += kChunk) {
            int64_t count = std::min(kChunk, frames - i);
            for (int64_t k = 0; k < count; ++k) {
                out[static_cast<size_t>(k * 2)] = static_cast<int16_t>(
                    ditherL.quantize(buffer.left[static_cast<size_t>(i + k)], 16, dither));
                out[static_cast<size_t>(k * 2 + 1)] = static_cast<int16_t>(
                    ditherR.quantize(buffer.right[static_cast<size_t>(i + k)], 16, dither));
            }
            std::fwrite(out.data(), sizeof(int16_t), static_cast<size_t>(count * 2), f);
        }
    }

    std::fclose(f);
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
    std::string& outError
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

    for (int64_t i = 0; i < frames; i += kChunk) {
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
    return ok;
}

} // namespace AudioFileIO
