#pragma once
// Finds the time offset between your mix (A) and a reference (B) playing the same music, by cross-correlation.
// No JUCE dependency, so the self-test can run it.
#include <cmath>
#include <complex>
#include <cstdint>
#include <vector>

namespace refdeck
{
struct AlignResult
{
    bool found = false;
    int lag = 0;              // B plays `lag` samples ahead of A (positive) or behind it (negative)
    float correlation = 0.0f; // normalised peak, -1..1 (negative = B is polarity-inverted)
};

inline void fftInPlace (std::vector<std::complex<double>>& x, bool inverse)
{
    const size_t n = x.size();
    for (size_t i = 1, j = 0; i < n; ++i)
    {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap (x[i], x[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1)
    {
        const double ang = 2.0 * 3.14159265358979323846 / (double) len * (inverse ? 1.0 : -1.0);
        const std::complex<double> wl (std::cos (ang), std::sin (ang));
        for (size_t i = 0; i < n; i += len)
        {
            std::complex<double> w (1.0);
            for (size_t k = 0; k < len / 2; ++k)
            {
                const auto u = x[i + k], v = x[i + k + len / 2] * w;
                x[i + k] = u + v;
                x[i + k + len / 2] = u - v;
                w *= wl;
            }
        }
    }
    if (inverse) for (auto& v : x) v /= (double) n;
}

// a and b: the same stretch of time (n samples each). Searches lags within +-maxLag.
inline AlignResult findAlignment (const float* a, const float* b, int n, int maxLag)
{
    AlignResult res;
    if (n < 1024 || maxLag < 1) return res;
    size_t size = 1;
    while (size < (size_t) (n + maxLag + 1)) size <<= 1;
    std::vector<std::complex<double>> A (size), B (size);
    double ea = 0, eb = 0;
    for (int i = 0; i < n; ++i) { A[(size_t) i] = a[i]; B[(size_t) i] = b[i]; ea += (double) a[i] * a[i]; eb += (double) b[i] * b[i]; }
    if (ea <= 1e-9 || eb <= 1e-9) return res;
    fftInPlace (A, false);
    fftInPlace (B, false);
    for (size_t i = 0; i < size; ++i) A[i] *= std::conj (B[i]);
    fftInPlace (A, true);   // A[k] = sum a[m + k] * b[m]  (negative k wraps to the end)
    double best = 0; int bestLag = 0;
    for (int k = -maxLag; k <= maxLag; ++k)
    {
        const double v = A[(size_t) (k >= 0 ? k : (int) size + k)].real();
        // overlap shrinks with the lag; compensate so far lags aren't penalised
        const double scaled = v * (double) n / (double) (n - std::abs (k));
        if (std::abs (scaled) > std::abs (best)) { best = scaled; bestLag = k; }
    }
    res.lag = bestLag;
    res.correlation = (float) (best / std::sqrt (ea * eb));
    res.found = std::abs (res.correlation) > 0.5f;
    return res;
}
} // namespace refdeck
