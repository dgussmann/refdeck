#pragma once
// Whole-track profile for the mix report: loudness, peaks, dynamics (PSR / PLR / LRA), tonal balance,
// stereo width, phase correlation and balance, measured over everything fed in.
// Plain C++ (no JUCE) so it runs on a background thread and in the command-line self-test.

#include "Loudness.h"
#include "Bands.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <numeric>
#include <string>
#include <vector>

namespace refdeck
{

// Report bands: 10 octaves (31.5 Hz .. 16 kHz) for the summary, 31 third-octaves (20 Hz .. 20 kHz) for detail.
inline const std::vector<Band>& reportOctaves()     { static const auto b = makeBands (GraphStyle::Octave);      return b; }
inline const std::vector<Band>& reportThirds()      { static const auto b = makeBands (GraphStyle::ThirdOctave); return b; }

struct BandProfile
{
    double centre = 0;
    float levelDb = -120.0f;   // average mid level, dB (power mean over the analysis)
    float relDb = -120.0f;     // level relative to the track's integrated loudness (loudness-matched tonal balance)
    float width = 0.0f;        // side share 0..1 (energy weighted)
    float corr = 1.0f;         // energy-weighted correlation -1..1
    float corrLow = 1.0f;      // 5th percentile of the per-frame correlation (frames where the band is active)
    float corrNegShare = 0.0f; // share of active frames with correlation below 0
    float balance = 0.0f;      // -1 left .. +1 right (power)
};

// Measurements over time (mix only), so the report can say where in the song something happens.
// Times are song positions in seconds when the host reported them, otherwise seconds into the analysis.
struct TimeSeries
{
    bool hostTime = false;
    double frameHop = 0.0;                         // seconds between spectrum frames
    std::vector<double> frameTime;                 // per spectrum frame
    std::vector<std::vector<float>> octCorr, octEnergy, octWidth, octBal;   // [octave][frame]
    std::vector<float> lowWidth, lowEnergy;        // below 160 Hz, per frame
    std::vector<double> psrTime; std::vector<float> psr;   // gated PSR samples (every 100 ms), time = centre of the 3 s window
    std::vector<float> st;                         // short-term loudness of the same windows (LUFS)
    std::vector<double> peakTime; std::vector<float> peakDb;   // 100 ms blocks whose true peak reached -1.5 dBTP or more
    bool empty() const { return frameTime.empty() && psrTime.empty(); }
};

struct AudioProfile
{
    double seconds = 0.0;          // audio analysed (above the silence gate)
    double sampleRate = 0.0;
    float integrated = -100.0f, truePeak = -100.0f, lra = -1.0f;
    float plr = 0.0f;              // true peak - integrated
    float samplePeak = -100.0f;
    // PSR (short-term true peak - short-term loudness, 3 s windows every 100 ms, gated)
    float psrMedian = 0.0f, psrP10 = 0.0f, psrP90 = 0.0f, psrMean = 0.0f;
    std::vector<float> psrValues;  // for "% of the time above a target"
    float stP10 = -100.0f, stP50 = -100.0f, stP95 = -100.0f;  // short-term loudness distribution
    // PSR in the loud sections only (the drops): median over windows within kDropRange LU of the loudest (stP95).
    // Quiet intros and breakdowns raise the song-wide median by design, so density is judged here.
    static constexpr float kDropRange = 4.0f;
    float psrDrop = 0.0f, stDropFloor = -100.0f;   // stDropFloor stays -100 when not measured
    bool hasDrop() const { return stDropFloor > -99.0f; }
    float dropPsr() const { return hasDrop() ? psrDrop : psrMedian; }
    std::vector<BandProfile> octaves, thirds;
    float widthAll = 0.0f, widthLow = 0.0f, widthHigh = 0.0f;  // side share: 20 Hz-20 kHz, <160 Hz, >=160 Hz
    float corrAll = 1.0f, corrLowAll = 1.0f;                   // full band: energy weighted, 5th percentile
    float balanceAll = 0.0f;
    TimeSeries series;             // mix only (empty for references)
    bool valid() const { return integrated > -99.0f && seconds > 1.0; }

