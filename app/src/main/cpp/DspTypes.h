#pragma once

#include <cstdint>
#include <string>
#include <vector>

enum class EngineType : int {
    RUBBERBAND_R3 = 0,
    RUBBERBAND_R2 = 1,
    SIGNALSMITH = 2,
    TAPE_SINC = 3
};

enum class DitherMode : int {
    NONE = 0,
    TPDF = 1,
    TPDF_SHAPED = 2
};

enum class ExportContainer : int {
    WAV_16 = 0,
    WAV_24 = 1,
    WAV_32F = 2,
    FLAC_16 = 3,
    FLAC_24 = 4
};

struct DspParams {
    int engine = 0;            // EngineType
    float pitchSemitones = 0.0f;
    float tempoRatio = 1.0f;   // 1.0 = 100%, 1.2 = 120% (faster)
    bool preserveFormants = false;
    float formantSemitones = 0.0f;

    // Rubber Band options
    int transients = 0;        // 0=Crisp, 1=Mixed, 2=Smooth
    int phase = 0;             // 0=Laminar, 1=Independent
    int window = 0;            // 0=Standard, 1=Short, 2=Long
    int channelsMode = 0;      // 0=Together, 1=Apart
    int detector = 0;          // 0=Compound, 1=Percussive, 2=Soft

    // Signalsmith overlap preset: 0=Default(4x), 1=High(8x), 2=Cheaper
    int signalsmithMode = 0;

    // FX & output
    float reverbMix = 0.0f;    // 0..1
    float reverbRoom = 0.65f;  // 0..1
    float reverbDamp = 0.45f;  // 0..1
    float gainDb = 0.0f;       // -12..+6
    bool limiterEnabled = true;
    float limiterCeilingDb = -0.3f;
    bool bypass = false;

    // Creative macro parameters
    float smear = 0.0f;        // 0..1 (transient diffusion + soft highs + stereo tail)
    float freqShiftHz = 0.0f;  // -60..+60 Hz (additive Hilbert frequency shift)
    float drift = 0.0f;        // 0..1 (organic non-periodic pitch/freq/stereo drift)
};

struct AudioTrackInfo {
    int sampleRate = 0;
    int channels = 0;
    int bitsPerSample = 0;     // 16, 24, 32, or 0 for lossy
    bool isFloat = false;
    bool isLossy = false;
    int64_t totalFrames = 0;
    std::string codecName;
};

struct AudioBufferStereo {
    std::vector<float> left;
    std::vector<float> right;
    int sampleRate = 44100;

    int64_t frames() const { return static_cast<int64_t>(left.size()); }
    bool empty() const { return left.empty(); }
    void clear() {
        left.clear();
        right.clear();
        left.shrink_to_fit();
        right.shrink_to_fit();
    }
};

struct ExportConfig {
    ExportContainer container = ExportContainer::FLAC_24;
    int targetSampleRate = 0;  // 0 = keep original
    DitherMode dither = DitherMode::TPDF;
    bool normalize = false;
    float ceilingDb = -0.3f;
    int flacCompression = 5;   // 0..8
};
