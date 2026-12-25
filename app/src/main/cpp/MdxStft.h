#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

// Exact mixed-radix (2, 3, 5) Stockham FFT and torch.stft/torch.istft-compatible
// complex STFT/iSTFT for UVR MDX-Net ONNX models (supports n_fft = 4096, 6144, 7680, 8192, 16384, etc.).
class MdxStft {
public:
    static bool isSupportedFftSize(int n) {
        if (n < 256 || n > 32768 || (n & 1) != 0) return false;
        int m = n;
        while (m % 2 == 0) m /= 2;
        while (m % 3 == 0) m /= 3;
        while (m % 5 == 0) m /= 5;
        return m == 1;
    }

    bool prepare(int nFft, int hopLength, int dimF, int dimT) {
        if (!isSupportedFftSize(nFft)) return false;
        if (hopLength <= 0 || dimF <= 0 || dimT < 2) return false;
        if (dimF > nFft / 2 + 1) return false;

        nFft_ = nFft;
        half_ = nFft / 2;
        hop_ = hopLength;
        dimF_ = dimF;
        dimT_ = dimT;
        pad_ = nFft / 2;
        chunkSize_ = hop_ * (dimT_ - 1);
        paddedLen_ = chunkSize_ + 2 * pad_;

        radices_.clear();
        int m = nFft_;
        while (m % 5 == 0) { radices_.push_back(5); m /= 5; }
        while (m % 3 == 0) { radices_.push_back(3); m /= 3; }
        while (m % 2 == 0) { radices_.push_back(2); m /= 2; }

        // Periodic Hann window (matches torch.hann_window(n_fft, periodic=True))
        constexpr double kTwoPi = 6.28318530717958647692;
        window_.resize(static_cast<size_t>(nFft_));
        for (int i = 0; i < nFft_; ++i) {
            window_[static_cast<size_t>(i)] = 0.5 * (1.0 - std::cos(kTwoPi * static_cast<double>(i) / static_cast<double>(nFft_)));
        }

        twRe_.resize(static_cast<size_t>(nFft_));
        twIm_.resize(static_cast<size_t>(nFft_));
        for (int k = 0; k < nFft_; ++k) {
            double ang = -kTwoPi * static_cast<double>(k) / static_cast<double>(nFft_);
            twRe_[static_cast<size_t>(k)] = std::cos(ang);
            twIm_[static_cast<size_t>(k)] = std::sin(ang);
        }

        winSum_.assign(static_cast<size_t>(paddedLen_), 0.0);
        for (int t = 0; t < dimT_; ++t) {
            const int base = t * hop_;
            for (int i = 0; i < nFft_; ++i) {
                double w = window_[static_cast<size_t>(i)];
                winSum_[static_cast<size_t>(base + i)] += w * w;
            }
        }

        bufReA_.resize(static_cast<size_t>(nFft_));
        bufImA_.resize(static_cast<size_t>(nFft_));
        bufReB_.resize(static_cast<size_t>(nFft_));
        bufImB_.resize(static_cast<size_t>(nFft_));
        accL_.resize(static_cast<size_t>(paddedLen_));
        accR_.resize(static_cast<size_t>(paddedLen_));
        prepared_ = true;
        return true;
    }

    void clear() {
        prepared_ = false;
        nFft_ = half_ = hop_ = dimF_ = dimT_ = pad_ = chunkSize_ = paddedLen_ = 0;
        radices_.clear();
        std::vector<double>().swap(window_);
        std::vector<double>().swap(twRe_);
        std::vector<double>().swap(twIm_);
        std::vector<double>().swap(winSum_);
        std::vector<double>().swap(bufReA_);
        std::vector<double>().swap(bufImA_);
        std::vector<double>().swap(bufReB_);
        std::vector<double>().swap(bufImB_);
        std::vector<double>().swap(accL_);
        std::vector<double>().swap(accR_);
    }

    bool isPrepared() const { return prepared_; }
    int nFft() const { return nFft_; }
    int hopLength() const { return hop_; }
    int dimF() const { return dimF_; }
    int dimT() const { return dimT_; }
    int chunkSize() const { return chunkSize_; }
    size_t tensorElements() const { return static_cast<size_t>(4) * static_cast<size_t>(dimF_) * static_cast<size_t>(dimT_); }

