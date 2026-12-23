#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

// 2nd-order Butterworth high-pass filter (~18 Hz) to remove inaudible DC/subsonic rumble
class DcBlocker20Hz {
public:
    void prepare(int sampleRate, double cutoffHz = 18.0) {
        constexpr double kPi = 3.14159265358979323846;
        double sr = static_cast<double>(std::max(8000, sampleRate));
        double fc = std::clamp(cutoffHz, 5.0, sr * 0.2);
        double w0 = 2.0 * kPi * fc / sr;
        double c = std::cos(w0);
        double s = std::sin(w0);
        double alpha = s * 0.7071067811865475; // Q = 1/sqrt(2)
        double invA0 = 1.0 / (1.0 + alpha);

        b0_ = ((1.0 + c) * 0.5) * invA0;
        b1_ = -(1.0 + c) * invA0;
        b2_ = ((1.0 + c) * 0.5) * invA0;
        a1_ = (-2.0 * c) * invA0;
        a2_ = (1.0 - alpha) * invA0;
        reset();
    }

    void reset() {
        z1L_ = z2L_ = z1R_ = z2R_ = 0.0;
    }

    inline void processStereo(float& l, float& r) {
        l = static_cast<float>(processOne(static_cast<double>(l), z1L_, z2L_));
        r = static_cast<float>(processOne(static_cast<double>(r), z1R_, z2R_));
    }

private:
    double b0_ = 1.0, b1_ = 0.0, b2_ = 0.0, a1_ = 0.0, a2_ = 0.0;
    double z1L_ = 0.0, z2L_ = 0.0, z1R_ = 0.0, z2R_ = 0.0;

    inline double processOne(double x, double& z1, double& z2) const {
        double y = b0_ * x + z1;
        z1 = b1_ * x - a1_ * y + z2;
        z2 = b2_ * x - a2_ * y;
        return y;
    }
};

// Single-sideband Frequency Shifter using Olli Niemitalo's 12th-order Hilbert allpass pair
// Shifts all frequencies by a fixed Hz offset (additive, unlike multiplicative pitch shift).
class FrequencyShifter {
public:
    void prepare(int sampleRate) {
        sampleRate_ = static_cast<double>(std::max(8000, sampleRate));
        reset();
    }

    void reset() {
        std::memset(l_, 0, sizeof(l_));
        std::memset(r_, 0, sizeof(r_));
        prevAL_ = prevAR_ = 0.0;
        phase_ = 0.0;
    }

    inline void processStereo(float& l, float& r, float shiftHz) {
        float absHz = std::abs(shiftHz);
        if (absHz < 1e-4f) {
            return;
        }

        // Smooth dry/wet crossfade near 0 Hz to avoid allpass phase click
        float wet = (absHz < 0.08f) ? (absHz / 0.08f) : 1.0f;

        double reL = 0.0, imL = 0.0;
        double reR = 0.0, imR = 0.0;
        hilbert(static_cast<double>(l), l_, prevAL_, reL, imL);
        hilbert(static_cast<double>(r), r_, prevAR_, reR, imR);

        double cs = std::cos(phase_);
        double sn = std::sin(phase_);

        float shiftedL = static_cast<float>(reL * cs - imL * sn);
        float shiftedR = static_cast<float>(reR * cs - imR * sn);

        l = l * (1.0f - wet) + shiftedL * wet;
        r = r * (1.0f - wet) + shiftedR * wet;

        constexpr double kTwoPi = 6.28318530717958647692;
        phase_ += kTwoPi * static_cast<double>(shiftHz) / sampleRate_;
        if (phase_ >= kTwoPi) phase_ -= kTwoPi;
        else if (phase_ < 0.0) phase_ += kTwoPi;
    }

private:
    struct Allpass2 {
        double x1, x2, y1, y2;
    };

    // Squared Niemitalo coefficients (phase diff ~90 deg across 20 Hz .. 20 kHz)
    static constexpr double kCoefA[4] = {
        0.4794008655888400,
        0.8762184935393101,
        0.9765975895081993,
        0.9974992559355491
    };
    static constexpr double kCoefB[4] = {
        0.1617584983677010,
        0.7330289323414905,
        0.9453497003291130,
        0.9905991566845292
    };

    static inline void hilbert(double in, Allpass2 st[8], double& prevA, double& re, double& im) {
        double va = in;
        for (int k = 0; k < 4; ++k) {
            double c = kCoefA[k];
            double y = c * (st[k].y2 - va) + st[k].x2;
            st[k].x2 = st[k].x1;
            st[k].x1 = va;
            st[k].y2 = st[k].y1;
            st[k].y1 = y;
            va = y;
        }
        im = prevA;
        prevA = va;

        double vb = in;
        for (int k = 0; k < 4; ++k) {
            double c = kCoefB[k];
            Allpass2& s = st[4 + k];
            double y = c * (s.y2 - vb) + s.x2;
            s.x2 = s.x1;
            s.x1 = vb;
            s.y2 = s.y1;
            s.y1 = y;
            vb = y;
        }
        re = vb;
    }

