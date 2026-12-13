#pragma once
// EBU R128 / ITU-R BS.1770-4 loudness meter: momentary, short-term, integrated (gated),
// 4x true peak, RMS. Plain C++ so it can be unit-tested without JUCE.

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <vector>

namespace refdeck
{

inline float gainToDb (double g, float floorDb = -100.0f)
{
    return g > 0.0 ? std::max (floorDb, (float) (20.0 * std::log10 (g))) : floorDb;
}
inline double dbToGain (double db) { return std::pow (10.0, db / 20.0); }
inline float energyToLufs (double e) { return e > 1.0e-12 ? (float) (-0.691 + 10.0 * std::log10 (e)) : -100.0f; }

struct Biquad
{
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    double z1 = 0, z2 = 0;
    inline double process (double x)
    {
        const double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
    void reset() { z1 = z2 = 0; }
};

// BS.1770 K-weighting at an arbitrary sample rate (coefficient derivation as used by libebur128).
inline void makeKWeighting (double fs, Biquad& shelf, Biquad& hp)
{
    {
        const double f0 = 1681.974450955533, G = 3.999843853973347, Q = 0.7071752369554196;
        const double K = std::tan (M_PI * f0 / fs);
        const double Vh = std::pow (10.0, G / 20.0);
        const double Vb = std::pow (Vh, 0.4996667741545416);
        const double a0 = 1.0 + K / Q + K * K;
        shelf.b0 = (Vh + Vb * K / Q + K * K) / a0;
        shelf.b1 = 2.0 * (K * K - Vh) / a0;
        shelf.b2 = (Vh - Vb * K / Q + K * K) / a0;
        shelf.a1 = 2.0 * (K * K - 1.0) / a0;
        shelf.a2 = (1.0 - K / Q + K * K) / a0;
    }
    {
        const double f0 = 38.13547087602444, Q = 0.5003270373238773;
        const double K = std::tan (M_PI * f0 / fs);
        const double a0 = 1.0 + K / Q + K * K;
        hp.b0 = 1.0; hp.b1 = -2.0; hp.b2 = 1.0;
        hp.a1 = 2.0 * (K * K - 1.0) / a0;
        hp.a2 = (1.0 - K / Q + K * K) / a0;
    }
}

// 4x oversampling true-peak detector (windowed-sinc polyphase interpolator, 12 taps per phase).
class TruePeak
{
public:
    static constexpr int kPhases = 4, kTaps = 12;

    TruePeak()
    {
        const int N = kPhases * kTaps;
        const double centre = (N - 1) * 0.5;
        for (int n = 0; n < N; ++n)
        {
            const double t = (n - centre) / kPhases;
            const double sinc = std::abs (t) < 1e-9 ? 1.0 : std::sin (M_PI * t) / (M_PI * t);
            const double w = 0.42 - 0.5 * std::cos (2 * M_PI * n / (N - 1)) + 0.08 * std::cos (4 * M_PI * n / (N - 1));
            coeffs[n % kPhases][n / kPhases] = (float) (sinc * w);
        }
        for (auto& p : coeffs) // normalise each phase to unity DC gain
        {
            double s = 0; for (float c : p) s += c;
            for (float& c : p) c = (float) (c / s);
        }
    }

    void reset() { std::fill (std::begin (hist), std::end (hist), 0.0f); pos = 0; }

    // returns the max absolute interpolated value for this input sample
    inline float process (float x)
    {
        hist[pos] = x;
        hist[pos + kTaps] = x;
        float peak = std::abs (x);
        const float* h = hist + pos + 1; // oldest..newest
        for (int p = 0; p < kPhases; ++p)
        {
            float acc = 0;
            for (int k = 0; k < kTaps; ++k) acc += coeffs[p][kTaps - 1 - k] * h[k];
            peak = std::max (peak, std::abs (acc));
        }
        pos = (pos + 1) % kTaps;
        return peak;
    }

private:
    float coeffs[kPhases][kTaps] {};
    float hist[2 * kTaps] {};
    int pos = 0;
};

// Stereo loudness meter. process() is real-time safe after prepare().
class LoudnessMeter
{
public:
    void prepare (double sampleRate, double maxSeconds = 3.0 * 3600.0)
    {
        fs = sampleRate;
        for (int c = 0; c < 2; ++c) { makeKWeighting (fs, shelf[c], hp[c]); }
        subBlockLen = std::max (1, (int) std::lround (fs * 0.1));
        blocks.assign ((size_t) (maxSeconds * 10.0) + 4, 0.0f);
        stBlocks.assign ((size_t) (maxSeconds * 10.0) + 4, 0.0f);
        reset();
    }