    // inL, inR: length chunkSize_. outTensor: NCHW [1, 4, dimF_, dimT_] = [ReL, ImL, ReR, ImR].
    void stft(const float* inL, const float* inR, float* outTensor) {
        if (!prepared_ || !inL || !inR || !outTensor) return;
        const size_t plane = static_cast<size_t>(dimF_) * static_cast<size_t>(dimT_);
        const float* chIn[2] = { inL, inR };
        float* chRe[2] = { outTensor + 0 * plane, outTensor + 2 * plane };
        float* chIm[2] = { outTensor + 1 * plane, outTensor + 3 * plane };

        for (int c = 0; c < 2; ++c) {
            const float* src = chIn[c];
            float* dstRe = chRe[c];
            float* dstIm = chIm[c];
            for (int t = 0; t < dimT_; ++t) {
                const int frameStart = t * hop_ - pad_;
                for (int i = 0; i < nFft_; ++i) {
                    int si = reflectIdx(frameStart + i, chunkSize_);
                    bufReA_[static_cast<size_t>(i)] = static_cast<double>(src[si]) * window_[static_cast<size_t>(i)];
                    bufImA_[static_cast<size_t>(i)] = 0.0;
                }
                const double* outRe = nullptr;
                const double* outIm = nullptr;
                runFft(false, outRe, outIm);
                for (int k = 0; k < dimF_; ++k) {
                    const size_t idx = static_cast<size_t>(k) * static_cast<size_t>(dimT_) + static_cast<size_t>(t);
                    dstRe[idx] = static_cast<float>(outRe[k]);
                    dstIm[idx] = static_cast<float>(outIm[k]);
                }
            }
        }
    }

    // inTensor: NCHW [1, 4, dimF_, dimT_]. outL, outR: length chunkSize_.
    void istft(const float* inTensor, float* outL, float* outR, float compensate = 1.0f) {
        if (!prepared_ || !inTensor || !outL || !outR) return;
        const size_t plane = static_cast<size_t>(dimF_) * static_cast<size_t>(dimT_);
        const float* chRe[2] = { inTensor + 0 * plane, inTensor + 2 * plane };
        const float* chIm[2] = { inTensor + 1 * plane, inTensor + 3 * plane };
        double* chAcc[2] = { accL_.data(), accR_.data() };

        std::fill(accL_.begin(), accL_.end(), 0.0);
        std::fill(accR_.begin(), accR_.end(), 0.0);
        const double invN = 1.0 / static_cast<double>(nFft_);

        for (int c = 0; c < 2; ++c) {
            const float* srcRe = chRe[c];
            const float* srcIm = chIm[c];
            double* acc = chAcc[c];
            for (int t = 0; t < dimT_; ++t) {
                for (int k = 0; k <= half_; ++k) {
                    if (k < dimF_) {
                        const size_t idx = static_cast<size_t>(k) * static_cast<size_t>(dimT_) + static_cast<size_t>(t);
                        bufReA_[static_cast<size_t>(k)] = static_cast<double>(srcRe[idx]);
                        bufImA_[static_cast<size_t>(k)] = static_cast<double>(srcIm[idx]);
                    } else {
                        bufReA_[static_cast<size_t>(k)] = 0.0;
                        bufImA_[static_cast<size_t>(k)] = 0.0;
                    }
                }
                bufImA_[0] = 0.0;
                bufImA_[static_cast<size_t>(half_)] = 0.0;
                for (int k = 1; k < half_; ++k) {
                    bufReA_[static_cast<size_t>(nFft_ - k)] = bufReA_[static_cast<size_t>(k)];
                    bufImA_[static_cast<size_t>(nFft_ - k)] = -bufImA_[static_cast<size_t>(k)];
                }

                const double* outRe = nullptr;
                const double* outIm = nullptr;
                runFft(true, outRe, outIm);

                const int base = t * hop_;
                for (int i = 0; i < nFft_; ++i) {
                    acc[base + i] += (outRe[i] * invN) * window_[static_cast<size_t>(i)];
                }
            }
        }

        const double comp = static_cast<double>(compensate);
        for (int i = 0; i < chunkSize_; ++i) {
            const size_t pi = static_cast<size_t>(pad_ + i);
            const double ws = winSum_[pi];
            const double inv = (ws > 1e-8) ? (comp / ws) : 0.0;
            outL[i] = static_cast<float>(accL_[pi] * inv);
            outR[i] = static_cast<float>(accR_[pi] * inv);
        }
    }

private:
    static inline int reflectIdx(int idx, int len) {
        if (len <= 1) return 0;
        while (idx < 0 || idx >= len) {
            if (idx < 0) idx = -idx;
            if (idx >= len) idx = 2 * len - 2 - idx;
        }
        return idx;
    }

