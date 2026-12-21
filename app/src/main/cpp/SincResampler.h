#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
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

    // Real-time 64-tap Kaiser-windowed sinc sample lookup with anti-aliasing
    static inline float sampleRealtime(
        const std::vector<float>& buf,
        double pos,
        double rate,
        int halfTaps = 24
    ) {
        const int64_t n = static_cast<int64_t>(buf.size());
        if (n == 0) return 0.0f;

        const double cutoff = (rate > 1.0) ? (0.94 / rate) : 0.96;
        constexpr double beta = 8.0;
        static const double invI0 = 1.0 / besselI0(beta);

        const int64_t center = static_cast<int64_t>(std::floor(pos));
        const double frac = pos - static_cast<double>(center);
        double acc = 0.0;
        double wSum = 0.0;
        const double invHalf = 1.0 / static_cast<double>(halfTaps);

        for (int i = -halfTaps + 1; i <= halfTaps; ++i) {
            int64_t idx = center + i;
            if (idx < 0 || idx >= n) continue;
            double t = static_cast<double>(i) - frac;
            double u = t * invHalf;
            if (std::abs(u) >= 1.0) continue;
            double win = besselI0(beta * std::sqrt(1.0 - u * u)) * invI0;
            double w = cutoff * sinc(cutoff * t) * win;
            acc += static_cast<double>(buf[static_cast<size_t>(idx)]) * w;
            wSum += w;
        }
        if (wSum <= 1e-12) return 0.0f;
        return static_cast<float>(acc / wSum);
    }

    // High-precision 128-tap offline polyphase-free SRC (double precision)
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

        // Precompute polyphase kernel table (512 phases) for speed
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
};
