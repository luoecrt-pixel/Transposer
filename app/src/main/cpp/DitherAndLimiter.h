#pragma once

#include "DspTypes.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

inline float dbToLinear(float db) {
    return std::pow(10.0f, db / 20.0f);
}

class DitherGenerator {
public:
    explicit DitherGenerator(uint32_t seed = 0x12345678u) : state_(seed) {}

    void reset() {
        prevError_ = 0.0;
    }

    // Returns quantized signed integer for targetBits (16 or 24)
    inline int32_t quantize(float sample, int targetBits, DitherMode mode) {
        const double maxVal = (targetBits == 24) ? 8388607.0 : 32767.0;
        const double minVal = (targetBits == 24) ? -8388608.0 : -32768.0;
        double scaled = static_cast<double>(sample) * maxVal;
        if (mode == DitherMode::TPDF) {
            double r1 = nextUniform();
            double r2 = nextUniform();
            scaled += (r1 - r2);
            double q = std::floor(scaled + 0.5);
            return static_cast<int32_t>(std::clamp(q, minVal, maxVal));
        } else if (mode == DitherMode::TPDF_SHAPED) {
            // First-order high-pass error feedback + TPDF
            double shaped = scaled - 0.5 * prevError_;
            double r1 = nextUniform();
            double r2 = nextUniform();
            double q = std::floor(shaped + (r1 - r2) + 0.5);
            q = std::clamp(q, minVal, maxVal);
            prevError_ = q - scaled;
            return static_cast<int32_t>(q);
        } else {
            double q = std::floor(scaled + 0.5);
            return static_cast<int32_t>(std::clamp(q, minVal, maxVal));
        }
    }

private:
    uint32_t state_;
    double prevError_ = 0.0;

    inline double nextUniform() {
        uint32_t x = state_;
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        state_ = x;
        return static_cast<double>(x) * (1.0 / 4294967296.0);
    }
};

class PeakLimiter {
public:
    void prepare(int sampleRate) {
        sampleRate_ = std::max(8000, sampleRate);
        attackCoeff_ = std::exp(-1.0f / (0.0005f * sampleRate_)); // 0.5 ms
        releaseCoeff_ = std::exp(-1.0f / (0.080f * sampleRate_)); // 80 ms
        gain_ = 1.0f;
    }

    void reset() {
        gain_ = 1.0f;
    }

    inline void processStereo(float& l, float& r, float ceilingLin) {
        float peak = std::max(std::abs(l), std::abs(r));
        float targetGain = (peak > ceilingLin && peak > 1e-9f) ? (ceilingLin / peak) : 1.0f;
        if (targetGain < gain_) {
            gain_ = targetGain + attackCoeff_ * (gain_ - targetGain);
        } else {
            gain_ = targetGain + releaseCoeff_ * (gain_ - targetGain);
        }
        l = std::clamp(l * gain_, -ceilingLin, ceilingLin);
        r = std::clamp(r * gain_, -ceilingLin, ceilingLin);
    }

private:
    int sampleRate_ = 48000;
    float attackCoeff_ = 0.9f;
    float releaseCoeff_ = 0.999f;
    float gain_ = 1.0f;
};

// Lightweight Schroeder-Moorer stereo reverb (for Slowed + Reverb)
class SimpleReverb {
public:
    void prepare(int sampleRate) {
        float scale = static_cast<float>(sampleRate) / 44100.0f;
        static constexpr int combTuningL[4] = {1116, 1188, 1277, 1356};
        static constexpr int combTuningR[4] = {1139, 1211, 1300, 1379};
        static constexpr int allpassTuningL[2] = {556, 441};
        static constexpr int allpassTuningR[2] = {579, 464};
        for (int i = 0; i < 4; ++i) {
            combL_[i].resize(std::max(16, static_cast<int>(combTuningL[i] * scale)), 0.0f);
            combR_[i].resize(std::max(16, static_cast<int>(combTuningR[i] * scale)), 0.0f);
            combIdxL_[i] = 0;
            combIdxR_[i] = 0;
            combStoreL_[i] = 0.0f;
            combStoreR_[i] = 0.0f;
        }
        for (int i = 0; i < 2; ++i) {
            apL_[i].resize(std::max(16, static_cast<int>(allpassTuningL[i] * scale)), 0.0f);
            apR_[i].resize(std::max(16, static_cast<int>(allpassTuningR[i] * scale)), 0.0f);
            apIdxL_[i] = 0;
            apIdxR_[i] = 0;
        }
    }

    void reset() {
        for (int i = 0; i < 4; ++i) {
            std::fill(combL_[i].begin(), combL_[i].end(), 0.0f);
            std::fill(combR_[i].begin(), combR_[i].end(), 0.0f);
            combStoreL_[i] = 0.0f;
            combStoreR_[i] = 0.0f;
        }
        for (int i = 0; i < 2; ++i) {
            std::fill(apL_[i].begin(), apL_[i].end(), 0.0f);
            std::fill(apR_[i].begin(), apR_[i].end(), 0.0f);
        }
    }

    inline void processStereo(float& l, float& r, float mix, float room, float damp) {
        if (mix <= 0.0005f) return;
        float feedback = 0.28f + std::clamp(room, 0.0f, 1.0f) * 0.68f;
        float damp1 = std::clamp(damp, 0.0f, 1.0f) * 0.55f;
        float damp2 = 1.0f - damp1;
        float input = (l + r) * 0.03f;
        float outL = 0.0f;
        float outR = 0.0f;
        for (int i = 0; i < 4; ++i) {
            outL += processComb(combL_[i], combIdxL_[i], combStoreL_[i], input, feedback, damp1, damp2);
            outR += processComb(combR_[i], combIdxR_[i], combStoreR_[i], input, feedback, damp1, damp2);
        }
        for (int i = 0; i < 2; ++i) {
            outL = processAllpass(apL_[i], apIdxL_[i], outL);
            outR = processAllpass(apR_[i], apIdxR_[i], outR);
        }
        float dry = 1.0f - mix * 0.5f;
        l = l * dry + outL * mix * 2.5f;
        r = r * dry + outR * mix * 2.5f;
    }

private:
    std::vector<float> combL_[4], combR_[4], apL_[2], apR_[2];
    size_t combIdxL_[4]{}, combIdxR_[4]{}, apIdxL_[2]{}, apIdxR_[2]{};
    float combStoreL_[4]{}, combStoreR_[4]{};

    static inline float processComb(
        std::vector<float>& buf,
        size_t& idx,
        float& store,
        float input,
        float fb,
        float d1,
        float d2
    ) {
        float out = buf[idx];
        store = out * d2 + store * d1;
        buf[idx] = input + store * fb;
        if (++idx >= buf.size()) idx = 0;
        return out;
    }

    static inline float processAllpass(std::vector<float>& buf, size_t& idx, float input) {
        float bufOut = buf[idx];
        float out = -input + bufOut;
        buf[idx] = input + bufOut * 0.5f;
        if (++idx >= buf.size()) idx = 0;
        return out;
    }
};
