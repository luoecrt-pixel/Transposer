#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <vector>

class SincResampler {
public:
    static constexpr double PI = 3.14159265358979323846;

    static double besselI0(double x) {
        double sum = 1.0;
        double y = x * x * 0.25;
        double t = y;
        for (int k = 1; k < 25; ++k) {
            sum += t;
            t *= y / ((k + 1.0) * (k + 1.0));
            if (t < 1e-15 * sum) break;
        }
        return sum;
    }

    static double sinc(double x) {
        if (std::abs(x) < 1e-12) return 1.0;
        double px = PI * x;
        return std::sin(px) / px;
    }

    // Call once off the audio thread to precompute the real-time polyphase table
    static void warmUpRealtimeTable() {
        (void)getRealtimeTable();
    }

    // Fast 32-tap precomputed Kaiser-windowed sinc lookup with linear phase interpolation
    static inline float sampleRealtime(
        const std::vector<float>& buf,
        double pos,
        double rate
    ) {
        const int64_t n = static_cast<int64_t>(buf.size());
        if (n == 0) return 0.0f;

        const RealtimeTable& tbl = getRealtimeTable();
        int bucket = 0;
        if (rate > 2.25) bucket = 3;
        else if (rate > 1.55) bucket = 2;
        else if (rate > 1.05) bucket = 1;

        const int64_t center = static_cast<int64_t>(std::floor(pos));
        const double frac = pos - static_cast<double>(center);
        const double pPos = frac * kRtPhases;
        const int p0 = std::clamp(static_cast<int>(pPos), 0, kRtPhases - 1);
        const float pf = static_cast<float>(pPos - static_cast<double>(p0));

        const float* k0 = tbl.kernel(bucket, p0);
        const float* k1 = tbl.kernel(bucket, p0 + 1);
        const int64_t startIdx = center - kRtHalfTaps + 1;

        if (startIdx >= 0 && (startIdx + kRtTaps) <= n) {
            const float* src = buf.data() + startIdx;
            float acc = 0.0f;
            for (int i = 0; i < kRtTaps; ++i) {
                float w = k0[i] + (k1[i] - k0[i]) * pf;
                acc += src[i] * w;
            }
            return acc;
        }

        float acc = 0.0f;
        float wSum = 0.0f;
        for (int i = 0; i < kRtTaps; ++i) {
            int64_t idx = startIdx + i;
            if (idx >= 0 && idx < n) {
                float w = k0[i] + (k1[i] - k0[i]) * pf;
                acc += buf[static_cast<size_t>(idx)] * w;
                wSum += w;
            }
        }
        return (wSum > 1e-6f) ? (acc / wSum) : 0.0f;
    }

    // High-precision 128-tap offline SRC (double precision)
    static void resampleOffline(
        const std::vector<float>& in,
        std::vector<float>& out,
        int inRate,
        int outRate,
        int halfTaps = 64
    ) {
        if (in.empty() || inRate <= 0 || outRate <= 0) {
            out.clear();
            return;
        }
        if (inRate == outRate) {
            out = in;
            return;
        }

        const double ratio = static_cast<double>(inRate) / static_cast<double>(outRate);
        const int64_t outLen = static_cast<int64_t>(std::llround(static_cast<double>(in.size()) / ratio));
        out.resize(static_cast<size_t>(std::max<int64_t>(0, outLen)));

        const double cutoff = (ratio > 1.0) ? (0.95 / ratio) : 0.98;
        constexpr double beta = 10.0;
        const double invI0 = 1.0 / besselI0(beta);
        const double invHalf = 1.0 / static_cast<double>(halfTaps);
        const int64_t n = static_cast<int64_t>(in.size());

        constexpr int kPhases = 512;
        const int taps = halfTaps * 2;
        std::vector<double> table(static_cast<size_t>(kPhases * taps), 0.0);

        for (int p = 0; p < kPhases; ++p) {
            double frac = static_cast<double>(p) / static_cast<double>(kPhases);
            double wSum = 0.0;
            for (int i = 0; i < taps; ++i) {
                double t = static_cast<double>(i - halfTaps + 1) - frac;
                double u = t * invHalf;
                double w = 0.0;
                if (std::abs(u) < 1.0) {
                    w = cutoff * sinc(cutoff * t) * besselI0(beta * std::sqrt(1.0 - u * u)) * invI0;
                }
                table[static_cast<size_t>(p * taps + i)] = w;
                wSum += w;
            }
            if (wSum > 1e-12) {
                double invSum = 1.0 / wSum;
                for (int i = 0; i < taps; ++i) {
                    table[static_cast<size_t>(p * taps + i)] *= invSum;
                }
            }
        }

        for (int64_t o = 0; o < outLen; ++o) {
            double pos = static_cast<double>(o) * ratio;
            int64_t center = static_cast<int64_t>(std::floor(pos));
            double frac = pos - static_cast<double>(center);
            int phase = std::clamp(static_cast<int>(frac * kPhases), 0, kPhases - 1);
            const double* kernel = &table[static_cast<size_t>(phase * taps)];

            double acc = 0.0;
            for (int i = 0; i < taps; ++i) {
                int64_t idx = center + i - halfTaps + 1;
                if (idx >= 0 && idx < n) {
                    acc += static_cast<double>(in[static_cast<size_t>(idx)]) * kernel[i];
                }
            }
            out[static_cast<size_t>(o)] = static_cast<float>(acc);
        }
    }

private:
    static constexpr int kRtBuckets = 4;
    static constexpr int kRtPhases = 256;
    static constexpr int kRtHalfTaps = 16;
    static constexpr int kRtTaps = kRtHalfTaps * 2;

    struct RealtimeTable {
        std::vector<float> data;

        const float* kernel(int bucket, int phase) const {
            return data.data() + ((bucket * (kRtPhases + 1) + phase) * kRtTaps);
        }

        void build() {
            static constexpr double kCutoffs[kRtBuckets] = {
                0.94,
                0.94 / 1.55,
                0.94 / 2.25,
                0.94 / 3.0
            };
            constexpr double beta = 8.0;
            const double invI0 = 1.0 / besselI0(beta);
            const double invHalf = 1.0 / static_cast<double>(kRtHalfTaps);

            data.assign(static_cast<size_t>(kRtBuckets * (kRtPhases + 1) * kRtTaps), 0.0f);
            for (int b = 0; b < kRtBuckets; ++b) {
                double cutoff = kCutoffs[b];
                for (int p = 0; p <= kRtPhases; ++p) {
                    double frac = static_cast<double>(p) / static_cast<double>(kRtPhases);
                    double wSum = 0.0;
                    double tmp[kRtTaps];
                    for (int i = 0; i < kRtTaps; ++i) {
                        double t = static_cast<double>(i - kRtHalfTaps + 1) - frac;
                        double u = t * invHalf;
                        double w = 0.0;
                        if (std::abs(u) < 1.0) {
                            w = cutoff * sinc(cutoff * t) * besselI0(beta * std::sqrt(1.0 - u * u)) * invI0;
                        }
                        tmp[i] = w;
                        wSum += w;
                    }
                    float* dst = data.data() + ((b * (kRtPhases + 1) + p) * kRtTaps);
                    double invSum = (wSum > 1e-12) ? (1.0 / wSum) : 0.0;
                    for (int i = 0; i < kRtTaps; ++i) {
                        dst[i] = static_cast<float>(tmp[i] * invSum);
                    }
                }
            }
        }
    };

    static const RealtimeTable& getRealtimeTable() {
        static RealtimeTable table;
        static std::once_flag once;
        std::call_once(once, []() { table.build(); });
        return table;
    }
};