    float shareAtOrAbove (float target) const
    {
        if (psrValues.empty()) return 0.0f;
        size_t n = 0; for (float v : psrValues) if (v >= target) ++n;
        return (float) n / (float) psrValues.size();
    }
};

// Small in-place radix-2 complex FFT (forward), split real / imaginary arrays.
class SimpleFft
{
public:
    explicit SimpleFft (int order) : n (1 << order)
    {
        cosT.resize ((size_t) n / 2); sinT.resize ((size_t) n / 2);
        for (int k = 0; k < n / 2; ++k) { cosT[(size_t) k] = std::cos (2.0 * M_PI * k / n); sinT[(size_t) k] = -std::sin (2.0 * M_PI * k / n); }
        rev.resize ((size_t) n);
        for (int i = 0; i < n; ++i)
        {
            int r = 0; for (int b = 0; b < order; ++b) if (i & (1 << b)) r |= 1 << (order - 1 - b);
            rev[(size_t) i] = r;
        }
    }
    int size() const { return n; }
    void perform (double* re, double* im) const
    {
        for (int i = 0; i < n; ++i)
        {
            const int r = rev[(size_t) i];
            if (i < r) { std::swap (re[i], re[r]); std::swap (im[i], im[r]); }
        }
        for (int len = 2; len <= n; len <<= 1)
        {
            const int half = len / 2, step = n / len;
            for (int i = 0; i < n; i += len)
                for (int j = 0; j < half; ++j)
                {
                    const double wr = cosT[(size_t) (j * step)], wi = sinT[(size_t) (j * step)];
                    const int a = i + j, b = a + half;
                    const double vr = re[b] * wr - im[b] * wi, vi = re[b] * wi + im[b] * wr;
                    re[b] = re[a] - vr; im[b] = im[a] - vi;
                    re[a] += vr; im[a] += vi;
                }
        }
    }
private:
    int n;
    std::vector<double> cosT, sinT;
    std::vector<int> rev;
};

class ProfileBuilder
{
public:
    static constexpr int kFftOrder = 13;   // 8192 points, 50% overlap

    void prepare (double sampleRate, bool trackMoments = false)
    {
        fs = sampleRate > 0 ? sampleRate : 48000.0;
        moments = trackMoments;
        meter.prepare (fs, 4.0 * 3600.0);
        subLen = std::max (1, (int) std::lround (fs * 0.1));
        subL.assign ((size_t) subLen, 0.0f); subR.assign ((size_t) subLen, 0.0f); subFill = 0; subBlocks = 0; subStart = -1.0; anyHostTime = false;
        fftN = 1 << kFftOrder;
        fft = std::make_unique<SimpleFft> (kFftOrder);
        window.resize ((size_t) fftN);
        for (int i = 0; i < fftN; ++i) window[(size_t) i] = 0.5 - 0.5 * std::cos (2.0 * M_PI * i / (fftN - 1));
        ringL.assign ((size_t) fftN, 0.0f); ringR.assign ((size_t) fftN, 0.0f); ringPos = 0; sinceFrame = 0; ringFilled = 0;
        ringTime.assign ((size_t) fftN, -1.0);
        oct = Acc (reportOctaves(), fs, fftN);
        third = Acc (reportThirds(), fs, fftN);
        allBand = Acc ({ Band { 20.0, 20000.0, 632.0 } }, fs, fftN);
        lowBand = Acc ({ Band { 20.0, 160.0, 57.0 } }, fs, fftN);
        highBand = Acc ({ Band { 160.0, 20000.0, 1789.0 } }, fs, fftN);
        st.clear(); psr.clear(); stTime.clear(); frameTimes.clear(); peakT.clear(); peakV.clear(); activeBlocks = 0; samplePeak = 0.0f; frameIndex = 0;
    }

    double getSampleRate() const { return fs; }
    double analysedSeconds() const { return activeBlocks * 0.1; }

    // hostSec: song position of the first sample (seconds), or < 0 when unknown
    void process (const float* L, const float* R, int n, double hostSec = -1.0)
    {
        for (int i = 0; i < n; ++i)
        {
            const float l = L[i], r = R ? R[i] : L[i];
            samplePeak = std::max (samplePeak, std::max (std::abs (l), std::abs (r)));
            if (subFill == 0) { subStart = hostSec >= 0 ? hostSec + i / fs : subBlocks * 0.1; if (hostSec >= 0) anyHostTime = true; }
            subL[(size_t) subFill] = l; subR[(size_t) subFill] = r;
            if (++subFill == subLen) finishSubBlock();
            ringL[(size_t) ringPos] = l; ringR[(size_t) ringPos] = r;
            ringTime[(size_t) ringPos] = hostSec >= 0 ? hostSec + i / fs : -1.0;
            ringPos = (ringPos + 1) % fftN;
            ringFilled = std::min (ringFilled + 1, fftN);
            if (++sinceFrame >= fftN / 2 && ringFilled == fftN) { sinceFrame = 0; doFrame(); }
        }
    }

