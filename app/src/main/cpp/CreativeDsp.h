#pragma once

#include "DspTypes.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

// Continuous-cutoff 32-tap Blackman-windowed sinc resampler (64 fractional phases).
// Eliminates the coarse 4-step high-frequency rolloff of sampleRealtime at small upshifts (e.g. +1 st).
class ContinuousSincResampler {
public:
    static constexpr int kTaps = 32;
    static constexpr int kHalf = kTaps / 2;
    static constexpr int kPhases = 64;

    void prepare() {
        lastCutoff_ = -1.0f;
        rebuild(0.98f);
    }

    inline void updateForRate(double rate) {
        float cutoff = (rate > 1.0) ? static_cast<float>(0.94 / rate) : 0.98f;
        cutoff = std::clamp(cutoff, 0.12f, 0.98f);
        if (std::abs(cutoff - lastCutoff_) > 0.004f) {
            rebuild(cutoff);
        }
    }

    inline float sample(const float* data, int64_t size, double pos) const {
        if (size <= 0) return 0.0f;
        const int64_t idx = static_cast<int64_t>(std::floor(pos));
        const double frac = pos - static_cast<double>(idx);
        const double pf = frac * static_cast<double>(kPhases);
        const int p0 = std::clamp(static_cast<int>(pf), 0, kPhases);
        const int p1 = std::min(kPhases, p0 + 1);
        const float t = static_cast<float>(pf - static_cast<double>(p0));
        const float* k0 = table_[p0];
        const float* k1 = table_[p1];

        const int64_t base = idx - (kHalf - 1);
        if (base >= 0 && base + kTaps <= size) {
            float sum = 0.0f;
            const float* src = data + base;
            for (int i = 0; i < kTaps; ++i) {
                sum += src[i] * (k0[i] + (k1[i] - k0[i]) * t);
            }
            return sum;
        }
        float sum = 0.0f;
        for (int i = 0; i < kTaps; ++i) {
            int64_t si = base + i;
            if (si >= 0 && si < size) {
                sum += data[si] * (k0[i] + (k1[i] - k0[i]) * t);
            }
        }
        return sum;
    }

private:
    void rebuild(float cutoff) {
        constexpr double kPi = 3.14159265358979323846;
        constexpr double kTwoPi = 6.28318530717958647692;
        const double fc = static_cast<double>(cutoff);
        for (int p = 0; p <= kPhases; ++p) {
            const double frac = static_cast<double>(p) / static_cast<double>(kPhases);
            double sum = 0.0;
            for (int i = 0; i < kTaps; ++i) {
                const double x = static_cast<double>(i - (kHalf - 1)) - frac;
                const double sinc = (std::abs(x) < 1e-9)
                    ? fc
                    : (std::sin(kPi * fc * x) / (kPi * x));
                const double u = (static_cast<double>(i) - frac + 0.5) / static_cast<double>(kTaps);
                const double win = (u >= 0.0 && u <= 1.0)
                    ? (0.42 - 0.5 * std::cos(kTwoPi * u) + 0.08 * std::cos(2.0 * kTwoPi * u))
                    : 0.0;
                const double v = sinc * win;
                table_[p][i] = static_cast<float>(v);
                sum += v;
            }
            if (std::abs(sum) > 1e-12) {
                const float inv = static_cast<float>(1.0 / sum);
                for (int i = 0; i < kTaps; ++i) table_[p][i] *= inv;
            }
        }
        lastCutoff_ = cutoff;
    }

    float lastCutoff_ = -1.0f;
    float table_[kPhases + 1][kTaps]{};
};

// Single-sideband Frequency Shifter using Olli Niemitalo's 12th-order Hilbert allpass pair.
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

// True-stereo 4x4 Hadamard FDN Reverb
class FdnReverb {
public:
    void prepare(int sampleRate) {
        int sr = std::max(8000, sampleRate);
        float scale = static_cast<float>(sr) / 44100.0f;

        static constexpr int kDelayBase[4] = {1601, 2113, 2777, 3541};
        for (int i = 0; i < 4; ++i) {
            lines_[i].assign(static_cast<size_t>(std::max(64, static_cast<int>(kDelayBase[i] * scale))), 0.0f);
            idx_[i] = 0;
            dampState_[i] = 0.0f;
        }
    }

    void reset() {
        for (int i = 0; i < 4; ++i) {
            std::fill(lines_[i].begin(), lines_[i].end(), 0.0f);
            idx_[i] = 0;
            dampState_[i] = 0.0f;
        }
    }

    inline void processStereo(float& l, float& r, float mix, float room, float damp) {
        if (mix <= 0.0005f) return;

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

        float inL = l * 0.38f;
        float inR = r * 0.38f;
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
        l = l * dryGain + wetL * wetGain;
        r = r * dryGain + wetR * wetGain;
    }

private:
    std::vector<float> lines_[4];
    size_t idx_[4]{};
    float dampState_[4]{};
};

// Phase-aligned 3-band 4th-order Linkwitz-Riley (LR4) stereo crossover.
// Sums flat (0.00 dB magnitude across all frequencies) when bands are unchanged.
class Lr4Crossover3Band {
public:
    void prepare(int sampleRate, double fLow = 300.0, double fHigh = 3000.0) {
        double sr = static_cast<double>(std::max(8000, sampleRate));
        double fl = std::clamp(fLow, 40.0, sr * 0.2);
        double fh = std::clamp(fHigh, fl * 2.0, sr * 0.4);

        Biquad::makeButterworthLowpass(lp1a_, sr, fl);
        Biquad::makeButterworthLowpass(lp1b_, sr, fl);
        Biquad::makeButterworthHighpass(hp1a_, sr, fl);
        Biquad::makeButterworthHighpass(hp1b_, sr, fl);

        Biquad::makeButterworthLowpass(lp2a_, sr, fh);
        Biquad::makeButterworthLowpass(lp2b_, sr, fh);
        Biquad::makeButterworthHighpass(hp2a_, sr, fh);
        Biquad::makeButterworthHighpass(hp2b_, sr, fh);

        // 2nd-order allpass matching phase of LP2^2 + HP2^2 so low + mid + high sums flat
        Biquad::makeButterworthAllpass(ap2_, sr, fh);
        reset();
    }

    void reset() {
        lp1a_.reset(); lp1b_.reset();
        hp1a_.reset(); hp1b_.reset();
        lp2a_.reset(); lp2b_.reset();
        hp2a_.reset(); hp2b_.reset();
        ap2_.reset();
    }

    inline void processStereo(
        float inL, float inR,
        float& lowL, float& lowR,
        float& midL, float& midR,
        float& highL, float& highR
    ) {
        double lL = lp1b_.processL(lp1a_.processL(inL));
        double lR = lp1b_.processR(lp1a_.processR(inR));
        double mhL = hp1b_.processL(hp1a_.processL(inL));
        double mhR = hp1b_.processR(hp1a_.processR(inR));

        lowL = static_cast<float>(ap2_.processL(lL));
        lowR = static_cast<float>(ap2_.processR(lR));
        midL = static_cast<float>(lp2b_.processL(lp2a_.processL(mhL)));
        midR = static_cast<float>(lp2b_.processR(lp2a_.processR(mhR)));
        highL = static_cast<float>(hp2b_.processL(hp2a_.processL(mhL)));
        highR = static_cast<float>(hp2b_.processR(hp2a_.processR(mhR)));
    }

private:
    struct Biquad {
        double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
        double z1L = 0.0, z2L = 0.0, z1R = 0.0, z2R = 0.0;

        void reset() { z1L = z2L = z1R = z2R = 0.0; }

        inline double processL(double x) {
            double y = b0 * x + z1L;
            z1L = b1 * x - a1 * y + z2L;
            z2L = b2 * x - a2 * y;
            return y;
        }
        inline double processR(double x) {
            double y = b0 * x + z1R;
            z1R = b1 * x - a1 * y + z2R;
            z2R = b2 * x - a2 * y;
            return y;
        }

