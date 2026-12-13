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
    std::vector<bool> applies;    // false = leave this reference's current gain alone (match-all off)
};

inline bool known (float lufs) { return lufs > -99.0f; }

// selected: index of the reference currently selected.
// all = true: every reference is matched; false: only the selected one (others keep their gains).
inline MatchResult computeMatch (MatchMode mode, float mixLufs, const std::vector<float>& refLufs,
                                 int selected, float targetLufs, bool all = true)
{
    MatchResult r;
    r.refGainDb.assign (refLufs.size(), 0.0f);
    r.applies.assign (refLufs.size(), all);
    const bool selValid = selected >= 0 && selected < (int) refLufs.size();
    if (! all)
    {
        if (! selValid) return r;
        r.applies[(size_t) selected] = true;
    }
    auto inScope = [&] (size_t i) { return all || (int) i == selected; };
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
            for (size_t i = 0; i < refLufs.size(); ++i) if (inScope (i) && known (refLufs[i])) q = std::min (q, refLufs[i]);
            if (q > 999.0f) return r;
            if (mixKnown) r.mixGainDb = q - mixLufs;
            for (size_t i = 0; i < refLufs.size(); ++i)
                if (known (refLufs[i])) r.refGainDb[i] = q - refLufs[i];
            r.ok = true;
            break;
        }
    }
    for (size_t i = 0; i < refLufs.size(); ++i) if (! r.applies[i]) r.refGainDb[i] = 0.0f;
    // keep gains sane
    r.mixGainDb = std::clamp (r.mixGainDb, -40.0f, 24.0f);
    for (auto& g : r.refGainDb) g = std::clamp (g, -40.0f, 24.0f);
    return r;
}

} // namespace refdeck
