// Command-line self-test for RefDeck's DSP core (no JUCE needed).
#include "Dsp/Loudness.h"
#include "Dsp/ListenFilter.h"
#include "Dsp/Matching.h"
#include "Dsp/Bands.h"
#include "Dsp/Monitor.h"
#include "Dsp/MusicalTime.h"
#include "Dsp/Align.h"
#include "Dsp/DocExport.h"
#include "Dsp/Phasing.h"
#include "Dsp/Compare.h"
#include "Dsp/Lanes.h"
#include "Dsp/Sources.h"
#include "Dsp/ClaudeBrief.h"
#include "Dsp/GuideReport.h"
#include "Bus/BusReader.h"
#include <random>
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
        // EBU Tech 3342 case 1: 20 s at -20 dBFS then 20 s at -30 dBFS -> LRA 10 LU (+-1)
        const double fs = 48000;
        auto a = sine (fs, 1000.0, -20.0, 20.0), b = sine (fs, 1000.0, -30.0, 20.0);
        a.insert (a.end(), b.begin(), b.end());
        auto r = analyseOffline (a.data(), a.data(), (int64_t) a.size(), fs);
        check (std::abs (r.range - 10.0f) < 1.0f, "loudness range, EBU 3342 case 1 (LU)", r.range);
        auto c = sine (fs, 1000.0, -20.0, 20.0);
        auto rc = analyseOffline (c.data(), c.data(), (int64_t) c.size(), fs);
        check (rc.range >= 0.0f && rc.range < 0.2f, "loudness range of a steady tone (LU)", rc.range);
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

        for (int slope : { 12, 24 })
        {
            ListenFilter q; q.prepare (48000); q.setImmediate (1000, 2, slope);
            const double oneOct = 20 * std::log10 (q.magnitudeAt (250));   // an octave below the 500 Hz edge
            char name[64]; std::snprintf (name, sizeof name, "%d dB/oct slope: about %d dB down an octave out", slope, slope);
            check (oneOct < -(slope - 4.0) && oneOct > -(slope + 4.0), name, oneOct);
        }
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
        check (r.ok && std::abs (r.mixGainDb - 2) < 1e-4 && std::abs (r.refGainDb[0] + 3) < 1e-4 && std::abs (r.refGainDb[1]) < 1e-4,
               "match all to B: mix and other refs to the selected ref", r.mixGainDb);
        r = computeMatch (MatchMode::Target, -10.0f, refs, 0, -14.0f);
        check (r.ok && std::abs (r.mixGainDb + 4) < 1e-4 && std::abs (r.refGainDb[1] + 2) < 1e-4, "match to target -14", r.mixGainDb);
        r = computeMatch (MatchMode::Quietest, -10.0f, refs, 0, -14.0f);
        check (r.ok && std::abs (r.mixGainDb + 2) < 1e-4 && std::abs (r.refGainDb[0] + 3) < 1e-4 && std::abs (r.refGainDb[1]) < 1e-4,
               "match to quietest (-12)", r.mixGainDb);
        r = computeMatch (MatchMode::BToA, -14.0f, refs, 1, -14.0f, false);
        check (r.ok && r.applies[1] && ! r.applies[0] && std::abs (r.refGainDb[1] + 2) < 1e-4,
               "match all OFF: only the selected ref is matched", r.refGainDb[1]);
        std::vector<float> refs2 { -20.0f, -12.0f };
        r = computeMatch (MatchMode::Quietest, -10.0f, refs2, 1, -14.0f, true);
        check (r.ok && std::abs (r.mixGainDb + 10) < 1e-4, "quietest, match all ON: everything to -20", r.mixGainDb);
        r = computeMatch (MatchMode::Quietest, -10.0f, refs2, 1, -14.0f, false);
        check (r.ok && std::abs (r.mixGainDb + 2) < 1e-4 && ! r.applies[0], "quietest, match all OFF: mix and selected to -12", r.mixGainDb);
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


    {
        // stereo image: balance per band from bin powers
        BinFrame f; f.resize (8);
        for (int i = 0; i < 8; ++i) { f.pl[(size_t) i] = 1.0f; f.pr[(size_t) i] = 0.25f; f.mid[(size_t) i] = 0.5f; f.side[(size_t) i] = 0.1f; }
        auto st = bandStats (f, { 1, 6 }, false);
        check (std::abs (st.balance + 0.6) < 1e-6, "balance: left 4x the power of right = -0.6 (leans left)", st.balance);
        for (int i = 0; i < 8; ++i) f.pr[(size_t) i] = 1.0f;
        st = bandStats (f, { 1, 6 }, false);
        check (std::abs (st.balance) < 1e-9, "balance: equal L and R = centred", st.balance);
    }

    {
        // monitor modes (after the 10 ms glide)
        auto run = [] (MonitorMode m, bool swap, float l, float r)
        {
            MonitorMatrix mm; mm.prepare (48000);
            std::vector<float> L (2048, l), R (2048, r);
            mm.process (L.data(), R.data(), 2048, m, swap);
            return std::pair<float, float> { L.back(), R.back() };
        };
        auto o = run (MonitorMode::Mono, false, 1.0f, 0.0f);
        check (std::abs (o.first - 0.5f) < 1e-5 && std::abs (o.second - 0.5f) < 1e-5, "monitor Mono: (L+R)/2 in both", o.first);
        o = run (MonitorMode::Sides, false, 1.0f, 0.2f);
        check (std::abs (o.first - 0.4f) < 1e-5 && std::abs (o.second - 0.4f) < 1e-5, "monitor Sides: (L-R)/2 in both", o.first);
        o = run (MonitorMode::Sides, false, 0.7f, 0.7f);
        check (std::abs (o.first) < 1e-6, "monitor Sides: mono content cancels", o.first);
        o = run (MonitorMode::Left, false, 0.3f, 0.9f);
        check (std::abs (o.first - 0.3f) < 1e-6 && std::abs (o.second - 0.3f) < 1e-6, "monitor L: left in both speakers", o.second);
        o = run (MonitorMode::Right, false, 0.3f, 0.9f);
        check (std::abs (o.first - 0.9f) < 1e-6 && std::abs (o.second - 0.9f) < 1e-6, "monitor R: right in both speakers", o.first);
        o = run (MonitorMode::Stereo, true, 0.3f, 0.9f);
        check (std::abs (o.first - 0.9f) < 1e-6 && std::abs (o.second - 0.3f) < 1e-6, "monitor Swap: L and R exchanged", o.first);
        {
            MonitorMatrix sip; sip.prepare (48000);
            std::vector<float> L (2048, 0.3f), R (2048, 0.9f);
            sip.process (L.data(), R.data(), 2048, MonitorMode::Left, false, true);
            check (std::abs (L.back() - 0.3f) < 1e-6 && std::abs (R.back()) < 1e-6, "solo in place: L only from the left speaker", R.back());
        }
        MonitorMatrix mm; mm.prepare (48000);
        std::vector<float> L (100, 1.0f), R (100, 0.0f);
        mm.process (L.data(), R.data(), 100, MonitorMode::Right, false);
        check (L[0] > 0.95f && L[99] < 1.0f && L[99] > 0.0f, "monitor switch glides (no click)", L[99]);
    }

    {
        // low-pass / high-pass filter types
        ListenFilter lp; lp.prepare (48000); lp.setImmediate (1000, 2, 48, FilterType::LowPass);
        const double lpPass = 20 * std::log10 (lp.magnitudeAt (100)), lpStop = 20 * std::log10 (lp.magnitudeAt (4000));
        check (std::abs (lpPass) < 0.1 && lpStop < -40, "low-pass at 1 kHz passes 100 Hz, rejects 4 kHz", lpStop);
        ListenFilter hp; hp.prepare (48000); hp.setImmediate (1000, 2, 48, FilterType::HighPass);
        const double hpPass = 20 * std::log10 (hp.magnitudeAt (10000)), hpStop = 20 * std::log10 (hp.magnitudeAt (250));
        check (std::abs (hpPass) < 0.1 && hpStop < -40, "high-pass at 1 kHz passes 10 kHz, rejects 250 Hz", hpStop);
        const auto pr = passRange (FilterType::Band, 1000, 2);
        check (std::abs (pr.lowHz - 500) < 1e-6 && std::abs (pr.highHz - 2000) < 1e-6, "band pass range 500 Hz - 2 kHz", pr.lowHz);
    }

    {
        // bars / beats
        auto b = secondsToBarsBeats (0.0, 120, 4, 4);
        check (b.bar == 1 && b.beat == 1 && b.sixteenth == 1 && b.ms == 0.0, "1.1.1 at 0 s", b.bar);
        b = secondsToBarsBeats (8.0 + 0.5 + 0.125, 120, 4, 4); // bar 5, beat 2, 16th 2 at 120 BPM
        check (b.bar == 5 && b.beat == 2 && b.sixteenth == 2 && b.ms < 0.01, "8.625 s @ 120 BPM = 5.2.2", b.bar * 100 + b.beat * 10 + b.sixteenth);
        refdeck::BarsBeats x { 17, 3, 4, 12.0 };
        const double sec = barsBeatsToSeconds (x, 124, 4, 4);
        b = secondsToBarsBeats (sec, 124, 4, 4);
        check (b.bar == 17 && b.beat == 3 && b.sixteenth == 4 && std::abs (b.ms - 12.0) < 0.01, "bars/beats round trip 17.3.4 +12 ms @ 124", b.ms);
        b = secondsToBarsBeats (3.0, 120, 6, 8); // 6/8: beat = eighth note, 6 per bar = 3 quarters = 1.5 s
        check (b.bar == 3 && b.beat == 1, "6/8 bar length", b.bar);
    }
    {   // alignment: B ahead, behind, inverted, unrelated
        std::mt19937 g (3);
        std::uniform_real_distribution<float> u (-1.0f, 1.0f);
        const int n = 96000, total = n + 4000;
        std::vector<float> src (total), other (total);
        for (auto& v : src) v = u (g);
        for (auto& v : other) v = u (g);
        auto test = [&] (int d, float sign, const char* name, bool expectFound, const std::vector<float>& bSrc)
        {
            // a[i] = src[i + 2000], b[i] = src[i + 2000 + d]  ->  B plays d samples ahead
            std::vector<float> a (n), b (n);
            for (int i = 0; i < n; ++i) { a[(size_t) i] = src[(size_t) (i + 2000)]; b[(size_t) i] = sign * bSrc[(size_t) (i + 2000 + d)]; }
            auto r = findAlignment (a.data(), b.data(), n, 12000);
            check (r.found == expectFound && (! expectFound || (r.lag == d && (r.correlation > 0) == (sign > 0))), name, r.lag);
        };
        test (137, 1.0f, "align: B 137 samples ahead", true, src);
        test (-1500, 1.0f, "align: B 1500 samples behind", true, src);
        test (0, 1.0f, "align: already aligned", true, src);
        test (42, -1.0f, "align: polarity-inverted B found", true, src);
        test (0, 1.0f, "align: unrelated audio is not a match", false, other);
    }
    {
        // mix report profile: stereo measures, tonal level and the exporters
        const double fs = 48000;
        auto a = sine (fs, 1000.0, -12.0, 12.0);
        std::vector<float> neg (a.size()), quiet (a.size());
        for (size_t i = 0; i < a.size(); ++i) { neg[i] = -a[i]; quiet[i] = a[i] * 0.5f; }
        AudioProfile mono, anti, left;
        profileBuffer (a.data(), a.data(), (int64_t) a.size(), fs, mono, [] { return false; });
        profileBuffer (a.data(), neg.data(), (int64_t) a.size(), fs, anti, [] { return false; });
        profileBuffer (a.data(), quiet.data(), (int64_t) a.size(), fs, left, [] { return false; });
        const auto& o1k = mono.octaves[5];
        check (std::abs (o1k.centre - 1000.0) < 1.0 && o1k.width < 0.001f, "profile: mono 1 kHz has no side signal", o1k.width);
        check (o1k.corr > 0.99f, "profile: mono correlation +1", o1k.corr);
        check (anti.octaves[5].corr < -0.99f && anti.octaves[5].width > 0.99f, "profile: L = -R correlation -1", anti.octaves[5].corr);
        const double leanDb = 10.0 * std::log10 ((1.0 + left.octaves[5].balance) / (1.0 - left.octaves[5].balance));
        check (std::abs (leanDb + 6.02) < 0.2, "profile: R 6 dB lower leans left by 6 dB", leanDb);
        check (std::abs (mono.integrated + 12.0f) < 0.2f, "profile: integrated of -12 dBFS sine", mono.integrated);
        check (std::abs (mono.octaves[5].levelDb + 12.0f) < 1.0f, "profile: 1 kHz octave level (dB)", mono.octaves[5].levelDb);
        check (mono.octaves[5].relDb > mono.octaves[2].relDb + 40.0f, "profile: other octaves far below the tone", mono.octaves[2].relDb);
        check (std::abs (mono.psrMedian) < 0.5f, "profile: PSR of a steady sine (0 dB)", mono.psrMedian);
        // drop PSR: a quiet, spiky intro (clicks) followed by a loud steady section (a sine, PSR about 0)
        {
            std::vector<float> L; const int n1 = (int) (fs * 30), n2 = (int) (fs * 20);
            L.assign ((size_t) (n1 + n2), 0.0f);
            for (int i = 0; i < n1; ++i) L[(size_t) i] = (i % (int) (fs / 2) < 40 ? 0.8f : 0.0f) + 0.12f * (float) std::sin (2.0 * M_PI * 220.0 * i / fs);
            for (int i = 0; i < n2; ++i) L[(size_t) (n1 + i)] = 0.5f * (float) std::sin (2.0 * M_PI * 110.0 * i / fs);
            std::vector<float> R (L);
            AudioProfile dp; profileBuffer (L.data(), R.data(), (int64_t) L.size(), fs, dp, [] { return false; });
            std::printf ("    (typical %.1f, drops %.1f, has %d)\n", dp.psrMedian, dp.psrDrop, dp.hasDrop() ? 1 : 0);
            check (dp.hasDrop() && dp.psrDrop < 3.0f && dp.psrMedian > dp.psrDrop + 10.0f, "profile: PSR in the drops ignores a quiet, spiky intro", dp.psrDrop);
        }

        std::vector<NamedProfile> refs { { "Ref", anti, 12.0 } };
        auto doc = buildReport (mono, refs, ReportOptions{});
        bool phaseFound = false;   // the mix is mono and the reference out of phase: no phase warning for the mix
        for (auto& b : doc.blocks) if (b.type == DocBlock::Table) for (auto& r : b.rows) if (r.size() > 2 && r[2] == "Phase") phaseFound = true;
        check (! phaseFound && doc.blocks.size() > 10, "report: builds, no false phase warning", (double) doc.blocks.size());
        refs[0].profile = mono;
        auto doc2 = buildReport (anti, refs, ReportOptions{});
        for (auto& b : doc2.blocks) if (b.type == DocBlock::Table) for (auto& r : b.rows) if (r.size() > 2 && r[2] == "Phase") phaseFound = true;
        check (phaseFound, "report: out-of-phase mix gets a phase recommendation", phaseFound ? 1 : 0);
        {
            // location: 120 BPM 4/4 (2 s bars). 80 Hz bass, out of phase only in bars 5-8 (8-16 s); song starts at 0.
            const double len = 24.0;
            auto bass = sine (fs, 80.0, -10.0, len);
            std::vector<float> R2 (bass);
            for (size_t i = (size_t) (8.0 * fs); i < (size_t) (16.0 * fs); ++i) R2[i] = -bass[i];
            ProfileBuilder pb; pb.prepare (fs, true);
            for (size_t i = 0; i < bass.size(); i += 512)
            {
                const int n = (int) std::min<size_t> (512, bass.size() - i);
                pb.process (bass.data() + i, R2.data() + i, n, (double) i / fs);
            }
            const auto mixP = pb.finish();
            auto refP = mixP; std::vector<float> m (bass);
            profileBuffer (bass.data(), m.data(), (int64_t) bass.size(), fs, refP, [] { return false; });
            std::vector<NamedProfile> rr { { "Ref", refP, len } };
            ReportOptions o; o.bpm = 120; o.timeSigNum = 4; o.timeSigDen = 4;
            auto d3 = buildReport (mixP, rr, o);
            std::string bars;
            for (auto& b : d3.blocks) if (b.type == DocBlock::Table && b.header.size() == 3 && b.header[1] == "Bars")
                for (auto& r : b.rows) if (r[0] == "Out of phase around 62 Hz") bars = r[1];
            std::printf ("    (phase located at: %s)\n", bars.c_str());
            check (bars == "bars 5-8", "report: out-of-phase bars located (5-8)", bars.empty() ? 0 : 1);
        }
        {
            // loudness diagnosis: build one reference profile, then mixes that differ only in the fields that matter
            auto tone = sine (fs, 110.0, -12.0, 20.0);
            std::vector<float> R3 (tone);
            AudioProfile base; profileBuffer (tone.data(), R3.data(), (int64_t) tone.size(), fs, base, [] { return false; });
            AudioProfile ref = base; ref.integrated = -8.3f; ref.truePeak = 0.6f; ref.plr = 8.9f; ref.psrMedian = 8.3f; ref.psrP10 = 7.1f; ref.psrP90 = 14.1f; ref.lra = 8.0f;
            ref.stP95 = -6.6f; ref.stP10 = -15.4f;
            ref.psrDrop = 0.0f; ref.stDropFloor = -100.0f;   // drop PSR falls back to the typical value unless a test sets it
            std::vector<NamedProfile> rr { { "Ref", ref, 180.0 } };
            ReportOptions loudOpt;
            auto loudRec = [&] (const AudioProfile& m, std::string& finding, std::string& act, std::string& prio)
            {
                auto doc = buildReport (m, rr, loudOpt);
                finding.clear(); act.clear(); prio.clear();
                for (auto& b : doc.blocks) if (b.type == DocBlock::Table && b.header.size() == 5 && b.header[2] == "Area")
                    for (auto& r : b.rows) if (r[2] == "Loudness") { prio = r[1]; finding = r[3]; act = r[4]; }
                return doc;
            };
            auto has = [] (const std::string& a, const char* b) { return a.find (b) != std::string::npos; };
            std::string fi, ac, pr;
            // 1) as dense as the reference, quieter only because the reference peaks higher -> no "trim the peaks", low priority
            AudioProfile m1 = ref; m1.truePeak = -1.0f; m1.plr = 8.4f; m1.integrated = -9.4f; m1.psrMedian = 7.5f; m1.stP95 = -7.4f;
            loudRec (m1, fi, ac, pr);
            check (has (fi, "peak higher") && has (ac, "Don't add more clipping") && ! has (ac, "Trim the peaks") && pr == "Low", "report: loudness gap from ceiling is not blamed on density", 0);
            // 2) genuinely less dense -> trim peaks at several stages
            AudioProfile m2 = ref; m2.truePeak = 0.6f; m2.plr = 10.9f; m2.integrated = -10.3f; m2.psrMedian = 10.3f;
            loudRec (m2, fi, ac, pr);
            check (has (ac, "Trim the peaks") && ! has (ac, "Don't add more clipping") && pr == "Medium", "report: density shortfall gives peak-trimming advice", 0);
            // 2b) the drums don't reach the top: name the tracks that do, never "clip the kick and snare"
            loudOpt.peakOwners = { { "4b Punch Kick", 0.17f }, { "21 Movement Bass", 0.16f }, { "13 saw square", 0.11f } };
            loudRec (m2, fi, ac, pr);
            check (has (ac, "21 Movement Bass 16%") && has (ac, "hardly reach it") && ! has (ac, "clipping on the kick and snare"), "report: peak trimming aimed at the tracks that own the peaks", 0);
            // 2b2) the mix guide report: the method's checks, with the problems it can measure flagged
            {
                AudioProfile m = m2;
                for (auto& o : m.octaves) if (std::abs (o.centre - 4000.0) < 500.0) o.relDb += 5.0f;
                m.widthLow = 0.20f; m.truePeak = 0.2f;
                auto doc = buildGuideReport (m, rr, ReportOptions(), nullptr);
                auto rowOf = [&] (const char* check) -> std::vector<std::string>
                {
                    for (auto& b : doc.blocks) if (b.type == DocBlock::Table && b.header.size() == 5 && b.header[1] == "Check")
                        for (auto& r : b.rows) if (r[1] == check) return r;
                    return {};
                };
                auto harsh = rowOf ("Harsh upper mids"), mono = rowOf ("Low end in mono"), tp = rowOf ("True peak and ceiling"), fnd = rowOf ("Foundation (peaks and low end)"),
                     stress = rowOf ("Limiter stress test");
                if (harsh.size() == 5) std::printf ("    (%s | %s)\n", harsh[2].c_str(), harsh[3].c_str()); else std::printf ("    (no harsh row)\n");
                check (harsh.size() == 5 && harsh[2] == "Fix" && has (harsh[3], "+5.0 dB") && has (harsh[4], "More than about 3 dB"),
                       "guide report: harsh upper mids flagged with the method's fix", 0);
                check (mono.size() == 5 && mono[2] == "Fix" && tp.size() == 5 && tp[2] == "Fix" && fnd.size() == 5 && fnd[2] == "Not measured" && stress.size() == 5,
                       "guide report: low end in mono, true peak, foundation needs sends, stress test present", 0);
                auto ok = buildGuideReport (m2, rr, ReportOptions(), nullptr);
                bool anyFix = false;
                for (auto& b : ok.blocks) if (b.type == DocBlock::Table && b.header.size() == 5 && b.header[1] == "Check") for (auto& r : b.rows) if (r[2] == "Fix" && r[1] != "True peak and ceiling") anyFix = true;
                std::printf ("    (guide on a matching mix: %s)\n", anyFix ? "has fixes" : "no fixes");
            }
            // 2c) the Dynamics recommendation uses the same drum-aware advice: hard-clipped drums are never told to clip again
            {
                ReportOptions o; o.drumHitCrest = { { "4b Punch Kick", 4.1f } };
                o.peakOwners = { { "4b Punch Kick", 0.20f }, { "13 saw square", 0.11f } };
                auto doc = buildReport (m2, rr, o);
                std::string dynF, dynA, loudA;
                for (auto& b : doc.blocks) if (b.type == DocBlock::Table && b.header.size() == 5 && b.header[2] == "Area")
                    for (auto& r : b.rows) { if (r[2] == "Dynamics" && has (r[3], "less dense")) { dynF = r[3]; dynA = r[4]; } if (r[2] == "Loudness") loudA = r[4]; }
                check (has (dynA, "already dense") && ! has (dynA, "clipping on the kick and snare") && has (dynA, "13 saw square 11%") && ! has (loudA, "clipping on the kick and snare"),
                       "report: density advice never tells hard-clipped drums to clip again", 0);
            }
            // 2d) dense in the drops, open intro and breakdown: no "less dense" finding, contrast is named instead
            {
                AudioProfile m = m2; m.psrMedian = 10.3f; m.psrDrop = 8.5f; m.stDropFloor = -11.0f;
                AudioProfile r2 = ref; r2.psrDrop = 8.3f; r2.stDropFloor = -10.6f;
                std::vector<NamedProfile> rr2 { { "Ref", r2, 180.0 } };
                auto doc = buildReport (m, rr2, ReportOptions());
                bool lessDense = false, contrast = false;
                for (auto& b : doc.blocks)
                {
                    if (b.type == DocBlock::Table && b.header.size() == 5 && b.header[2] == "Area") for (auto& r : b.rows) if (r[2] == "Dynamics" && has (r[3], "less dense")) lessDense = true;
                    if (b.type == DocBlock::Bullet && has (b.text, "contrast, not a density problem")) contrast = true;
                }
                check (! lessDense && contrast, "report: density is judged in the drops, not across quiet sections", 0);
            }
            // 2e) "most noticeable" points at the drop, never at a sparse intro
            {
                AudioProfile m = m2; m.psrDrop = 11.0f; m.stDropFloor = -12.0f; m.series = TimeSeries(); m.series.hostTime = true;
                for (int k = 0; k < 480; ++k)
                {
                    const double t = k * 0.1; const bool intro = t < 16.0;
                    m.series.psrTime.push_back (t); m.series.psr.push_back (intro ? 16.0f : 11.0f); m.series.st.push_back (intro ? -20.0f : -8.0f);
                }
                ReportOptions o; o.bpm = 120;
                auto doc = buildReport (m, rr, o);
                std::string dynF;
                for (auto& b : doc.blocks) if (b.type == DocBlock::Table && b.header.size() == 5 && b.header[2] == "Area")
                    for (auto& r : b.rows) if (r[2] == "Dynamics" && has (r[3], "less dense")) dynF = r[3];
                std::printf ("    (%s)\n", dynF.c_str());
                check (has (dynF, "Most noticeable at bars 9") && ! has (dynF, "bars 1-"), "report: least-dense bars are searched in the drops only", 0);
            }
            loudOpt.drumHitCrest = { { "9 Snare", 13.0f } };   // a drum that does reach the top and isn't clipped yet
            loudRec (m2, fi, ac, pr);
            check (has (ac, "clipping on 9 Snare 13.0 dB"), "report: an unclipped drum that reaches the top is still named", 0);
            loudOpt = ReportOptions();
            // 3) unused headroom -> raise the level
            AudioProfile m3 = ref; m3.truePeak = -4.0f; m3.plr = 8.9f; m3.integrated = -12.9f;
            loudRec (m3, fi, ac, pr);
            check (has (ac, "Raise the level into the limiter"), "report: unused headroom is spotted", 0);
            // 4) a true peak that displays as -1.0 is not flagged
            auto d4 = buildReport (m1, rr, ReportOptions());
            bool tpFlag = false;
            for (auto& b : d4.blocks) for (auto& r : b.rows) if (r.size() > 2 && r[2] == "Peaks") tpFlag = true;
            check (! tpFlag, "report: -1.0 dBTP is not flagged as over -1", 0);
            // 5) the user's case: 1.0 dB quieter, as dense, references peak at +0.6 -> a low-priority ceiling note, not "matching"
            AudioProfile m5 = ref; m5.truePeak = -1.0f; m5.plr = 8.4f; m5.integrated = -9.27f; m5.psrMedian = 7.4f;
            loudRec (m5, fi, ac, pr);
            check (pr == "Low" && has (fi, "close to matching") && has (ac, "ceiling of -0.5 to -0.3"), "report: borderline loudness gap explains the ceiling", 0);
            // 6) within 0.5 dB stays "matching"
            AudioProfile m6 = m5; m6.integrated = -8.6f;
            loudRec (m6, fi, ac, pr);
            check (pr.empty(), "report: a 0.3 dB gap is not flagged", 0);
            // 7) a finding from the Phasing page joins the summary, recommendations and the Where table
            ReportOptions o7; o7.bpm = 120;
            ReportFinding x; x.priority = 0; x.area = "Track phasing"; x.finding = "Bass A and Bass B carry the same sound in phase."; x.action = "Keep one.";
            x.whereIssue = "Same sound on two tracks: Bass A + Bass B"; x.whereBars = "bars 25-52"; x.whereTimes = "0:48-1:44";
            o7.extra.push_back (x);
            auto d7 = buildReport (m6, rr, o7);
            bool inSummary = false, firstRec = false, inWhere = false;
            for (auto& b : d7.blocks)
            {
                if (b.type == DocBlock::Bullet && b.text == x.finding) inSummary = true;
                if (b.type == DocBlock::Table && b.header.size() == 5 && b.header[2] == "Area" && ! b.rows.empty() && b.rows[0][2] == "Track phasing" && b.rows[0][1] == "High") firstRec = true;
                if (b.type == DocBlock::Table) for (auto& r : b.rows) if (r[0] == x.whereIssue && (r[1] == "bars 25-52" || r[1] == "0:48-1:44")) inWhere = true;
            }
            if (! (inSummary && firstRec && inWhere)) for (auto& b : d7.blocks) if (b.type == DocBlock::Table) for (auto& r : b.rows) std::printf ("    [%s | %s]\n", r[0].c_str(), r.size() > 2 ? r[2].c_str() : "");
            std::printf ("    (summary %d, first rec %d, where %d)\n", inSummary, firstRec, inWhere);
            check (inSummary && firstRec && inWhere, "report: track-phasing finding in summary, first recommendation, and Where table", 0);
            // 8) reference comparison: B is 1.6 dB louder - 1.0 from peaking higher, 0.6 from being denser - and has 3 dB more presence
            {
                AudioProfile pa = ref, pb = ref;
                for (auto* q : { &pa, &pb }) for (auto& o : q->octaves) o.relDb = -10.0f;   // a full-range spectrum
                pa.integrated = -8.6f; pa.truePeak = -0.4f; pa.plr = 8.2f;
                pb.integrated = -7.0f; pb.truePeak = 0.6f;  pb.plr = 7.6f; pb.psrMedian = ref.psrMedian - 0.4f;
                for (auto& o : pb.octaves) if (o.centre > 2800 && o.centre < 5600) o.relDb += 3.0f;
                CompareOptions co; co.nameA = "Mine"; co.nameB = "Label";
                auto dc = buildComparison ({ { "Track 1", pa, 200 } }, { { "Track 2", pb, 210 } }, co);
                std::string diffs, alike;
                for (auto& b : dc.blocks)
                {
                    if (b.type == DocBlock::Table && b.header.size() == 4 && b.header[2] == "What differs") for (auto& r : b.rows) diffs += r[2] + "\n";
                    if (b.type == DocBlock::Bullet) alike += b.text + "\n";
                }
                std::printf ("%s", diffs.c_str());
                check (has (diffs, "Label is 1.6 dB louder than Mine") && has (diffs, "1.0 dB of that comes from peaking higher and 0.6 dB from a denser"), "compare: loudness split into peak level and density", 0);
                check (has (diffs, "Label has more 4 kHz (presence)") && has (diffs, "up to 3.0 dB"), "compare: presence difference found", 0);
                check (! has (diffs, "LRA") && has (alike, "Loudness range"), "compare: equal measures listed as alike", 0);
                // groups: a difference smaller than the spread inside the groups isn't counted as clear
                AudioProfile a1 = ref, a2 = ref, b1 = ref; a1.lra = 4.0f; a2.lra = 12.0f; b1.lra = 10.5f;
                auto dg = buildComparison ({ { "A1", a1, 200 }, { "A2", a2, 200 } }, { { "B1", b1, 200 } }, co);
                std::string gd; for (auto& b : dg.blocks) if (b.type == DocBlock::Table && b.header.size() == 4 && b.header[2] == "What differs") for (auto& r : b.rows) gd += r[2] + "\n";
                check (! has (gd, "contrast between sections") || has (gd, "vary more than this"), "compare: in-group spread keeps a 2.5 LU LRA gap from counting as clear", 0);
            }
        }
        {
            // track-against-track phasing: a doubled noise layer offset by 1 ms, and a sub cancelled by an inverted, quieter copy
            const double fsP = 48000.0, len = 20.0;
            const size_t n = (size_t) (len * fsP);
            std::mt19937 rng (7); std::normal_distribution<float> nd (0.0f, 0.1f);
            std::vector<float> A (n), B (n), C (n), D (n), E (n);
            const int off = (int) (0.001 * fsP);
            for (size_t i = 0; i < n; ++i)
            {
                const double t = (double) i / fsP;
                const float burst = std::fmod (t, 0.5) < 0.12 ? 1.0f : 0.0f;          // snare-like noise hits twice a second
                A[i] = burst * nd (rng);
                C[i] = 0.3f * (float) std::sin (2 * M_PI * 50.0 * t);
                D[i] = -0.8f * C[i];                                                       // inverted copy, 2 dB quieter
                E[i] = nd (rng) * 0.5f;                                                  // unrelated
            }
            for (size_t i = 0; i < n; ++i) { const double t = (double) i / fsP; B[i] = (i >= (size_t) off && t >= 4.0 && t < 12.0) ? A[i - (size_t) off] : 0.0f; }   // copy only in bars 3-6
            // give D its own broadband content so it isn't a pure copy of C
            for (size_t i = 0; i < n; ++i) D[i] += 0.15f * nd (rng);
            PhaseAnalyser pa; pa.prepare (fsP);
            std::vector<PhaseTrack> tr { { 1, "Snare A", 0 }, { 2, "Snare B", 0 }, { 3, "Sub", 0 }, { 4, "Bass", 0 }, { 5, "Pad", 0 } };
            for (size_t s0 = 0; s0 + (size_t) pa.frameSize() <= n; s0 += (size_t) pa.hop())
                pa.addFrame ((double) s0 / fsP, tr, { A.data() + s0, B.data() + s0, C.data() + s0, D.data() + s0, E.data() + s0 });
            PhaseDocOptions po; po.bpm = 120; po.sendsConnected = 5;
            auto pd = pa.document (po);
            std::string dbl, canc, all, dblWhere;
            for (auto& b : pd.blocks) if (b.type == DocBlock::Table) for (auto& r : b.rows)
            {
                all += r[0] + " | " + r[1] + " | " + r[2] + "\n";
                if (b.header[1] == "Offset") { dbl += r[0] + " " + r[1] + "; "; dblWhere = r[4]; }
                if (b.header[1] == "Range" && b.header[2] == "Lost when summed") canc += r[0] + " " + r[1] + " " + r[2] + "; ";
            }
            std::printf ("%s", all.c_str());
            check (dbl.find ("Snare A + Snare B") != std::string::npos && dbl.find ("1.0 ms") != std::string::npos, "phasing: doubled layer found with its 1 ms offset", 0);
            std::printf ("    (doubled layer located at: %s)\n", dblWhere.c_str());
            check (dblWhere == "bars 3-6", "phasing: doubled layer located in bars 3-6", 0);
            std::vector<ReportFinding> pf; pa.document (po, &pf);
            bool dblHigh = false, subFound = false;
            for (auto& x : pf) { if (x.priority == 1 && x.finding.find ("Snare A and Snare B") != std::string::npos && x.whereBars == "bars 3-6") dblHigh = true;
                                 if (x.finding.find ("Sub and Bass cancel") != std::string::npos) subFound = true; }
            check (dblHigh && subFound, "phasing: findings handed to the mix report (1 ms copy = medium, with bars)", (double) pf.size());
            check (canc.find ("Sub + Bass") != std::string::npos && canc.find ("31 Hz to 125 Hz") != std::string::npos, "phasing: sub cancelled by the bass found in the low end", 0);
            check (all.find ("Pad") == std::string::npos, "phasing: unrelated track not flagged", 0);
            std::string act; for (auto& x : pf) if (x.finding.find ("Sub and Bass cancel") != std::string::npos) act = x.action;
            std::printf ("    (%s)\n", act.substr (0, 140).c_str());
            check (act.find ("Let Sub own this range: high-pass Bass") != std::string::npos && act.find ("side-chained from Sub") != std::string::npos,
                   "phasing: the sub keeps the low end, the other track is high-passed", 0);
            {   // a kick against a sub: take turns (duck the sub), never high-pass the kick at its fundamental
                PhaseAnalyser pk; pk.prepare (fsP);
                std::vector<PhaseTrack> t2 { { 1, "Snare A", 0 }, { 2, "Snare B", 0 }, { 3, "Sub", 0 }, { 4, "Kick", 0 }, { 5, "Pad", 0 } };
                for (size_t s0 = 0; s0 + (size_t) pk.frameSize() <= n; s0 += (size_t) pk.hop())
                    pk.addFrame ((double) s0 / fsP, t2, { A.data() + s0, B.data() + s0, C.data() + s0, D.data() + s0, E.data() + s0 });
                std::vector<ReportFinding> f2; pk.document (po, &f2);
                std::string a2; for (auto& x : f2) if (x.finding.find ("Sub and Kick cancel") != std::string::npos) a2 = x.action;
                check (a2.find ("Duck Sub under Kick") != std::string::npos && a2.find ("high-pass Kick with a steep") == std::string::npos,
                       "phasing: kick against sub - duck the sub, keep the kick's fundamental", 0);
            }
            {   // a group with its own send stands in for its tracks against tracks outside it; tracks inside one group still meet
                PhaseAnalyser pg; pg.prepare (fsP);
                // Bass sits in the group "Mid Bass"; the group's output (here the unrelated pad = the bass after a low cut) is measured too
                std::vector<PhaseTrack> t3 { { 1, "Snare A", 0 }, { 2, "Snare B", 0 }, { 3, "Sub", 0 }, { 4, "Bass", 0 }, { 5, "Mid Bass", 0 } };
                for (size_t s0 = 0; s0 + (size_t) pg.frameSize() <= n; s0 += (size_t) pg.hop())
                    pg.addFrame ((double) s0 / fsP, t3, { A.data() + s0, B.data() + s0, C.data() + s0, D.data() + s0, E.data() + s0 });
                PhaseDocOptions og = po;
                og.parentOf = { { "Snare A", "Drums" }, { "Snare B", "Drums" }, { "Drums", "" }, { "Sub", "" }, { "Bass", "Mid Bass" }, { "Mid Bass", "" } };
                og.groupsTotal = 2; og.groupsMeasured = 1;
                std::vector<ReportFinding> f3; auto d3 = pg.document (og, &f3);
                bool subBass = false, snares = false;
                for (auto& x : f3) { if (x.finding.find ("Sub and Bass") != std::string::npos || x.finding.find ("Bass and Sub") != std::string::npos) subBass = true;
                                     if (x.finding.find ("Snare A and Snare B") != std::string::npos) snares = true; }
                check (! subBass && snares, "phasing: a measured group stands in for its tracks; tracks in one group still compared", 0);
                check (phasePairJudged ("Bass", "Mid Bass", og.parentOf, { "Bass", "Mid Bass" }) == false
                       && phasePairJudged ("Bass", "Sub", og.parentOf, { "Bass", "Sub" }) == true, "phasing: pair rules (group vs its own track; no group send)", 0);
            }
            check (phaseRole ("2-Sub Fm") == 2 && phaseRole ("76-KIS1_140_D_Bass_Orbital_02") == 0 && phaseRole ("4b Punch Kick") == 1, "phasing: low-end roles from track names", 0);
        }
        {
            // send bus: two writers in blocks, the second joining later in the song; the reader must line them up
            using namespace refdeck::bus;
            Mapping map;
            bool aligned = map.get() != nullptr, gotFrames = false;
            if (map.get() != nullptr)
            {
                Writer w1 (map.get()), w2 (map.get());
                w1.setName ("Kick", 0); w2.setName ("Bass", 0);
                w1.claim(); w2.claim();
                Reader rd (map.get());
                rd.poll();
                auto sig = [] (int64_t pos) { return (float) std::sin (0.001 * (double) pos) * 0.5f; };
                std::vector<float> blk (512);
                for (int64_t pos = 0; pos < 48000 * 3; pos += 512)
                {
                    for (int k = 0; k < 512; ++k) blk[(size_t) k] = sig (pos + k);
                    w1.heartbeat (48000); w1.write (blk.data(), blk.data(), 512, pos);
                    if (pos >= 48000) { w2.heartbeat (48000); w2.write (blk.data(), blk.data(), 512, pos); }
                    if ((pos / 512) % 8 == 0)
                    {
                        rd.poll();
                        rd.frames (4096, 2048, [&] (int64_t songPos, const std::vector<int>& idx, const std::vector<const float*>& p)
                        {
                            gotFrames = true;
                            if (idx.size() != 2 || songPos < 48000) aligned = false;
                            for (int k = 0; k < 4096; k += 97)
                                if (std::abs (p[0][k] - sig (songPos + k)) > 1e-6f || std::abs (p[1][k] - sig (songPos + k)) > 1e-6f) aligned = false;
                        });
                    }
                }
                check (rd.track (w1.slotIndex()).name == "Kick" && rd.track (w2.slotIndex()).name == "Bass", "send bus: track names arrive", 0);
            }
            check (map.get() != nullptr, "send bus: shared memory opens", 0);
            check (gotFrames && aligned, "send bus: tracks line up by song position", 0);
            shm_unlink (refdeck::bus::kShmName);
        }
        {
            // one broken send (its song position jumps every block, or lags far behind) must not stop the others being measured
            using namespace refdeck::bus;
            Mapping map;
            int frames2 = 0; bool only2 = true;
            if (map.get() != nullptr)
            {
                Writer a (map.get()), b (map.get()), c (map.get()), d (map.get());
                a.setName ("Kick", 0); b.setName ("Bass", 0); c.setName ("Jumpy", 0); d.setName ("Laggy", 0);
                a.claim(); b.claim(); c.claim(); d.claim();
                Reader rd (map.get()); rd.poll();
                std::vector<float> blk (512, 0.1f);
                int64_t lagPos = 0;
                for (int64_t pos = 0; pos < 48000 * 4; pos += 512)
                {
                    a.heartbeat (48000); a.write (blk.data(), blk.data(), 512, pos + 480000);
                    b.heartbeat (48000); b.write (blk.data(), blk.data(), 512, pos + 480000);
                    c.heartbeat (48000); c.write (blk.data(), blk.data(), 512, (pos / 512) * 100000);   // a new position every block
                    // a send that keeps sending but sits 3 s behind the others
                    d.heartbeat (48000); d.write (blk.data(), blk.data(), 512, lagPos + 480000 - 48000 * 3); lagPos += 512;
                    if ((pos / 512) % 8 == 0)
                    {
                        rd.poll();
                        rd.frames (4096, 2048, [&] (int64_t, const std::vector<int>& idx, const std::vector<const float*>&)
                        { ++frames2; if (idx.size() != 2) only2 = false; });
                    }
                }
            }
            check (frames2 > 50 && only2, "send bus: a send with broken song positions is left out, the rest are still measured", frames2);
            shm_unlink (refdeck::bus::kShmName);
        }
        const auto pdf = documentToPdf (doc2);
        check (pdf.rfind ("%PDF-1.4", 0) == 0 && pdf.find ("%%EOF") != std::string::npos, "pdf: header and trailer", (double) pdf.size());
        const auto parts = documentToDocxParts (doc2);
        check (parts.size() == 6 && parts[3].second.find ("<w:tbl>") != std::string::npos, "docx: document with tables", (double) parts.size());
    }


    {
        // ---- track lanes ----
        const double fs = 48000;
        LaneFrameBuilder b; b.prepare (fs);
        LaneStore store;
        auto s = sine (fs, 1000.0, -20.0, 12.0);
        // main output: stereo, in 512-sample blocks, song starting at 0
        for (size_t p = 0; p + 512 <= s.size(); p += 512)
            b.push (s.data() + p, s.data() + p, 512, (int64_t) p, [&] (int64_t i, const LaneFrame& f) { store.add ("Main", i, f, 0, true); });
        // a track: mono sum of the same centred sine, so it must read the same
        LaneFrameBuilder bm; bm.prepare (fs);
        for (size_t p = 0; p + 480 <= s.size(); p += 480)
            bm.push (s.data() + p, nullptr, 480, (int64_t) p, [&] (int64_t i, const LaneFrame& f) { store.add ("Tone", i, f); });
        auto st = store.stats ("Main", 0, 12, 8);
        check (std::abs (st.loudness + 20.0f) < 0.15f, "lanes: loudness of 1 kHz -20 dBFS stereo (LUFS)", st.loudness);
        check (std::abs (st.psrMedian) < 0.2f, "lanes: PSR of a 1 kHz stereo sine = 0 dB", st.psrMedian);
        check (std::abs (st.crest - 3.01f) < 0.1f, "lanes: crest factor of a sine (dB)", st.crest);
        check (st.pctAtTarget < 0.1f, "lanes: sine never reaches PSR 8 (%)", st.pctAtTarget);
        auto sm = store.stats ("Tone", 0, 12, 8);
        check (std::abs (sm.loudness - st.loudness) < 0.1f, "lanes: mono send reads like the stereo main (LU)", sm.loudness - st.loudness);
        check (sm.bandShare[2] > 0.95f, "lanes: 1 kHz energy lands in the mid band", sm.bandShare[2]);
        auto cols = store.columns ("Main", 0, 12, 120);
        int ok = 0; for (auto& c : cols) ok += c.valid ? 1 : 0;
        check (ok >= 90 && std::abs (cols[100].shortTerm + 20.0f) < 0.2f, "lanes: columns carry short-term loudness", cols[100].shortTerm);
        check (std::abs (cols[100].peakDb + 20.0f) < 0.05f, "lanes: column peak (dBFS)", cols[100].peakDb);

        // sub band, and a jump in the song (loop back): frames are replaced, nothing smeared across the jump
        LaneFrameBuilder bs; bs.prepare (fs);
        auto sub = sine (fs, 40.0, -10.0, 6.0);
        for (size_t p = 0; p + 512 <= sub.size(); p += 512)
            bs.push (sub.data() + p, nullptr, 512, (int64_t) p + 480000, [&] (int64_t i, const LaneFrame& f) { store.add ("Sub", i, f); });
        auto ss = store.stats ("Sub", 10, 16, 8);
        check (ss.valid && ss.bandShare[0] > 0.9f, "lanes: 40 Hz energy lands in the sub band", ss.bandShare[0]);
        check (! store.stats ("Sub", 0, 9.9, 8).valid, "lanes: nothing recorded before the song position", 0);

        // a part that falls silent must not read as PSR 0 (peak and loudness both at the floor)
        LaneFrameBuilder bq; bq.prepare (fs);
        auto hit = sine (fs, 1000.0, -10.0, 2.0); hit.resize (hit.size() * 4, 0.0f);
        for (size_t p = 0; p + 512 <= hit.size(); p += 512)
            bq.push (hit.data() + p, nullptr, 512, (int64_t) p + 960000, [&] (int64_t i, const LaneFrame& f) { store.add ("Gap", i, f); });
        auto sg = store.stats ("Gap", 20, 28, 8);
        check (sg.valid && sg.psrMin > -0.5f && sg.psrMin < 1.0f && sg.seconds > 7.0, "lanes: silence leaves PSR out (lowest = the tone's 0 dB)", sg.psrMin);
        auto cg = store.columns ("Gap", 26.5, 27.5, 4);
        check (! cg[2].valid, "lanes: silent stretch draws nothing", 0);

        // round trip
        LaneStore copy;
        check (copy.deserialise (store.serialise()) && std::abs (copy.stats ("Main", 0, 12, 8).loudness - st.loudness) < 1e-4f,
               "lanes: save and load", (double) store.serialise().size());
    }

    {
        // ---- lanes phase 2: who makes up the main output ----
        const double fs = 48000;
        const int N = (int) (fs * 12);
        std::vector<float> kick ((size_t) N, 0.0f), pad ((size_t) N), mixL ((size_t) N);
        for (int i = 0; i < N; ++i)
        {
            const int ph = i % (int) (fs * 0.5);                      // a kick every half second
            kick[(size_t) i] = ph < 4800 ? (float) (0.9 * std::sin (2 * M_PI * 60 * ph / fs) * std::exp (-ph / 1500.0)) : 0.0f;
            pad[(size_t) i] = (float) (0.12 * std::sin (2 * M_PI * 440 * i / fs));
            mixL[(size_t) i] = kick[(size_t) i] + pad[(size_t) i];
        }
        LaneStore st;
        LaneFrameBuilder bm, bk, bp, bg; bm.prepare (fs); bk.prepare (fs); bp.prepare (fs); bg.prepare (fs);
        for (int p = 0; p + 512 <= N; p += 512)
        {
            bm.push (mixL.data() + p, mixL.data() + p, 512, p, [&] (int64_t i, const LaneFrame& f) { st.add ("Main", i, f, 0, true); });
            bk.push (kick.data() + p, nullptr, 512, p, [&] (int64_t i, const LaneFrame& f) { st.add ("Kick", i, f); });
            bp.push (pad.data() + p, nullptr, 512, p, [&] (int64_t i, const LaneFrame& f) { st.add ("Pad", i, f); });
            bg.push (mixL.data() + p, nullptr, 512, p, [&] (int64_t i, const LaneFrame& f) { st.add ("Group", i, f); });
        }
        st.setMeta ("Group", true, ""); st.setMeta ("Kick", false, "Group"); st.setMeta ("Pad", false, "Group");
        auto idx = [] (const LaneBreakdown& b, const char* n) { for (size_t k = 0; k < b.names.size(); ++k) if (b.names[k] == n) return (int) k; return -1; };
        auto pk = st.breakdown (1, 12, 50, LaneBreakdownMode::Peaks, LaneLevel::Tracks);
        check (pk.names.size() == 2 && pk.framesUsed > 10 && pk.total[(size_t) idx (pk, "Kick")] > 0.95f, "lanes: the kick owns the hits", pk.total[(size_t) idx (pk, "Kick")]);
        auto bd = st.breakdown (1, 12, 50, LaneBreakdownMode::Body, LaneLevel::Tracks);
        check (bd.framesUsed > 10 && bd.total[(size_t) idx (bd, "Pad")] > 0.8f, "lanes: the pad fills between the hits", bd.total[(size_t) idx (bd, "Pad")]);
        auto ct = st.breakdown (1, 12, 50, LaneBreakdownMode::Contribution, LaneLevel::Tracks);
        check (std::abs (ct.total[0] + ct.total[1] - 1.0f) < 1e-4f && ct.cols[10].valid, "lanes: contribution shares add up to 100%", ct.total[0] + ct.total[1]);
        auto bu = st.breakdown (1, 12, 50, LaneBreakdownMode::Contribution, LaneLevel::Buses);
        check (bu.names.size() == 1 && bu.names[0] == "Group", "lanes: bus level shows the group, not its tracks", (double) bu.names.size());
        // "Copy for Claude": the brief carries the per-track numbers, the timeline, the Live track list and the report as Markdown
        {
            Document rep; rep.title1 ("Mix report"); rep.h1 ("Recommendations"); rep.bullet ("first | point"); rep.bullet ("second");
            rep.para ("After the list.");
            auto& t = rep.table ({ "#", "Area" }, { 1, 2 }); t.rows.push_back ({ "1", "Tone" });
            BriefOptions bo; bo.bpm = 120; bo.referenceNames = { "Ref A", "Ref B" };
            bo.liveTracks = { { "Kick", "Group", -3.0, true, false, false }, { "Pad", "Group", -11.9, true, true, false } };
            const auto txt = buildClaudeBrief (rep, st, bo);
            auto hasT = [&] (const char* x) { return txt.find (x) != std::string::npos; };
            check (hasT ("## How to read the numbers") && hasT ("References (2): Ref A, Ref B") && hasT ("| Pad |  | Group | -11.9 | muted |"),
                   "brief: session, guide and Live track list", 0);
            check (hasT ("## Main output, section by section") && hasT ("| Bars |") && hasT ("## Tracks over the whole song"), "brief: timeline and track tables", 0);
            const auto kr = txt.find ("| Kick |", txt.find ("## Tracks over the whole song"));
            const auto line = kr == std::string::npos ? std::string() : txt.substr (kr, txt.find ('\n', kr) - kr);
            std::printf ("    (%s)\n", line.c_str());
            check (kr != std::string::npos && line.find ("| 100% |") != std::string::npos, "brief: the kick's share of the peaks is listed", 0);
            check (hasT ("### Mix report") && hasT ("#### Recommendations") && hasT ("- first | point\n- second\n\nAfter the list.") && hasT ("| # | Area |\n| --- | --- |\n| 1 | Tone |"),
                   "brief: the report as Markdown", 0);
            // a muted track: its Send still measures it, but it never reaches the main output - no share, not in the tables
            {
                LaneStore mu;
                check (mu.deserialise (st.serialise()), "lanes: copy for the muted test", 0);
                mu.setMeta ("Group", true, ""); mu.setMeta ("Kick", false, "Group"); mu.setMeta ("Pad", false, "Group", true);
                auto mc = mu.breakdown (1, 12, 50, LaneBreakdownMode::Contribution, LaneLevel::Tracks);
                check (mc.names.size() == 1 && mc.names[0] == "Kick" && mc.total[0] > 0.99f, "lanes: a muted track gets no share", (double) mc.names.size());
                const auto mt = buildClaudeBrief (rep, mu, bo);
                const auto tw = mt.find ("## Tracks over the whole song");
                check (tw != std::string::npos && mt.find ("| Pad |", tw) == std::string::npos && mt.find ("1 muted track is left out") != std::string::npos,
                       "brief: muted tracks are left out of the track tables", 0);
            }
            // a track from an earlier version of the set (no longer in Live), with bars long past the current song:
            // no share, not in the tables, and the section table ends where the main output was last played
            {
                LaneStore sl;
                check (sl.deserialise (st.serialise()), "lanes: copy for the stale test", 0);
                sl.setMeta ("Group", true, ""); sl.setMeta ("Kick", false, "Group"); sl.setMeta ("Pad", false, "Group");
                LaneFrameBuilder bo2; bo2.prepare (fs);
                std::vector<float> old (48000 * 4, 0.3f);
                for (int p = 0; p + 512 <= (int) old.size(); p += 512)   // "2-Sub Fm", recorded at 10:00-10:04 of an older, longer song
                    bo2.push (old.data() + p, nullptr, 512, (int64_t) 48000 * 600 + p, [&] (int64_t i, const LaneFrame& f) { sl.add ("2-Sub Fm", i, f); });
                sl.markStale ([] (const std::string& n) { return n == "Kick" || n == "Pad" || n == "Group"; });
                bool staleFlag = false; for (auto& i : sl.list()) if (i.name == "2-Sub Fm") staleFlag = i.stale;
                auto sc = sl.breakdown (1, 12, 50, LaneBreakdownMode::Peaks, LaneLevel::Tracks);
                check (staleFlag && idx (sc, "2-Sub Fm") < 0 && sc.names.size() == 2, "lanes: a track no longer in the set is stale and gets no share", (double) sc.names.size());
                check (std::abs (sl.extentSec ("Main") - sl.extentSec ("Kick")) < 0.2 && sl.extentSec() > 590.0, "lanes: the main output's own extent", sl.extentSec ("Main"));
                const auto stxt = buildClaudeBrief (rep, sl, bo);
                const auto tw2 = stxt.find ("## Tracks over the whole song");
                check (tw2 != std::string::npos && stxt.find ("| 2-Sub Fm |", tw2) == std::string::npos && stxt.find ("1 recorded track is left out") != std::string::npos,
                       "brief: tracks no longer in the set are left out", 0);
                const auto secEnd = stxt.find ("## Tracks over the whole song");
                check (stxt.substr (0, secEnd).find ("| 297-") == std::string::npos && stxt.substr (0, secEnd).find ("| - | - | - |") == std::string::npos,
                       "brief: the section table stops at the last bar played", 0);
                sl.markStale ([] (const std::string&) { return true; });
                bool back = true; for (auto& i : sl.list()) if (i.stale) back = false;
                check (back, "lanes: a track that is back in the set counts again", 0);
            }
            LaneStore none;
            check (buildClaudeBrief (rep, none, BriefOptions()).find ("No per-track data") != std::string::npos, "brief: says when there's no per-track data", 0);
        }
        // the mix guide report reads the foundation from the lanes: the kick owns the peaks and carries the low end
        {
            AudioProfile gm; gm.integrated = -10.0f; gm.seconds = 30.0; gm.stP95 = -8.0f; gm.stP10 = -12.0f; gm.lra = 5.0f; gm.truePeak = -1.0f;
            std::vector<NamedProfile> gr { { "Ref", gm, 180.0 } };
            auto doc = buildGuideReport (gm, gr, ReportOptions(), &st);
            std::string peakRow, vuRow;
            for (auto& b : doc.blocks) if (b.type == DocBlock::Table && b.header.size() == 5 && b.header[1] == "Check")
                for (auto& r : b.rows) { if (r[1] == "Peak order (gain staging)") peakRow = r[2] + " | " + r[3]; if (r[1] == "Foundation low end (VU)") vuRow = r[2] + " | " + r[3]; }
            std::printf ("    (%s)\n    (%s)\n", peakRow.c_str(), vuRow.c_str());
            check (peakRow.rfind ("OK", 0) == 0 && peakRow.find ("Kick") != std::string::npos && vuRow.find ("Counted: Kick") != std::string::npos,
                   "guide report: foundation peak order and low end from the lanes", 0);
        }
        // the main lane keeps frames from earlier plays: the loudest stretch must be one the track lanes cover
        {
            LaneStore ls;
            for (int i = 0; i < 3000; ++i)                       // main: 5 min, loudest at 150-180 s (played before the sends existed)
                ls.add ("Main", i, LaneFrame { 0.5f, i >= 1500 && i < 1800 ? 0.3f : 0.05f, 0.05f, {}, true }, 0, true);
            for (int i = 0; i < 600; ++i)                        // the sends only played the first minute
                ls.add ("Kick", i, LaneFrame { 0.4f, 0.03f, 0.03f, {}, true });
            const double old = ls.loudestStretch ("Main", 30.0), cov = ls.loudestStretchCovered ("Main", 30.0, { "Kick" });
            check (old > 100.0 && cov >= 0.0 && cov <= 30.5, "lanes: loudest stretch covered by the track lanes", cov);
            AudioProfile gm; gm.integrated = -10.0f; gm.seconds = 60.0; gm.stP95 = -8.0f; gm.stP10 = -12.0f; gm.lra = 5.0f; gm.truePeak = -1.0f;
            std::vector<NamedProfile> gr { { "Ref", gm, 180.0 } };
            auto doc = buildGuideReport (gm, gr, ReportOptions(), &ls);
            bool measured = false;
            for (auto& b : doc.blocks) if (b.type == DocBlock::Table && b.header.size() == 5 && b.header[1] == "Check")
                for (auto& r : b.rows) if (r[1] == "Peak order (gain staging)" && r[2] != "Not measured") measured = true;
            check (measured, "guide report: finds the tracks when the main lane has older frames", 0);
            // no track lanes yet but sends connected: the report says so, not "put sends on"
            LaneStore only; for (int i = 0; i < 600; ++i) only.add ("Main", i, LaneFrame { 0.5f, 0.05f, 0.05f, {}, true }, 0, true);
            ReportOptions o2; o2.sendsConnected = 12;
            auto d2 = buildGuideReport (gm, gr, o2, &only);
            std::string why;
            for (auto& b : d2.blocks) if (b.type == DocBlock::Table && b.header.size() == 5 && b.header[1] == "Check")
                for (auto& r : b.rows) if (r[1] == "Foundation (peaks and low end)") why = r[4];
            std::printf ("    (%s)\n", why.c_str());
            check (why.find ("12 RefDeck Sends are connected") != std::string::npos, "guide report: says why per-track data is missing", 0);
        }
        {   // a stray frame far past the song (the playhead jumped) doesn't stretch "Whole song"
            LaneStore sx;
            for (int i = 0; i < 600; ++i) sx.add ("Main", i, LaneFrame { 0.5f, 0.1f, 0.1f, {}, true }, 0, true);
            sx.add ("Main", 12000, LaneFrame { 0.5f, 0.1f, 0.1f, {}, true }, 0, true);
            check (sx.extentSec() > 1000.0 && std::abs (sx.contentExtentSec() - 600 * kLaneHopSec) < 0.5, "lanes: whole-song view ignores stray frames", sx.contentExtentSec());
        }
        {   // Sources: which track fills a frequency range
            const double fs = 48000;
            SourceStore st;
            SourceSpectrumBuilder bs, bh, bg;
            bs.prepare (fs); bh.prepare (fs); bg.prepare (fs);
            std::mt19937 rng (7); std::normal_distribution<float> nd (0.0f, 1.0f);
            const int n = (int) fs * 3;
            std::vector<float> sub ((size_t) n), hat ((size_t) n), grp ((size_t) n);
            float hp = 0, prev = 0;
            for (int i = 0; i < n; ++i)
            {
                sub[(size_t) i] = 0.5f * (float) std::sin (2.0 * M_PI * 43.65 * i / fs);   // F1 sub
                const float w = 0.2f * nd (rng); hp = 0.9f * (hp + w - prev); prev = w;        // bright noise
                hat[(size_t) i] = hp;
                grp[(size_t) i] = sub[(size_t) i] + hat[(size_t) i];
            }
            auto feed = [&] (SourceSpectrumBuilder& b, const std::vector<float>& x, const char* name, double gainDb)
            {
                const double g2 = std::pow (10.0, gainDb / 10.0);
                b.push (x.data(), (int) x.size(), [&] (std::vector<double>& p) { for (auto& v : p) v *= g2; st.add (name, p, b.binHz(), b.frameSeconds(), 0); });
            };
            feed (bs, sub, "Sub", 0); feed (bh, hat, "Hats", 0); feed (bg, grp, "Drums", 0);
            st.setMeta ("Sub", false, "Drums", false); st.setMeta ("Hats", false, "Drums", false); st.setMeta ("Drums", true, "", false);
            auto rs = st.contributions (20, 60, false, false);
            check (rs.size() == 2 && rs[0].name == "Sub" && rs[0].share > 0.95, "sources: the sub owns 20-60 Hz", rs.empty() ? 0 : rs[0].share);
            auto rh = st.contributions (5000, 10000, false, false);
            check (! rh.empty() && rh[0].name == "Hats" && rh[0].share > 0.95, "sources: the hats own 5-10 kHz", rh.empty() ? 0 : rh[0].share);
            auto rr = st.contributions (5000, 10000, true, false);
            check (! rr.empty() && rr[0].name == "Hats", "sources: recent window agrees", rr.empty() ? 0 : rr[0].share);
            auto rg = st.contributions (20, 60, false, true);
            check (rg.size() == 1 && rg[0].name == "Drums" && rg[0].isGroup, "sources: group level shows the group, not its tracks", (double) rg.size());
            // a sine at 0 dBFS peak reads about -3 dB (mean square 0.5)... here 0.5 peak: about -9 dB
            check (std::abs (rs[0].levelDb - (-9.0)) < 1.5, "sources: level is in dB of mean square", rs[0].levelDb);
            st.setMeta ("Hats", false, "Drums", true);
            auto rm = st.contributions (5000, 10000, false, false);
            check (rm.empty() || rm[0].name != "Hats", "sources: muted tracks are left out", (double) rm.size());
            // faders count: hats 20 dB down drop well under the sub in a wide range
            SourceStore st2; SourceSpectrumBuilder b1, b2; b1.prepare (fs); b2.prepare (fs);
            auto feed2 = [&] (SourceSpectrumBuilder& b, const std::vector<float>& x, const char* name, double gainDb)
            {
                const double g2 = std::pow (10.0, gainDb / 10.0);
                b.push (x.data(), (int) x.size(), [&] (std::vector<double>& p) { for (auto& v : p) v *= g2; st2.add (name, p, b.binHz(), b.frameSeconds(), 0); });
            };
            feed2 (b1, hat, "Hats", 0); feed2 (b2, hat, "Hats quiet", -20);
            auto rf = st2.contributions (2000, 20000, false, false);
            check (rf.size() == 2 && std::abs (rf[1].relDb + 20.0) < 0.5, "sources: fader level shows as dB below the top track", rf.size() == 2 ? rf[1].relDb : 0);
        }
        LaneStore e2; e2.add ("Kick", 5, LaneFrame { 0.5f, 0.1f, 0.1f, {}, true });
        check (e2.breakdown (0, 2, 4, LaneBreakdownMode::Peaks, LaneLevel::Tracks).needsMain && e2.breakdown (0, 2, 4, LaneBreakdownMode::Peaks, LaneLevel::Tracks).framesUsed == 0,
               "lanes: peaks need the main output", 0);
        // loudest stretch, and references kept out of saving and clearing
        std::vector<LaneFrame> ref (600);
        for (int i = 0; i < 600; ++i) { ref[(size_t) i].valid = true; ref[(size_t) i].peak = 0.5f; ref[(size_t) i].energyK = i >= 300 && i < 380 ? 0.2f : 0.02f; }
        st.setReference ("Ref: A", ref);
        const double ls = st.loudestStretch ("Ref: A", 8.0);
        check (std::abs (ls - 30.0) < 0.15, "lanes: loudest 8 s of a reference found (s)", ls);
        LaneStore st2; st2.deserialise (st.serialise());
        check (! st2.has ("Ref: A") && st2.has ("Kick"), "lanes: references aren't saved with the set", 0);
        LaneStore st3; st3.deserialise (st.serialise());
        auto m3 = st3.list(); bool grp = false; for (auto& i : m3) if (i.name == "Group") grp = i.isGroup;
        check (grp, "lanes: group membership saved", 0);
        st.clear();
        check (st.has ("Ref: A") && ! st.has ("Kick"), "lanes: Clear keeps the references", 0);
    }

    {
        // ---- lanes phase 3: hit crest, before/after, drum advice ----
        const double fs = 48000;
        const int N = (int) (fs * 8);
        std::vector<float> soft ((size_t) N, 0.0f), hard ((size_t) N, 0.0f);
        for (int i = 0; i < N; ++i)
        {
            const int ph = i % (int) (fs * 0.5);
            const double x = ph < 9600 ? std::sin (2 * M_PI * 55 * ph / fs) * std::exp (-ph / 900.0) : 0.0;   // a short decaying kick
            soft[(size_t) i] = (float) (0.9 * x);
            hard[(size_t) i] = (float) std::tanh (12.0 * x) * 0.9f;                                       // the same, clipped hard
        }
        LaneStore st; LaneFrameBuilder a, b; a.prepare (fs); b.prepare (fs);
        for (int p = 0; p + 512 <= N; p += 512)
        {
            a.push (soft.data() + p, nullptr, 512, p, [&] (int64_t i, const LaneFrame& f) { st.add ("Kick soft", i, f); });
            b.push (hard.data() + p, nullptr, 512, p, [&] (int64_t i, const LaneFrame& f) { st.add ("Kick hard", i, f); });
        }
        const float cs = st.hitCrest ("Kick soft"), ch = st.hitCrest ("Kick hard");
        check (cs > 10.0f, "lanes: hit crest of an unclipped kick (dB)", cs);
        check (ch < 9.5f && ch < cs - 3.0f, "lanes: hit crest of a hard-clipped kick (dB)", ch);
        check (isKickOrSnareName ("8 Kicks") && isKickOrSnareName ("9 Snare 1") && ! isKickOrSnareName ("29 Mid Bass"), "report: kick / snare tracks recognised by name", 0);

        st.snapshot();
        LaneFrame louder; louder.valid = true; louder.peak = 0.99f; louder.energyK = 0.5f; louder.energy = 0.25f;
        for (int i = 0; i < 80; ++i) st.add ("Kick soft", i, louder);
        auto now = st.stats ("Kick soft", 0, 8, 8), was = st.statsBefore ("Kick soft", 0, 8, 8);
        check (st.hasSnapshot() && was.valid && now.loudness > was.loudness + 3.0f, "lanes: before stays as it was while the lane changes", now.loudness - was.loudness);
        LaneStore st2; st2.deserialise (st.serialise());
        check (st2.hasSnapshot() && std::abs (st2.statsBefore ("Kick soft", 0, 8, 8).loudness - was.loudness) < 1e-3f, "lanes: before saved with the set", 0);
    }
    std::printf ("\n%s (%d failure%s)\n", failures ? "SELF-TEST FAILED" : "ALL TESTS PASSED", failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}
