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
        for (int k = 0; k <= kHalf; ++k) {
            float f = std::max(1.0f, static_cast<float>(k) * binHz_);
            binFreq_[k] = f;
            logBinFreq_[k] = std::log(f);
        }

        targetShift_.assign(kHalf + 1, 0.0f);
        currentShift_.assign(kHalf + 1, 0.0f);
        currentRatio_.assign(kHalf + 1, 1.0f);
        curveTableDirty_ = false;

        for (int c = 0; c < 2; ++c) {
            inFifo_[c].assign(kFftSize, 0.0f);
            outAccum_[c].assign(kFftSize, 0.0f);
            outReady_[c].assign(hop_, 0.0f);
            dryDelay_[c].assign(kFftSize, 0.0f);
            lastPhase_[c].assign(kHalf + 1, 0.0f);
            sumPhase_[c].assign(kHalf + 1, 0.0f);
            prevSynPeak_[c].assign(kHalf + 1, 0.0f);
        }
        dryPos_ = 0;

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
            std::fill(dryDelay_[c].begin(), dryDelay_[c].end(), 0.0f);
            std::fill(lastPhase_[c].begin(), lastPhase_[c].end(), 0.0f);
            std::fill(sumPhase_[c].begin(), sumPhase_[c].end(), 0.0f);
            std::fill(prevSynPeak_[c].begin(), prevSynPeak_[c].end(), 0.0f);
        }
        dryPos_ = 0;
        currentShift_ = targetShift_;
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
            currentShift_ = targetShift_;
            rebuildRatios();
            curveTableDirty_ = false;
        } else {
            curveTableDirty_ = true;
        }
    }

    void processBlock(float* l, float* r, int32_t numFrames, bool immediate = false, float mix = 1.0f) {
        if (!prepared_ || numFrames <= 0) return;
        const float wet = std::clamp(mix, 0.0f, 1.0f);
        const float dry = 1.0f - wet;

        for (int32_t i = 0; i < numFrames; ++i) {
            const float inL = l[i];
            const float inR = r[i];
            const float dryL = dryDelay_[0][dryPos_];
            const float dryR = dryDelay_[1][dryPos_];
            dryDelay_[0][dryPos_] = inL;
            dryDelay_[1][dryPos_] = inR;
            dryPos_ = (dryPos_ + 1) & (kFftSize - 1);

            inFifo_[0][fifoPos_] = inL;
            inFifo_[1][fifoPos_] = inR;
            const float wetL = outReady_[0][outReadPos_];
            const float wetR = outReady_[1][outReadPos_];
            l[i] = dryL * dry + wetL * wet;
            r[i] = dryR * dry + wetR * wet;
            ++fifoPos_;
            ++outReadPos_;

            if (fifoPos_ >= kFftSize) {
                if (curveTableDirty_) {
                    if (immediate) {
                        currentShift_ = targetShift_;
                        curveTableDirty_ = false;
                    } else {
                        bool stillMoving = false;
                        for (int k = 1; k < kHalf; ++k) {
                            float diff = targetShift_[k] - currentShift_[k];
                            if (std::abs(diff) > 1e-3f) {
                                currentShift_[k] += diff * smoothAlpha_;
                                stillMoving = true;
                            } else {
                                currentShift_[k] = targetShift_[k];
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

    std::vector<float> window_, twRe_, twIm_, binFreq_, logBinFreq_;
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

    std::vector<float> inFifo_[2], outAccum_[2], outReady_[2], dryDelay_[2];
    int dryPos_ = 0;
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

// ---------------- Transient / Beat Shaping (Wideband, 3-band, HPSS) ----------------

class TransientEnvelopeDetector {
public:
    void prepare(int sampleRate, float fastAtkMs = 0.8f, float fastRelMs = 24.0f,
                 float slowAtkMs = 55.0f, float slowRelMs = 160.0f) {
        const float sr = static_cast<float>(std::max(8000, sampleRate));
        fastAtk_ = std::exp(-1.0f / std::max(1.0f, fastAtkMs * 0.001f * sr));
        fastRel_ = std::exp(-1.0f / std::max(1.0f, fastRelMs * 0.001f * sr));
        slowAtk_ = std::exp(-1.0f / std::max(1.0f, slowAtkMs * 0.001f * sr));
        slowRel_ = std::exp(-1.0f / std::max(1.0f, slowRelMs * 0.001f * sr));
        gainAtk_ = std::exp(-1.0f / std::max(1.0f, 0.35f * 0.001f * sr));
        gainRel_ = std::exp(-1.0f / std::max(1.0f, 45.0f * 0.001f * sr));
        reset();
    }

    void reset() {
        fastEnv_ = 0.0f;
        slowEnv_ = 0.0f;
        gain_ = 1.0f;
    }

    inline float computeGain(float l, float r, float amount) {
        const float det = std::max(std::abs(l), std::abs(r));
        fastEnv_ = (det > fastEnv_) ? (det + fastAtk_ * (fastEnv_ - det))
                                    : (det + fastRel_ * (fastEnv_ - det));
        slowEnv_ = (det > slowEnv_) ? (det + slowAtk_ * (slowEnv_ - det))
                                    : (det + slowRel_ * (slowEnv_ - det));

        float targetGain = 1.0f;
        const float ratio = (fastEnv_ + 1.2e-4f) / (slowEnv_ + 1.2e-4f);
        if (ratio > 1.015f) {
            const float clampedRatio = std::min(ratio, 10.0f);
            const float slope = (amount < 0.0f) ? (amount * 2.45f) : (amount * 1.90f);
            targetGain = std::clamp(std::pow(clampedRatio, slope), 0.025f, 6.0f);
        }

        // Gently dip body level when boosting so the peak limiter doesn't crush the boosted hit
        if (amount > 0.0f) {
            targetGain /= (1.0f + 0.85f * amount);
        }

        const float gc = (targetGain < gain_) ? gainAtk_ : gainRel_;
        gain_ = targetGain + gc * (gain_ - targetGain);
        return gain_;
    }

private:
    float fastAtk_ = 0.9f, fastRel_ = 0.99f;
    float slowAtk_ = 0.99f, slowRel_ = 0.999f;
    float gainAtk_ = 0.9f, gainRel_ = 0.99f;
    float fastEnv_ = 0.0f, slowEnv_ = 0.0f, gain_ = 1.0f;
};

class TransientShaperWide {
public:
    void prepare(int sampleRate) {
        det_.prepare(sampleRate, 0.8f, 24.0f, 55.0f, 160.0f);
    }

    void reset() { det_.reset(); }

    void processBlock(float* l, float* r, int32_t numFrames, float amount) {
        for (int32_t i = 0; i < numFrames; ++i) {
            const float g = det_.computeGain(l[i], r[i], amount);
            l[i] *= g;
            r[i] *= g;
        }
    }

private:
    TransientEnvelopeDetector det_;
};

class TransientShaper3Band {
public:
    void prepare(int sampleRate) {
        crossover_.prepare(sampleRate, 240.0, 2600.0);
        detLow_.prepare(sampleRate, 1.4f, 38.0f, 75.0f, 200.0f);
        detMid_.prepare(sampleRate, 0.8f, 24.0f, 48.0f, 150.0f);
        detHigh_.prepare(sampleRate, 0.4f, 16.0f, 26.0f, 100.0f);
    }

    void reset() {
        crossover_.reset();
        detLow_.reset();
        detMid_.reset();
        detHigh_.reset();
    }

    void processBlock(float* l, float* r, int32_t numFrames, float amount) {
        for (int32_t i = 0; i < numFrames; ++i) {
            float lL, lR, mL, mR, hL, hR;
            crossover_.processStereo(l[i], r[i], lL, lR, mL, mR, hL, hR);
            const float gL = detLow_.computeGain(lL, lR, amount);
            const float gM = detMid_.computeGain(mL, mR, amount);
            const float gH = detHigh_.computeGain(hL, hR, amount);
            l[i] = lL * gL + mL * gM + hL * gH;
            r[i] = lR * gL + mR * gM + hR * gH;
        }
    }

private:
    Lr4Crossover3Band crossover_;
    TransientEnvelopeDetector detLow_, detMid_, detHigh_;
};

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
        if (!prepared_ || numFrames <= 0) return;
        for (int32_t i = 0; i < numFrames; ++i) {
            inFifo_[0][static_cast<size_t>(fifoPos_)] = l[i];
            inFifo_[1][static_cast<size_t>(fifoPos_)] = r[i];
            l[i] = outQueue_[0][static_cast<size_t>(outPos_)];
            r[i] = outQueue_[1][static_cast<size_t>(outPos_)];
            ++fifoPos_;
            ++outPos_;
            if (fifoPos_ >= fftSize_) {
                processHop(amount);
                for (int c = 0; c < 2; ++c) {
                    std::memmove(
                        inFifo_[c].data(),
                        inFifo_[c].data() + hop_,
                        static_cast<size_t>(fftSize_ - hop_) * sizeof(float)
                    );
                    std::memcpy(
                        outQueue_[c].data(),
                        outAccum_[c].data(),
                        static_cast<size_t>(hop_) * sizeof(float)
                    );
                    std::memmove(
                        outAccum_[c].data(),
                        outAccum_[c].data() + hop_,
                        static_cast<size_t>(fftSize_ - hop_) * sizeof(float)
                    );
                    std::memset(
                        outAccum_[c].data() + (fftSize_ - hop_),
                        0,
                        static_cast<size_t>(hop_) * sizeof(float)
                    );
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

    void processHop(float amount) {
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
        if (std::abs(amt) < 1e-4f) {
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
                mask_[static_cast<size_t>(k)] = ((1.0f - maskP) * harmGain + percGain * maskP) * autoComp;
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
    float colaScale_ = 2.0f / 3.0f;

    std::vector<float> window_, twRe_, twIm_, fftRe_, fftIm_, mask_, magRing_;
    std::vector<int> bitRev_;
    std::vector<float> inFifo_[2], outAccum_[2], outQueue_[2];
    std::vector<float> stftRe_[2], stftIm_[2];
    int fifoPos_ = 0;
    int outPos_ = 0;
    int writeIdx_ = 0;
};

class TransientProcessor {
public:
    void prepare(int sampleRate) {
        wide_.prepare(sampleRate);
        band3_.prepare(sampleRate);
        hpss_.prepare(sampleRate);
    }

    void reset() {
        wide_.reset();
        band3_.reset();
        hpss_.reset();
    }

    int latencyForMode(int mode) const {
        return (mode == static_cast<int>(TransientMode::HPSS)) ? hpss_.totalLatency() : 0;
    }

    void processBlock(float* l, float* r, int32_t numFrames, int mode, float amount) {
        if (numFrames <= 0) return;
        switch (static_cast<TransientMode>(mode)) {
            case TransientMode::WIDEBAND:
                wide_.processBlock(l, r, numFrames, amount);
                break;
            case TransientMode::MULTIBAND:
                band3_.processBlock(l, r, numFrames, amount);
                break;
            case TransientMode::HPSS:
                hpss_.processBlock(l, r, numFrames, amount);
                break;
            case TransientMode::OFF:
            default:
                break;
        }
    }

private:
    TransientShaperWide wide_;
    TransientShaper3Band band3_;
    HpssSeparator hpss_;
};

// ---------------- Phase Dispersion (Cascaded 2nd-order All-Pass) ----------------
// Flat magnitude response; delays frequencies around freqHz (solid-body / spring dispersion).
class DispersionFilter {
public:
    static constexpr int kStages = 12;

    void prepare(int sampleRate) {
        sampleRate_ = static_cast<double>(std::max(8000, sampleRate));
        lastFreq_ = -1.0f;
        lastAmt_ = -1.0f;
        updateCoeffs(400.0f, 0.5f);
        reset();
    }

    void reset() {
        for (int s = 0; s < kStages; ++s) {
            st_[s] = {};
        }
    }

    void processBlock(float* l, float* r, int32_t numFrames, float amount, float freqHz) {
        const float amt = std::clamp(amount, 0.0f, 1.0f);
        if (amt <= 0.001f || numFrames <= 0) return;
        const float fc = std::clamp(freqHz, 60.0f, static_cast<float>(sampleRate_ * 0.42));
        if (std::abs(fc - lastFreq_) > 0.25f || std::abs(amt - lastAmt_) > 0.002f) {
            updateCoeffs(fc, amt);
        }

        // Smooth fade-in only across 0..8% so 0% is untouched while >=8% is pure flat all-pass
        const float wet = (amt < 0.08f) ? (amt / 0.08f) : 1.0f;
        const float dry = 1.0f - wet;

        const double b0 = b0_, b1 = b1_, b2 = b2_, a1 = a1_, a2 = a2_;
        for (int32_t i = 0; i < numFrames; ++i) {
            double xl = static_cast<double>(l[i]);
            double xr = static_cast<double>(r[i]);
            for (int s = 0; s < kStages; ++s) {
                State& st = st_[s];
                double yl = b0 * xl + b1 * st.lx1 + b2 * st.lx2 - a1 * st.ly1 - a2 * st.ly2;
                st.lx2 = st.lx1; st.lx1 = xl; st.ly2 = st.ly1; st.ly1 = yl;
                xl = yl;

                double yr = b0 * xr + b1 * st.rx1 + b2 * st.rx2 - a1 * st.ry1 - a2 * st.ry2;
                st.rx2 = st.rx1; st.rx1 = xr; st.ry2 = st.ry1; st.ry1 = yr;
                xr = yr;
            }
            if (dry > 0.0f) {
                l[i] = l[i] * dry + static_cast<float>(xl) * wet;
                r[i] = r[i] * dry + static_cast<float>(xr) * wet;
            } else {
                l[i] = static_cast<float>(xl);
                r[i] = static_cast<float>(xr);
            }
        }
    }

private:
    struct State {
        double lx1 = 0.0, lx2 = 0.0, ly1 = 0.0, ly2 = 0.0;
        double rx1 = 0.0, rx2 = 0.0, ry1 = 0.0, ry2 = 0.0;
    };

    void updateCoeffs(float freqHz, float amount) {
        constexpr double kTwoPi = 6.28318530717958647692;
        const double fc = std::clamp(static_cast<double>(freqHz), 60.0, sampleRate_ * 0.42);
        const double q = 0.35 + static_cast<double>(amount) * 2.15; // 0.35 .. 2.50
        const double w0 = kTwoPi * fc / sampleRate_;
        const double cs = std::cos(w0);
        const double sn = std::sin(w0);
        const double alpha = sn / (2.0 * q);
        const double a0 = 1.0 + alpha;
        b0_ = (1.0 - alpha) / a0;
        b1_ = (-2.0 * cs) / a0;
        b2_ = (1.0 + alpha) / a0;
        a1_ = b1_;
        a2_ = b0_;
        lastFreq_ = freqHz;
        lastAmt_ = amount;
    }

    double sampleRate_ = 48000.0;
    double b0_ = 1.0, b1_ = 0.0, b2_ = 0.0, a1_ = 0.0, a2_ = 0.0;
    float lastFreq_ = -1.0f, lastAmt_ = -1.0f;
    State st_[kStages]{};
};

// ---------------- Spectral Moment Freezer (PaulStretch-style STFT) ----------------
// Captures a single 4096-sample window and regenerates a seamless, wide stereo cloud.
class SpectralFreezer {
public:
    static constexpr int kFftSize = 4096;
    static constexpr int kHalf = kFftSize / 2;
    static constexpr int kHop = 1024; // 75% overlap
    static constexpr int kBins = kHalf + 1;

    void prepare(int sampleRate) {
        (void)sampleRate;
        constexpr double kTwoPi = 6.28318530717958647692;
        window_.resize(kFftSize);
        for (int i = 0; i < kFftSize; ++i) {
            window_[i] = static_cast<float>(0.5 * (1.0 - std::cos(kTwoPi * i / kFftSize)));
        }
        bitRev_.assign(kFftSize, 0);
        for (int i = 0; i < kFftSize; ++i) {
            int r = 0;
            for (int b = 0; b < 12; ++b) r = (r << 1) | ((i >> b) & 1);
            bitRev_[i] = r;
        }
        twRe_.resize(kHalf);
        twIm_.resize(kHalf);
        for (int i = 0; i < kHalf; ++i) {
            double ang = -kTwoPi * i / kFftSize;
            twRe_[i] = static_cast<float>(std::cos(ang));
            twIm_[i] = static_cast<float>(std::sin(ang));
        }
        for (int c = 0; c < 2; ++c) {
            mag_[c].assign(kBins, 0.0f);
            outAccum_[c].assign(kFftSize, 0.0f);
            ready_[c].assign(kHop, 0.0f);
        }
        fftRe_.assign(kFftSize, 0.0f);
        fftIm_.assign(kFftSize, 0.0f);
        prepared_ = true;
        reset();
    }

    void reset() {
        hasCapture_ = false;
        readPos_ = kHop;
        prevSampleL_ = prevSampleR_ = 0.0f;
        curSampleL_ = curSampleR_ = 0.0f;
        fracPos_ = 0.0;
        for (int c = 0; c < 2; ++c) {
            if (!outAccum_[c].empty()) std::fill(outAccum_[c].begin(), outAccum_[c].end(), 0.0f);
            if (!ready_[c].empty()) std::fill(ready_[c].begin(), ready_[c].end(), 0.0f);
        }
    }

    bool hasCapture() const { return hasCapture_; }

    void captureFromBuffer(const AudioBufferStereo& src, int64_t centerFrame) {
        if (!prepared_ || src.empty()) return;
        const int64_t total = src.frames();
        const int64_t start = centerFrame - kHalf;
        double sumSq = 0.0;
        double winSq = 0.0;

        for (int c = 0; c < 2; ++c) {
            const auto& ch = (c == 0) ? src.left : src.right;
            for (int i = 0; i < kFftSize; ++i) {
                int64_t idx = start + i;
                float s = (idx >= 0 && idx < total) ? ch[static_cast<size_t>(idx)] : 0.0f;
                float w = window_[i];
                fftRe_[i] = s * w;
                fftIm_[i] = 0.0f;
                sumSq += static_cast<double>(s * s * w * w);
                if (c == 0) winSq += static_cast<double>(w * w);
            }
            fft(fftRe_.data(), fftIm_.data(), false);
            for (int k = 0; k < kBins; ++k) {
                mag_[c][k] = std::sqrt(fftRe_[k] * fftRe_[k] + fftIm_[k] * fftIm_[k]);
            }
            std::fill(outAccum_[c].begin(), outAccum_[c].end(), 0.0f);
        }

        // Preserve input loudness when randomizing phases across 75% overlap
        const float targetRms = static_cast<float>(std::sqrt(sumSq / std::max(1.0, 2.0 * winSq)));
        synthGain_ = (targetRms > 1e-6f) ? 1.0f : 0.0f;
        hasCapture_ = true;

        // Pre-fill overlap-add buffer so first block is already steady & click-free
        for (int p = 0; p < 4; ++p) {
            synthHop();
        }
        // Calibrate gain once using the first ready hop
        double outSq = 0.0;
        for (int i = 0; i < kHop; ++i) {
            outSq += static_cast<double>(ready_[0][i] * ready_[0][i] + ready_[1][i] * ready_[1][i]);
        }
        const float outRms = static_cast<float>(std::sqrt(outSq / (2.0 * kHop)));
        if (outRms > 1e-6f && targetRms > 1e-6f) {
            synthGain_ = std::clamp(targetRms / outRms, 0.1f, 8.0f);
            for (int i = 0; i < kHop; ++i) {
                ready_[0][i] *= synthGain_;
                ready_[1][i] *= synthGain_;
            }
        }
        readPos_ = 0;
        prevSampleL_ = curSampleL_ = ready_[0][0];
        prevSampleR_ = curSampleR_ = ready_[1][0];
        fracPos_ = 0.0;
    }

    void generate(float* outL, float* outR, int32_t numFrames) {
        if (!hasCapture_ || numFrames <= 0) {
            if (numFrames > 0) {
                std::memset(outL, 0, static_cast<size_t>(numFrames) * sizeof(float));
                std::memset(outR, 0, static_cast<size_t>(numFrames) * sizeof(float));
            }
            return;
        }
        for (int32_t i = 0; i < numFrames; ++i) {
            if (readPos_ >= kHop) {
                synthHop();
                for (int j = 0; j < kHop; ++j) {
                    ready_[0][j] *= synthGain_;
                    ready_[1][j] *= synthGain_;
                }
                readPos_ = 0;
            }
            outL[i] = ready_[0][readPos_];
            outR[i] = ready_[1][readPos_];
            ++readPos_;
        }
    }

    // Variable-rate readout for Tape (Sinc) mode while frozen
    void generateResampled(float* outL, float* outR, int32_t numFrames, double r0, double rStep) {
        if (!hasCapture_ || numFrames <= 0) {
            if (numFrames > 0) {
                std::memset(outL, 0, static_cast<size_t>(numFrames) * sizeof(float));
                std::memset(outR, 0, static_cast<size_t>(numFrames) * sizeof(float));
            }
            return;
        }
        double rate = r0;
        for (int32_t i = 0; i < numFrames; ++i) {
            while (fracPos_ >= 1.0) {
                prevSampleL_ = curSampleL_;
                prevSampleR_ = curSampleR_;
                if (readPos_ >= kHop) {
                    synthHop();
                    for (int j = 0; j < kHop; ++j) {
                        ready_[0][j] *= synthGain_;
                        ready_[1][j] *= synthGain_;
                    }
                    readPos_ = 0;
                }
                curSampleL_ = ready_[0][readPos_];
                curSampleR_ = ready_[1][readPos_];
                ++readPos_;
                fracPos_ -= 1.0;
            }
            const float f = static_cast<float>(fracPos_);
            outL[i] = prevSampleL_ + (curSampleL_ - prevSampleL_) * f;
            outR[i] = prevSampleR_ + (curSampleR_ - prevSampleR_) * f;
            fracPos_ += std::clamp(rate, 0.1, 4.0);
            rate += rStep;
        }
    }

private:
    inline float nextRandSigned() {
        uint32_t x = rng_;
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        rng_ = x;
        return static_cast<float>(static_cast<int32_t>(x)) * (1.0f / 2147483648.0f);
    }

    void synthHop() {
        constexpr float kPi = 3.14159265358979323846f;
        // Generate correlated random phases for lush wide stereo without hollowness
        for (int c = 0; c < 2; ++c) {
            if (c == 0) {
                seedSaved_ = rng_;
            } else {
                rng_ = seedSaved_;
            }
            fftRe_[0] = 0.0f;
            fftIm_[0] = 0.0f;
            for (int k = 1; k < kHalf; ++k) {
                float ph = nextRandSigned() * kPi;
                if (c == 1) {
                    ph += nextRandSigned() * 0.55f;
                } else {
                    (void)nextRandSigned();
                }
                float m = mag_[c][k];
                float re = m * std::cos(ph);
                float im = m * std::sin(ph);
                fftRe_[k] = re;
                fftIm_[k] = im;
                fftRe_[kFftSize - k] = re;
                fftIm_[kFftSize - k] = -im;
            }
            fftRe_[kHalf] = 0.0f;
            fftIm_[kHalf] = 0.0f;
            fft(fftRe_.data(), fftIm_.data(), true);

            float* acc = outAccum_[c].data();
            for (int i = 0; i < kFftSize; ++i) {
                acc[i] += fftRe_[i] * window_[i];
            }
            std::memcpy(ready_[c].data(), acc, static_cast<size_t>(kHop) * sizeof(float));
            std::memmove(acc, acc + kHop, static_cast<size_t>(kFftSize - kHop) * sizeof(float));
            std::memset(acc + (kFftSize - kHop), 0, static_cast<size_t>(kHop) * sizeof(float));
        }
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

    bool prepared_ = false;
    bool hasCapture_ = false;
    float synthGain_ = 1.0f;
    uint32_t rng_ = 0x12345679u;
    uint32_t seedSaved_ = 0x12345679u;
    int readPos_ = kHop;
    float prevSampleL_ = 0.0f, prevSampleR_ = 0.0f;
    float curSampleL_ = 0.0f, curSampleR_ = 0.0f;
    double fracPos_ = 0.0;

    std::vector<float> window_, twRe_, twIm_, fftRe_, fftIm_;
    std::vector<int> bitRev_;
    std::vector<float> mag_[2], outAccum_[2], ready_[2];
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
