#pragma once
#include <JuceHeader.h>
#include "Dsp/Bands.h"
#include "PluginProcessor.h"

// Message-thread analyser: drains the A/B FIFOs, runs an 8192-point FFT per stream and keeps smoothed
// per-band spectrum, stereo width, correlation and dynamics values for the current graph style.
class Analyser
{
public:
    static constexpr int kOrder = 13, kSize = 1 << kOrder;

    struct StreamResult
    {
        std::vector<float> spectrumDb;   // per band
        std::vector<float> width;        // 0..1
        std::vector<float> correlation;  // -1..1
        std::vector<float> dynamicsDb;   // peak-to-average per band
        std::vector<float> balance;      // -1 left .. +1 right
        std::vector<float> widthPeak;    // held maximum width (outer envelope on the Stereo Image page)
        std::vector<float> corrMin, corrMax;  // held range of the correlation per band (Correlation page)
        float totalBalance = 0.0f, totalWidth = 0.0f; // whole signal, 20 Hz - 20 kHz
        float totalCorrelation = 1.0f, totalCorrMin = 1.0f, totalCorrMax = 1.0f;
        bool active = false;             // got audio recently
    };

    Analyser() : fft (kOrder)
    {
        window.resize (kSize);
        for (int i = 0; i < kSize; ++i) window[(size_t) i] = 0.5f - 0.5f * std::cos (2.0f * juce::MathConstants<float>::pi * i / (kSize - 1));
        for (auto& s : streams) { s.histL.assign (kSize, 0.0f); s.histR.assign (kSize, 0.0f); }
        tmpL.resize (1 << 16); tmpR.resize (1 << 16);
        setStyle (refdeck::GraphStyle::Plot);
    }

    void setStyle (refdeck::GraphStyle s)
    {
        style = s;
        bands = refdeck::makeBands (s);
        binsForRate = -1.0;
        for (auto& st : streams) st.reset (bands.size());
    }
    refdeck::GraphStyle getStyle() const { return style; }
    const std::vector<refdeck::Band>& getBands() const { return bands; }

    void setHoldSeconds (float s) { holdSeconds = juce::jlimit (0.1f, 10.0f, s); }
    void setWeighting (float dbPerOct) { weighting = dbPerOct; }
    void setEnvelopeHoldSeconds (float s) { envHoldSeconds = juce::jlimit (0.2f, 30.0f, s); }

    // call at ~30 Hz
    void update (RefDeckProcessor& p, double tickSeconds)
    {
        const double sr = p.getSampleRateSafe() > 0 ? p.getSampleRateSafe() : 48000.0;
        if (std::abs (sr - binsForRate) > 0.5)
        {
            binsForRate = sr;
            binRanges = refdeck::mapBandsToBins (bands, sr / kSize, kSize / 2);
        }
        tickHz = 1.0 / std::max (1.0e-3, tickSeconds);
        historyRunning = p.isHostPlaying() || p.refRunning.load();
        update (p.fifoA, streams[0], sr, tickSeconds);
        update (p.fifoB, streams[1], sr, tickSeconds);
    }

    const StreamResult& result (int stream) const { return streams[stream].res; }

    // Full-band correlation over time (one value per tick, ~30 Hz, up to 10 minutes). kGap marks silence.
    static constexpr float kGap = -9.0f;
    static constexpr int kHistoryLen = 30 * 600;
    struct History { std::vector<float> v = std::vector<float> (kHistoryLen, kGap); int pos = 0, count = 0; };
    const History& correlationHistory (int stream) const { return streams[stream].corrHist; }
    double tickRate() const { return tickHz; }
    void resetHistory() { for (auto& s : streams) s.corrHist = History(); }

private:
    struct Stream
    {
        std::vector<float> histL, histR;
        int writePos = 0;
        int silentTicks = 1000;
        StreamResult res;
        std::vector<std::vector<float>> dynHist; // [band][frame] band power (linear)
        History corrHist;
        int dynPos = 0, dynFilled = 0;
        void reset (size_t nb)
        {
            res.spectrumDb.assign (nb, -120.0f);
            res.width.assign (nb, 0.0f);
            res.correlation.assign (nb, 1.0f);
            res.dynamicsDb.assign (nb, 0.0f);
            res.balance.assign (nb, 0.0f);
            res.widthPeak.assign (nb, 0.0f);
            res.corrMin.assign (nb, 1.0f);
            res.corrMax.assign (nb, 1.0f);
            dynHist.assign (nb, std::vector<float> (kDynFrames, 0.0f));
            dynPos = 0; dynFilled = 0;
        }
    };
    static constexpr int kDynFrames = 90; // ≈3 s at 30 Hz