    double sampleRate_ = 48000.0;
    Allpass2 l_[8]{};
    Allpass2 r_[8]{};
    double prevAL_ = 0.0;
    double prevAR_ = 0.0;
    double phase_ = 0.0;
};

// True-stereo 4x4 Hadamard FDN Reverb with input transient diffuser and gentle high softening
class FdnSmearReverb {
public:
    void prepare(int sampleRate) {
        sampleRate_ = std::max(8000, sampleRate);
        float scale = static_cast<float>(sampleRate_) / 44100.0f;

        static constexpr int kDiffL[2] = {149, 271};
        static constexpr int kDiffR[2] = {173, 307};
        for (int i = 0; i < 2; ++i) {
            diffL_[i].assign(static_cast<size_t>(std::max(16, static_cast<int>(kDiffL[i] * scale))), 0.0f);
            diffR_[i].assign(static_cast<size_t>(std::max(16, static_cast<int>(kDiffR[i] * scale))), 0.0f);
            diffIdxL_[i] = diffIdxR_[i] = 0;
        }

        static constexpr int kDelayBase[4] = {1601, 2113, 2777, 3541};
        for (int i = 0; i < 4; ++i) {
            lines_[i].assign(static_cast<size_t>(std::max(64, static_cast<int>(kDelayBase[i] * scale))), 0.0f);
            idx_[i] = 0;
            dampState_[i] = 0.0f;
        }
        dryLpL_ = dryLpR_ = 0.0f;
    }

    void reset() {
        for (int i = 0; i < 2; ++i) {
            std::fill(diffL_[i].begin(), diffL_[i].end(), 0.0f);
            std::fill(diffR_[i].begin(), diffR_[i].end(), 0.0f);
            diffIdxL_[i] = diffIdxR_[i] = 0;
        }
        for (int i = 0; i < 4; ++i) {
            std::fill(lines_[i].begin(), lines_[i].end(), 0.0f);
            idx_[i] = 0;
            dampState_[i] = 0.0f;
        }
        dryLpL_ = dryLpR_ = 0.0f;
    }

    inline void processStereo(
        float& l, float& r,
        float mix, float room, float damp, float smear
    ) {
        if (mix <= 0.0005f && smear <= 0.0005f) return;

        float dryL = l;
        float dryR = r;

        // Soften sharp transients & harsh highs when smear is active
        float sm = std::clamp(smear, 0.0f, 1.0f);
        if (sm > 0.001f) {
            float dL = processAllpass(diffL_[0], diffIdxL_[0], dryL, 0.52f);
            dL = processAllpass(diffL_[1], diffIdxL_[1], dL, 0.48f);
            float dR = processAllpass(diffR_[0], diffIdxR_[0], dryR, 0.52f);
            dR = processAllpass(diffR_[1], diffIdxR_[1], dR, 0.48f);
            float dMix = sm * 0.85f;
            dryL = dryL * (1.0f - dMix) + dL * dMix;
            dryR = dryR * (1.0f - dMix) + dR * dMix;

            // Gentle 1-pole low-pass on smeared dry path (18 kHz -> ~3.2 kHz)
            float cutoff = 18000.0f * std::pow(3200.0f / 18000.0f, sm);
            float g = 1.0f - std::exp(-6.2831853f * cutoff / static_cast<float>(sampleRate_));
            dryLpL_ += g * (dryL - dryLpL_);
            dryLpR_ += g * (dryR - dryLpR_);
            dryL = dryL * (1.0f - sm * 0.65f) + dryLpL_ * (sm * 0.65f);
            dryR = dryR * (1.0f - sm * 0.65f) + dryLpR_ * (sm * 0.65f);
        }

        // Read FDN delay lines
        float d[4];
        for (int i = 0; i < 4; ++i) {
            d[i] = lines_[i][idx_[i]];
        }

        // 4x4 Hadamard unitary feedback matrix
        float h[4];
        h[0] = (d[0] + d[1] + d[2] + d[3]) * 0.5f;
        h[1] = (d[0] - d[1] + d[2] - d[3]) * 0.5f;
        h[2] = (d[0] + d[1] - d[2] - d[3]) * 0.5f;
        h[3] = (d[0] - d[1] - d[2] + d[3]) * 0.5f;

        float fb = 0.24f + std::clamp(room, 0.0f, 1.0f) * 0.70f; // max 0.94
        float d1 = std::clamp(damp, 0.0f, 1.0f) * 0.68f;
        float d2 = 1.0f - d1;

        float inL = dryL * 0.38f;
        float inR = dryR * 0.38f;
        float inject[4] = { inL, inR, inL * 0.85f, inR * 0.85f };

        for (int i = 0; i < 4; ++i) {
            dampState_[i] = h[i] * d2 + dampState_[i] * d1;
            lines_[i][idx_[i]] = inject[i] + dampState_[i] * fb;
            if (++idx_[i] >= lines_[i].size()) idx_[i] = 0;
        }

        float wetL = (d[0] + d[2]) * 0.65f;
        float wetR = (d[1] + d[3]) * 0.65f;

        float m = std::clamp(mix, 0.0f, 0.95f);
        float dryGain = std::sqrt(1.0f - m * 0.75f);
        float wetGain = std::sqrt(m);
        l = dryL * dryGain + wetL * wetGain;
        r = dryR * dryGain + wetR * wetGain;
    }

private:
    int sampleRate_ = 48000;
    std::vector<float> diffL_[2], diffR_[2];
    size_t diffIdxL_[2]{}, diffIdxR_[2]{};
    std::vector<float> lines_[4];
    size_t idx_[4]{};
    float dampState_[4]{};
    float dryLpL_ = 0.0f, dryLpR_ = 0.0f;