    AudioProfile finish() const
    {
        AudioProfile p;
        p.sampleRate = fs;
        p.seconds = analysedSeconds();
        p.integrated = meter.getIntegrated();
        p.truePeak = meter.truePeakMax.load();
        p.lra = meter.getLoudnessRange();
        p.samplePeak = gainToDb (samplePeak);
        p.plr = p.integrated > -99.0f && p.truePeak > -99.0f ? p.truePeak - p.integrated : 0.0f;

        // PSR / short-term loudness: gated like the loudness range (absolute -70, relative -20 LU)
        std::vector<float> psrG, stG; std::vector<double> tG;
        if (! st.empty())
        {
            double sum = 0; size_t k = 0;
            for (float v : st) if (v > -70.0f) { sum += std::pow (10.0, v / 10.0); ++k; }
            const float rel = k ? (float) (10.0 * std::log10 (sum / (double) k)) - 20.0f : -70.0f;
            for (size_t i = 0; i < st.size(); ++i)
                if (st[i] > -70.0f && st[i] > rel) { psrG.push_back (psr[i]); stG.push_back (st[i]); tG.push_back (stTime[i]); }
        }
        if (! psrG.empty())
        {
            p.psrValues = psrG;
            p.psrMedian = percentile (psrG, 0.5); p.psrP10 = percentile (psrG, 0.1); p.psrP90 = percentile (psrG, 0.9);
            p.psrMean = (float) (std::accumulate (psrG.begin(), psrG.end(), 0.0) / (double) psrG.size());
            p.stP10 = percentile (stG, 0.10); p.stP50 = percentile (stG, 0.5); p.stP95 = percentile (stG, 0.95);
            std::vector<float> loud;
            const float floorSt = p.stP95 - AudioProfile::kDropRange;
            for (size_t i = 0; i < stG.size(); ++i) if (stG[i] >= floorSt) loud.push_back (psrG[i]);
            if (loud.size() >= 20) { p.psrDrop = percentile (loud, 0.5); p.stDropFloor = floorSt; }   // 2 s of windows at least
        }

        p.octaves = oct.result (p.integrated);
        p.thirds = third.result (p.integrated);
        const auto a = allBand.result (p.integrated), lo = lowBand.result (p.integrated), hi = highBand.result (p.integrated);
        p.widthAll = a[0].width; p.corrAll = a[0].corr; p.corrLowAll = a[0].corrLow; p.balanceAll = a[0].balance;
        p.widthLow = lo[0].width; p.widthHigh = hi[0].width;

        if (moments)
        {
            auto& ts = p.series;
            ts.hostTime = anyHostTime;
            ts.frameHop = (fftN / 2) / fs;
            ts.frameTime = frameTimes;
            ts.octCorr = oct.frameCorr; ts.octEnergy = oct.frameEnergy; ts.octWidth = oct.frameWidth; ts.octBal = oct.frameBal;
            ts.lowWidth = lowBand.frameWidth[0]; ts.lowEnergy = lowBand.frameEnergy[0];
            ts.psrTime = tG; ts.psr = psrG; ts.st = stG;
            ts.peakTime = peakT; ts.peakDb = peakV;
        }
        return p;
    }

private:
    // Per-band accumulators
    struct Acc
    {
        std::vector<Band> bands;
        std::vector<BinRange> bins;
        std::vector<double> mid, side, l, r, x;
        std::vector<std::vector<float>> frameCorr, frameEnergy, frameWidth, frameBal;
        long long frames = 0;
        static constexpr size_t kMaxFrames = 40000;
        Acc() = default;
        Acc (const std::vector<Band>& b, double fs, int n) : bands (b)
        {
            bins = mapBandsToBins (bands, fs / n, n / 2);
            const size_t nb = bands.size();
            mid.assign (nb, 0); side.assign (nb, 0); l.assign (nb, 0); r.assign (nb, 0); x.assign (nb, 0);
            frameCorr.assign (nb, {}); frameEnergy.assign (nb, {}); frameWidth.assign (nb, {}); frameBal.assign (nb, {});
        }
        void add (const BinFrame& f)
        {
            ++frames;
            for (size_t b = 0; b < bands.size(); ++b)
            {
                double sl = 0, sr = 0, sx = 0, sm = 0, ss = 0;
                for (int i = bins[b].first; i <= bins[b].last; ++i)
                { sl += f.pl[(size_t) i]; sr += f.pr[(size_t) i]; sx += f.cross[(size_t) i]; sm += f.mid[(size_t) i]; ss += f.side[(size_t) i]; }
                mid[b] += sm; side[b] += ss; l[b] += sl; r[b] += sr; x[b] += sx;
                const double e = sl + sr;
                if (frameEnergy[b].size() >= kMaxFrames) continue;   // about an hour; enough for the percentiles
                frameEnergy[b].push_back ((float) e);
                frameCorr[b].push_back (sl > 1e-20 && sr > 1e-20 ? (float) std::clamp (sx / std::sqrt (sl * sr), -1.0, 1.0) : 1.0f);
                frameWidth[b].push_back ((sm + ss) > 1e-20 ? (float) (ss / (sm + ss)) : 0.0f);
                frameBal[b].push_back (e > 1e-20 ? (float) std::clamp ((sr - sl) / e, -1.0, 1.0) : 0.0f);
            }
        }
        std::vector<BandProfile> result (float integrated) const
        {
            std::vector<BandProfile> out (bands.size());
            for (size_t b = 0; b < bands.size(); ++b)
            {
                auto& o = out[b];
                o.centre = bands[b].centre;
                if (frames == 0) continue;
                const int nBins = bins[b].last - bins[b].first + 1;
                // level: mean power per frame (summed over the band's bins) - the same scale as the Spectrum page's bars
                (void) nBins;
                const double m = mid[b] / (double) frames;
                o.levelDb = (float) (10.0 * std::log10 (m + 1e-14));
                o.relDb = integrated > -99.0f ? o.levelDb - integrated : o.levelDb;
                o.width = (mid[b] + side[b]) > 1e-20 ? (float) (side[b] / (mid[b] + side[b])) : 0.0f;
                o.corr = (l[b] > 1e-20 && r[b] > 1e-20) ? (float) std::clamp (x[b] / std::sqrt (l[b] * r[b]), -1.0, 1.0) : 1.0f;
                o.balance = (l[b] + r[b]) > 1e-20 ? (float) std::clamp ((r[b] - l[b]) / (l[b] + r[b]), -1.0, 1.0) : 0.0f;
                // correlation spread over the frames where the band is active (within 15 dB of its average)
                const double meanE = (l[b] + r[b]) / (double) frames;
                std::vector<float> active;
                for (size_t k = 0; k < frameCorr[b].size(); ++k)
                    if (frameEnergy[b][k] > meanE * 0.0316) active.push_back (frameCorr[b][k]);
                if (! active.empty())
                {
                    o.corrLow = percentile (active, 0.05);
                    size_t neg = 0; for (float c : active) if (c < 0.0f) ++neg;
                    o.corrNegShare = (float) neg / (float) active.size();
                }
            }
            return out;
        }
    };