    // Iterative Stockham auto-sort mixed-radix FFT (unscaled on inverse).
    void runFft(bool inverse, const double*& outRe, const double*& outIm) {
        double* inR = bufReA_.data();
        double* inI = bufImA_.data();
        double* otR = bufReB_.data();
        double* otI = bufImB_.data();
        const double* twR = twRe_.data();
        const double* twI = twIm_.data();
        const double sgn = inverse ? -1.0 : 1.0;

        constexpr double kCos120 = -0.5;
        constexpr double kSin120 = -0.86602540378443864676;
        constexpr double kC5_1 =  0.30901699437494742410;
        constexpr double kS5_1 = -0.95105651629515357212;
        constexpr double kC5_2 = -0.80901699437494742410;
        constexpr double kS5_2 = -0.58778525229247312917;

        int s = 1;
        for (int r : radices_) {
            const int m = nFft_ / (s * r);
            if (r == 2) {
                for (int q = 0; q < s; ++q) {
                    const int twIdx = q * m;
                    const double wr1 = twR[twIdx];
                    const double wi1 = twI[twIdx] * sgn;
                    for (int p = 0; p < m; ++p) {
                        const double a0r = inR[q + s * (p + 0 * m)];
                        const double a0i = inI[q + s * (p + 0 * m)];
                        const double a1r = inR[q + s * (p + 1 * m)];
                        const double a1i = inI[q + s * (p + 1 * m)];
                        const double b1r = a1r * wr1 - a1i * wi1;
                        const double b1i = a1r * wi1 + a1i * wr1;
                        otR[q + s * (0 + 2 * p)] = a0r + b1r;
                        otI[q + s * (0 + 2 * p)] = a0i + b1i;
                        otR[q + s * (1 + 2 * p)] = a0r - b1r;
                        otI[q + s * (1 + 2 * p)] = a0i - b1i;
                    }
                }
            } else if (r == 3) {
                const double s3 = kSin120 * sgn;
                for (int q = 0; q < s; ++q) {
                    const int t1 = q * m;
                    const int t2 = 2 * t1;
                    const double wr1 = twR[t1], wi1 = twI[t1] * sgn;
                    const double wr2 = twR[t2], wi2 = twI[t2] * sgn;
                    for (int p = 0; p < m; ++p) {
                        const double x0r = inR[q + s * (p + 0 * m)], x0i = inI[q + s * (p + 0 * m)];
                        const double a1r = inR[q + s * (p + 1 * m)], a1i = inI[q + s * (p + 1 * m)];
                        const double a2r = inR[q + s * (p + 2 * m)], a2i = inI[q + s * (p + 2 * m)];
                        const double x1r = a1r * wr1 - a1i * wi1, x1i = a1r * wi1 + a1i * wr1;
                        const double x2r = a2r * wr2 - a2i * wi2, x2i = a2r * wi2 + a2i * wr2;

                        const double sr = x1r + x2r, si = x1i + x2i;
                        const double dr = x1r - x2r, di = x1i - x2i;
                        const double mr = x0r + kCos120 * sr;
                        const double mi = x0i + kCos120 * si;

                        otR[q + s * (0 + 3 * p)] = x0r + sr;
                        otI[q + s * (0 + 3 * p)] = x0i + si;
                        otR[q + s * (1 + 3 * p)] = mr - s3 * di;
                        otI[q + s * (1 + 3 * p)] = mi + s3 * dr;
                        otR[q + s * (2 + 3 * p)] = mr + s3 * di;
                        otI[q + s * (2 + 3 * p)] = mi - s3 * dr;
                    }
                }
            } else { // r == 5
                const double s1 = kS5_1 * sgn;
                const double s2 = kS5_2 * sgn;
                for (int q = 0; q < s; ++q) {
                    const int t1 = q * m;
                    const double wr1 = twR[t1],     wi1 = twI[t1] * sgn;
                    const double wr2 = twR[2 * t1], wi2 = twI[2 * t1] * sgn;
                    const double wr3 = twR[3 * t1], wi3 = twI[3 * t1] * sgn;
                    const double wr4 = twR[4 * t1], wi4 = twI[4 * t1] * sgn;
                    for (int p = 0; p < m; ++p) {
                        const double x0r = inR[q + s * (p + 0 * m)], x0i = inI[q + s * (p + 0 * m)];
                        const double a1r = inR[q + s * (p + 1 * m)], a1i = inI[q + s * (p + 1 * m)];
                        const double a2r = inR[q + s * (p + 2 * m)], a2i = inI[q + s * (p + 2 * m)];
                        const double a3r = inR[q + s * (p + 3 * m)], a3i = inI[q + s * (p + 3 * m)];
                        const double a4r = inR[q + s * (p + 4 * m)], a4i = inI[q + s * (p + 4 * m)];

                        const double x1r = a1r * wr1 - a1i * wi1, x1i = a1r * wi1 + a1i * wr1;
                        const double x2r = a2r * wr2 - a2i * wi2, x2i = a2r * wi2 + a2i * wr2;
                        const double x3r = a3r * wr3 - a3i * wi3, x3i = a3r * wi3 + a3i * wr3;
                        const double x4r = a4r * wr4 - a4i * wi4, x4i = a4r * wi4 + a4i * wr4;

                        const double s14r = x1r + x4r, s14i = x1i + x4i;
                        const double d14r = x1r - x4r, d14i = x1i - x4i;
                        const double s23r = x2r + x3r, s23i = x2i + x3i;
                        const double d23r = x2r - x3r, d23i = x2i - x3i;

                        const double m1r = x0r + kC5_1 * s14r + kC5_2 * s23r;
                        const double m1i = x0i + kC5_1 * s14i + kC5_2 * s23i;
                        const double m2r = x0r + kC5_2 * s14r + kC5_1 * s23r;
                        const double m2i = x0i + kC5_2 * s14i + kC5_1 * s23i;

                        const double n1r = s1 * d14r + s2 * d23r;
                        const double n1i = s1 * d14i + s2 * d23i;
                        const double n2r = s2 * d14r - s1 * d23r;
                        const double n2i = s2 * d14i - s1 * d23i;

                        otR[q + s * (0 + 5 * p)] = x0r + s14r + s23r;
                        otI[q + s * (0 + 5 * p)] = x0i + s14i + s23i;
                        otR[q + s * (1 + 5 * p)] = m1r - n1i;
                        otI[q + s * (1 + 5 * p)] = m1i + n1r;
                        otR[q + s * (4 + 5 * p)] = m1r + n1i;
                        otI[q + s * (4 + 5 * p)] = m1i - n1r;
                        otR[q + s * (2 + 5 * p)] = m2r - n2i;
                        otI[q + s * (2 + 5 * p)] = m2i + n2r;
                        otR[q + s * (3 + 5 * p)] = m2r + n2i;
                        otI[q + s * (3 + 5 * p)] = m2i - n2r;
                    }
                }
            }
            std::swap(inR, otR);
            std::swap(inI, otI);
            s *= r;
        }
        outRe = inR;
        outIm = inI;
    }

    bool prepared_ = false;
    int nFft_ = 0, half_ = 0, hop_ = 0, dimF_ = 0, dimT_ = 0;
    int pad_ = 0, chunkSize_ = 0, paddedLen_ = 0;
    std::vector<int> radices_;
    std::vector<double> window_, twRe_, twIm_, winSum_;
    std::vector<double> bufReA_, bufImA_, bufReB_, bufImB_;
    std::vector<double> accL_, accR_;
};
