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