    static float percentile (std::vector<float> v, double q)
    {
        if (v.empty()) return 0.0f;
        const size_t k = (size_t) std::lround (q * (double) (v.size() - 1));
        std::nth_element (v.begin(), v.begin() + (long) k, v.end());
        return v[k];
    }

    void finishSubBlock()
    {
        meter.process (subL.data(), subR.data(), subLen, true);
        subFill = 0;
        ++subBlocks;
        const float m = meter.momentary.load();
        if (m > -70.0f) ++activeBlocks;
        const float tpNow = meter.truePeakNow.load();
        if (moments && tpNow >= -1.5f && peakT.size() < 200000) { peakT.push_back (subStart); peakV.push_back (tpNow); }
        if (subBlocks >= 30)   // a full 3 s short-term window
        {
            const float s = meter.shortTerm.load();
            st.push_back (s);
            stTime.push_back (subStart + 0.1 - 1.5);   // centre of the 3 s window that ends with this block
            psr.push_back (meter.shortTermPeak.load() - s);
        }
    }

    void doFrame()
    {
        zr.resize ((size_t) fftN); zi.resize ((size_t) fftN);
        double e = 0;
        for (int i = 0; i < fftN; ++i)
        {
            const int idx = (ringPos + i) % fftN;
            const double w = window[(size_t) i];
            zr[(size_t) i] = ringL[(size_t) idx] * w;
            zi[(size_t) i] = ringR[(size_t) idx] * w;
            e += (double) ringL[(size_t) idx] * ringL[(size_t) idx] + (double) ringR[(size_t) idx] * ringR[(size_t) idx];
        }
        if (e / fftN < 1e-9) return;   // below about -90 dBFS: silence, skip
        fft->perform (zr.data(), zi.data());
        const int nb = fftN / 2;
        frame.resize ((size_t) nb);
        const double norm = 16.0 / ((double) fftN * (double) fftN) / 1.5;   // full-scale sine -> 0 dB summed over a band (Hann ENBW 1.5)
        for (int k = 0; k < nb; ++k)
        {
            // separate the two real spectra packed into one complex FFT: L = (Z[k] + conj Z[N-k]) / 2, R = (Z[k] - conj Z[N-k]) / 2i
            const int m = (fftN - k) % fftN;
            const double ar = zr[(size_t) k], ai = zi[(size_t) k], br = zr[(size_t) m], bi = -zi[(size_t) m];
            const double lr = 0.5 * (ar + br), li = 0.5 * (ai + bi);
            const double rr = 0.5 * (ai - bi), ri = -0.5 * (ar - br);
            const double pl = lr * lr + li * li, pr = rr * rr + ri * ri;
            const double cross = lr * rr + li * ri;
            const double mr = 0.5 * (lr + rr), mi = 0.5 * (li + ri), sr = 0.5 * (lr - rr), si = 0.5 * (li - ri);
            frame.pl[(size_t) k] = (float) (pl * norm);
            frame.pr[(size_t) k] = (float) (pr * norm);
            frame.cross[(size_t) k] = (float) (cross * norm);
            frame.mid[(size_t) k] = (float) ((mr * mr + mi * mi) * norm);
            frame.side[(size_t) k] = (float) ((sr * sr + si * si) * norm);
        }
        oct.add (frame); third.add (frame); allBand.add (frame); lowBand.add (frame); highBand.add (frame);
        if (moments && frameTimes.size() < Acc::kMaxFrames)
        {
            const double t = ringTime[(size_t) ((ringPos + fftN / 2) % fftN)];
            frameTimes.push_back (t >= 0 ? t : frameIndex * (fftN / 2) / fs);
        }
        ++frameIndex;
    }

