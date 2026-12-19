#pragma once
// RefDeck send bus: a block of shared memory that RefDeck Send instances (one per track) write their audio into,
// and the RefDeck on the master reads. RefDeck and RefDeck Send are separate plug-in binaries, so a plain static
// object would not be shared between them; POSIX shared memory is, as long as both run in the same machine.
//
// Each slot holds one track: a mono ring buffer (the track's L+R sum, which is what cancels or adds up in the mix)
// plus block markers that tie the samples to the song position (host sample time). Writers are lock-free and never
// block the audio thread; readers copy what they need and check that the ring hasn't wrapped past it meanwhile.

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <random>
#include <string>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace refdeck::bus
{
constexpr uint32_t kMagic   = 0x52444231;    // "RDB1"
constexpr int      kSlots   = 64;
constexpr int      kRing    = 1 << 17;       // mono samples per slot (about 2.7 s at 48 kHz)
constexpr int      kMarks   = 2048;          // block markers per slot
constexpr int      kNameLen = 96;
constexpr const char* kShmName = "/refdeck.bus.v1";   // macOS: at most 31 characters

inline int64_t nowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds> (std::chrono::system_clock::now().time_since_epoch()).count();
}

struct Mark
{
    std::atomic<uint64_t> frame;   // index of the block's first sample in the slot's stream
    std::atomic<int64_t>  host;    // song position of that sample (host samples), -1 if unknown
    std::atomic<uint32_t> n;       // block length
};

struct Slot
{
    std::atomic<uint64_t> owner;       // 0 = free, otherwise the writing instance's token
    std::atomic<int64_t>  heartbeat;   // ms since epoch, refreshed by the writer
    std::atomic<uint32_t> sampleRate;
    std::atomic<uint32_t> nameSeq;     // odd while the name is being written
    char                  name[kNameLen];
    std::atomic<uint32_t> colour;
    std::atomic<uint64_t> written;     // samples written in total
    std::atomic<uint64_t> marks;       // markers written in total
    Mark                  mark[kMarks];
    float                 ring[kRing];
};

struct Header
{
    std::atomic<uint32_t> magic;
    std::atomic<uint32_t> ready;
    char pad[56];
};

struct Layout
{
    Header h;
    Slot   slot[kSlots];
};

// Maps the shared block (creating it the first time). Cheap enough to have one per plug-in instance.
class Mapping
{
public:
    Mapping()
    {
        const int fd = shm_open (kShmName, O_CREAT | O_RDWR, 0600);
        if (fd < 0) return;
        struct stat st {};
        if (fstat (fd, &st) == 0 && st.st_size < (off_t) sizeof (Layout))
            if (ftruncate (fd, (off_t) sizeof (Layout)) != 0) { close (fd); return; }
        void* p = mmap (nullptr, sizeof (Layout), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        close (fd);
        if (p == MAP_FAILED) return;
        mem = static_cast<Layout*> (p);
        uint32_t expected = 0;
        mem->h.magic.compare_exchange_strong (expected, kMagic);   // fresh shared memory is zero-filled
    }
    ~Mapping() { if (mem != nullptr) munmap (mem, sizeof (Layout)); }
    Mapping (const Mapping&) = delete;
    Mapping& operator= (const Mapping&) = delete;

    Layout* get() const { return mem != nullptr && mem->h.magic.load() == kMagic ? mem : nullptr; }

private:
    Layout* mem = nullptr;
};

inline uint64_t newToken()
{
    std::random_device rd;
    uint64_t t = 0;
    while (t == 0) t = ((uint64_t) rd() << 32) ^ (uint64_t) rd() ^ (uint64_t) nowMs();
    return t;
}

// Writer side (RefDeck Send). claim() once, write() from the audio thread, release() when done.
class Writer
{
public:
    explicit Writer (Layout* l) : lay (l), token (newToken()) {}
    ~Writer() { release(); }

    bool claim()
    {
        if (lay == nullptr) return false;
        if (slot != nullptr) return true;
        const int64_t now = nowMs();
        for (int pass = 0; pass < 2 && slot == nullptr; ++pass)
            for (int i = 0; i < kSlots && slot == nullptr; ++i)
            {
                auto& s = lay->slot[i];
                uint64_t cur = s.owner.load();
                // first pass: free slots; second pass: slots whose writer vanished without releasing (crash, 15 s silence)
                const bool take = pass == 0 ? cur == 0 : (cur != 0 && now - s.heartbeat.load() > 15000);
                if (take && s.owner.compare_exchange_strong (cur, token))
                {
                    s.written.store (0); s.marks.store (0);
                    s.heartbeat.store (now);
                    slot = &s; index = i;
                }
            }
        if (slot != nullptr) setName (name, colour);
        return slot != nullptr;
    }

    void release()
    {
        if (slot == nullptr) return;
        uint64_t t = token;
        slot->owner.compare_exchange_strong (t, 0);
        slot = nullptr; index = -1;
    }

    void setName (const std::string& n, uint32_t c)
    {
        name = n; colour = c;
        if (slot == nullptr) return;
        slot->nameSeq.fetch_add (1);
        std::memset (slot->name, 0, kNameLen);
        std::memcpy (slot->name, n.data(), std::min<size_t> (n.size(), kNameLen - 1));
        slot->colour.store (c);
        slot->nameSeq.fetch_add (1);
    }

    void heartbeat (double sampleRate)
    {
        if (slot == nullptr) return;
        slot->heartbeat.store (nowMs(), std::memory_order_relaxed);
        slot->sampleRate.store ((uint32_t) sampleRate, std::memory_order_relaxed);
    }

    // audio thread: append one block (mono sum of L and R) stamped with its song position
    void write (const float* L, const float* R, int n, int64_t hostSample)
    {
        if (slot == nullptr || n <= 0) return;
        const uint64_t w = slot->written.load (std::memory_order_relaxed);
        const uint64_t m = slot->marks.load (std::memory_order_relaxed);
        auto& mk = slot->mark[m % kMarks];
        mk.frame.store (w, std::memory_order_relaxed);
        mk.host.store (hostSample, std::memory_order_relaxed);
        mk.n.store ((uint32_t) n, std::memory_order_relaxed);
        for (int i = 0; i < n; ++i)
            slot->ring[(w + (uint64_t) i) & (kRing - 1)] = R != nullptr ? 0.5f * (L[i] + R[i]) : L[i];
        slot->written.store (w + (uint64_t) n, std::memory_order_release);
        slot->marks.store (m + 1, std::memory_order_release);
    }

    int slotIndex() const { return index; }
    bool connected() const { return slot != nullptr; }

private:
    Layout* lay;
    const uint64_t token;
    Slot* slot = nullptr;
    int index = -1;
    std::string name;
    uint32_t colour = 0;
};

// Reader helpers (RefDeck on the master)
inline std::string readName (const Slot& s)
{
    for (int attempt = 0; attempt < 4; ++attempt)
    {
        const uint32_t a = s.nameSeq.load();
        if (a & 1u) continue;
        char buf[kNameLen];
        std::memcpy (buf, s.name, kNameLen);
        buf[kNameLen - 1] = 0;
        if (s.nameSeq.load() == a) return std::string (buf);
    }
    return {};
}

} // namespace refdeck::bus