    static inline float processAllpass(std::vector<float>& buf, size_t& idx, float input, float g) {
        float delayed = buf[idx];
        float out = -input * g + delayed;
        buf[idx] = input + delayed * g;
        if (++idx >= buf.size()) idx = 0;
        return out;
    }
};

// Smooth, non-periodic organic drift using 3 independent value-noise oscillators
class OrganicDrift {
public:
    struct Values {
        float pitchSemitones = 0.0f;
        float freqHz = 0.0f;
        float pan = 0.0f;
    };

    void reset(uint32_t seed = 0x51A7F321u) {
        static constexpr float kPeriods[3] = { 4.7f, 7.3f, 11.9f };
        for (int i = 0; i < 3; ++i) {
            ch_[i].rng = seed ^ (0x9E3779B9u * static_cast<uint32_t>(i + 1));
            ch_[i].period = kPeriods[i];
            ch_[i].t = 0.0f;
            ch_[i].prev = 0.0f;
            ch_[i].next = nextSigned(ch_[i].rng);
        }
    }

    Values advance(float dtSec, float amount) {
        Values v;
        float amt = std::clamp(amount, 0.0f, 1.0f);
        if (amt <= 0.0005f) return v;

        float n0 = step(ch_[0], dtSec);
        float n1 = step(ch_[1], dtSec);
        float n2 = step(ch_[2], dtSec);

        v.pitchSemitones = n0 * 0.25f * amt;
        v.freqHz = n1 * 0.35f * amt;
        v.pan = n2 * 0.16f * amt;
        return v;
    }

private:
    struct Channel {
        uint32_t rng = 1u;
        float period = 5.0f;
        float t = 0.0f;
        float prev = 0.0f;
        float next = 0.0f;
    };
    Channel ch_[3]{};

    static inline float nextSigned(uint32_t& s) {
        uint32_t x = s ? s : 1u;
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        s = x;
        return (static_cast<float>(x) * (2.0f / 4294967296.0f)) - 1.0f;
    }

    static inline float step(Channel& c, float dt) {
        c.t += dt / c.period;
        while (c.t >= 1.0f) {
            c.t -= 1.0f;
            c.prev = c.next;
            c.next = nextSigned(c.rng);
        }
        // Smoothstep interpolation
        float u = c.t * c.t * (3.0f - 2.0f * c.t);
        return c.prev + (c.next - c.prev) * u;
    }
};

// Lock-free single-producer single-consumer float ring buffer for live recording
class SpscFloatRing {
public:
    static constexpr size_t kCapacity = 1u << 19; // 524,288 floats (~5.4 s @ 48 kHz stereo)
    static constexpr size_t kMask = kCapacity - 1u;

    SpscFloatRing() : buf_(kCapacity, 0.0f) {}

    void reset() {
        head_.store(0, std::memory_order_relaxed);
        tail_.store(0, std::memory_order_relaxed);
    }

    size_t push(const float* src, size_t count) {
        size_t h = head_.load(std::memory_order_relaxed);
        size_t t = tail_.load(std::memory_order_acquire);
        size_t avail = kCapacity - (h - t);
        size_t n = std::min(count, avail);
        for (size_t i = 0; i < n; ++i) {
            buf_[(h + i) & kMask] = src[i];
        }
        head_.store(h + n, std::memory_order_release);
        return n;
    }

    size_t pop(float* dst, size_t maxCount) {
        size_t t = tail_.load(std::memory_order_relaxed);
        size_t h = head_.load(std::memory_order_acquire);
        size_t avail = h - t;
        size_t n = std::min(maxCount, avail);
        for (size_t i = 0; i < n; ++i) {
            dst[i] = buf_[(t + i) & kMask];
        }
        tail_.store(t + n, std::memory_order_release);
        return n;
    }

private:
    std::vector<float> buf_;
    std::atomic<size_t> head_{0};
    std::atomic<size_t> tail_{0};
};