    double fs = 48000.0;
    bool moments = false;
    LoudnessMeter meter;
    int subLen = 4800, subFill = 0;
    long long subBlocks = 0, activeBlocks = 0, frameIndex = 0;
    std::vector<float> subL, subR, st, psr;
    float samplePeak = 0.0f;
    int fftN = 8192, ringPos = 0, sinceFrame = 0, ringFilled = 0;
    std::unique_ptr<SimpleFft> fft;
    std::vector<double> window, ringTime, zr, zi;
    std::vector<float> ringL, ringR;
    BinFrame frame;
    Acc oct, third, allBand, lowBand, highBand;
    std::vector<double> stTime, frameTimes, peakT;
    std::vector<float> peakV;
    double subStart = -1.0;
    bool anyHostTime = false;
};

// Profile of a whole stereo buffer (reference tracks). `cancel` is polled between chunks.
template <typename CancelFn>
inline bool profileBuffer (const float* L, const float* R, int64_t numSamples, double fs, AudioProfile& out, CancelFn cancel)
{
    ProfileBuilder b;
    b.prepare (fs);
    const int chunk = 1 << 15;
    for (int64_t s = 0; s < numSamples; s += chunk)
    {
        if (cancel()) return false;
        const int n = (int) std::min<int64_t> (chunk, numSamples - s);
        b.process (L + s, R ? R + s : nullptr, n);
    }
    out = b.finish();
    return true;
}

} // namespace refdeck
