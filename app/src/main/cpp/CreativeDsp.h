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
            lastPhase_[c].assign(kHalf + 1, 0.0f);
            sumPhase_[c].assign(kHalf + 1, 0.0f);
            prevSynPeak_[c].assign(kHalf + 1, 0.0f);
        }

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

    void processBlock(float* l, float* r, int32_t numFrames, bool immediate = false) {
        if (!prepared_ || numFrames <= 0) return;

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

    std::vector<float> inFifo_[2], outAccum_[2], outReady_[2];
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
