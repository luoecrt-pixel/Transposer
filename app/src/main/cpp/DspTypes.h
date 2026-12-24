#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

static constexpr int kCurveNodeCount = 6;
static constexpr int kSpectrumBands = 64;

enum class EngineType : int {
    RUBBERBAND_R3 = 0,
    SIGNALSMITH = 2,
    TAPE_SINC = 3
};

enum class PitchModMode : int {
    OFF = 0,
    RANDOM = 1,
    MULTIBAND = 2,
    CURVE = 3
};

enum class TransientMode : int {
    OFF = 0,
    WIDEBAND = 1,
    MULTIBAND = 2,
    HPSS = 3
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

struct PitchCurveNode {
    bool enabled = true;
    int type = 1;          // 0 = Low shelf, 1 = Bell, 2 = High shelf
    float freqHz = 500.0f; // 20 .. 20000
    float gainSt = 0.0f;   // -12 .. +12 semitones
    float q = 0.71f;       // 0.15 .. 8.0
};

using PitchCurveArray = std::array<PitchCurveNode, kCurveNodeCount>;

inline PitchCurveArray makeDefaultPitchCurve() {
    return PitchCurveArray{{
        { true, 0,    63.0f, 0.0f, 0.71f },
        { true, 1,   160.0f, 0.0f, 0.71f },
        { true, 1,   500.0f, 0.0f, 0.71f },
        { true, 1,  1500.0f, 0.0f, 0.71f },
        { true, 1,  4000.0f, 0.0f, 0.71f },
        { true, 2, 10000.0f, 0.0f, 0.71f }
    }};
}

struct DspParams {
    int engine = 0;            // EngineType (0=R3, 2=Signalsmith, 3=Tape)
    float pitchSemitones = 0.0f;
    float tempoRatio = 1.0f;   // 1.0 = 100%, 1.2 = 120% (faster)
    bool preserveFormants = false;
    float formantSemitones = 0.0f;

    // Rubber Band R3 options
    int window = 0;            // 0=Standard, 1=Short, 2=Long
    int channelsMode = 0;      // 0=Together, 1=Apart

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

    // Frequency shift & Pitch modulation (Random drift / 3-band / Parametric curve)
    float freqShiftHz = 0.0f;  // -60..+60 Hz (additive Hilbert frequency shift)
    int pitchModMode = 0;      // PitchModMode: 0=Off, 1=Random, 2=Multiband, 3=Curve
    float driftDepth = 0.6f;   // 0..2.0 semitones
    float driftSpeed = 0.45f;  // 0..1.0 (maps to 10.0s .. 1.2s period)
    float bandLowSt = 0.0f;    // -12..+12 semitones (< 300 Hz)
    float bandMidSt = 0.0f;    // -12..+12 semitones (300 Hz .. 3 kHz)
    float bandHighSt = 0.0f;   // -12..+12 semitones (> 3 kHz)

    float curveMix = 1.0f;     // 0..1.0 dry/wet mix for parametric curve

    // Transient / beat shaping (0=Off, 1=Wideband, 2=3-band, 3=HPSS)
    int transientMode = 0;
    float transientAmount = 0.0f; // -1.0..+1.0 (-100%..+100%)

    // Phase dispersion (cascaded all-pass "solid-body" medium)
    float disperseAmount = 0.0f;  // 0..1.0
    float disperseFreqHz = 400.0f; // 80..4000 Hz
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