    void reset()
    {
        for (int c = 0; c < 2; ++c) { shelf[c].reset(); hp[c].reset(); tp[c].reset(); }
        std::fill (std::begin (sub), std::end (sub), 0.0);
        std::fill (std::begin (subMs), std::end (subMs), 0.0);
        std::fill (std::begin (subPeak), std::end (subPeak), 0.0f);
        subIndex = 0; subCount = 0; accE = 0; accMs = 0; accPeak = 0; filled = 0;
        numBlocks.store (0);
        numStBlocks.store (0);
        momentary.store (-100.0f); shortTerm.store (-100.0f);
        truePeakMax.store (-100.0f); truePeakNow.store (-100.0f); rms.store (-100.0f);
        shortTermPeak.store (-100.0f);
        resetPending.store (false);
    }

    void requestReset() { resetPending.store (true); }

    // accumulateIntegrated: whether 400 ms blocks count towards the integrated value
    void process (const float* L, const float* R, int n, bool accumulateIntegrated)
    {
        if (resetPending.load()) reset();
        for (int i = 0; i < n; ++i)
        {
            const float l = L[i], r = R ? R[i] : L[i];
            const double kl = hp[0].process (shelf[0].process (l));
            const double kr = hp[1].process (shelf[1].process (r));
            accE += kl * kl + kr * kr;
            accMs += 0.5 * ((double) l * l + (double) r * r);
            accPeak = std::max (accPeak, std::max (tp[0].process (l), tp[1].process (r)));

            if (++subCount >= subBlockLen)
                finishSubBlock (accumulateIntegrated);
        }
        // denormal protection
        auto flush = [] (double& z) { if (std::abs (z) < 1e-25) z = 0; };
        for (int c = 0; c < 2; ++c)
        {
            flush (shelf[c].z1); flush (shelf[c].z2);
            flush (hp[c].z1);    flush (hp[c].z2);
        }
    }

    // Gated integrated loudness (absolute -70 LUFS, relative -10 LU). Safe to call from another thread.
    float getIntegrated() const
    {
        const size_t count = std::min ((size_t) numBlocks.load(), blocks.size());
        double sum = 0; size_t k = 0;
        for (size_t i = 0; i < count; ++i)
        {
            const double e = blocks[i];
            if (energyToLufs (e) > -70.0f) { sum += e; ++k; }
        }
        if (k == 0) return -100.0f;
        const float relGate = energyToLufs (sum / (double) k) - 10.0f;
        double sum2 = 0; size_t k2 = 0;
        for (size_t i = 0; i < count; ++i)
        {
            const double e = blocks[i];
            const float l = energyToLufs (e);
            if (l > -70.0f && l > relGate) { sum2 += e; ++k2; }
        }
        return k2 ? energyToLufs (sum2 / (double) k2) : -100.0f;
    }

    // Loudness range (EBU Tech 3342): spread between the 10th and 95th percentile of gated short-term loudness.
    // Returns -1 when there is not enough material yet. Safe to call from another thread.
    float getLoudnessRange() const
    {
        const size_t count = std::min ((size_t) numStBlocks.load(), stBlocks.size());
        std::vector<float> vals;
        vals.reserve (count);
        double sum = 0;
        for (size_t i = 0; i < count; ++i)
            if (energyToLufs (stBlocks[i]) > -70.0f) { vals.push_back (stBlocks[i]); sum += stBlocks[i]; }
        if (vals.size() < 2) return -1.0f;
        const float relGate = energyToLufs (sum / (double) vals.size()) - 20.0f;
        std::vector<float> gated;
        gated.reserve (vals.size());
        for (float e : vals) { const float l = energyToLufs (e); if (l > relGate) gated.push_back (l); }
        if (gated.size() < 2) return -1.0f;
        auto pct = [&gated] (double p)
        {
            const size_t k = (size_t) std::lround (p * (double) (gated.size() - 1));
            std::nth_element (gated.begin(), gated.begin() + (long) k, gated.end());
            return gated[k];
        };
        const float lo = pct (0.10), hi = pct (0.95);
        return std::max (0.0f, hi - lo);
    }

