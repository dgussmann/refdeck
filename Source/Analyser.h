#pragma once
#include <JuceHeader.h>
#include "Dsp/Bands.h"
#include "PluginProcessor.h"

// Message-thread analyser: drains the A/B FIFOs, runs an FFT per stream (4096 / 8192 / 16384 points) and keeps
// per-band spectrum (peak, hold, average), stereo width, balance, correlation and dynamics for the current style.
class Analyser
{
public:
    struct StreamResult
    {
        std::vector<float> spectrumDb;   // smoothed level per band (used for crosshair / level weighting)
        std::vector<float> specPeak;     // fast peak line
        std::vector<float> specHold;     // peak hold
        std::vector<float> specAvg;      // average (or whole-song average when Infinite)
        std::vector<float> width;        // 0..1
        std::vector<float> correlation;  // -1..1
        std::vector<float> dynamicsDb;   // peak-to-average per band
        std::vector<float> balance;      // -1 left .. +1 right
        std::vector<float> widthPeak;    // held maximum width (outer envelope on the Stereo Image page)
        std::vector<float> corrMin, corrMax;  // held range of the correlation per band (Correlation page)
        float totalBalance = 0.0f, totalWidth = 0.0f; // whole signal, 20 Hz - 20 kHz
        float totalCorrelation = 1.0f, totalCorrMin = 1.0f, totalCorrMax = 1.0f;
        double averagedSeconds = 0.0;    // how much audio the Infinite average holds
        bool active = false;             // got audio recently
    };

    Analyser()
    {
        tmpL.resize (1 << 16); tmpR.resize (1 << 16);
        setFftOrder (13);
        setStyle (refdeck::GraphStyle::Plot);
    }

    // FFT size: 12 = 4096, 13 = 8192, 14 = 16384 points
    void setFftOrder (int order)
    {
        order = juce::jlimit (12, 14, order);
        if (fft != nullptr && order == fftOrder) return;
        fftOrder = order;
        size = 1 << order;
        fft = std::make_unique<juce::dsp::FFT> (order);
        window.resize ((size_t) size);
        for (int i = 0; i < size; ++i) window[(size_t) i] = 0.5f - 0.5f * std::cos (2.0f * juce::MathConstants<float>::pi * i / (size - 1));
        for (auto& s : streams) { s.histL.assign ((size_t) size, 0.0f); s.histR.assign ((size_t) size, 0.0f); s.writePos = 0; }
        binsForRate = -1.0;
    }
    int getFftOrder() const { return fftOrder; }

    // Multi-band style: the five edges between its six bands (Hz)
    void setMultiBandEdges (const std::vector<double>& e)
    {
        if (e.size() != 5) return;
        multiBandEdges = e;
        std::sort (multiBandEdges.begin(), multiBandEdges.end());
        if (style == refdeck::GraphStyle::MultiBand) setStyle (style);
    }
    const std::vector<double>& getMultiBandEdges() const { return multiBandEdges; }

    void setStyle (refdeck::GraphStyle s)
    {
        style = s;
        bands = refdeck::makeBands (s);
        if (s == refdeck::GraphStyle::MultiBand)
        {
            std::vector<double> edges { 20.0 };
            edges.insert (edges.end(), multiBandEdges.begin(), multiBandEdges.end());
            edges.push_back (20000.0);
            bands.clear();
            for (size_t i = 0; i + 1 < edges.size(); ++i) bands.push_back ({ edges[i], edges[i + 1], std::sqrt (edges[i] * edges[i + 1]) });
        }
        binsForRate = -1.0;
        for (auto& st : streams) st.reset (bands.size());
    }
    refdeck::GraphStyle getStyle() const { return style; }
    const std::vector<refdeck::Band>& getBands() const { return bands; }

    // Average time for every page; <= 0 = Infinite (the spectrum averages everything since the last reset;
    // other pages fall back to a 10 s average)
    void setHoldSeconds (float s) { averageInfinite = s <= 0.0f; holdSeconds = averageInfinite ? 10.0f : juce::jlimit (0.1f, 30.0f, s); }
    bool isAverageInfinite() const { return averageInfinite; }
    void setWeighting (float dbPerOct) { weighting = dbPerOct; }
    void setEnvelopeHoldSeconds (float s) { envHoldSeconds = juce::jlimit (0.2f, 30.0f, s); }

    // Clears the spectrum lines and the whole-song average (Reset meters, track change)
    void resetSpectrum()
    {
        for (auto& s : streams)
        {
            std::fill (s.res.specPeak.begin(), s.res.specPeak.end(), -120.0f);
            std::fill (s.res.specHold.begin(), s.res.specHold.end(), -120.0f);
            std::fill (s.res.specAvg.begin(), s.res.specAvg.end(), -120.0f);
            std::fill (s.avgPow.begin(), s.avgPow.end(), 0.0);
            std::fill (s.holdTimer.begin(), s.holdTimer.end(), 0.0f);
            s.avgFrames = 0;
            s.res.averagedSeconds = 0.0;
        }
    }

    // call at ~30 Hz
    void update (RefDeckProcessor& p, double tickSeconds)
    {
        const double sr = p.getSampleRateSafe() > 0 ? p.getSampleRateSafe() : 48000.0;
        if (std::abs (sr - binsForRate) > 0.5)
        {
            binsForRate = sr;
            binRanges = refdeck::mapBandsToBins (bands, sr / size, size / 2);
        }
        tickHz = 1.0 / std::max (1.0e-3, tickSeconds);
        historyRunning = p.isHostPlaying() || p.refRunning.load();
        update (p.fifoA, streams[0], sr, tickSeconds);
        update (p.fifoB, streams[1], sr, tickSeconds);
    }

