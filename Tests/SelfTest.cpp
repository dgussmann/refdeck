// Command-line self-test for RefDeck's DSP core (no JUCE needed).
#include "Dsp/Loudness.h"
#include "Dsp/ListenFilter.h"
#include "Dsp/Matching.h"
#include "Dsp/Bands.h"
#include <cstdio>
#include <vector>

using namespace refdeck;

static int failures = 0;
static void check (bool ok, const char* what, double got)
{
    std::printf ("%s  %-58s %10.3f\n", ok ? "PASS" : "FAIL", what, got);
    if (! ok) ++failures;
}

static std::vector<float> sine (double fs, double hz, double ampDb, double seconds, double phase = 0)
{
    std::vector<float> v ((size_t) (fs * seconds));
    const double a = dbToGain (ampDb);
    for (size_t i = 0; i < v.size(); ++i) v[i] = (float) (a * std::sin (2 * M_PI * hz * i / fs + phase));
    return v;
}

int main()
{
    for (double fs : { 44100.0, 48000.0, 96000.0 })
    {
        // EBU Tech 3341: 1 kHz stereo sine at -20 dBFS (each channel) reads -20 LUFS
        auto s = sine (fs, 1000.0, -20.0, 20.0);
        auto r = analyseOffline (s.data(), s.data(), (int64_t) s.size(), fs);
        char name[96];
        std::snprintf (name, sizeof name, "integrated, 1 kHz -20 dBFS stereo @ %.1f kHz", fs / 1000);
        check (std::abs (r.integrated + 20.0f) < 0.1f, name, r.integrated);
    }

    {
        // gating: 10 s of tone followed by 10 s of silence must still read the tone's loudness
        const double fs = 48000;
        auto s = sine (fs, 1000.0, -23.0, 10.0);
        s.resize (s.size() * 2, 0.0f);
        auto r = analyseOffline (s.data(), s.data(), (int64_t) s.size(), fs);
        check (std::abs (r.integrated + 23.0f) < 0.1f, "integrated ignores silence (absolute gate)", r.integrated);
    }

    {
        // relative gate: -20 for 10 s then -40 for 10 s -> quiet part gated out (more than 10 LU below)
        const double fs = 48000;
        auto a = sine (fs, 1000.0, -20.0, 10.0), b = sine (fs, 1000.0, -40.0, 10.0);
        a.insert (a.end(), b.begin(), b.end());
        auto r = analyseOffline (a.data(), a.data(), (int64_t) a.size(), fs);
        check (std::abs (r.integrated + 20.0f) < 0.2f, "relative gate removes a part 20 LU quieter", r.integrated);
    }

    {
        // true peak: fs/4 sine at 45 deg phase -> samples hit 0.707 but the waveform peaks at 1.0
        const double fs = 48000;
        auto s = sine (fs, fs / 4, 0.0, 2.0, M_PI / 4);
        float samplePeak = 0; for (float x : s) samplePeak = std::max (samplePeak, std::abs (x));
        auto r = analyseOffline (s.data(), s.data(), (int64_t) s.size(), fs);
        check (gainToDb (samplePeak) < -2.9f, "sample peak of the fs/4 test sine (dBFS)", gainToDb (samplePeak));
        check (r.truePeak > -0.6f && r.truePeak < 0.3f, "true peak finds the inter-sample peak (dBTP)", r.truePeak);
    }

    {
        // momentary / short-term on the real-time meter
        const double fs = 48000;
        LoudnessMeter m; m.prepare (fs, 60);
        auto s = sine (fs, 1000.0, -18.0, 4.0);
        for (size_t i = 0; i < s.size(); i += 512) m.process (s.data() + i, s.data() + i, (int) std::min<size_t> (512, s.size() - i), true);
        check (std::abs (m.momentary.load() + 18.0f) < 0.15f, "momentary loudness of -18 dBFS sine", m.momentary.load());
        check (std::abs (m.shortTerm.load() + 18.0f) < 0.15f, "short-term loudness of -18 dBFS sine", m.shortTerm.load());
        check (std::abs (m.rms.load() + 21.01f) < 0.1f, "RMS of -18 dBFS sine (dBFS, sine = peak - 3 dB)", m.rms.load());
    }

    {
        // listening filter: 2-octave band around 1 kHz, 48 dB/oct
        ListenFilter f; f.prepare (48000); f.setImmediate (1000, 2, 48);
        const double pass = 20 * std::log10 (f.magnitudeAt (1000));
        const double low = 20 * std::log10 (f.magnitudeAt (125));
        const double high = 20 * std::log10 (f.magnitudeAt (8000));
        const double edge = 20 * std::log10 (f.magnitudeAt (500));
        check (std::abs (pass) < 0.5, "filter passband at centre (dB)", pass);
        check (std::abs (edge + 3.0) < 0.6, "filter -3 dB at the lower edge (500 Hz)", edge);
        check (low < -40, "filter rejects 125 Hz, 2 oct below the edge (dB)", low);
        check (high < -40, "filter rejects 8 kHz (dB)", high);

        ListenFilter g; g.prepare (48000); g.setImmediate (1000, 2, 36);
        const double low36 = 20 * std::log10 (g.magnitudeAt (125));
        check (low36 < -30 && low36 > low, "36 dB/oct slope is gentler than 48", low36);

        // process: a 1 kHz tone passes, a 100 Hz tone is removed once the filter fades in
        ListenFilter p; p.prepare (48000);
        auto in = sine (48000, 100, 0, 1.0), in2 = in;
        p.process (in.data(), in2.data(), (int) in.size(), 1000, 2, 48, true);
        float tail = 0; for (size_t i = in.size() / 2; i < in.size(); ++i) tail = std::max (tail, std::abs (in[i]));
        check (gainToDb (tail) < -40, "filter on: 100 Hz tone level after fade-in (dB)", gainToDb (tail));
        auto in3 = sine (48000, 100, 0, 0.5), in4 = in3;
        ListenFilter q; q.prepare (48000);
        q.process (in3.data(), in4.data(), (int) in3.size(), 1000, 2, 48, false);
        float peak = 0; for (float x : in3) peak = std::max (peak, std::abs (x));
        check (std::abs (gainToDb (peak)) < 0.01, "filter off: signal untouched (dB)", gainToDb (peak));
    }

    {
        std::vector<float> refs { -9.0f, -12.0f, -100.0f };
        auto r = computeMatch (MatchMode::BToA, -14.0f, refs, 0, -14.0f);
        check (r.ok && std::abs (r.refGainDb[0] + 5) < 1e-4 && std::abs (r.refGainDb[1] + 2) < 1e-4 && r.refGainDb[2] == 0 && r.mixGainDb == 0,
               "match B to A: refs turned down to the mix", r.refGainDb[0]);
        r = computeMatch (MatchMode::AToB, -14.0f, refs, 1, -14.0f);
        check (r.ok && std::abs (r.mixGainDb - 2) < 1e-4, "match A to B: mix raised to the selected ref", r.mixGainDb);
        r = computeMatch (MatchMode::Target, -10.0f, refs, 0, -14.0f);
        check (r.ok && std::abs (r.mixGainDb + 4) < 1e-4 && std::abs (r.refGainDb[1] + 2) < 1e-4, "match to target -14", r.mixGainDb);
        r = computeMatch (MatchMode::Quietest, -10.0f, refs, 0, -14.0f);
        check (r.ok && std::abs (r.mixGainDb + 2) < 1e-4 && std::abs (r.refGainDb[0] + 3) < 1e-4 && std::abs (r.refGainDb[1]) < 1e-4,
               "match to quietest (-12)", r.mixGainDb);
        r = computeMatch (MatchMode::BToA, -100.0f, refs, 0, -14.0f);
        check (! r.ok, "match B to A refuses without a mix measurement", 0);
    }

    {
        const int counts[] = { 240, 10, 31, 25, 6 };
        for (int s = 0; s < 5; ++s)
        {
            auto b = makeBands ((GraphStyle) s);
            auto bins = mapBandsToBins (b, 48000.0 / 8192, 4096);
            bool ok = (int) b.size() == counts[s];
            for (auto& br : bins) ok = ok && br.first >= 1 && br.last >= br.first && br.last < 4096;
            check (ok, "band layout and bin mapping", (double) b.size());
        }
    }

    std::printf ("\n%s (%d failure%s)\n", failures ? "SELF-TEST FAILED" : "ALL TESTS PASSED", failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}