    bool hasIntegrated() const { return getIntegrated() > -99.0f; }
    double getMeasuredSeconds() const { return numBlocks.load() * 0.1; }

    std::atomic<float> momentary { -100.0f }, shortTerm { -100.0f };
    std::atomic<float> truePeakMax { -100.0f }, truePeakNow { -100.0f };
    std::atomic<float> rms { -100.0f };
    std::atomic<float> shortTermPeak { -100.0f }; // highest true peak in last 3 s (for PSR)

private:
    void finishSubBlock (bool accumulate)
    {
        sub[subIndex] = accE / (double) subCount;
        subMs[subIndex] = accMs / (double) subCount;
        subPeak[subIndex] = accPeak;
        subIndex = (subIndex + 1) % 30;
        filled = std::min (filled + 1, 30);
        accE = 0; accMs = 0; accPeak = 0; subCount = 0;

        auto meanOf = [this] (int count)
        {
            double s = 0;
            for (int k = 0; k < count; ++k) s += sub[(subIndex - 1 - k + 30) % 30];
            return s / count;
        };
        const int mCount = std::min (filled, 4), sCount = std::min (filled, 30);
        const double mE = meanOf (mCount);
        momentary.store (energyToLufs (mE));
        shortTerm.store (energyToLufs (meanOf (sCount)));

        double ms = 0; for (int k = 0; k < std::min (filled, 3); ++k) ms += subMs[(subIndex - 1 - k + 30) % 30];
        rms.store (gainToDb (std::sqrt (ms / std::min (filled, 3))));

        const float pk = subPeak[(subIndex + 29) % 30];
        truePeakNow.store (gainToDb (pk));
        float stp = 0; for (int k = 0; k < sCount; ++k) stp = std::max (stp, subPeak[(subIndex - 1 - k + 30) % 30]);
        shortTermPeak.store (gainToDb (stp));

        if (accumulate)
        {
            truePeakMax.store (std::max (truePeakMax.load(), gainToDb (pk)));
            if (filled >= 4)
            {
                const int nb = numBlocks.load();
                if ((size_t) nb < blocks.size()) { blocks[(size_t) nb] = (float) mE; numBlocks.store (nb + 1); }
            }
            if (filled >= 30)
            {
                const int ns = numStBlocks.load();
                if ((size_t) ns < stBlocks.size()) { stBlocks[(size_t) ns] = (float) meanOf (30); numStBlocks.store (ns + 1); }
            }
        }
    }

    double fs = 48000.0;
    Biquad shelf[2], hp[2];
    TruePeak tp[2];
    int subBlockLen = 4800, subCount = 0, subIndex = 0, filled = 0;
    double accE = 0, accMs = 0; float accPeak = 0;
    double sub[30] {}, subMs[30] {}; float subPeak[30] {};
    std::vector<float> blocks, stBlocks;
    std::atomic<int> numBlocks { 0 }, numStBlocks { 0 };
    std::atomic<bool> resetPending { false };
};

struct OfflineLoudness { float integrated = -100.0f, truePeak = -100.0f, range = -1.0f; };

// Analyse a whole stereo buffer (used for reference tracks).
inline OfflineLoudness analyseOffline (const float* L, const float* R, int64_t numSamples, double fs)
{
    LoudnessMeter m;
    m.prepare (fs, (double) numSamples / fs + 2.0);
    const int chunk = 4096;
    for (int64_t s = 0; s < numSamples; s += chunk)
    {
        const int n = (int) std::min<int64_t> (chunk, numSamples - s);
        m.process (L + s, R ? R + s : nullptr, n, true);
    }
    return { m.getIntegrated(), m.truePeakMax.load(), m.getLoudnessRange() };
}

} // namespace refdeck