        static void makeButterworthLowpass(Biquad& q, double sr, double fc) {
            constexpr double kPi = 3.14159265358979323846;
            double w0 = 2.0 * kPi * fc / sr;
            double c = std::cos(w0);
            double alpha = std::sin(w0) * 0.7071067811865475;
            double invA0 = 1.0 / (1.0 + alpha);
            q.b0 = ((1.0 - c) * 0.5) * invA0;
            q.b1 = (1.0 - c) * invA0;
            q.b2 = q.b0;
            q.a1 = (-2.0 * c) * invA0;
            q.a2 = (1.0 - alpha) * invA0;
        }

        static void makeButterworthHighpass(Biquad& q, double sr, double fc) {
            constexpr double kPi = 3.14159265358979323846;
            double w0 = 2.0 * kPi * fc / sr;
            double c = std::cos(w0);
            double alpha = std::sin(w0) * 0.7071067811865475;
            double invA0 = 1.0 / (1.0 + alpha);
            q.b0 = ((1.0 + c) * 0.5) * invA0;
            q.b1 = -(1.0 + c) * invA0;
            q.b2 = q.b0;
            q.a1 = (-2.0 * c) * invA0;
            q.a2 = (1.0 - alpha) * invA0;
        }

        static void makeButterworthAllpass(Biquad& q, double sr, double fc) {
            constexpr double kPi = 3.14159265358979323846;
            double w0 = 2.0 * kPi * fc / sr;
            double c = std::cos(w0);
            double alpha = std::sin(w0) * 0.7071067811865475;
            double invA0 = 1.0 / (1.0 + alpha);
            q.b0 = (1.0 - alpha) * invA0;
            q.b1 = (-2.0 * c) * invA0;
            q.b2 = 1.0;
            q.a1 = q.b1;
            q.a2 = q.b0;
        }
    };

    Biquad lp1a_, lp1b_, hp1a_, hp1b_;
    Biquad lp2a_, lp2b_, hp2a_, hp2b_;
    Biquad ap2_;
};

// Self-contained STFT phase-vocoder spectral pitch warper driven by a 6-node parametric curve.
// Each frequency bin is shifted smoothly by shiftSemitones(freqHz) without crossover seams.
class SpectralPitchWarper {
public:
    static constexpr int kFftSize = 4096;
    static constexpr int kHalf = kFftSize / 2;

    static inline bool isCurveActive(const PitchCurveArray& nodes) {
        for (int i = 0; i < kCurveNodeCount; ++i) {
            if (nodes[i].enabled && std::abs(nodes[i].gainSt) > 0.005f) return true;
        }
        return false;
    }

    static inline bool isTopoActive(const TopoCurveArray& topo) {
        for (int i = 0; i < kTopoPointCount; ++i) {
            if (std::abs(topo[static_cast<size_t>(i)]) > 0.005f) return true;
        }
        return false;
    }

    static inline float evalTopoAt(float frac, const TopoCurveArray& topo, float phase, bool mobius) {
        float u = std::clamp(frac, 0.0f, 1.0f) - phase;
        float wrapsF = std::floor(u);
        int wraps = static_cast<int>(wrapsF);
        float uw = u - wrapsF; // [0, 1)
        float baseSign = (mobius && ((wraps & 1) != 0)) ? -1.0f : 1.0f;

        float pos = uw * static_cast<float>(kTopoPointCount);
        int i0 = static_cast<int>(pos) % kTopoPointCount;
        if (i0 < 0) i0 += kTopoPointCount;
        int i1 = i0 + 1;
        float s1 = 1.0f;
        if (i1 >= kTopoPointCount) {
            i1 = 0;
            if (mobius) s1 = -1.0f;
        }
        float f = pos - std::floor(pos);
        float v0 = topo[static_cast<size_t>(i0)];
        float v1 = topo[static_cast<size_t>(i1)] * s1;
        return std::clamp((v0 + (v1 - v0) * f) * baseSign, -24.0f, 24.0f);
    }

    static inline float evalCurveAt(float freqHz, float logFreq, const PitchCurveArray& nodes) {
        double sum = 0.0;
        double f = std::max(1.0, static_cast<double>(freqHz));
        double lf = static_cast<double>(logFreq);
        for (int i = 0; i < kCurveNodeCount; ++i) {
            const auto& n = nodes[i];
            if (!n.enabled || std::abs(n.gainSt) < 1e-5f) continue;
            double fc = std::clamp(static_cast<double>(n.freqHz), 20.0, 20000.0);
            double q = std::clamp(static_cast<double>(n.q), 0.15, 8.0);
            double g = static_cast<double>(n.gainSt);
            if (n.type == 1) {
                double s = (f / fc - fc / f) * q;
                sum += g / (1.0 + s * s);
            } else if (n.type == 0) {
                double x = std::clamp(2.8 * q * (lf - std::log(fc)), -40.0, 40.0);
                sum += g / (1.0 + std::exp(x));
            } else {
                double x = std::clamp(-2.8 * q * (lf - std::log(fc)), -40.0, 40.0);
                sum += g / (1.0 + std::exp(x));
            }
        }
        return static_cast<float>(std::clamp(sum, -24.0, 24.0));
    }

    void prepare(int sampleRate, int hopSize = 1024) {
        constexpr double kTwoPi = 6.28318530717958647692;
        sampleRate_ = std::max(8000, sampleRate);
        hop_ = (hopSize == 512) ? 512 : 1024;
        binHz_ = static_cast<float>(sampleRate_) / static_cast<float>(kFftSize);
        invBinHz_ = 1.0f / binHz_;
        nyquist_ = static_cast<float>(sampleRate_) * 0.5f;
        expPhase_ = static_cast<float>(kTwoPi * static_cast<double>(hop_) / static_cast<double>(kFftSize));
        twoPiHopOverSr_ = static_cast<float>(kTwoPi * static_cast<double>(hop_) / static_cast<double>(sampleRate_));
        // Exact COLA factor for squared Hann window (analysis + synthesis)
        colaGain_ = (8.0f * static_cast<float>(hop_)) / (3.0f * static_cast<float>(kFftSize));

        float hopSec = static_cast<float>(hop_) / static_cast<float>(sampleRate_);
        smoothAlpha_ = 1.0f - std::exp(-hopSec / 0.040f);

        window_.resize(kFftSize);
        for (int i = 0; i < kFftSize; ++i) {
            window_[i] = static_cast<float>(0.5 * (1.0 - std::cos(kTwoPi * i / kFftSize)));
        }

        bitRev_.resize(kFftSize);
        int bits = 0;
        while ((1 << bits) < kFftSize) ++bits;
        for (int i = 0; i < kFftSize; ++i) {
            int r = 0;
            for (int b = 0; b < bits; ++b) {
                r = (r << 1) | ((i >> b) & 1);
            }
            bitRev_[i] = r;
        }

        twRe_.resize(kHalf);
        twIm_.resize(kHalf);
        for (int i = 0; i < kHalf; ++i) {
            double ang = -kTwoPi * i / kFftSize;
            twRe_[i] = static_cast<float>(std::cos(ang));
            twIm_[i] = static_cast<float>(std::sin(ang));
        }

        binFreq_.resize(kHalf + 1);
        logBinFreq_.resize(kHalf + 1);
        binLogFrac_.resize(kHalf + 1);
        const float logMin = std::log(20.0f);
        const float invLogSpan = 1.0f / (std::log(20000.0f) - logMin);
        for (int k = 0; k <= kHalf; ++k) {
            float f = std::max(1.0f, static_cast<float>(k) * binHz_);
            binFreq_[k] = f;
            float lf = std::log(f);
            logBinFreq_[k] = lf;
            binLogFrac_[k] = std::clamp((lf - logMin) * invLogSpan, 0.0f, 1.0f);
        }

        targetShift_.assign(kHalf + 1, 0.0f);
        currentShift_.assign(kHalf + 1, 0.0f);
        currentRatio_.assign(kHalf + 1, 1.0f);
        curveTableDirty_ = false;

        for (int c = 0; c < 2; ++c) {
            inFifo_[c].assign(kFftSize, 0.0f);
            outAccum_[c].assign(kFftSize, 0.0f);
            outReady_[c].assign(hop_, 0.0f);
            lastPhase_[c].assign(kHalf + 1, 0.0f);
            sumPhase_[c].assign(kHalf + 1, 0.0f);
            prevSynPeak_[c].assign(kHalf + 1, 0.0f);
        }
        lastDepth_ = 1.0f;

        fftRe_.assign(kFftSize, 0.0f);
        fftIm_.assign(kFftSize, 0.0f);
        anaMag_.assign(kHalf + 1, 0.0f);
        anaFreq_.assign(kHalf + 1, 0.0f);
        anaPhase_.assign(kHalf + 1, 0.0f);
        synPow_.assign(kHalf + 1, 0.0f);
        synPeak_.assign(kHalf + 1, 0.0f);
        synFreq_.assign(kHalf + 1, 0.0f);
        synSrcPhase_.assign(kHalf + 1, 0.0f);
        synPeakOut_.assign(kHalf + 1, -1);
        synPhaseOff_.assign(kHalf + 1, 0.0f);

        fifoPos_ = kFftSize - hop_;
        outReadPos_ = 0;
        prepared_ = true;
    }

