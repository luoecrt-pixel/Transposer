#pragma once

#include "DspTypes.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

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

        // Peak-guided spectral warping: keeps sinusoidal lobes intact when stretching/compressing
        for (int k = 1; k < kHalf; ++k) {
            float mag = anaMag_[k];
            if (mag <= 1e-8f) continue;
            float ratio = currentRatio_[k];
            float newFreq = anaFreq_[k] * ratio;
            if (newFreq <= 5.0f || newFreq >= nyquist_ - 5.0f) continue;

            // Find local peak in immediate neighborhood [k-1..k+1] to keep side-lobes together
            int kPeak = k;
            if (anaMag_[k - 1] > anaMag_[kPeak]) kPeak = k - 1;
            if (anaMag_[k + 1] > anaMag_[kPeak]) kPeak = k + 1;
            float peakRatio = currentRatio_[kPeak];
            int delta = static_cast<int>(std::lround(static_cast<float>(kPeak) * (peakRatio - 1.0f)));
            int kOut = k + delta;
            if (kOut < 1 || kOut >= kHalf) continue;

            synPow_[kOut] += mag;
            if (mag > synPeak_[kOut]) {
                synPeak_[kOut] = mag;
                synFreq_[kOut] = newFreq;
                synSrcPhase_[kOut] = anaPhase_[k];
            }
        }

        re[0] = im[0] = 0.0f;
        re[kHalf] = im[kHalf] = 0.0f;
        float* sumPh = sumPhase_[c].data();
        float* prevPk = prevSynPeak_[c].data();

        for (int j = 1; j < kHalf; ++j) {
            float pk = synPeak_[j];
            if (pk > 1e-8f) {
                float mag = synPow_[j];
                float ph = (prevPk[j] <= 1e-7f)
                    ? synSrcPhase_[j]
                    : wrapPi(sumPh[j] + twoPiHopOverSr_ * synFreq_[j]);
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
    std::vector<float> synPow_, synPeak_, synFreq_, synSrcPhase_;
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

// ---------------- HPSS Percussive / Beat Separator ----------------

// Enhanced stereo-linked STFT median-filter HPSS (21-frame time window ~112 ms, margin Wiener mask)
// Scales FFT size with sample rate so time/frequency resolution stays consistent up to 192 kHz.
class HpssSeparator {
public:
    static constexpr int kTimeMed = 21; // ~112 ms at 48 kHz (hop=256)
    static constexpr int kTimeHalf = kTimeMed / 2;
    static constexpr int kFreqHalf = 4; // 9-bin frequency median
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
        hop_ = fftSize_ / 4; // 75% overlap
        half_ = fftSize_ / 2;
        bins_ = half_ + 1;
        colaScale_ = 2.0f / 3.0f; // exact inverse of sum(Hann^2) at 75% overlap
        lowBinLimit_ = std::max(4, static_cast<int>(std::lround(360.0 * fftSize_ / static_cast<double>(sr))));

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
            for (int b = 0; b < bits; ++b) {
                r = (r << 1) | ((i >> b) & 1);
            }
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
            percAccum_[c].assign(static_cast<size_t>(fftSize_), 0.0f);
            percQueue_[c].assign(static_cast<size_t>(hop_), 0.0f);
            stftRe_[c].assign(static_cast<size_t>(kTimeMed * bins_), 0.0f);
            stftIm_[c].assign(static_cast<size_t>(kTimeMed * bins_), 0.0f);
        }
        magRing_.assign(static_cast<size_t>(kTimeMed * bins_), 0.0f);
        fftRe_.assign(static_cast<size_t>(fftSize_), 0.0f);
        fftIm_.assign(static_cast<size_t>(fftSize_), 0.0f);
        mask_.assign(static_cast<size_t>(bins_), 1.0f);
        percMask_.assign(static_cast<size_t>(bins_), 0.0f);
        prepared_ = true;
        reset();
    }

    void reset() {
        if (!prepared_) return;
        for (int c = 0; c < 2; ++c) {
            std::fill(inFifo_[c].begin(), inFifo_[c].end(), 0.0f);
            std::fill(outAccum_[c].begin(), outAccum_[c].end(), 0.0f);
            std::fill(outQueue_[c].begin(), outQueue_[c].end(), 0.0f);
            std::fill(percAccum_[c].begin(), percAccum_[c].end(), 0.0f);
            std::fill(percQueue_[c].begin(), percQueue_[c].end(), 0.0f);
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

    void processBlock(
        float* l, float* r, int32_t numFrames, float amount,
        float* outPercL = nullptr, float* outPercR = nullptr
    ) {
        if (!prepared_ || numFrames <= 0) return;
        const bool needPerc = (outPercL != nullptr && outPercR != nullptr);
        for (int32_t i = 0; i < numFrames; ++i) {
            inFifo_[0][static_cast<size_t>(fifoPos_)] = l[i];
            inFifo_[1][static_cast<size_t>(fifoPos_)] = r[i];
            l[i] = outQueue_[0][static_cast<size_t>(outPos_)];
            r[i] = outQueue_[1][static_cast<size_t>(outPos_)];
            if (needPerc) {
                outPercL[i] = percQueue_[0][static_cast<size_t>(outPos_)];
                outPercR[i] = percQueue_[1][static_cast<size_t>(outPos_)];
            }
            ++fifoPos_;
            ++outPos_;
            if (fifoPos_ >= fftSize_) {
                processHop(amount, needPerc);
                for (int c = 0; c < 2; ++c) {
                    std::memmove(inFifo_[c].data(), inFifo_[c].data() + hop_, static_cast<size_t>(fftSize_ - hop_) * sizeof(float));
                    std::memcpy(outQueue_[c].data(), outAccum_[c].data(), static_cast<size_t>(hop_) * sizeof(float));
                    std::memmove(outAccum_[c].data(), outAccum_[c].data() + hop_, static_cast<size_t>(fftSize_ - hop_) * sizeof(float));
                    std::memset(outAccum_[c].data() + (fftSize_ - hop_), 0, static_cast<size_t>(hop_) * sizeof(float));
                    if (needPerc) {
                        std::memcpy(percQueue_[c].data(), percAccum_[c].data(), static_cast<size_t>(hop_) * sizeof(float));
                        std::memmove(percAccum_[c].data(), percAccum_[c].data() + hop_, static_cast<size_t>(fftSize_ - hop_) * sizeof(float));
                        std::memset(percAccum_[c].data() + (fftSize_ - hop_), 0, static_cast<size_t>(hop_) * sizeof(float));
                    }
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
    void fft(float* re, float* im, bool inverse) const {
        for (int i = 0; i < fftSize_; ++i) {
            int j = bitRev_[static_cast<size_t>(i)];
            if (j > i) {
                std::swap(re[i], re[j]);
                std::swap(im[i], im[j]);
            }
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
                    re[v] = re[u] - tr;
                    im[v] = im[u] - ti;
                    re[u] += tr;
                    im[u] += ti;
                }
            }
        }
        if (inverse) {
            const float invN = 1.0f / static_cast<float>(fftSize_);
            for (int i = 0; i < fftSize_; ++i) {
                re[i] *= invN;
                im[i] *= invN;
            }
        }
    }

    void processHop(float amount, bool needPerc) {
        const size_t wOff = static_cast<size_t>(writeIdx_ * bins_);
        for (int c = 0; c < 2; ++c) {
            for (int i = 0; i < fftSize_; ++i) {
                fftRe_[static_cast<size_t>(i)] = inFifo_[c][static_cast<size_t>(i)] * window_[static_cast<size_t>(i)];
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

        const float amt = std::clamp(amount, -1.0f, 1.0f);
        const bool activeAmt = std::abs(amt) >= 1e-4f;
        if (!activeAmt && !needPerc) {
            std::fill(mask_.begin(), mask_.end(), 1.0f);
        } else {
            // Margin-based Wiener masking (p=4) protects synths/vocals from bleeding into percussion.
            // When boosting, duck harmonic body slightly so the peak limiter preserves drum punch.
            const float percGain = (amt < 0.0f)
                ? std::pow(std::max(0.0f, 1.0f + amt), 1.85f)
                : (1.0f + amt * 2.6f);
            const float harmGain = (amt < 0.0f) ? 1.0f : (1.0f - 0.58f * amt);
            const float autoComp = (amt < 0.0f) ? 1.0f : (1.0f / (1.0f + 0.55f * amt));
            const float beta = (amt < 0.0f) ? 1.25f : 1.40f;
            const float beta4 = beta * beta * beta * beta;

            float tBuf[kTimeMed];
            float fBuf[kFreqMed];
            const float* midMag = magRing_.data() + mOff;

            for (int k = 0; k < bins_; ++k) {
                for (int t = 0; t < kTimeMed; ++t) {
                    tBuf[t] = magRing_[static_cast<size_t>(t * bins_ + k)];
                }
                const int fHalf = (k < lowBinLimit_) ? 2 : kFreqHalf;
                const int fLen = fHalf * 2 + 1;
                for (int f = -fHalf; f <= fHalf; ++f) {
                    int idx = std::clamp(k + f, 0, bins_ - 1);
                    fBuf[f + fHalf] = midMag[idx];
                }
                const float h = medianN(tBuf, kTimeMed);
                const float p = medianN(fBuf, fLen);
                const float h2 = h * h;
                const float p2 = p * p;
                const float h4 = h2 * h2;
                const float p4 = p2 * p2;
                const float maskP = p4 / (p4 + h4 * beta4 + 1e-18f);
                mask_[static_cast<size_t>(k)] = activeAmt
                    ? (((1.0f - maskP) * harmGain + percGain * maskP) * autoComp)
                    : 1.0f;
                if (needPerc) percMask_[static_cast<size_t>(k)] = maskP;
            }
        }

        auto synthChannel = [&](int c, const std::vector<float>& mVec, std::vector<float>& accum) {
            const float* srcRe = stftRe_[c].data() + mOff;
            const float* srcIm = stftIm_[c].data() + mOff;
            fftRe_[0] = srcRe[0] * mVec[0];
            fftIm_[0] = 0.0f;
            for (int k = 1; k < half_; ++k) {
                float m = mVec[static_cast<size_t>(k)];
                float re = srcRe[k] * m;
                float im = srcIm[k] * m;
                fftRe_[static_cast<size_t>(k)] = re;
                fftIm_[static_cast<size_t>(k)] = im;
                fftRe_[static_cast<size_t>(fftSize_ - k)] = re;
                fftIm_[static_cast<size_t>(fftSize_ - k)] = -im;
            }
            fftRe_[static_cast<size_t>(half_)] = srcRe[half_] * mVec[static_cast<size_t>(half_)];
            fftIm_[static_cast<size_t>(half_)] = 0.0f;

            fft(fftRe_.data(), fftIm_.data(), true);
            float* acc = accum.data();
            for (int i = 0; i < fftSize_; ++i) {
                acc[i] += fftRe_[static_cast<size_t>(i)] * window_[static_cast<size_t>(i)] * colaScale_;
            }
        };

        for (int c = 0; c < 2; ++c) {
            synthChannel(c, mask_, outAccum_[c]);
            if (needPerc) synthChannel(c, percMask_, percAccum_[c]);
        }
    }

    bool prepared_ = false;
    int fftSize_ = 1024;
    int hop_ = 256;
    int half_ = 512;
    int bins_ = 513;
    int lowBinLimit_ = 8;
    float colaScale_ = 2.0f / 3.0f;

    std::vector<float> window_, twRe_, twIm_, fftRe_, fftIm_, mask_, percMask_, magRing_;
    std::vector<int> bitRev_;
    std::vector<float> inFifo_[2], outAccum_[2], outQueue_[2];
    std::vector<float> percAccum_[2], percQueue_[2];
    std::vector<float> stftRe_[2], stftIm_[2];
    int fifoPos_ = 0;
    int outPos_ = 0;
    int writeIdx_ = 0;
};

// ---------------- TrackMap (Single-Pass Global Structural Analysis) ----------------
// Computed once on load (or offline render). Captures phrase-scale structure (0.125s+ grid):
//  - RMS, sub-bass (<120 Hz) RMS, spectral tonality, 12-bin chroma
//  - Symmetric structural novelty (2s past vs 2s future window) & phrase boundaries
//  - Sparse self-similarity links (most similar past moment >= 4.5s earlier, preferring earlier sections)
//  - Sparse onset-refined causal hole points (~1-2 per 30s)
//  - Per-section stable harmonic modal profiles (8 frequencies) for Body Inversion
class TrackMap {
public:
    static constexpr int kModes = 8;
    static constexpr int kFftSize = 2048;
    static constexpr int kHalf = kFftSize / 2;
    static constexpr int kSpecBins = 160; // log-spaced 60 Hz .. 5500 Hz

    struct SectionProfile {
        int64_t startFrame = 0;
        int64_t endFrame = 0;
        float meanRms = 0.0f;
        float chroma[12]{};
        float modeFreq[kModes]{};
        float modeWeight[kModes]{};
        int modeCount = 0;
        int contrastSection = 0;
    };

    struct FrameInfo {
        int64_t centerFrame = 0;
        float rms = 0.0f;
        float subRms = 0.0f;
        float tonality = 0.0f;
        float chroma[12]{};
        float novelty = 0.0f;
        int64_t pastMatchFrame = -1;
        float pastSim = 0.0f;
        int64_t nextBoundaryFrame = -1;
        float boundaryStrength = 0.0f;
        int sectionId = 0;
    };

    void clear() {
        frames_.clear();
        sections_.clear();
        causalHoles_.clear();
        boundaries_.clear();
        sampleRate_ = 0;
        totalFrames_ = 0;
        hopFrames_ = 1;
        climaxSection_ = 0;
        ready_ = false;
    }

    bool isReady() const { return ready_ && !frames_.empty(); }
    int sampleRate() const { return sampleRate_; }
    int64_t totalFrames() const { return totalFrames_; }
    int climaxSection() const { return climaxSection_; }
    int sectionCount() const { return static_cast<int>(sections_.size()); }
    int holeCount() const { return static_cast<int>(causalHoles_.size()); }
    int boundaryCount() const { return static_cast<int>(boundaries_.size()); }
    const std::vector<int64_t>& causalHoles() const { return causalHoles_; }

    const FrameInfo* queryFrame(int64_t samplePos) const {
        if (!ready_ || frames_.empty()) return nullptr;
        int64_t idx = std::clamp<int64_t>(samplePos / hopFrames_, 0, static_cast<int64_t>(frames_.size()) - 1);
        return &frames_[static_cast<size_t>(idx)];
    }

    int resolveBodySection(int currentSection, int bodyMode) const {
        const int n = static_cast<int>(sections_.size());
        if (n <= 0) return -1;
        if (n == 1) return 0;
        const int cur = std::clamp(currentSection, 0, n - 1);
        switch (static_cast<BodyMode>(bodyMode)) {
            case BodyMode::CLIMAX:
                return (cur == climaxSection_) ? sections_[static_cast<size_t>(cur)].contrastSection : climaxSection_;
            case BodyMode::CONTRAST:
                return sections_[static_cast<size_t>(cur)].contrastSection;
            case BodyMode::PAST:
                return (cur > 0) ? (cur - 1) : (n - 1);
            case BodyMode::OFF:
            default:
                return -1;
        }
    }

    const SectionProfile* section(int id) const {
        if (id < 0 || id >= static_cast<int>(sections_.size())) return nullptr;
        return &sections_[static_cast<size_t>(id)];
    }

    void analyze(const AudioBufferStereo& src) {
        clear();
        if (src.empty() || src.sampleRate <= 0) return;

        sampleRate_ = src.sampleRate;
        totalFrames_ = src.frames();
        const double durationSec = static_cast<double>(totalFrames_) / static_cast<double>(sampleRate_);
        if (durationSec < 0.25) return;

        const int decim = std::max(1, sampleRate_ / 48000);
        const double effSr = static_cast<double>(sampleRate_) / static_cast<double>(decim);
        const double hopSec = std::max(0.125, durationSec / 2200.0);
        hopFrames_ = std::max<int64_t>(256, static_cast<int64_t>(std::llround(hopSec * static_cast<double>(sampleRate_))));
        const int numFrames = std::max(1, static_cast<int>((totalFrames_ + hopFrames_ - 1) / hopFrames_));

        frames_.resize(static_cast<size_t>(numFrames));
        std::vector<float> logSpec(static_cast<size_t>(numFrames * kSpecBins), 0.0f);

        constexpr double kTwoPi = 6.28318530717958647692;
        float win[kFftSize];
        for (int i = 0; i < kFftSize; ++i) {
            win[i] = static_cast<float>(0.5 * (1.0 - std::cos(kTwoPi * static_cast<double>(i) / static_cast<double>(kFftSize))));
        }
        int bitRev[kFftSize];
        for (int i = 0; i < kFftSize; ++i) {
            int r = 0;
            for (int b = 0; b < 11; ++b) r = (r << 1) | ((i >> b) & 1);
            bitRev[i] = r;
        }
        float twRe[kHalf], twIm[kHalf];
        for (int i = 0; i < kHalf; ++i) {
            double ang = -kTwoPi * static_cast<double>(i) / static_cast<double>(kFftSize);
            twRe[i] = static_cast<float>(std::cos(ang));
            twIm[i] = static_cast<float>(std::sin(ang));
        }

        const double binHz = effSr / static_cast<double>(kFftSize);
        const double logMin = std::log(60.0);
        const double logSpan = std::log(5500.0) - logMin;
        int binChroma[kHalf + 1];
        int binLogIdx[kHalf + 1];
        for (int k = 0; k <= kHalf; ++k) {
            double f = static_cast<double>(k) * binHz;
            if (f >= 65.0 && f <= 3200.0) {
                double midi = 69.0 + 12.0 * std::log2(f / 440.0);
                int pc = static_cast<int>(std::llround(midi)) % 12;
                if (pc < 0) pc += 12;
                binChroma[k] = pc;
            } else {
                binChroma[k] = -1;
            }
            if (f >= 60.0 && f <= 5500.0) {
                int li = static_cast<int>(std::floor((std::log(f) - logMin) / logSpan * kSpecBins));
                binLogIdx[k] = std::clamp(li, 0, kSpecBins - 1);
            } else {
                binLogIdx[k] = -1;
            }
        }
        const int subEnd = std::clamp(static_cast<int>(std::ceil(120.0 / binHz)), 1, kHalf);
        const int flatEnd = std::clamp(static_cast<int>(std::ceil(6000.0 / binHz)), subEnd + 1, kHalf);

        const float* srcL = src.left.data();
        const float* srcR = src.right.data();
        float re[kFftSize], im[kFftSize];
        double sumGlobalRms = 0.0;
        double sumGlobalSub = 0.0;

        for (int fi = 0; fi < numFrames; ++fi) {
            const int64_t center = std::min<int64_t>(totalFrames_ - 1, static_cast<int64_t>(fi) * hopFrames_ + hopFrames_ / 2);
            const int64_t start = center - static_cast<int64_t>(kHalf) * decim;
            double sqSum = 0.0;
            for (int i = 0; i < kFftSize; ++i) {
                int64_t base = start + static_cast<int64_t>(i) * decim;
                float mono = 0.0f;
                if (decim == 1) {
                    if (base >= 0 && base < totalFrames_) {
                        mono = 0.5f * (srcL[static_cast<size_t>(base)] + srcR[static_cast<size_t>(base)]);
                    }
                } else {
                    float acc = 0.0f;
                    int cnt = 0;
                    for (int d = 0; d < decim; ++d) {
                        int64_t p = base + d;
                        if (p >= 0 && p < totalFrames_) {
                            acc += 0.5f * (srcL[static_cast<size_t>(p)] + srcR[static_cast<size_t>(p)]);
                            ++cnt;
                        }
                    }
                    if (cnt > 0) mono = acc / static_cast<float>(cnt);
                }
                sqSum += static_cast<double>(mono) * static_cast<double>(mono);
                re[i] = mono * win[i];
                im[i] = 0.0f;
            }

            for (int i = 0; i < kFftSize; ++i) {
                int j = bitRev[i];
                if (j > i) { std::swap(re[i], re[j]); std::swap(im[i], im[j]); }
            }
            for (int len = 2; len <= kFftSize; len <<= 1) {
                int halfLen = len >> 1;
                int step = kFftSize / len;
                for (int i = 0; i < kFftSize; i += len) {
                    int twIdx = 0;
                    for (int j = 0; j < halfLen; ++j) {
                        float wr = twRe[twIdx];
                        float wi = twIm[twIdx];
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

            FrameInfo& f = frames_[static_cast<size_t>(fi)];
            f.centerFrame = center;
            f.rms = static_cast<float>(std::sqrt(sqSum / static_cast<double>(kFftSize)));

            double subSq = 0.0;
            double arith = 0.0;
            double logGeo = 0.0;
            int flatCnt = 0;
            float* spRow = logSpec.data() + static_cast<size_t>(fi * kSpecBins);

            for (int k = 1; k <= kHalf; ++k) {
                float pwr = re[k] * re[k] + im[k] * im[k];
                float mag = std::sqrt(pwr);
                if (k <= subEnd) subSq += static_cast<double>(pwr);
                if (k > subEnd && k <= flatEnd) {
                    arith += static_cast<double>(mag);
                    logGeo += std::log(static_cast<double>(mag) + 1e-10);
                    ++flatCnt;
                }
                int pc = binChroma[k];
                if (pc >= 0) f.chroma[pc] += mag;
                int li = binLogIdx[k];
                if (li >= 0) spRow[li] = std::max(spRow[li], mag);
            }

            f.subRms = static_cast<float>(std::sqrt(subSq) * (2.0 / static_cast<double>(kFftSize)));
            double flat = (flatCnt > 0 && arith > 1e-10)
                ? std::exp(logGeo / static_cast<double>(flatCnt)) / (arith / static_cast<double>(flatCnt))
                : 1.0;
            f.tonality = std::clamp(1.0f - static_cast<float>(flat), 0.0f, 1.0f);

            float cNorm = 0.0f;
            for (int c = 0; c < 12; ++c) cNorm += f.chroma[c] * f.chroma[c];
            if (cNorm > 1e-12f) {
                float inv = 1.0f / std::sqrt(cNorm);
                for (int c = 0; c < 12; ++c) f.chroma[c] *= inv;
            }

            sumGlobalRms += f.rms;
            sumGlobalSub += f.subRms;
        }

        const float globalRms = static_cast<float>(sumGlobalRms / std::max(1, numFrames));
        const float globalSub = static_cast<float>(sumGlobalSub / std::max(1, numFrames));

        // 2. Symmetric structural novelty (past ~2.0s vs future ~2.0s window)
        const int halfW = std::clamp(static_cast<int>(std::llround(2.0 / hopSec)), 3, 24);
        std::vector<float> subJump(static_cast<size_t>(numFrames), 0.0f);
        double novSum = 0.0;
        double novSq = 0.0;
        for (int i = 0; i < numFrames; ++i) {
            float cPast[12]{}, cFut[12]{};
            float rPast = 0.0f, rFut = 0.0f, sPast = 0.0f, sFut = 0.0f;
            int nPast = 0, nFut = 0;
            for (int j = std::max(0, i - halfW); j < i; ++j) {
                const FrameInfo& fr = frames_[static_cast<size_t>(j)];
                for (int c = 0; c < 12; ++c) cPast[c] += fr.chroma[c] * (0.25f + 0.75f * fr.tonality);
                rPast += fr.rms;
                sPast += fr.subRms;
                ++nPast;
            }
            for (int j = i + 1; j <= std::min(numFrames - 1, i + halfW); ++j) {
                const FrameInfo& fr = frames_[static_cast<size_t>(j)];
                for (int c = 0; c < 12; ++c) cFut[c] += fr.chroma[c] * (0.25f + 0.75f * fr.tonality);
                rFut += fr.rms;
                sFut += fr.subRms;
                ++nFut;
            }
            if (nPast == 0 || nFut == 0) {
                frames_[static_cast<size_t>(i)].novelty = 0.0f;
                continue;
            }
            rPast /= static_cast<float>(nPast);
            rFut /= static_cast<float>(nFut);
            sPast /= static_cast<float>(nPast);
            sFut /= static_cast<float>(nFut);

            float cDist = std::clamp(1.0f - cosine12(cPast, cFut), 0.0f, 1.0f);
            float eSym = std::clamp(std::abs(rFut - rPast) / (std::max(rPast, rFut) + globalRms * 0.25f + 1e-6f), 0.0f, 1.0f);
            float sJ = std::clamp((sFut - sPast) / (sPast + globalSub * 0.30f + 1e-6f), 0.0f, 2.0f);
            subJump[static_cast<size_t>(i)] = sJ;

            float nov = 0.55f * cDist + 0.30f * eSym + 0.15f * std::min(1.0f, sJ * 0.5f);
            frames_[static_cast<size_t>(i)].novelty = nov;
            novSum += nov;
            novSq += static_cast<double>(nov) * static_cast<double>(nov);
        }

        const float novMean = static_cast<float>(novSum / std::max(1, numFrames));
        const float novVar = std::max(0.0f, static_cast<float>(novSq / std::max(1, numFrames)) - novMean * novMean);
        const float novStd = std::sqrt(novVar);

        // 3. Pick major phrase boundaries (skip on flat unstructured drone/noise)
        struct Cand { int idx; float val; };
        std::vector<Cand> cands;
        const float bThresh = std::max(0.14f, novMean + 1.05f * novStd);
        const int edgeSkip = std::max(2, static_cast<int>(std::llround(2.0 / hopSec)));
        if (novStd >= 0.015f) {
            for (int i = edgeSkip; i < numFrames - edgeSkip; ++i) {
                float v = frames_[static_cast<size_t>(i)].novelty;
                if (v < bThresh) continue;
                if (v >= frames_[static_cast<size_t>(i - 1)].novelty &&
                    v > frames_[static_cast<size_t>(i + 1)].novelty) {
                    cands.push_back({ i, v });
                }
            }
        }
        std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.val > b.val; });

        const int minSecGap = std::max(4, static_cast<int>(std::llround(std::clamp(durationSec / 8.0, 5.0, 14.0) / hopSec)));
        const int maxBounds = 10;
        std::vector<int> boundIdx;
        for (const auto& c : cands) {
            if (static_cast<int>(boundIdx.size()) >= maxBounds) break;
            bool farEnough = true;
            for (int b : boundIdx) {
                if (std::abs(c.idx - b) < minSecGap) { farEnough = false; break; }
            }
            if (farEnough) boundIdx.push_back(c.idx);
        }
        std::sort(boundIdx.begin(), boundIdx.end());

        float maxNov = bThresh;
        for (int b : boundIdx) maxNov = std::max(maxNov, frames_[static_cast<size_t>(b)].novelty);
        boundaries_.reserve(boundIdx.size());
        for (int b : boundIdx) {
            boundaries_.push_back(frames_[static_cast<size_t>(b)].centerFrame);
        }

        size_t bPtr = 0;
        for (int i = 0; i < numFrames; ++i) {
            int64_t pos = frames_[static_cast<size_t>(i)].centerFrame;
            while (bPtr < boundIdx.size() && frames_[static_cast<size_t>(boundIdx[bPtr])].centerFrame <= pos) {
                ++bPtr;
            }
            if (bPtr < boundIdx.size()) {
                int bi = boundIdx[bPtr];
                frames_[static_cast<size_t>(i)].nextBoundaryFrame = frames_[static_cast<size_t>(bi)].centerFrame;
                frames_[static_cast<size_t>(i)].boundaryStrength = std::clamp(
                    frames_[static_cast<size_t>(bi)].novelty / std::max(1e-4f, maxNov), 0.2f, 1.0f
                );
            }
        }

        // 4. Build per-section stable modal profiles (8 frequencies)
        std::vector<int> secStarts;
        secStarts.push_back(0);
        for (int b : boundIdx) secStarts.push_back(b);
        secStarts.push_back(numFrames);

        const int numSecs = static_cast<int>(secStarts.size()) - 1;
        sections_.resize(static_cast<size_t>(numSecs));
        float bestRms = -1.0f;
        climaxSection_ = 0;

        for (int s = 0; s < numSecs; ++s) {
            int i0 = secStarts[static_cast<size_t>(s)];
            int i1 = secStarts[static_cast<size_t>(s + 1)];
            SectionProfile& sp = sections_[static_cast<size_t>(s)];
            sp.startFrame = frames_[static_cast<size_t>(i0)].centerFrame;
            sp.endFrame = (i1 < numFrames) ? frames_[static_cast<size_t>(i1)].centerFrame : totalFrames_;

            float avgSpec[kSpecBins]{};
            double rmsAcc = 0.0;
            for (int i = i0; i < i1; ++i) {
                frames_[static_cast<size_t>(i)].sectionId = s;
                const FrameInfo& fr = frames_[static_cast<size_t>(i)];
                rmsAcc += fr.rms;
                float tw = 0.20f + 0.80f * fr.tonality;
                for (int c = 0; c < 12; ++c) sp.chroma[c] += fr.chroma[c] * tw;
                const float* row = logSpec.data() + static_cast<size_t>(i * kSpecBins);
                for (int b = 0; b < kSpecBins; ++b) avgSpec[b] += row[b] * tw;
            }
            int cnt = std::max(1, i1 - i0);
            sp.meanRms = static_cast<float>(rmsAcc / static_cast<double>(cnt));
            if (sp.meanRms > bestRms) { bestRms = sp.meanRms; climaxSection_ = s; }

            std::vector<Cand> pks;
            for (int b = 1; b < kSpecBins - 1; ++b) {
                float v = avgSpec[b];
                if (v <= 1e-8f) continue;
                if (v >= avgSpec[b - 1] && v > avgSpec[b + 1]) {
                    float u = static_cast<float>(b) / static_cast<float>(kSpecBins);
                    float percW = 0.65f + 0.70f * std::sin(u * 3.14159265f);
                    pks.push_back({ b, v * percW });
                }
            }
            std::sort(pks.begin(), pks.end(), [](const Cand& a, const Cand& b) { return a.val > b.val; });

            int selBins[kModes]{};
            float wSumSq = 0.0f;
            for (const auto& pk : pks) {
                if (sp.modeCount >= kModes) break;
                bool ok = true;
                for (int m = 0; m < sp.modeCount; ++m) {
                    if (std::abs(pk.idx - selBins[m]) < 4) { ok = false; break; }
                }
                if (!ok) continue;
                float mL = avgSpec[pk.idx - 1];
                float mC = avgSpec[pk.idx];
                float mR = avgSpec[pk.idx + 1];
                float den = mL - 2.0f * mC + mR;
                float delta = (std::abs(den) > 1e-12f) ? std::clamp(0.5f * (mL - mR) / den, -0.5f, 0.5f) : 0.0f;
                double frac = (static_cast<double>(pk.idx) + 0.5 + static_cast<double>(delta)) / static_cast<double>(kSpecBins);
                float freq = static_cast<float>(std::exp(logMin + frac * logSpan));
                selBins[sp.modeCount] = pk.idx;
                sp.modeFreq[sp.modeCount] = std::clamp(freq, 65.0f, 5200.0f);
                sp.modeWeight[sp.modeCount] = pk.val;
                wSumSq += pk.val * pk.val;
                ++sp.modeCount;
            }
            if (wSumSq > 1e-12f) {
                float inv = 1.0f / std::sqrt(wSumSq);
                for (int m = 0; m < sp.modeCount; ++m) sp.modeWeight[m] *= inv;
            }
        }

        for (int s = 0; s < numSecs; ++s) {
            int bestOther = s;
            float lowestSim = 2.0f;
            for (int o = 0; o < numSecs; ++o) {
                if (o == s) continue;
                float sim = cosine12(sections_[static_cast<size_t>(s)].chroma, sections_[static_cast<size_t>(o)].chroma);
                if (sim < lowestSim) { lowestSim = sim; bestOther = o; }
            }
            sections_[static_cast<size_t>(s)].contrastSection = bestOther;
        }

        // 5. Sparse causal holes (~1-2 per 30s), refined to exact sharpest impact onset
        if (novStd >= 0.015f) {
            std::vector<Cand> holeCands;
            const float hThresh = std::max(0.13f, novMean + 0.95f * novStd);
            const int endSkip = std::max(2, static_cast<int>(std::llround(1.0 / hopSec)));
            for (int i = edgeSkip; i < numFrames - endSkip; ++i) {
                float score = frames_[static_cast<size_t>(i)].novelty * (0.45f + 0.55f * std::min(1.5f, subJump[static_cast<size_t>(i)]));
                if (score < hThresh) continue;
                if (frames_[static_cast<size_t>(i)].novelty >= frames_[static_cast<size_t>(i - 1)].novelty &&
                    frames_[static_cast<size_t>(i)].novelty > frames_[static_cast<size_t>(i + 1)].novelty) {
                    holeCands.push_back({ i, score });
                }
            }
            std::sort(holeCands.begin(), holeCands.end(), [](const Cand& a, const Cand& b) { return a.val > b.val; });

            const int minHoleGap = std::max(4, static_cast<int>(std::llround(12.0 / hopSec)));
            const int maxHoles = std::clamp(static_cast<int>(durationSec / 20.0) + 1, 1, 20);
            std::vector<int> chosen;
            for (const auto& hc : holeCands) {
                if (static_cast<int>(chosen.size()) >= maxHoles) break;
                bool ok = true;
                for (int prev : chosen) {
                    if (std::abs(hc.idx - prev) < minHoleGap) { ok = false; break; }
                }
                if (ok) chosen.push_back(hc.idx);
            }
            std::sort(chosen.begin(), chosen.end());
            for (int idx : chosen) {
                causalHoles_.push_back(refineOnset(src, frames_[static_cast<size_t>(idx)].centerFrame));
            }
        }

        // 6. Self-similarity links (most similar past moment >= 4.5s earlier, prefer earlier section)
        const int smW = std::clamp(static_cast<int>(std::llround(0.6 / hopSec)), 1, 8);
        std::vector<float> smChroma(static_cast<size_t>(numFrames * 12), 0.0f);
        for (int i = 0; i < numFrames; ++i) {
            float* dst = smChroma.data() + static_cast<size_t>(i * 12);
            for (int j = std::max(0, i - smW); j <= std::min(numFrames - 1, i + smW); ++j) {
                for (int c = 0; c < 12; ++c) dst[c] += frames_[static_cast<size_t>(j)].chroma[c];
            }
            float norm = 0.0f;
            for (int c = 0; c < 12; ++c) norm += dst[c] * dst[c];
            if (norm > 1e-12f) {
                float inv = 1.0f / std::sqrt(norm);
                for (int c = 0; c < 12; ++c) dst[c] *= inv;
            }
        }

        const int minPastGap = std::max(4, static_cast<int>(std::llround(4.5 / hopSec)));
        const int stride = std::max(1, numFrames / 900);
        const float quietFloor = globalRms * 0.12f;
        for (int i = minPastGap; i < numFrames; ++i) {
            if (frames_[static_cast<size_t>(i)].rms < quietFloor) continue;
            const float* ci = smChroma.data() + static_cast<size_t>(i * 12);
            float bestSim = 0.74f;
            int bestJ = -1;
            const int limit = i - minPastGap;
            for (int j = 0; j <= limit; j += stride) {
                if (frames_[static_cast<size_t>(j)].rms < quietFloor) continue;
                const float* cj = smChroma.data() + static_cast<size_t>(j * 12);
                float dot = 0.0f;
                for (int c = 0; c < 12; ++c) dot += ci[c] * cj[c];
                float bonus = (frames_[static_cast<size_t>(j)].sectionId != frames_[static_cast<size_t>(i)].sectionId) ? 0.05f : 0.0f;
                if (dot + bonus > bestSim + 1e-4f) {
                    bestSim = dot + bonus;
                    bestJ = j;
                }
            }
            if (bestJ >= 0) {
                frames_[static_cast<size_t>(i)].pastMatchFrame = frames_[static_cast<size_t>(bestJ)].centerFrame;
                frames_[static_cast<size_t>(i)].pastSim = std::clamp((bestSim - 0.74f) / 0.26f, 0.0f, 1.0f);
            }
        }

        ready_ = true;
    }

private:
    static inline float cosine12(const float a[12], const float b[12]) {
        float dot = 0.0f, na = 0.0f, nb = 0.0f;
        for (int c = 0; c < 12; ++c) {
            dot += a[c] * b[c];
            na += a[c] * a[c];
            nb += b[c] * b[c];
        }
        float den = std::sqrt(na * nb);
        return (den > 1e-10f) ? (dot / den) : 0.0f;
    }

    int64_t refineOnset(const AudioBufferStereo& src, int64_t approxFrame) const {
        const int64_t winHalf = static_cast<int64_t>(0.18 * static_cast<double>(sampleRate_));
        const int64_t step = std::max<int64_t>(16, static_cast<int64_t>(0.002 * static_cast<double>(sampleRate_)));
        const int64_t s0 = std::max<int64_t>(step, approxFrame - winHalf);
        const int64_t s1 = std::min<int64_t>(totalFrames_ - step, approxFrame + winHalf);
        float prevRms = 1e9f;
        float bestJump = -1.0f;
        int64_t bestPos = approxFrame;
        for (int64_t p = s0; p < s1; p += step) {
            double sq = 0.0;
            for (int64_t k = 0; k < step; ++k) {
                float m = 0.5f * (src.left[static_cast<size_t>(p + k)] + src.right[static_cast<size_t>(p + k)]);
                sq += static_cast<double>(m) * static_cast<double>(m);
            }
            float r = static_cast<float>(std::sqrt(sq / static_cast<double>(step)));
            float jump = r - prevRms;
            if (prevRms < 1e8f && jump > bestJump) {
                bestJump = jump;
                bestPos = p;
            }
            prevRms = r;
        }
        return bestPos;
    }

    int sampleRate_ = 0;
    int64_t totalFrames_ = 0;
    int64_t hopFrames_ = 1;
    int climaxSection_ = 0;
    bool ready_ = false;
    std::vector<FrameInfo> frames_;
    std::vector<SectionProfile> sections_;
    std::vector<int64_t> boundaries_;
    std::vector<int64_t> causalHoles_;
};

// ---------------- Time Fabric (Shadow + Memory Echo + Causal Hole) ----------------
class TimeFabric {
public:
    static constexpr int kShadowTaps = 12;

    void prepare(int sampleRate) {
        sr_ = static_cast<double>(std::max(8000, sampleRate));
        const float scale = static_cast<float>(sr_ / 48000.0);
        lastBrightnessHz_ = -1.0f;
        updateBrightness(2400.0f);

        static constexpr int kApBaseL[2] = { 173, 359 };
        static constexpr int kApBaseR[2] = { 197, 389 };
        static constexpr int kMemApL[2] = { 211, 419 };
        static constexpr int kMemApR[2] = { 239, 443 };
        for (int s = 0; s < 2; ++s) {
            apL_[s].assign(static_cast<size_t>(std::max(16, static_cast<int>(kApBaseL[s] * scale))), 0.0f);
            apR_[s].assign(static_cast<size_t>(std::max(16, static_cast<int>(kApBaseR[s] * scale))), 0.0f);
            memApL_[s].assign(static_cast<size_t>(std::max(16, static_cast<int>(kMemApL[s] * scale))), 0.0f);
            memApR_[s].assign(static_cast<size_t>(std::max(16, static_cast<int>(kMemApR[s] * scale))), 0.0f);
            apIdxL_[s] = apIdxR_[s] = memApIdxL_[s] = memApIdxR_[s] = 0;
        }

        subCrossover_.prepare(sampleRate, 120.0, 2000.0);
        holeAtk_ = static_cast<float>(std::exp(-1.0 / std::max(1.0, 0.014 * sr_)));
        holeRel_ = static_cast<float>(std::exp(-1.0 / std::max(1.0, 0.004 * sr_)));
        shadowSmooth_ = static_cast<float>(std::exp(-1.0 / std::max(1.0, 0.160 * sr_)));
        memFadeStep_ = static_cast<float>(1.0 / std::max(1.0, 1.20 * sr_));
        reset();
    }

    void reset() {
        lpStateL_ = lpStateR_ = 0.0f;
        memLpL_ = memLpR_ = 0.0f;
        for (int s = 0; s < 2; ++s) {
            std::fill(apL_[s].begin(), apL_[s].end(), 0.0f);
            std::fill(apR_[s].begin(), apR_[s].end(), 0.0f);
            std::fill(memApL_[s].begin(), memApL_[s].end(), 0.0f);
            std::fill(memApR_[s].begin(), memApR_[s].end(), 0.0f);
            apIdxL_[s] = apIdxR_[s] = memApIdxL_[s] = memApIdxR_[s] = 0;
        }
        subCrossover_.reset();
        subGain_ = 1.0f;
        shadowWeight_ = 0.35f;
        memSimSmooth_ = 0.0f;
        memActiveVoice_ = 0;
        memVoice_[0] = {};
        memVoice_[1] = {};
    }

    void processChunk(
        const AudioBufferStereo& src,
        const TrackMap* map,
        double startPos, double rate0, double rateStep,
        bool loop, int64_t loopS, int64_t loopE,
        float* outL, float* outR, int32_t numFrames,
        int mode, float amount, float horizonSec, float listeningTempo,
        float brightnessHz = 2400.0f
    ) {
        const float amt = std::clamp(amount, 0.0f, 1.0f);
        if (mode == static_cast<int>(TimeFabricMode::OFF) || amt <= 1e-4f || numFrames <= 0 || src.empty()) {
            return;
        }

        if (std::abs(brightnessHz - lastBrightnessHz_) > 0.5f) {
            updateBrightness(brightnessHz);
        }

        const bool doShadow = (mode == static_cast<int>(TimeFabricMode::SHADOW) || mode == static_cast<int>(TimeFabricMode::WEAVE));
        const bool doMemory = (mode == static_cast<int>(TimeFabricMode::MEMORY) || mode == static_cast<int>(TimeFabricMode::WEAVE));
        const bool doHole   = (mode == static_cast<int>(TimeFabricMode::HOLE)   || mode == static_cast<int>(TimeFabricMode::WEAVE));
        const bool isWeave  = (mode == static_cast<int>(TimeFabricMode::WEAVE));

        const int64_t total = src.frames();
        const int64_t effLoopE = std::min(loopE, total);
        const int64_t loopLen = std::max<int64_t>(1, effLoopE - loopS);
        const float* srcL = src.left.data();
        const float* srcR = src.right.data();
        const double tempoScale = std::clamp(static_cast<double>(listeningTempo), 0.25, 3.0);

        const TrackMap::FrameInfo* fi = (map && map->isReady()) ? map->queryFrame(static_cast<int64_t>(startPos)) : nullptr;

        float targetShadowW = 0.35f;
        if (doShadow && fi != nullptr) {
            if (fi->nextBoundaryFrame >= 0) {
                double distSec = std::max(0.0, static_cast<double>(fi->nextBoundaryFrame - static_cast<int64_t>(startPos)) / (sr_ * tempoScale));
                double sigma = std::max(0.9, static_cast<double>(horizonSec) * 2.4);
                float swell = static_cast<float>(std::exp(-(distSec * distSec) / (sigma * sigma)));
                targetShadowW = 0.32f + 0.68f * fi->boundaryStrength * swell;
            } else {
                targetShadowW = 0.25f;
            }
        }

        float targetMemSim = 0.0f;
        if (doMemory && fi != nullptr && fi->pastMatchFrame >= 0 && fi->pastSim > 0.05f) {
            targetMemSim = fi->pastSim;
            double wantedOffset = startPos - static_cast<double>(fi->pastMatchFrame);
            if (wantedOffset >= sr_ * 2.0) {
                MemVoice& curV = memVoice_[memActiveVoice_];
                if (!curV.active) {
                    curV.active = true;
                    curV.offset = wantedOffset;
                    curV.gain = 0.0f;
                } else if (std::abs(wantedOffset - curV.offset) > sr_ * 1.8) {
                    int nextIdx = 1 - memActiveVoice_;
                    memVoice_[nextIdx].active = true;
                    memVoice_[nextIdx].offset = wantedOffset;
                    memVoice_[nextIdx].gain = 0.0f;
                    memActiveVoice_ = nextIdx;
                }
            }
        }

        int64_t nextHole = -1;
        const double holeLenFrames = (0.12 + 0.06 * static_cast<double>(amt)) * sr_ * tempoScale;
        if (doHole && map && !map->causalHoles().empty()) {
            const auto& holes = map->causalHoles();
            auto it = std::lower_bound(holes.begin(), holes.end(), static_cast<int64_t>(startPos));
            if (it != holes.end()) {
                nextHole = *it;
            } else if (loop) {
                auto itL = std::lower_bound(holes.begin(), holes.end(), loopS);
                if (itL != holes.end() && *itL < effLoopE) {
                    nextHole = *itL + loopLen;
                }
            }
        }

        static constexpr float kTapU[kShadowTaps] = {
            0.067f, 0.113f, 0.171f, 0.239f, 0.317f, 0.409f,
            0.503f, 0.607f, 0.709f, 0.811f, 0.907f, 0.991f
        };
        static constexpr float kTapW[kShadowTaps] = {
            0.220f, 0.188f, 0.157f, 0.128f, 0.102f, 0.079f,
            0.060f, 0.044f, 0.032f, 0.023f, 0.017f, 0.012f
        };

        const double horizonFramesBase = std::max(8.0, static_cast<double>(horizonSec) * sr_ * tempoScale);
        const float shadowBaseMix = amt * (isWeave ? 0.68f : 0.95f) * 0.94f;
        const float memBaseMix    = amt * (isWeave ? 0.44f : 0.62f);

        auto sampleLin = [&](const float* buf, double p, bool allowLoop) -> float {
            if (allowLoop && loop) {
                while (p >= static_cast<double>(effLoopE)) p -= static_cast<double>(loopLen);
            }
            if (p < 0.0 || p >= static_cast<double>(total - 1)) return 0.0f;
            int64_t i0 = static_cast<int64_t>(p);
            float f = static_cast<float>(p - static_cast<double>(i0));
            return buf[static_cast<size_t>(i0)] + (buf[static_cast<size_t>(i0 + 1)] - buf[static_cast<size_t>(i0)]) * f;
        };

        double pos = startPos;
        double rate = rate0;

        for (int32_t i = 0; i < numFrames; ++i) {
            if (loop && pos >= static_cast<double>(effLoopE)) {
                pos = static_cast<double>(loopS);
            }
            float l = outL[i];
            float r = outR[i];

            if (doHole) {
                float targetSub = 1.0f;
                if (nextHole >= 0) {
                    double dist = static_cast<double>(nextHole) - pos;
                    if (dist > 0.0 && dist <= holeLenFrames) {
                        targetSub = std::clamp(1.0f - 0.94f * amt, 0.06f, 1.0f);
                    }
                }
                float hc = (targetSub < subGain_) ? holeAtk_ : holeRel_;
                subGain_ = targetSub + hc * (subGain_ - targetSub);

                float lL, lR, mL, mR, hL, hR;
                subCrossover_.processStereo(l, r, lL, lR, mL, mR, hL, hR);
                l = lL * subGain_ + mL + hL;
                r = lR * subGain_ + mR + hR;
            }

            float addL = 0.0f;
            float addR = 0.0f;
            float dryScale = 1.0f;

            if (doShadow) {
                shadowWeight_ = targetShadowW + shadowSmooth_ * (shadowWeight_ - targetShadowW);
                const float effMix = shadowBaseMix * shadowWeight_;
                dryScale *= (1.0f - 0.22f * amt * shadowWeight_);

                const double hFrames = std::max(8.0, horizonFramesBase * (rate0 != 1.0 ? std::clamp(rate, 0.2, 3.5) / tempoScale : 1.0));
                float sumL = 0.0f, sumR = 0.0f;
                for (int t = 0; t < kShadowTaps; ++t) {
                    double off = std::max(1.0, static_cast<double>(kTapU[t]) * hFrames);
                    double offR = off * ((t & 1) ? 1.031 : 0.969);
                    float w = (t & 1) ? -kTapW[t] : kTapW[t];
                    sumL += sampleLin(srcL, pos + off, true) * w;
                    sumR += sampleLin(srcR, pos + offR, true) * w;
                }
                lpStateL_ += (sumL - lpStateL_) * lpCoeff_;
                lpStateR_ += (sumR - lpStateR_) * lpCoeff_;
                float dL = runAllpass(apL_[0], apIdxL_[0], lpStateL_, 0.58f);
                dL = runAllpass(apL_[1], apIdxL_[1], dL, 0.52f);
                float dR = runAllpass(apR_[0], apIdxR_[0], lpStateR_, 0.58f);
                dR = runAllpass(apR_[1], apIdxR_[1], dR, 0.52f);
                addL += dL * effMix;
                addR += dR * effMix;
            }

            if (doMemory) {
                memSimSmooth_ = targetMemSim + shadowSmooth_ * (memSimSmooth_ - targetMemSim);
                float mSumL = 0.0f, mSumR = 0.0f;
                for (int v = 0; v < 2; ++v) {
                    MemVoice& mv = memVoice_[v];
                    if (!mv.active) continue;
                    if (v == memActiveVoice_ && targetMemSim > 0.05f) {
                        mv.gain = std::min(1.0f, mv.gain + memFadeStep_);
                    } else {
                        mv.gain = std::max(0.0f, mv.gain - memFadeStep_);
                        if (mv.gain <= 0.0f) { mv.active = false; continue; }
                    }
                    double mp = pos - mv.offset;
                    mSumL += sampleLin(srcL, mp, false) * mv.gain;
                    mSumR += sampleLin(srcR, mp, false) * mv.gain;
                }
                memLpL_ += (mSumL - memLpL_) * lpCoeff_;
                memLpR_ += (mSumR - memLpR_) * lpCoeff_;
                float dmL = runAllpass(memApL_[0], memApIdxL_[0], memLpL_, 0.62f);
                dmL = runAllpass(memApL_[1], memApIdxL_[1], dmL, 0.55f);
                float dmR = runAllpass(memApR_[0], memApIdxR_[0], memLpR_, 0.62f);
                dmR = runAllpass(memApR_[1], memApIdxR_[1], dmR, 0.55f);
                const float effMem = memBaseMix * (0.25f + 0.75f * memSimSmooth_);
                dryScale *= (1.0f - 0.14f * effMem);
                addL += dmL * effMem;
                addR += dmR * effMem;
            }

            outL[i] = l * dryScale + addL;
            outR[i] = r * dryScale + addR;
            pos += rate;
            rate += rateStep;
        }
    }

private:
    struct MemVoice {
        bool active = false;
        double offset = 0.0;
        float gain = 0.0f;
    };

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
    float memLpL_ = 0.0f, memLpR_ = 0.0f;
    std::vector<float> apL_[2], apR_[2], memApL_[2], memApR_[2];
    size_t apIdxL_[2]{}, apIdxR_[2]{}, memApIdxL_[2]{}, memApIdxR_[2]{};

    Lr4Crossover3Band subCrossover_;
    float holeAtk_ = 0.99f, holeRel_ = 0.99f, subGain_ = 1.0f;
    float shadowSmooth_ = 0.99f, shadowWeight_ = 0.35f;
    float memSimSmooth_ = 0.0f, memFadeStep_ = 0.00002f;
    int memActiveVoice_ = 0;
    MemVoice memVoice_[2]{};
};

// ---------------- Body Inversion (Figure / Ground + Energy Conservation) ----------------
// Uses unit-energy (constant broadband RMS) modal bandpass filters: b0 = sqrt(alpha / (1 + alpha))
// so impulse excitation stays consistent across all frequencies, Q values, and sample rates (44.1-192 kHz).
class BodyInverter {
public:
    static constexpr int kModes = TrackMap::kModes;

    void prepare(int sampleRate) {
        sr_ = std::max(8000, sampleRate);
        dryXover_.prepare(sr_, 250.0, 2500.0);
        resXover_.prepare(sr_, 250.0, 2500.0);
        const float fSr = static_cast<float>(sr_);
        envAtk_ = std::exp(-1.0f / std::max(1.0f, 0.008f * fSr));
        envRel_ = std::exp(-1.0f / std::max(1.0f, 0.110f * fSr));
        gainAtk_ = std::exp(-1.0f / std::max(1.0f, 0.006f * fSr));
        gainRel_ = std::exp(-1.0f / std::max(1.0f, 0.090f * fSr));
        bankFadeStep_ = 1.0f / std::max(1.0f, 1.00f * fSr);
        lastResonance_ = -1.0f;
        reset();
    }

    void reset() {
        dryXover_.reset();
        resXover_.reset();
        bank_[0].reset();
        bank_[1].reset();
        activeBank_ = 0;
        currentTargetSec_ = -1;
        bankExcite_[0] = 0.0f;
        bankExcite_[1] = 0.0f;
        for (int b = 0; b < 3; ++b) {
            dryE_[b] = 0.0f;
            resE_[b] = 0.0f;
            bandGain_[b] = 1.0f;
        }
    }

    void processBlock(
        float* l, float* r,
        const float* percL, const float* percR,
        int32_t numFrames,
        const TrackMap* map, int64_t trackPos,
        int bodyMode, float amount, float resonance
    ) {
        const float amt = std::clamp(amount, 0.0f, 1.0f);
        if (bodyMode == static_cast<int>(BodyMode::OFF) || amt <= 1e-4f || numFrames <= 0 || !map || !map->isReady()) {
            return;
        }
        const float resNorm = std::clamp(resonance, 0.0f, 1.0f);
        const float baseQ = 10.0f + resNorm * 38.0f; // 10 .. 48

        const TrackMap::FrameInfo* fi = map->queryFrame(trackPos);
        const int curSec = fi ? fi->sectionId : 0;
        const int targetSec = map->resolveBodySection(curSec, bodyMode);
        if (targetSec < 0) return;

        if (targetSec != currentTargetSec_) {
            const TrackMap::SectionProfile* sp = map->section(targetSec);
            if (sp && sp->modeCount > 0) {
                int nextBank = (currentTargetSec_ < 0) ? 0 : (1 - activeBank_);
                bank_[nextBank].reset();
                bank_[nextBank].tune(sr_, *sp, baseQ);
                bankExcite_[nextBank] = (currentTargetSec_ < 0) ? 1.0f : 0.0f;
                activeBank_ = nextBank;
                currentTargetSec_ = targetSec;
                lastResonance_ = resNorm;
            }
        } else if (std::abs(resNorm - lastResonance_) > 0.015f) {
            const TrackMap::SectionProfile* sp = map->section(currentTargetSec_);
            if (sp && sp->modeCount > 0) {
                bank_[activeBank_].tune(sr_, *sp, baseQ);
            }
            lastResonance_ = resNorm;
        }

        // Unit-energy modes + unit-L2 weights already transfer ~100% of percussive energy at drive=1.0
        const float drive = 0.58f + 0.26f * resNorm;

        for (int32_t i = 0; i < numFrames; ++i) {
            for (int bk = 0; bk < 2; ++bk) {
                if (bk == activeBank_) {
                    bankExcite_[bk] = std::min(1.0f, bankExcite_[bk] + bankFadeStep_);
                } else {
                    bankExcite_[bk] = std::max(0.0f, bankExcite_[bk] - bankFadeStep_);
                }
            }

            float pL = percL[i];
            float pR = percR[i];
            float rL = 0.0f, rR = 0.0f;
            for (int bk = 0; bk < 2; ++bk) {
                float ex = bankExcite_[bk];
                if (ex > 0.0f || bank_[bk].isRinging()) {
                    float oL, oR;
                    bank_[bk].process(pL * ex, pR * ex, oL, oR);
                    rL += oL;
                    rR += oR;
                }
            }
            rL *= drive * amt;
            rR *= drive * amt;

            // Gentle safety knee prevents runaway spikes if a resonant kick directly aligns with a mode
            if (std::abs(rL) > 1.25f) rL = 1.25f * std::tanh(rL / 1.25f);
            if (std::abs(rR) > 1.25f) rR = 1.25f * std::tanh(rR / 1.25f);

            float dLowL, dLowR, dMidL, dMidR, dHiL, dHiR;
            float rLowL, rLowR, rMidL, rMidR, rHiL, rHiR;
            dryXover_.processStereo(l[i], r[i], dLowL, dLowR, dMidL, dMidR, dHiL, dHiR);
            resXover_.processStereo(rL, rR, rLowL, rLowR, rMidL, rMidR, rHiL, rHiR);

            float dB[3][2] = { { dLowL, dLowR }, { dMidL, dMidR }, { dHiL, dHiR } };
            float rB[3][2] = { { rLowL, rLowR }, { rMidL, rMidR }, { rHiL, rHiR } };

            float outL = 0.0f, outR = 0.0f;
            for (int b = 0; b < 3; ++b) {
                float de = 0.5f * (dB[b][0] * dB[b][0] + dB[b][1] * dB[b][1]);
                float re = 0.5f * (rB[b][0] * rB[b][0] + rB[b][1] * rB[b][1]);
                dryE_[b] = de + ((de > dryE_[b]) ? envAtk_ : envRel_) * (dryE_[b] - de);
                resE_[b] = re + ((re > resE_[b]) ? envAtk_ : envRel_) * (resE_[b] - re);

                float targetG = 1.0f;
                if (dryE_[b] > 1e-9f && resE_[b] > 1e-10f) {
                    float ratio = std::max(0.08f, (dryE_[b] - 0.90f * resE_[b]) / (dryE_[b] + 1e-9f));
                    targetG = std::sqrt(ratio);
                }
                bandGain_[b] = targetG + ((targetG < bandGain_[b]) ? gainAtk_ : gainRel_) * (bandGain_[b] - targetG);
                outL += dB[b][0] * bandGain_[b] + rB[b][0];
                outR += dB[b][1] * bandGain_[b] + rB[b][1];
            }

            l[i] = outL;
            r[i] = outR;
        }
    }

private:
    struct ModeFilter {
        double b0 = 0.0, a1 = 0.0, a2 = 0.0;
        double x1 = 0.0, x2 = 0.0, y1 = 0.0, y2 = 0.0;

        void reset() { x1 = x2 = y1 = y2 = 0.0; }

        void setBandpass(double sr, double freqHz, double q) {
            constexpr double kTwoPi = 6.28318530717958647692;
            double fc = std::clamp(freqHz, 40.0, sr * 0.44);
            double qc = std::clamp(q, 4.0, 68.0);
            double w0 = kTwoPi * fc / sr;
            double sn = std::sin(w0);
            double cs = std::cos(w0);
            double alpha = sn / (2.0 * qc);
            double invA0 = 1.0 / (1.0 + alpha);
            // Constant-energy gain referenced to 48 kHz so 48 kHz RT preview and 192 kHz export match in dB
            constexpr double kPi = 3.14159265358979323846;
            double peakGain = std::sqrt((qc * 48000.0) / std::max(1.0, kPi * fc));
            b0 = (alpha * invA0) * peakGain;
            a1 = (-2.0 * cs) * invA0;
            a2 = (1.0 - alpha) * invA0;
        }

        inline float process(float in) {
            double x = static_cast<double>(in);
            double y = b0 * (x - x2) - a1 * y1 - a2 * y2;
            if (std::abs(y) < 1e-24) y = 0.0;
            x2 = x1; x1 = x;
            y2 = y1; y1 = y;
            return static_cast<float>(y);
        }
    };

    struct ModalBank {
        ModeFilter fL[kModes]{}, fR[kModes]{};
        float weight[kModes]{};
        int count = 0;
        float tailEnergy = 0.0f;

        void reset() {
            for (int m = 0; m < kModes; ++m) { fL[m].reset(); fR[m].reset(); }
            tailEnergy = 0.0f;
        }

        bool isRinging() const { return count > 0 && tailEnergy > 1e-10f; }

        void tune(int sr, const TrackMap::SectionProfile& sp, float baseQ) {
            count = std::min(kModes, sp.modeCount);
            double dSr = static_cast<double>(sr);
            for (int m = 0; m < count; ++m) {
                double f = static_cast<double>(sp.modeFreq[m]);
                double q = static_cast<double>(baseQ) * std::clamp(std::sqrt(f / 300.0), 0.55, 1.45);
                double detune = (m & 1) ? 0.0028 : -0.0028;
                fL[m].setBandpass(dSr, f * (1.0 + detune), q);
                fR[m].setBandpass(dSr, f * (1.0 - detune), q);
                weight[m] = sp.modeWeight[m];
            }
        }

        inline void process(float inL, float inR, float& outL, float& outR) {
            float sL = 0.0f, sR = 0.0f;
            for (int m = 0; m < count; ++m) {
                sL += fL[m].process(inL) * weight[m];
                sR += fR[m].process(inR) * weight[m];
            }
            outL = sL;
            outR = sR;
            tailEnergy = tailEnergy * 0.995f + 0.005f * (sL * sL + sR * sR);
        }
    };

    int sr_ = 48000;
    Lr4Crossover3Band dryXover_, resXover_;
    ModalBank bank_[2]{};
    int activeBank_ = 0;
    int currentTargetSec_ = -1;
    float bankExcite_[2]{};
    float bankFadeStep_ = 0.00002f;
    float lastResonance_ = -1.0f;
    float envAtk_ = 0.99f, envRel_ = 0.999f;
    float gainAtk_ = 0.99f, gainRel_ = 0.999f;
    float dryE_[3]{}, resE_[3]{}, bandGain_[3]{ 1.0f, 1.0f, 1.0f };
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
