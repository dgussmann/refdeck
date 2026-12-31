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

    // Calls fn (songSample, trackIndices, blockPointers) for every complete block of n samples, stepping by hop, with every
    // live track that has that stretch of the song. A send that is silent for 1.5 s, lags far behind the others, or keeps
    // jumping (its song position doesn't match the rest) is left out of those blocks instead of stopping the measurement.
    template <typename Fn> int frames (int n, int hop, Fn&& fn, int64_t now = nowMs())
    {
        std::vector<int> live;
        for (int i = 0; i < kSlots; ++i) if (tracks[(size_t) i].owner != 0 && tracks[(size_t) i].live (now) && ! tracks[(size_t) i].data.empty()) live.push_back (i);
        lastLive = (int) live.size(); lastUsed = 0;
        if (live.size() < 2) return 0;
        // the song position most sends have reached: the median end
        std::vector<int64_t> ends; for (int i : live) ends.push_back (tracks[(size_t) i].base + (int64_t) tracks[(size_t) i].data.size());
        std::vector<int64_t> sorted = ends; std::sort (sorted.begin(), sorted.end());
        const int64_t median = sorted[sorted.size() / 2];
        const double sr = std::max (8000.0, tracks[(size_t) live[0]].sampleRate);
        const int64_t slack = (int64_t) (0.75 * sr);
        // in step: ends within 0.75 s of the median (a lagging send, or one off on another timeline, is out)
        std::vector<int> step;
        for (size_t k = 0; k < live.size(); ++k) if (std::llabs (ends[k] - median) <= slack) step.push_back (live[k]);
        if (step.size() < 2) return 0;
        int64_t end = INT64_MAX, earliest = INT64_MAX;
        for (int i : step)
        {
            const auto& t = tracks[(size_t) i];
            end = std::min (end, t.base + (int64_t) t.data.size());
            earliest = std::min (earliest, t.base);
        }
        if (cursor < earliest || cursor > end + n * 4)     // first time, or the song jumped
            cursor = ((earliest + hop - 1) / hop) * (int64_t) hop;
        int count = 0;
        std::vector<int> idx; std::vector<const float*> ptr;
        while (cursor + n <= end)
        {
            idx.clear(); ptr.clear();
            for (int i : step)
            {
                const auto& t = tracks[(size_t) i];
                if (t.base <= cursor && cursor + n <= t.base + (int64_t) t.data.size()) { idx.push_back (i); ptr.push_back (t.data.data() + (cursor - t.base)); }
            }
            if (idx.size() >= 2) { fn (cursor, idx, ptr); ++count; lastUsed = std::max (lastUsed, (int) idx.size()); }
            cursor += hop;
        }
        return count;
    }

    // for the Phasing page: sends with fresh audio, and how many the last blocks could use
    int liveCount() const { return lastLive; }
    int usedCount() const { return lastUsed; }

    const Track& track (int slot) const { return tracks[(size_t) slot]; }
    void resetCursor() { cursor = INT64_MIN / 2; }

private:
    Layout* lay;
    std::vector<Track> tracks = std::vector<Track> ((size_t) kSlots);
    std::vector<float> tmp;
    int64_t cursor = INT64_MIN / 2;
    int lastLive = 0, lastUsed = 0;
};

} // namespace refdeck::bus