    void reset() {
        if (!prepared_) return;
        for (int c = 0; c < 2; ++c) {
            std::fill(inFifo_[c].begin(), inFifo_[c].end(), 0.0f);
            std::fill(outAccum_[c].begin(), outAccum_[c].end(), 0.0f);
            std::fill(outReady_[c].begin(), outReady_[c].end(), 0.0f);
            std::fill(lastPhase_[c].begin(), lastPhase_[c].end(), 0.0f);
            std::fill(sumPhase_[c].begin(), sumPhase_[c].end(), 0.0f);
            std::fill(prevSynPeak_[c].begin(), prevSynPeak_[c].end(), 0.0f);
        }
        for (int k = 0; k <= kHalf; ++k) {
            currentShift_[k] = targetShift_[k] * lastDepth_;
        }
        rebuildRatios();
        fifoPos_ = kFftSize - hop_;
        outReadPos_ = 0;
    }

    int totalLatency() const { return kFftSize; }

    void setTargetCurve(const PitchCurveArray& nodes, bool immediate = false) {
        if (!prepared_) return;
        for (int k = 1; k < kHalf; ++k) {
            targetShift_[k] = evalCurveAt(binFreq_[k], logBinFreq_[k], nodes);
        }
        targetShift_[0] = 0.0f;
        targetShift_[kHalf] = 0.0f;
        if (immediate) {
            for (int k = 0; k <= kHalf; ++k) {
                currentShift_[k] = targetShift_[k] * lastDepth_;
            }
            rebuildRatios();
            curveTableDirty_ = false;
        } else {
            curveTableDirty_ = true;
        }
    }

    void setTargetTopoCurve(const TopoCurveArray& topo, float phase, bool mobius, bool immediate = false) {
        if (!prepared_) return;
        for (int k = 1; k < kHalf; ++k) {
            targetShift_[k] = evalTopoAt(binLogFrac_[k], topo, phase, mobius);
        }
        targetShift_[0] = 0.0f;
        targetShift_[kHalf] = 0.0f;
        if (immediate) {
            for (int k = 0; k <= kHalf; ++k) {
                currentShift_[k] = targetShift_[k] * lastDepth_;
            }
            rebuildRatios();
            curveTableDirty_ = false;
        } else {
            curveTableDirty_ = true;
        }
    }

    void processBlock(float* l, float* r, int32_t numFrames, bool immediate = false, float depth = 1.0f) {
        if (!prepared_ || numFrames <= 0) return;
        const float d = std::clamp(depth, 0.0f, 1.0f);
        if (std::abs(d - lastDepth_) > 1e-4f) {
            lastDepth_ = d;
            curveTableDirty_ = true;
        }

        for (int32_t i = 0; i < numFrames; ++i) {
            inFifo_[0][fifoPos_] = l[i];
            inFifo_[1][fifoPos_] = r[i];
            l[i] = outReady_[0][outReadPos_];
            r[i] = outReady_[1][outReadPos_];
            ++fifoPos_;
            ++outReadPos_;

            if (fifoPos_ >= kFftSize) {
                if (curveTableDirty_) {
                    if (immediate) {
                        for (int k = 1; k < kHalf; ++k) {
                            currentShift_[k] = targetShift_[k] * lastDepth_;
                        }
                        currentShift_[0] = 0.0f;
                        currentShift_[kHalf] = 0.0f;
                        curveTableDirty_ = false;
                    } else {
                        bool stillMoving = false;
                        for (int k = 1; k < kHalf; ++k) {
                            float goal = targetShift_[k] * lastDepth_;
                            float diff = goal - currentShift_[k];
                            if (std::abs(diff) > 1e-3f) {
                                currentShift_[k] += diff * smoothAlpha_;
                                stillMoving = true;
                            } else {
                                currentShift_[k] = goal;
                            }
                        }
                        curveTableDirty_ = stillMoving;
                    }
                    rebuildRatios();
                }

                processChannel(0);
                processChannel(1);
                fifoPos_ = kFftSize - hop_;
                outReadPos_ = 0;
            }
        }
    }

private:
    static inline float wrapPi(float x) {
        constexpr float kPi = 3.14159265358979323846f;
        constexpr float kTwoPi = 6.28318530717958647692f;
        float r = std::fmod(x + kPi, kTwoPi);
        if (r < 0.0f) r += kTwoPi;
        return r - kPi;
    }

    void fft(float* re, float* im, bool inverse) const {
        for (int i = 0; i < kFftSize; ++i) {
            int j = bitRev_[i];
            if (j > i) {
                std::swap(re[i], re[j]);
                std::swap(im[i], im[j]);
            }
        }
        const float sign = inverse ? -1.0f : 1.0f;
        for (int len = 2; len <= kFftSize; len <<= 1) {
            int halfLen = len >> 1;
            int step = kFftSize / len;
            for (int i = 0; i < kFftSize; i += len) {
                int twIdx = 0;
                for (int j = 0; j < halfLen; ++j) {
                    float wr = twRe_[twIdx];
                    float wi = twIm_[twIdx] * sign;
                    twIdx += step;
                    int u = i + j;
                    int v = u + halfLen;
                    float tr = re[v] * wr - im[v] * wi;
                    float ti = re[v] * wi + im[v] * wr;
                    re[v] = re[u] - tr;
                    im[v] = im[u] - ti;
                    re[u] += tr;
                    im[u] += ti;
                }
            }
        }
        if (inverse) {
            constexpr float invN = 1.0f / static_cast<float>(kFftSize);
            for (int i = 0; i < kFftSize; ++i) {
                re[i] *= invN;
                im[i] *= invN;
            }
        }
    }

