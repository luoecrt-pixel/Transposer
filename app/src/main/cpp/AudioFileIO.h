#pragma once

#include "DspTypes.h"
#include <atomic>
#include <string>

namespace AudioFileIO {
    bool loadAudioFile(
        const std::string& path,
        const std::string& extLower,
        AudioBufferStereo& outBuffer,
        AudioTrackInfo& outInfo,
        std::string& outError
    );

    bool writeWavFile(
        const std::string& path,
        const AudioBufferStereo& buffer,
        int sampleRate,
        int bitsPerSample, // 16, 24, 32
        bool isFloat,
        DitherMode dither,
        std::string& outError,
        std::atomic<float>* progress = nullptr,
        const std::atomic<bool>* cancel = nullptr
    );

    bool writeFlacFile(
        const std::string& path,
        const AudioBufferStereo& buffer,
        int sampleRate,
        int bitsPerSample, // 16 or 24
        int compressionLevel,
        DitherMode dither,
        std::atomic<float>& progress,
        std::string& outError,
        const std::atomic<bool>* cancel = nullptr
    );
} // namespace AudioFileIO
