#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

static constexpr int kCurveNodeCount = 6;
static constexpr int kTopoPointCount = 50;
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

enum class FutureMode : int {
    OFF = 0,
    SHADOW = 1,
    BREATH = 2,
    BOTH = 3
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
using TopoCurveArray = std::array<float, kTopoPointCount>;

inline TopoCurveArray makeDefaultTopoCurve() {
    TopoCurveArray a{};
    a.fill(0.0f);
    return a;
}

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

    float curveDepth = 1.0f;   // 0..1.0 scale factor for parametric/topo curve shifts
    bool curveTopoMode = false; // false = 6 nodes, true = 50-band topological canvas
    float curveTopoPhase = 0.0f; // 0..1.0 cyclic rotation around log-frequency axis
    bool curveTopoMobius = false; // flip sign when crossing wrap boundary

    // Multi-window 3-band HPSS percussive / beat balance (-1.0..+1.0; 0 = bypassed)
    float hpssAmount = 0.0f;      // master amount
    float hpssLow = 0.0f;         // low band (<250 Hz, kick/tom) offset
    float hpssMid = 0.0f;         // mid band (250..2800 Hz, snare/body) offset
    float hpssHigh = 0.0f;        // high band (>2800 Hz, hats/clicks) offset
    bool hpssPreEngine = true;    // true = run before pitch/tempo stretcher (R3/Signalsmith)

    // Future reading (lookahead shadow / pre-breath)
    int futureMode = 0;           // FutureMode: 0=Off, 1=Shadow, 2=Breath, 3=Both
    float futureAmount = 0.0f;    // 0..1.0
    float futureHorizonMs = 350.0f; // 50..1500 ms
    float futureBrightnessHz = 2400.0f; // 300..12000 Hz shadow lowpass cutoff

    // AI stem mix (MDX-Net primary stem + residual = src - stem; 1.0/1.0 = bit-exact bypass)
    float stemPrimaryGain = 1.0f;  // 0..1.0
    float stemResidualGain = 1.0f; // 0..1.0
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
