#pragma once
#include <cmath>
#include <vector>

// Symmetric 32-tap Blackman-windowed sinc, prepared outside the audio callback.
class StemResampler {
public:
    enum { Radius = 16, Phases = 512 };
    void prepare(double ratio) {
        if (ratio == 1.0) { taps.clear(); return; }
        taps.resize((Phases + 1) * 2 * Radius);
        const double pi = 3.141592653589793;
        const double cutoff = ratio > 1.0 ? 1.0 / ratio : 1.0;
        for (int p = 0; p <= Phases; ++p) {
            float *row = &taps[p * 2 * Radius];
            double total = 0;
            for (int k = 0; k < 2 * Radius; ++k) {
                const double x = k - Radius + 1 - double(p) / Phases;
                const double a = pi * x / Radius;
                const double win = 0.42 + 0.5 * std::cos(a) + 0.08 * std::cos(2 * a);
                row[k] = float(win * (x == 0 ? cutoff : std::sin(pi*x*cutoff)/(pi*x)));
                total += row[k];
            }
            for (int k = 0; k < 2 * Radius; ++k) row[k] /= float(total);
        }
    }
    template<class T> void stereo(const T *center, double fraction, float *out) const {
        float l = 0, r = 0;
        if (taps.empty()) { l = center[0]; r = center[1]; }
        else {
            const float *row = &taps[int(fraction * Phases + 0.5) * 2 * Radius];
            const T *s = center - 4 * (Radius - 1);
            for (int k = 0; k < 2 * Radius; ++k, s += 4) {
                l += s[0] * row[k]; r += s[1] * row[k];
            }
        }
        out[0] = l / 32767.0f; out[1] = r / 32767.0f;
    }
private:
    std::vector<float> taps;
};
