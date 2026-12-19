#pragma once
// Reads every RefDeck Send slot from the shared bus, rebuilds each track's audio on a song-position timeline,
// and hands out blocks that start at the same song position on every track (for the phasing analysis).

#include "SendBus.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace refdeck::bus
{

class Reader
{
public:
    struct Track
    {
        int slot = -1;
        uint64_t owner = 0;
        std::string name;
        uint32_t colour = 0;
        double sampleRate = 0;
        int64_t base = -1;               // song position (host samples) of data[0]
        std::vector<float> data;
        uint64_t readMark = 0;
        int64_t lastAppendMs = 0;
        int64_t heartbeatMs = 0;
        bool live (int64_t now) const { return base >= 0 && now - lastAppendMs < 1500; }
        bool connected (int64_t now) const { return now - heartbeatMs < 5000; }
    };

    explicit Reader (Layout* l) : lay (l) {}

    // pull everything new from the bus
    void poll (int64_t now = nowMs())
    {
        if (lay == nullptr) return;
        for (int i = 0; i < kSlots; ++i)
        {
            auto& s = lay->slot[i];
            auto& t = tracks[(size_t) i];
            const uint64_t owner = s.owner.load();
            if (owner == 0) { if (t.owner != 0) t = Track(); continue; }
            if (t.owner != owner)
            {
                t = Track(); t.slot = i; t.owner = owner;
                t.readMark = s.marks.load (std::memory_order_acquire);    // start from now
            }
            t.heartbeatMs = s.heartbeat.load();
            t.sampleRate = (double) s.sampleRate.load();
            t.colour = s.colour.load();
            t.name = readName (s);
            const uint64_t marks = s.marks.load (std::memory_order_acquire);
            if (marks - t.readMark > (uint64_t) kMarks) { t.readMark = marks; t.base = -1; t.data.clear(); }
            for (; t.readMark < marks; ++t.readMark)
            {
                const auto& mk = s.mark[t.readMark % kMarks];
                const uint64_t f = mk.frame.load (std::memory_order_relaxed);
                const int64_t h = mk.host.load (std::memory_order_relaxed);
                const uint32_t n = mk.n.load (std::memory_order_relaxed);
                const uint64_t written = s.written.load (std::memory_order_acquire);
                if (n == 0 || f + n > written) break;
                if (written - f > (uint64_t) kRing || h < 0) { t.base = -1; t.data.clear(); continue; }    // overwritten, or no song position
                tmp.resize (n);
                for (uint32_t k = 0; k < n; ++k) tmp[k] = s.ring[(f + k) & (kRing - 1)];
                if (s.written.load (std::memory_order_acquire) - f > (uint64_t) kRing) { t.base = -1; t.data.clear(); continue; }
                if (t.base < 0 || h != t.base + (int64_t) t.data.size()) { t.base = h; t.data.clear(); }   // start, loop or jump
                t.data.insert (t.data.end(), tmp.begin(), tmp.end());
                t.lastAppendMs = now;
            }
            // keep about 8-12 s
            const size_t keep = (size_t) (std::max (8000.0, t.sampleRate) * 8.0), maxLen = keep * 3 / 2;
            if (t.data.size() > maxLen)
            {
                const size_t drop = t.data.size() - keep;
                t.data.erase (t.data.begin(), t.data.begin() + (long) drop);
                t.base += (int64_t) drop;
            }
        }
    }

    // Calls fn (songSample, trackIndices, blockPointers) for every complete block of n samples that all live tracks share,
    // stepping by hop. Tracks that haven't sent anything for 1.5 s are left out.
    template <typename Fn> int frames (int n, int hop, Fn&& fn, int64_t now = nowMs())
    {
        std::vector<int> live;
        for (int i = 0; i < kSlots; ++i) if (tracks[(size_t) i].owner != 0 && tracks[(size_t) i].live (now)) live.push_back (i);
        if (live.size() < 2) return 0;
        int64_t start = INT64_MIN, end = INT64_MAX;
        for (int i : live) { const auto& t = tracks[(size_t) i]; start = std::max (start, t.base); end = std::min (end, t.base + (int64_t) t.data.size()); }
        if (end <= start) return 0;
        if (cursor < start || cursor > end + n * 4)     // first time, or the song jumped
            cursor = ((start + hop - 1) / hop) * (int64_t) hop;
        int count = 0;
        std::vector<const float*> ptr (live.size());
        while (cursor + n <= end)
        {
            for (size_t k = 0; k < live.size(); ++k) { const auto& t = tracks[(size_t) live[k]]; ptr[k] = t.data.data() + (cursor - t.base); }
            fn (cursor, live, ptr);
            cursor += hop; ++count;
        }
        return count;
    }

    const Track& track (int slot) const { return tracks[(size_t) slot]; }
    void resetCursor() { cursor = INT64_MIN / 2; }

private:
    Layout* lay;
    std::vector<Track> tracks = std::vector<Track> ((size_t) kSlots);
    std::vector<float> tmp;
    int64_t cursor = INT64_MIN / 2;
};

} // namespace refdeck::bus