    // Frozen / latched: throw the incoming audio away so the graphs hold still
    void drain (RefDeckProcessor& p)
    {
        while (p.fifoA.pull (tmpL.data(), tmpR.data(), (int) tmpL.size()) > 0) {}
        while (p.fifoB.pull (tmpL.data(), tmpR.data(), (int) tmpL.size()) > 0) {}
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
        std::vector<double> avgPow;              // power average per band (EMA or running mean when Infinite)
        std::vector<float> holdTimer;            // seconds left before a held peak starts to fall
        long long avgFrames = 0;
        History corrHist;
        int dynPos = 0, dynFilled = 0;
        void reset (size_t nb)
        {
            res.spectrumDb.assign (nb, -120.0f);
            res.specPeak.assign (nb, -120.0f);
            res.specHold.assign (nb, -120.0f);
            res.specAvg.assign (nb, -120.0f);
            res.width.assign (nb, 0.0f);
            res.correlation.assign (nb, 1.0f);
            res.dynamicsDb.assign (nb, 0.0f);
            res.balance.assign (nb, 0.0f);
            res.widthPeak.assign (nb, 0.0f);
            res.corrMin.assign (nb, 1.0f);
            res.corrMax.assign (nb, 1.0f);
            res.averagedSeconds = 0.0;
            avgPow.assign (nb, 0.0);
            holdTimer.assign (nb, 0.0f);
            avgFrames = 0;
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
                s.writePos = (s.writePos + 1) % size;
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

        // FFT of L and R (last `size` samples)
        std::vector<float>& fl = fftL; std::vector<float>& fr = fftR;
        fl.assign (2 * (size_t) size, 0.0f); fr.assign (2 * (size_t) size, 0.0f);
        for (int i = 0; i < size; ++i)
        {
            const int idx = (s.writePos + i) % size;
            fl[(size_t) i] = s.histL[(size_t) idx] * window[(size_t) i];
            fr[(size_t) i] = s.histR[(size_t) idx] * window[(size_t) i];
        }
        fft->performRealOnlyForwardTransform (fl.data(), true);
        fft->performRealOnlyForwardTransform (fr.data(), true);

        const int nb = size / 2;
        frame.resize ((size_t) nb);
        const float norm = 16.0f / ((float) size * (float) size); // full-scale sine -> 0 dB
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
        const float peakFall = (float) (24.0 * tick);   // peak line falls 24 dB/s
        const float holdFall = (float) (12.0 * tick);   // a released hold falls 12 dB/s
        {
            // whole-signal balance and width (20 Hz - 20 kHz)
            const double binHz = sr / size;
            const refdeck::BinRange all { std::max (1, (int) (20.0 / binHz)), std::min (size / 2 - 1, (int) (20000.0 / binHz)) };
            const auto st = refdeck::bandStats (frame, all, false);
            s.res.totalBalance += ((float) st.balance - s.res.totalBalance) * a;
            s.res.totalWidth += ((float) st.width - s.res.totalWidth) * a;
            const float c = (float) st.correlation;
            s.res.totalCorrelation += (c - s.res.totalCorrelation) * a;
            const float avg = s.res.totalCorrelation;
            s.res.totalCorrMax = std::max (c, avg + (s.res.totalCorrMax - avg) * envDecay);
            s.res.totalCorrMin = std::min (c, avg + (s.res.totalCorrMin - avg) * envDecay);
        }
        ++s.avgFrames;
        s.res.averagedSeconds += tick;
        for (size_t b = 0; b < bands.size(); ++b)
        {
            const auto st = refdeck::bandStats (frame, binRanges[b], plot);
            float db = 10.0f * std::log10 ((float) st.midPower + 1e-14f);
            if (plot && std::abs (weighting) > 0.01f) db += weighting * (float) std::log2 (bands[b].centre / 1000.0);
            auto& sd = s.res.spectrumDb[b];
            sd = db > sd ? sd + (db - sd) * std::min (1.0f, a * 4.0f) : sd + (db - sd) * a; // faster attack

            // spectrum lines: peak (fast), hold (peak held for the hold time), average (power, or whole-song)
            s.res.specPeak[b] = std::max (db, s.res.specPeak[b] - peakFall);
            if (db >= s.res.specHold[b]) { s.res.specHold[b] = db; s.holdTimer[b] = envHoldSeconds; }
            else if ((s.holdTimer[b] -= (float) tick) <= 0.0f) s.res.specHold[b] = std::max (db, s.res.specHold[b] - holdFall);
            const double p = std::pow (10.0, db / 10.0);
            if (averageInfinite) s.avgPow[b] += (p - s.avgPow[b]) / (double) s.avgFrames;   // running mean
            else s.avgPow[b] += (p - s.avgPow[b]) * a;
            s.res.specAvg[b] = (float) (10.0 * std::log10 (s.avgPow[b] + 1e-14));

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

    std::unique_ptr<juce::dsp::FFT> fft;
    int fftOrder = 13, size = 8192;
    std::vector<float> window, fftL, fftR, tmpL, tmpR;
    refdeck::BinFrame frame;
    refdeck::GraphStyle style = refdeck::GraphStyle::Plot;
    std::vector<refdeck::Band> bands;
    std::vector<refdeck::BinRange> binRanges;
    std::vector<double> multiBandEdges { 60, 250, 500, 2000, 6000 };
    double binsForRate = -1.0;
    float holdSeconds = 0.6f, weighting = 3.0f, envHoldSeconds = 2.0f;
    bool averageInfinite = false;
    double tickHz = 30.0;
    bool historyRunning = false;
    Stream streams[2];
};