    void processChannel(int c) {
        float* re = fftRe_.data();
        float* im = fftIm_.data();
        const float* in = inFifo_[c].data();
        const float* win = window_.data();

        // Zero-phase windowing (swap halves so window center is at index 0)
        for (int i = 0; i < kHalf; ++i) {
            re[i] = in[i + kHalf] * win[i + kHalf];
            re[i + kHalf] = in[i] * win[i];
            im[i] = 0.0f;
            im[i + kHalf] = 0.0f;
        }

        fft(re, im, false);

        float* lastPh = lastPhase_[c].data();
        const float invExp = 1.0f / expPhase_;
        for (int k = 0; k <= kHalf; ++k) {
            float rk = re[k];
            float ik = im[k];
            float mag = std::sqrt(rk * rk + ik * ik);
            anaMag_[k] = mag;
            if (mag > 1e-8f) {
                float ph = std::atan2(ik, rk);
                anaPhase_[k] = ph;
                float dp = wrapPi(ph - lastPh[k] - static_cast<float>(k) * expPhase_);
                lastPh[k] = ph;
                anaFreq_[k] = (static_cast<float>(k) + dp * invExp) * binHz_;
            } else {
                anaPhase_[k] = 0.0f;
                anaFreq_[k] = binFreq_[k];
            }
        }

        std::fill(synPow_.begin(), synPow_.end(), 0.0f);
        std::fill(synPeak_.begin(), synPeak_.end(), 0.0f);
        std::fill(synFreq_.begin(), synFreq_.end(), 0.0f);
        std::fill(synPeakOut_.begin(), synPeakOut_.end(), -1);
        std::fill(synPhaseOff_.begin(), synPhaseOff_.end(), 0.0f);

        // Peak-guided spectral warping with identity phase locking (prevents side-lobe cancellation)
        for (int k = 1; k < kHalf; ++k) {
            float mag = anaMag_[k];
            if (mag <= 1e-8f) continue;

            int kPeak = k;
            if (anaMag_[k - 1] > anaMag_[kPeak]) kPeak = k - 1;
            if (anaMag_[k + 1] > anaMag_[kPeak]) kPeak = k + 1;
            float peakRatio = currentRatio_[kPeak];
            float newFreq = anaFreq_[kPeak] * peakRatio;
            if (newFreq <= 5.0f || newFreq >= nyquist_ - 5.0f) continue;

            int delta = static_cast<int>(std::lround(static_cast<float>(kPeak) * (peakRatio - 1.0f)));
            int kOut = k + delta;
            int kPeakOut = kPeak + delta;
            if (kOut < 1 || kOut >= kHalf) continue;

            synPow_[kOut] += mag;
            if (mag > synPeak_[kOut]) {
                synPeak_[kOut] = mag;
                synFreq_[kOut] = newFreq;
                synSrcPhase_[kOut] = anaPhase_[k];
                if (k != kPeak && kPeakOut >= 1 && kPeakOut < kHalf) {
                    synPeakOut_[kOut] = kPeakOut;
                    synPhaseOff_[kOut] = wrapPi(anaPhase_[k] - anaPhase_[kPeak]);
                } else {
                    synPeakOut_[kOut] = -1;
                    synPhaseOff_[kOut] = 0.0f;
                }
            }
        }

        re[0] = im[0] = 0.0f;
        re[kHalf] = im[kHalf] = 0.0f;
        float* sumPh = sumPhase_[c].data();
        float* prevPk = prevSynPeak_[c].data();

        for (int j = 1; j < kHalf; ++j) {
            if (synPeak_[j] > 1e-8f && synPeakOut_[j] < 0) {
                sumPh[j] = (prevPk[j] <= 1e-7f)
                    ? synSrcPhase_[j]
                    : wrapPi(sumPh[j] + twoPiHopOverSr_ * synFreq_[j]);
            }
        }
        for (int j = 1; j < kHalf; ++j) {
            float pk = synPeak_[j];
            if (pk > 1e-8f) {
                float mag = synPow_[j];
                int pOut = synPeakOut_[j];
                float ph;
                if (pOut >= 1 && pOut < kHalf && synPeak_[pOut] > 1e-8f) {
                    ph = wrapPi(sumPh[pOut] + synPhaseOff_[j]);
                } else {
                    ph = (pOut >= 0)
                        ? ((prevPk[j] <= 1e-7f) ? synSrcPhase_[j] : wrapPi(sumPh[j] + twoPiHopOverSr_ * synFreq_[j]))
                        : sumPh[j];
                }
                sumPh[j] = ph;
                float rj = mag * std::cos(ph);
                float ij = mag * std::sin(ph);
                re[j] = rj;
                im[j] = ij;
                re[kFftSize - j] = rj;
                im[kFftSize - j] = -ij;
            } else {
                re[j] = im[j] = 0.0f;
                re[kFftSize - j] = im[kFftSize - j] = 0.0f;
            }
            prevPk[j] = pk;
        }

        fft(re, im, true);

        // Undo zero-phase half-swap and overlap-add
        float* acc = outAccum_[c].data();
        const float cg = colaGain_;
        for (int i = 0; i < kHalf; ++i) {
            acc[i] += re[i + kHalf] * win[i] * cg;
            acc[i + kHalf] += re[i] * win[i + kHalf] * cg;
        }

        std::memcpy(outReady_[c].data(), acc, static_cast<size_t>(hop_) * sizeof(float));
        std::memmove(acc, acc + hop_, static_cast<size_t>(kFftSize - hop_) * sizeof(float));
        std::memset(acc + (kFftSize - hop_), 0, static_cast<size_t>(hop_) * sizeof(float));
        std::memmove(inFifo_[c].data(), inFifo_[c].data() + hop_, static_cast<size_t>(kFftSize - hop_) * sizeof(float));
    }

    bool prepared_ = false;
    int sampleRate_ = 48000;
    int hop_ = 1024;
    float binHz_ = 11.71875f;
    float invBinHz_ = 0.085333f;
    float nyquist_ = 24000.0f;
    float expPhase_ = 1.5707963f;
    float twoPiHopOverSr_ = 0.134f;
    float colaGain_ = 0.6666667f;
    float smoothAlpha_ = 0.4f;

    std::vector<float> window_, twRe_, twIm_, binFreq_, logBinFreq_, binLogFrac_;
    std::vector<int> bitRev_;
    void rebuildRatios() {
        currentRatio_[0] = 1.0f;
        currentRatio_[kHalf] = 1.0f;
        for (int k = 1; k < kHalf; ++k) {
            float s = currentShift_[k];
            currentRatio_[k] = (std::abs(s) < 1e-4f) ? 1.0f : std::pow(2.0f, s * (1.0f / 12.0f));
        }
    }

    std::vector<float> targetShift_, currentShift_, currentRatio_;
    bool curveTableDirty_ = false;

    std::vector<float> inFifo_[2], outAccum_[2], outReady_[2];
    float lastDepth_ = 1.0f;
    std::vector<float> lastPhase_[2], sumPhase_[2], prevSynPeak_[2];
    std::vector<float> fftRe_, fftIm_, anaMag_, anaFreq_, anaPhase_;
    std::vector<float> synPow_, synPeak_, synFreq_, synSrcPhase_, synPhaseOff_;
    std::vector<int> synPeakOut_;
    int fifoPos_ = 0;
    int outReadPos_ = 0;
};

// Smooth, non-periodic random pitch drift with quintic interpolation (C2 continuous)
class OrganicPitchDrift {
public:
    void reset(uint32_t seed = 0x51A7F321u) {
        rng_ = seed ? seed : 1u;
        t_ = 0.0f;
        prev_ = 0.0f;
        next_ = nextSigned();
    }

    static inline float speedToPeriodSec(float speed) {
        float s = std::clamp(speed, 0.0f, 1.0f);
        // 0.0 -> 10.0 s, 0.5 -> 3.46 s, 1.0 -> 1.2 s
        return 10.0f * std::pow(0.12f, s);
    }

    inline float advance(float dtSec, float depthSemitones, float speed) {
        float depth = std::max(0.0f, depthSemitones);
        if (depth <= 1e-5f) return 0.0f;

        float period = speedToPeriodSec(speed);
        t_ += dtSec / period;
        while (t_ >= 1.0f) {
            t_ -= 1.0f;
            prev_ = next_;
            next_ = nextSigned();
        }
        // Quintic smootherstep for smooth pitch turns with zero jerk at nodes
        float u = t_ * t_ * t_ * (t_ * (t_ * 6.0f - 15.0f) + 10.0f);
        return (prev_ + (next_ - prev_) * u) * depth;
    }

private:
    uint32_t rng_ = 1u;
    float t_ = 0.0f;
    float prev_ = 0.0f;
    float next_ = 0.0f;

