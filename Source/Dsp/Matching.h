#pragma once
// Loudness-matching maths. Gains are in dB; loudness values are integrated LUFS (<= -99 means unknown).

#include <algorithm>
#include <vector>

namespace refdeck
{

enum class MatchMode { BToA = 0, AToB, Target, Quietest };

struct MatchResult
{
    bool ok = false;
    float mixGainDb = 0.0f;
    std::vector<float> refGainDb; // one per reference (0 for unknown loudness)
};

inline bool known (float lufs) { return lufs > -99.0f; }

// selected: index of the reference currently selected (used by AToB)
inline MatchResult computeMatch (MatchMode mode, float mixLufs, const std::vector<float>& refLufs,
                                 int selected, float targetLufs)
{
    MatchResult r;
    r.refGainDb.assign (refLufs.size(), 0.0f);
    const bool mixKnown = known (mixLufs);

    switch (mode)
    {
        case MatchMode::BToA:
            if (! mixKnown) return r;
            for (size_t i = 0; i < refLufs.size(); ++i)
                if (known (refLufs[i])) r.refGainDb[i] = mixLufs - refLufs[i];
            r.ok = true;
            break;

        case MatchMode::AToB: // match all (mix + every other reference) to the selected reference
        {
            if (selected < 0 || selected >= (int) refLufs.size() || ! known (refLufs[(size_t) selected])) return r;
            const float b = refLufs[(size_t) selected];
            if (mixKnown) r.mixGainDb = b - mixLufs;
            for (size_t i = 0; i < refLufs.size(); ++i)
                if (known (refLufs[i])) r.refGainDb[i] = b - refLufs[i];
            r.ok = true;
            break;
        }

        case MatchMode::Target:
            for (size_t i = 0; i < refLufs.size(); ++i)
                if (known (refLufs[i])) r.refGainDb[i] = targetLufs - refLufs[i];
            if (mixKnown) r.mixGainDb = targetLufs - mixLufs;
            r.ok = true;
            break;

        case MatchMode::Quietest:
        {
            float q = mixKnown ? mixLufs : 1000.0f;
            for (float l : refLufs) if (known (l)) q = std::min (q, l);
            if (q > 999.0f) return r;
            if (mixKnown) r.mixGainDb = q - mixLufs;
            for (size_t i = 0; i < refLufs.size(); ++i)
                if (known (refLufs[i])) r.refGainDb[i] = q - refLufs[i];
            r.ok = true;
            break;
        }
    }
    // keep gains sane
    r.mixGainDb = std::clamp (r.mixGainDb, -40.0f, 24.0f);
    for (auto& g : r.refGainDb) g = std::clamp (g, -40.0f, 24.0f);
    return r;
}

} // namespace refdeck