    void update (StereoFifo& fifo, Stream& s, double sr, double tick)
    {
        int got = 0;
        for (;;)
        {
            const int n = fifo.pull (tmpL.data(), tmpR.data(), (int) tmpL.size());
            if (n <= 0) break;
            got += n;
            for (int i = 0; i < n; ++i)
            {
                s.histL[(size_t) s.writePos] = tmpL[(size_t) i];
                s.histR[(size_t) s.writePos] = tmpR[(size_t) i];
                s.writePos = (s.writePos + 1) % kSize;
            }
        }
        auto pushHistory = [&s] (float v)
        {
            s.corrHist.v[(size_t) s.corrHist.pos] = v;
            s.corrHist.pos = (s.corrHist.pos + 1) % kHistoryLen;
            s.corrHist.count = std::min (s.corrHist.count + 1, kHistoryLen);
        };
        if (got == 0)
        {
            if (++s.silentTicks > 15) s.res.active = false;
            // brief pauses between audio blocks hold the last value; a real stop shows as a gap
            if (historyRunning) pushHistory (s.res.active ? s.res.totalCorrelation : kGap);
            return;
        }
        s.silentTicks = 0;
        s.res.active = true;

        // FFT of L and R (last kSize samples)
        std::vector<float>& fl = fftL; std::vector<float>& fr = fftR;
        fl.assign (2 * kSize, 0.0f); fr.assign (2 * kSize, 0.0f);
        for (int i = 0; i < kSize; ++i)
        {
            const int idx = (s.writePos + i) % kSize;
            fl[(size_t) i] = s.histL[(size_t) idx] * window[(size_t) i];
            fr[(size_t) i] = s.histR[(size_t) idx] * window[(size_t) i];
        }
        fft.performRealOnlyForwardTransform (fl.data(), true);
        fft.performRealOnlyForwardTransform (fr.data(), true);

        const int nb = kSize / 2;
        frame.resize ((size_t) nb);
        const float norm = 16.0f / ((float) kSize * (float) kSize); // full-scale sine -> 0 dB
        for (int k = 0; k < nb; ++k)
        {
            const float lr = fl[(size_t) (2 * k)], li = fl[(size_t) (2 * k + 1)];
            const float rr = fr[(size_t) (2 * k)], ri = fr[(size_t) (2 * k + 1)];
            frame.pl[(size_t) k] = (lr * lr + li * li) * norm;
            frame.pr[(size_t) k] = (rr * rr + ri * ri) * norm;
            frame.cross[(size_t) k] = (lr * rr + li * ri) * norm;
            const float mr = 0.5f * (lr + rr), mi = 0.5f * (li + ri), sr2 = 0.5f * (lr - rr), si = 0.5f * (li - ri);
            frame.mid[(size_t) k] = (mr * mr + mi * mi) * norm;
            frame.side[(size_t) k] = (sr2 * sr2 + si * si) * norm;
        }

        const bool plot = style == refdeck::GraphStyle::Plot;
        const float a = (float) (1.0 - std::exp (-tick / holdSeconds));
        const float envDecay = (float) std::exp (-tick / envHoldSeconds);
        {
            // whole-signal balance and width (20 Hz - 20 kHz)
            const double binHz = sr / kSize;
            const refdeck::BinRange all { std::max (1, (int) (20.0 / binHz)), std::min (kSize / 2 - 1, (int) (20000.0 / binHz)) };
            const auto st = refdeck::bandStats (frame, all, false);
            s.res.totalBalance += ((float) st.balance - s.res.totalBalance) * a;
            s.res.totalWidth += ((float) st.width - s.res.totalWidth) * a;
            const float c = (float) st.correlation;
            s.res.totalCorrelation += (c - s.res.totalCorrelation) * a;
            const float avg = s.res.totalCorrelation;
            s.res.totalCorrMax = std::max (c, avg + (s.res.totalCorrMax - avg) * envDecay);
            s.res.totalCorrMin = std::min (c, avg + (s.res.totalCorrMin - avg) * envDecay);
        }
        for (size_t b = 0; b < bands.size(); ++b)
        {
            const auto st = refdeck::bandStats (frame, binRanges[b], plot);
            float db = 10.0f * std::log10 ((float) st.midPower + 1e-14f);
            if (plot && std::abs (weighting) > 0.01f) db += weighting * (float) std::log2 (bands[b].centre / 1000.0);
            auto& sd = s.res.spectrumDb[b];
            sd = db > sd ? sd + (db - sd) * std::min (1.0f, a * 4.0f) : sd + (db - sd) * a; // faster attack
            s.res.width[b] += ((float) st.width - s.res.width[b]) * a;
            s.res.correlation[b] += ((float) st.correlation - s.res.correlation[b]) * a;
            s.res.balance[b] += ((float) st.balance - s.res.balance[b]) * a;
            s.res.widthPeak[b] = std::max (s.res.width[b], s.res.widthPeak[b] * envDecay);
            // correlation range: jumps out to new extremes, relaxes back towards the average over the hold time
            const float c = (float) st.correlation, avg = s.res.correlation[b];
            s.res.corrMax[b] = std::max (c, avg + (s.res.corrMax[b] - avg) * envDecay);
            s.res.corrMin[b] = std::min (c, avg + (s.res.corrMin[b] - avg) * envDecay);

            s.dynHist[b][(size_t) s.dynPos] = (float) st.midPower;
        }
        pushHistory (s.res.totalCorrelation);
        s.dynPos = (s.dynPos + 1) % kDynFrames;
        s.dynFilled = std::min (s.dynFilled + 1, kDynFrames);
        for (size_t b = 0; b < bands.size(); ++b)
        {
            float mx = 0; double sum = 0;
            for (int k = 0; k < s.dynFilled; ++k) { const float v = s.dynHist[b][(size_t) k]; mx = std::max (mx, v); sum += v; }
            const double mean = sum / std::max (1, s.dynFilled);
            const float d = mean > 1e-14 ? (float) (10.0 * std::log10 (mx / mean)) : 0.0f;
            s.res.dynamicsDb[b] += (d - s.res.dynamicsDb[b]) * a;
        }
    }

    juce::dsp::FFT fft;
    std::vector<float> window, fftL, fftR, tmpL, tmpR;
    refdeck::BinFrame frame;
    refdeck::GraphStyle style = refdeck::GraphStyle::Plot;
    std::vector<refdeck::Band> bands;
    std::vector<refdeck::BinRange> binRanges;
    double binsForRate = -1.0;
    float holdSeconds = 0.6f, weighting = 3.0f, envHoldSeconds = 2.0f;
    double tickHz = 30.0;
    bool historyRunning = false;
    Stream streams[2];
};