    inline float nextSigned() {
        uint32_t x = rng_ ? rng_ : 1u;
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        rng_ = x;
        return (static_cast<float>(x) * (2.0f / 4294967296.0f)) - 1.0f;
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

// ---------------- HPSS Percussive / Beat Separator (3-Band Multi-Window) ----------------

// Stereo-linked STFT median-filter HPSS with three aligned time-median windows:
//  - Low  (<250 Hz, kick/tom):    31 frames (~165 ms at 48 kHz)
//  - Mid  (250..2800 Hz, snare):  21 frames (~112 ms at 48 kHz)
//  - High (>2800 Hz, hats/click): 13 frames (~69 ms at 48 kHz)
// All three windows are centered on the same hop so latency is identical across all frequencies.
class HpssSeparator {
public:
    static constexpr int kTimeMedLow = 31;
    static constexpr int kTimeMedMid = 21;
    static constexpr int kTimeMedHigh = 13;
    static constexpr int kTimeMed = kTimeMedLow;
    static constexpr int kTimeHalf = kTimeMed / 2;
    static constexpr int kFreqHalf = 4;
    static constexpr int kFreqMed = kFreqHalf * 2 + 1;

    void prepare(int sampleRate) {
        const int sr = std::max(8000, sampleRate);
        if (sr <= 64000) {
            fftSize_ = 1024;
        } else if (sr <= 128000) {
            fftSize_ = 2048;
        } else {
            fftSize_ = 4096;
        }
        hop_ = fftSize_ / 4;
        half_ = fftSize_ / 2;
        bins_ = half_ + 1;
        colaScale_ = 2.0f / 3.0f;
        lowBinLimit_ = std::max(4, static_cast<int>(std::lround(360.0 * fftSize_ / static_cast<double>(sr))));
        lowCutBin_ = std::clamp(static_cast<int>(std::lround(250.0 * fftSize_ / static_cast<double>(sr))), 2, bins_ - 2);
        highCutBin_ = std::clamp(static_cast<int>(std::lround(2800.0 * fftSize_ / static_cast<double>(sr))), lowCutBin_ + 1, bins_ - 1);

        window_.resize(static_cast<size_t>(fftSize_));
        constexpr double kTwoPi = 6.28318530717958647692;
        for (int i = 0; i < fftSize_; ++i) {
            window_[static_cast<size_t>(i)] = static_cast<float>(
                0.5 * (1.0 - std::cos(kTwoPi * static_cast<double>(i) / static_cast<double>(fftSize_)))
            );
        }

        int bits = 0;
        for (int t = fftSize_; t > 1; t >>= 1) ++bits;
        bitRev_.assign(static_cast<size_t>(fftSize_), 0);
        for (int i = 0; i < fftSize_; ++i) {
            int r = 0;
            for (int b = 0; b < bits; ++b) r = (r << 1) | ((i >> b) & 1);
            bitRev_[static_cast<size_t>(i)] = r;
        }
        twRe_.resize(static_cast<size_t>(half_));
        twIm_.resize(static_cast<size_t>(half_));
        for (int i = 0; i < half_; ++i) {
            double ang = -kTwoPi * static_cast<double>(i) / static_cast<double>(fftSize_);
            twRe_[static_cast<size_t>(i)] = static_cast<float>(std::cos(ang));
            twIm_[static_cast<size_t>(i)] = static_cast<float>(std::sin(ang));
        }

        for (int c = 0; c < 2; ++c) {
            inFifo_[c].assign(static_cast<size_t>(fftSize_), 0.0f);
            outAccum_[c].assign(static_cast<size_t>(fftSize_), 0.0f);
            outQueue_[c].assign(static_cast<size_t>(hop_), 0.0f);
            stftRe_[c].assign(static_cast<size_t>(kTimeMed * bins_), 0.0f);
            stftIm_[c].assign(static_cast<size_t>(kTimeMed * bins_), 0.0f);
        }
        magRing_.assign(static_cast<size_t>(kTimeMed * bins_), 0.0f);
        fftRe_.assign(static_cast<size_t>(fftSize_), 0.0f);
        fftIm_.assign(static_cast<size_t>(fftSize_), 0.0f);
        mask_.assign(static_cast<size_t>(bins_), 1.0f);
        prepared_ = true;
        reset();
    }

    void reset() {
        if (!prepared_) return;
        for (int c = 0; c < 2; ++c) {
            std::fill(inFifo_[c].begin(), inFifo_[c].end(), 0.0f);
            std::fill(outAccum_[c].begin(), outAccum_[c].end(), 0.0f);
            std::fill(outQueue_[c].begin(), outQueue_[c].end(), 0.0f);
            std::fill(stftRe_[c].begin(), stftRe_[c].end(), 0.0f);
            std::fill(stftIm_[c].begin(), stftIm_[c].end(), 0.0f);
        }
        std::fill(magRing_.begin(), magRing_.end(), 0.0f);
        fifoPos_ = fftSize_ - hop_;
        outPos_ = 0;
        writeIdx_ = 0;
    }

    int totalLatency() const {
        return prepared_ ? (fftSize_ + kTimeHalf * hop_) : 0;
    }

    void processBlock(float* l, float* r, int32_t numFrames, float amount) {
        processBlock(l, r, numFrames, amount, amount, amount);
    }

    void processBlock(float* l, float* r, int32_t numFrames, float lowAmt, float midAmt, float highAmt) {
        if (!prepared_ || numFrames <= 0) return;
        for (int32_t i = 0; i < numFrames; ++i) {
            inFifo_[0][static_cast<size_t>(fifoPos_)] = l[i];
            inFifo_[1][static_cast<size_t>(fifoPos_)] = r[i];
            l[i] = outQueue_[0][static_cast<size_t>(outPos_)];
            r[i] = outQueue_[1][static_cast<size_t>(outPos_)];
            ++fifoPos_;
            ++outPos_;
            if (fifoPos_ >= fftSize_) {
                processHop(lowAmt, midAmt, highAmt);
                for (int c = 0; c < 2; ++c) {
                    std::memmove(inFifo_[c].data(), inFifo_[c].data() + hop_, static_cast<size_t>(fftSize_ - hop_) * sizeof(float));
                    std::memcpy(outQueue_[c].data(), outAccum_[c].data(), static_cast<size_t>(hop_) * sizeof(float));
                    std::memmove(outAccum_[c].data(), outAccum_[c].data() + hop_, static_cast<size_t>(fftSize_ - hop_) * sizeof(float));
                    std::memset(outAccum_[c].data() + (fftSize_ - hop_), 0, static_cast<size_t>(hop_) * sizeof(float));
                }
                fifoPos_ = fftSize_ - hop_;
                outPos_ = 0;
            }
        }
    }

    static inline float medianN(float* p, int n) {
        int mid = n >> 1;
        std::nth_element(p, p + mid, p + n);
        return p[mid];
    }

private:
    struct BandGains {
        float percGain;
        float harmGain;
        float autoComp;
        float beta4;
    };

    static inline BandGains computeGains(float rawAmt) {
        const float amt = std::clamp(rawAmt, -1.0f, 1.0f);
        const float percGain = (amt < 0.0f)
            ? std::pow(std::max(0.0f, 1.0f + amt), 1.85f)
            : (1.0f + amt * 2.6f);
        const float harmGain = (amt < 0.0f) ? 1.0f : (1.0f - 0.58f * amt);
        const float autoComp = (amt < 0.0f) ? 1.0f : (1.0f / (1.0f + 0.55f * amt));
        const float beta = (amt < 0.0f) ? 1.25f : 1.40f;
        const float b2 = beta * beta;
        return { percGain, harmGain, autoComp, b2 * b2 };
    }

    void fft(float* re, float* im, bool inverse) const {
        for (int i = 0; i < fftSize_; ++i) {
            int j = bitRev_[static_cast<size_t>(i)];
            if (j > i) { std::swap(re[i], re[j]); std::swap(im[i], im[j]); }
        }
        const float sign = inverse ? -1.0f : 1.0f;
        for (int len = 2; len <= fftSize_; len <<= 1) {
            int halfLen = len >> 1;
            int step = fftSize_ / len;
            for (int i = 0; i < fftSize_; i += len) {
                int twIdx = 0;
                for (int j = 0; j < halfLen; ++j) {
                    float wr = twRe_[static_cast<size_t>(twIdx)];
                    float wi = twIm_[static_cast<size_t>(twIdx)] * sign;
                    twIdx += step;
                    int u = i + j;
                    int v = u + halfLen;
                    float tr = re[v] * wr - im[v] * wi;
                    float ti = re[v] * wi + im[v] * wr;
                    re[v] = re[u] - tr; im[v] = im[u] - ti;
                    re[u] += tr;        im[u] += ti;
                }
            }
        }
        if (inverse) {
            const float invN = 1.0f / static_cast<float>(fftSize_);
            for (int i = 0; i < fftSize_; ++i) { re[i] *= invN; im[i] *= invN; }
        }
    }

    void processHop(float lowAmt, float midAmt, float highAmt) {
        const size_t wOff = static_cast<size_t>(writeIdx_ * bins_);
        for (int c = 0; c < 2; ++c) {
            const float* in = inFifo_[c].data();
            for (int i = 0; i < fftSize_; ++i) {
                fftRe_[static_cast<size_t>(i)] = in[i] * window_[static_cast<size_t>(i)];
                fftIm_[static_cast<size_t>(i)] = 0.0f;
            }
            fft(fftRe_.data(), fftIm_.data(), false);
            std::memcpy(stftRe_[c].data() + wOff, fftRe_.data(), static_cast<size_t>(bins_) * sizeof(float));
            std::memcpy(stftIm_[c].data() + wOff, fftIm_.data(), static_cast<size_t>(bins_) * sizeof(float));
        }

        for (int k = 0; k < bins_; ++k) {
            float rl = stftRe_[0][wOff + static_cast<size_t>(k)];
            float il = stftIm_[0][wOff + static_cast<size_t>(k)];
            float rr = stftRe_[1][wOff + static_cast<size_t>(k)];
            float ir = stftIm_[1][wOff + static_cast<size_t>(k)];
            magRing_[wOff + static_cast<size_t>(k)] = std::sqrt(rl * rl + il * il + rr * rr + ir * ir);
        }

        const int midIdx = (writeIdx_ + kTimeMed - kTimeHalf) % kTimeMed;
        const size_t mOff = static_cast<size_t>(midIdx * bins_);
        writeIdx_ = (writeIdx_ + 1) % kTimeMed;

        const bool anyActive = (std::abs(lowAmt) >= 1e-4f || std::abs(midAmt) >= 1e-4f || std::abs(highAmt) >= 1e-4f);
        if (!anyActive) {
            std::fill(mask_.begin(), mask_.end(), 1.0f);
        } else {
            const BandGains gLow = computeGains(lowAmt);
            const BandGains gMid = computeGains(midAmt);
            const BandGains gHigh = computeGains(highAmt);

            float tBuf[kTimeMed];
            float fBuf[kFreqMed];
            const float* midMag = magRing_.data() + mOff;

            for (int k = 0; k < bins_; ++k) {
                const bool isLow = (k < lowCutBin_);
                const bool isHigh = (k >= highCutBin_);
                const float bandAmt = isLow ? lowAmt : (isHigh ? highAmt : midAmt);
                if (std::abs(bandAmt) < 1e-4f) {
                    mask_[static_cast<size_t>(k)] = 1.0f;
                    continue;
                }
                const int tHalf = isLow ? (kTimeMedLow / 2) : (isHigh ? (kTimeMedHigh / 2) : (kTimeMedMid / 2));
                const int tLen = tHalf * 2 + 1;
                for (int dt = -tHalf; dt <= tHalf; ++dt) {
                    int ti = (midIdx + kTimeMed + dt) % kTimeMed;
                    tBuf[dt + tHalf] = magRing_[static_cast<size_t>(ti * bins_ + k)];
                }

                const int fHalf = (k < lowBinLimit_) ? 2 : kFreqHalf;
                const int fLen = fHalf * 2 + 1;
                for (int f = -fHalf; f <= fHalf; ++f) {
                    int idx = std::clamp(k + f, 0, bins_ - 1);
                    fBuf[f + fHalf] = midMag[idx];
                }

                const float h = medianN(tBuf, tLen);
                const float p = medianN(fBuf, fLen);
                const float h2 = h * h;
                const float p2 = p * p;
                const float h4 = h2 * h2;
                const float p4 = p2 * p2;
                const BandGains& g = isLow ? gLow : (isHigh ? gHigh : gMid);
                const float maskP = p4 / (p4 + h4 * g.beta4 + 1e-18f);
                mask_[static_cast<size_t>(k)] = ((1.0f - maskP) * g.harmGain + g.percGain * maskP) * g.autoComp;
            }
        }

        for (int c = 0; c < 2; ++c) {
            const float* srcRe = stftRe_[c].data() + mOff;
            const float* srcIm = stftIm_[c].data() + mOff;
            fftRe_[0] = srcRe[0] * mask_[0];
            fftIm_[0] = 0.0f;
            for (int k = 1; k < half_; ++k) {
                float m = mask_[static_cast<size_t>(k)];
                float re = srcRe[k] * m;
                float im = srcIm[k] * m;
                fftRe_[static_cast<size_t>(k)] = re;
                fftIm_[static_cast<size_t>(k)] = im;
                fftRe_[static_cast<size_t>(fftSize_ - k)] = re;
                fftIm_[static_cast<size_t>(fftSize_ - k)] = -im;
            }
            fftRe_[static_cast<size_t>(half_)] = srcRe[half_] * mask_[static_cast<size_t>(half_)];
            fftIm_[static_cast<size_t>(half_)] = 0.0f;

            fft(fftRe_.data(), fftIm_.data(), true);
            float* acc = outAccum_[c].data();
            for (int i = 0; i < fftSize_; ++i) {
                acc[i] += fftRe_[static_cast<size_t>(i)] * window_[static_cast<size_t>(i)] * colaScale_;
            }
        }
    }

    bool prepared_ = false;
    int fftSize_ = 1024;
    int hop_ = 256;
    int half_ = 512;
    int bins_ = 513;
    int lowBinLimit_ = 8;
    int lowCutBin_ = 6;
    int highCutBin_ = 60;
    float colaScale_ = 2.0f / 3.0f;

    std::vector<float> window_, twRe_, twIm_, fftRe_, fftIm_, mask_, magRing_;
    std::vector<int> bitRev_;
    std::vector<float> inFifo_[2], outAccum_[2], outQueue_[2];
    std::vector<float> stftRe_[2], stftIm_[2];
    int fifoPos_ = 0;
    int outPos_ = 0;
    int writeIdx_ = 0;
};

// ---------------- Future Reader (Lookahead Shadow & Pre-Breath) ----------------
// Peeks ahead in the already-decoded stereo buffer to generate:
//  - Shadow: a velvety reverse-reverb wash of upcoming harmony (adjustable brightness)
//  - Breath: anticipation ducking that dips right before a loud hit arrives
class FutureReader {
public:
    static constexpr int kShadowTaps = 12;

    void prepare(int sampleRate) {
        sr_ = static_cast<double>(std::max(8000, sampleRate));
        const float scale = static_cast<float>(sr_ / 48000.0);
        lastBrightnessHz_ = -1.0f;
        updateBrightness(2400.0f);

        static constexpr int kApBaseL[2] = { 173, 359 };
        static constexpr int kApBaseR[2] = { 197, 389 };
        for (int s = 0; s < 2; ++s) {
            apL_[s].assign(static_cast<size_t>(std::max(16, static_cast<int>(kApBaseL[s] * scale))), 0.0f);
            apR_[s].assign(static_cast<size_t>(std::max(16, static_cast<int>(kApBaseR[s] * scale))), 0.0f);
            apIdxL_[s] = 0;
            apIdxR_[s] = 0;
        }
        curAtk_ = static_cast<float>(std::exp(-1.0 / std::max(1.0, 0.004 * sr_)));
        curRel_ = static_cast<float>(std::exp(-1.0 / std::max(1.0, 0.080 * sr_)));
        breathAtk_ = static_cast<float>(std::exp(-1.0 / std::max(1.0, 0.025 * sr_)));
        breathRel_ = static_cast<float>(std::exp(-1.0 / std::max(1.0, 0.012 * sr_)));
        reset();
    }

    void reset() {
        lpStateL_ = lpStateR_ = 0.0f;
        for (int s = 0; s < 2; ++s) {
            std::fill(apL_[s].begin(), apL_[s].end(), 0.0f);
            std::fill(apR_[s].begin(), apR_[s].end(), 0.0f);
            apIdxL_[s] = 0;
            apIdxR_[s] = 0;
        }
        curEnv_ = 0.0f;
        futEnv_ = 0.0f;
        breathGain_ = 1.0f;
    }

    void processChunk(
        const AudioBufferStereo& src,
        double startPos, double rate0, double rateStep,
        bool loop, int64_t loopS, int64_t loopE,
        float* outL, float* outR, int32_t numFrames,
        int mode, float amount, float horizonSec, float listeningTempo,
        float brightnessHz = 2400.0f,
        const AudioBufferStereo* stem = nullptr,
        float stemPrimaryGain = 1.0f,
        float stemResidualGain = 1.0f
    ) {
        const float amt = std::clamp(amount, 0.0f, 1.0f);
        if (mode == static_cast<int>(FutureMode::OFF) || amt <= 1e-4f || numFrames <= 0 || src.empty()) {
            return;
        }

        if (std::abs(brightnessHz - lastBrightnessHz_) > 0.5f) {
            updateBrightness(brightnessHz);
        }

        const bool doShadow = (mode == static_cast<int>(FutureMode::SHADOW) || mode == static_cast<int>(FutureMode::BOTH));
        const bool doBreath = (mode == static_cast<int>(FutureMode::BREATH) || mode == static_cast<int>(FutureMode::BOTH));
        const int64_t total = src.frames();
        const int64_t effLoopE = std::min(loopE, total);
        const int64_t loopLen = std::max<int64_t>(1, effLoopE - loopS);
        const float* srcL = src.left.data();
        const float* srcR = src.right.data();
        const bool mixStem = (stem != nullptr && stem->frames() == total &&
                              (std::abs(stemPrimaryGain - 1.0f) > 1e-4f || std::abs(stemResidualGain - 1.0f) > 1e-4f));
        const float* stL = mixStem ? stem->left.data() : nullptr;
        const float* stR = mixStem ? stem->right.data() : nullptr;
        const float gR = stemResidualGain;
        const float gDiff = stemPrimaryGain - stemResidualGain;

        static constexpr float kTapU[kShadowTaps] = {
            0.067f, 0.113f, 0.171f, 0.239f, 0.317f, 0.409f,
            0.503f, 0.607f, 0.709f, 0.811f, 0.907f, 0.991f
        };
        static constexpr float kTapW[kShadowTaps] = {
            0.220f, 0.188f, 0.157f, 0.128f, 0.102f, 0.079f,
            0.060f, 0.044f, 0.032f, 0.023f, 0.017f, 0.012f
        };
        constexpr float kNorm = 0.94f;

        const double tempoScale = std::clamp(static_cast<double>(listeningTempo), 0.25, 3.0);
        const double horizonFramesBase = std::max(8.0, static_cast<double>(horizonSec) * sr_ * tempoScale);
        const float shadowMix = amt * 0.95f * kNorm;
        const float dryScale = doShadow ? (1.0f - 0.24f * amt) : 1.0f;

        double pos = startPos;
        double rate = rate0;

        auto readAt = [&](const float* buf, const float* sbuf, int64_t idx) -> float {
            float v = buf[static_cast<size_t>(idx)];
            return mixStem ? (v * gR + sbuf[static_cast<size_t>(idx)] * gDiff) : v;
        };
        auto sampleLin = [&](const float* buf, const float* sbuf, double p) -> float {
            if (loop) {
                while (p >= static_cast<double>(effLoopE)) p -= static_cast<double>(loopLen);
            }
            if (p < 0.0 || p >= static_cast<double>(total - 1)) return 0.0f;
            int64_t i0 = static_cast<int64_t>(p);
            float f = static_cast<float>(p - static_cast<double>(i0));
            float v0 = readAt(buf, sbuf, i0);
            float v1 = readAt(buf, sbuf, i0 + 1);
            return v0 + (v1 - v0) * f;
        };

        float targetBreath = 1.0f;
        if (doBreath) {
            float curPk = 0.0f;
            for (int32_t i = 0; i < numFrames; i += 4) {
                curPk = std::max(curPk, std::max(std::abs(outL[i]), std::abs(outR[i])));
            }
            float cc = (curPk > curEnv_) ? curAtk_ : curRel_;
            float blockCc = std::pow(cc, static_cast<float>(numFrames));
            curEnv_ = curPk + blockCc * (curEnv_ - curPk);

            const double breathSpan = std::clamp(horizonFramesBase * 0.65, 32.0, sr_ * 1.2);
            float futWeighted = 0.0f;
            constexpr int kProbes = 12;
            for (int k = 1; k <= kProbes; ++k) {
                float u = static_cast<float>(k) / static_cast<float>(kProbes);
                double fp = pos + std::max(1.0, static_cast<double>(u) * breathSpan);
                int64_t fi = static_cast<int64_t>(fp);
                if (loop && fi >= effLoopE) fi = loopS + ((fi - loopS) % loopLen);
                if (fi >= 0 && fi < total) {
                    float m = std::max(std::abs(readAt(srcL, stL, fi)), std::abs(readAt(srcR, stR, fi)));
                    float w = 0.30f + 0.70f * (1.0f - u);
                    futWeighted = std::max(futWeighted, m * w);
                }
            }
            float fc = (futWeighted > futEnv_) ? breathAtk_ : breathRel_;
            float blockFc = std::pow(fc, static_cast<float>(numFrames));
            futEnv_ = futWeighted + blockFc * (futEnv_ - futWeighted);

            if (futEnv_ > curEnv_ * 1.05f + 0.008f) {
                float excess = (futEnv_ - curEnv_) / (futEnv_ + 0.04f);
                float dip = std::clamp(excess * 1.35f, 0.0f, 1.0f) * amt;
                targetBreath = std::clamp(1.0f - 0.86f * dip, 0.12f, 1.0f);
            }
        }

        const float bCoeff = (targetBreath < breathGain_) ? breathAtk_ : breathRel_;

        for (int32_t i = 0; i < numFrames; ++i) {
            if (loop && pos >= static_cast<double>(effLoopE)) pos = static_cast<double>(loopS);
            float l = outL[i];
            float r = outR[i];

            if (doBreath) {
                breathGain_ = targetBreath + bCoeff * (breathGain_ - targetBreath);
                l *= breathGain_;
                r *= breathGain_;
            }

            if (doShadow) {
                const double hFrames = std::max(8.0, horizonFramesBase * (rate0 != 1.0 ? std::clamp(rate, 0.2, 3.5) / tempoScale : 1.0));
                float sumL = 0.0f;
                float sumR = 0.0f;
                for (int t = 0; t < kShadowTaps; ++t) {
                    double off = std::max(1.0, static_cast<double>(kTapU[t]) * hFrames);
                    double offR = off * ((t & 1) ? 1.031 : 0.969);
                    float w = (t & 1) ? -kTapW[t] : kTapW[t];
                    sumL += sampleLin(srcL, stL, pos + off) * w;
                    sumR += sampleLin(srcR, stR, pos + offR) * w;
                }
                lpStateL_ += (sumL - lpStateL_) * lpCoeff_;
                lpStateR_ += (sumR - lpStateR_) * lpCoeff_;
                float dL = runAllpass(apL_[0], apIdxL_[0], lpStateL_, 0.58f);
                dL = runAllpass(apL_[1], apIdxL_[1], dL, 0.52f);
                float dR = runAllpass(apR_[0], apIdxR_[0], lpStateR_, 0.58f);
                dR = runAllpass(apR_[1], apIdxR_[1], dR, 0.52f);
                l = l * dryScale + dL * shadowMix;
                r = r * dryScale + dR * shadowMix;
            }

            outL[i] = l;
            outR[i] = r;
            pos += rate;
            rate += rateStep;
        }
    }

private:
    void updateBrightness(float brightnessHz) {
        constexpr double kTwoPi = 6.28318530717958647692;
        double fc = std::clamp(static_cast<double>(brightnessHz), 200.0, sr_ * 0.45);
        lpCoeff_ = static_cast<float>(1.0 - std::exp(-kTwoPi * fc / sr_));
        lastBrightnessHz_ = brightnessHz;
    }

    static inline float runAllpass(std::vector<float>& buf, size_t& idx, float in, float g) {
        float delayed = buf[idx];
        float out = -in * g + delayed;
        buf[idx] = in + delayed * g;
        if (++idx >= buf.size()) idx = 0;
        return out;
    }

    double sr_ = 48000.0;
    float lastBrightnessHz_ = -1.0f;
    float lpCoeff_ = 0.25f;
    float lpStateL_ = 0.0f, lpStateR_ = 0.0f;
    std::vector<float> apL_[2], apR_[2];
    size_t apIdxL_[2]{}, apIdxR_[2]{};
    float curAtk_ = 0.99f, curRel_ = 0.999f;
    float breathAtk_ = 0.99f, breathRel_ = 0.99f;
    float curEnv_ = 0.0f, futEnv_ = 0.0f, breathGain_ = 1.0f;
};

// ---------------- Lock-Free 64-Band Log Spectrum Analyzer ----------------
class SpectrumAnalyzer {
public:
    static constexpr int kFftSize = 1024;
    static constexpr int kHalf = kFftSize / 2;

    SpectrumAnalyzer() {
        for (auto& b : bands_) b.store(0.0f, std::memory_order_relaxed);
    }

    void prepare(int sampleRate) {
        const double sr = static_cast<double>(std::max(8000, sampleRate));
        constexpr double kTwoPi = 6.28318530717958647692;
        for (int i = 0; i < kFftSize; ++i) {
            window_[i] = static_cast<float>(0.5 * (1.0 - std::cos(kTwoPi * i / kFftSize)));
        }
        for (int i = 0; i < kFftSize; ++i) {
            int r = 0;
            for (int b = 0; b < 10; ++b) r = (r << 1) | ((i >> b) & 1);
            bitRev_[i] = r;
        }
        for (int i = 0; i < kHalf; ++i) {
            double ang = -kTwoPi * i / kFftSize;
            twRe_[i] = static_cast<float>(std::cos(ang));
            twIm_[i] = static_cast<float>(std::sin(ang));
        }

        const double fMin = 20.0;
        const double fMax = std::min(20000.0, sr * 0.49);
        const double logMin = std::log(fMin);
        const double logSpan = std::log(fMax) - logMin;
        for (int b = 0; b < kSpectrumBands; ++b) {
            double u0 = static_cast<double>(b) / static_cast<double>(kSpectrumBands);
            double u1 = static_cast<double>(b + 1) / static_cast<double>(kSpectrumBands);
            double f0 = std::exp(logMin + u0 * logSpan);
            double f1 = std::exp(logMin + u1 * logSpan);
            int k0 = std::clamp(static_cast<int>(std::floor(f0 * kFftSize / sr)), 1, kHalf);
            int k1 = std::clamp(static_cast<int>(std::ceil(f1 * kFftSize / sr)), k0, kHalf);
            binStart_[b] = k0;
            binEnd_[b] = k1;
        }
        reset();
    }

    void reset() {
        writePos_ = 0;
        for (int b = 0; b < kSpectrumBands; ++b) {
            smoothed_[b] = 0.0f;
            bands_[b].store(0.0f, std::memory_order_relaxed);
        }
    }

    void pushBlock(const float* l, const float* r, int32_t numFrames) {
        for (int32_t i = 0; i < numFrames; ++i) {
            inBuf_[writePos_++] = 0.5f * (l[i] + r[i]);
            if (writePos_ >= kFftSize) {
                compute();
                writePos_ = 0;
            }
        }
    }

    void readBands(float* outDst) const {
        for (int b = 0; b < kSpectrumBands; ++b) {
            outDst[b] = bands_[b].load(std::memory_order_relaxed);
        }
    }

private:
    void compute() {
        for (int i = 0; i < kFftSize; ++i) {
            re_[i] = inBuf_[i] * window_[i];
            im_[i] = 0.0f;
        }
        for (int i = 0; i < kFftSize; ++i) {
            int j = bitRev_[i];
            if (j > i) {
                std::swap(re_[i], re_[j]);
                std::swap(im_[i], im_[j]);
            }
        }
        for (int len = 2; len <= kFftSize; len <<= 1) {
            int halfLen = len >> 1;
            int step = kFftSize / len;
            for (int i = 0; i < kFftSize; i += len) {
                int twIdx = 0;
                for (int j = 0; j < halfLen; ++j) {
                    float wr = twRe_[twIdx];
                    float wi = twIm_[twIdx];
                    twIdx += step;
                    int u = i + j;
                    int v = u + halfLen;
                    float tr = re_[v] * wr - im_[v] * wi;
                    float ti = re_[v] * wi + im_[v] * wr;
                    re_[v] = re_[u] - tr;
                    im_[v] = im_[u] - ti;
                    re_[u] += tr;
                    im_[u] += ti;
                }
            }
        }

        // Normalize for Hann-windowed real FFT (~0.25 * N peak for unit sine)
        constexpr float kNorm = 4.0f / static_cast<float>(kFftSize);
        for (int b = 0; b < kSpectrumBands; ++b) {
            float peak = 0.0f;
            for (int k = binStart_[b]; k <= binEnd_[b]; ++k) {
                float m = std::sqrt(re_[k] * re_[k] + im_[k] * im_[k]) * kNorm;
                if (m > peak) peak = m;
            }
            // Mild perceptual tilt (+3 dB/oct) so highs stay readable beside heavy bass
            float db = 20.0f * std::log10(peak + 1e-6f) + (static_cast<float>(b) / static_cast<float>(kSpectrumBands)) * 12.0f;
            float norm = std::clamp((db + 68.0f) / 64.0f, 0.0f, 1.0f);
            float prev = smoothed_[b];
            float coeff = (norm > prev) ? 0.65f : 0.24f;
            float next = prev + (norm - prev) * coeff;
            smoothed_[b] = next;
            bands_[b].store(next, std::memory_order_relaxed);
        }
    }

    float inBuf_[kFftSize]{};
    float window_[kFftSize]{};
    float re_[kFftSize]{};
    float im_[kFftSize]{};
    float twRe_[kHalf]{};
    float twIm_[kHalf]{};
    int bitRev_[kFftSize]{};
    int binStart_[kSpectrumBands]{};
    int binEnd_[kSpectrumBands]{};
    float smoothed_[kSpectrumBands]{};
    std::atomic<float> bands_[kSpectrumBands]{};
    int writePos_ = 0;
};
