#pragma once
// Listening modes for the monitor output: stereo, mono, left only, right only, sides (L-R) only,
// with optional left/right swap. Coefficients glide over ~10 ms so switching never clicks.

#include <algorithm>
#include <cmath>

namespace refdeck
{

enum class MonitorMode { Stereo = 0, Mono, Left, Right, Sides };

struct Matrix2 { float ll = 1, lr = 0, rl = 0, rr = 1; }; // outL = ll*L + lr*R, outR = rl*L + rr*R

// soloInPlace: Left / Right play from their own speaker only (instead of both)
inline Matrix2 monitorMatrix (MonitorMode m, bool swap, bool soloInPlace = false)
{
    Matrix2 x;
    switch (m)
    {
        case MonitorMode::Stereo: x = { 1, 0, 0, 1 }; break;
        case MonitorMode::Mono:   x = { 0.5f, 0.5f, 0.5f, 0.5f }; break;
        case MonitorMode::Left:   x = { 1, 0, 1, 0 }; break;
        case MonitorMode::Right:  x = { 0, 1, 0, 1 }; break;
        case MonitorMode::Sides:  x = { 0.5f, -0.5f, 0.5f, -0.5f }; break;
    }
    if (swap) { std::swap (x.ll, x.lr); std::swap (x.rl, x.rr); } // swap the inputs
    if (soloInPlace && m == MonitorMode::Left)  { x.rl = 0; x.rr = 0; }
    if (soloInPlace && m == MonitorMode::Right) { x.ll = 0; x.lr = 0; }
    return x;
}

class MonitorMatrix
{
public:
    void prepare (double sampleRate) { rampLen = std::max (1, (int) (sampleRate * 0.01)); }

    void process (float* L, float* R, int n, MonitorMode mode, bool swap, bool soloInPlace = false)
    {
        const Matrix2 target = monitorMatrix (mode, swap, soloInPlace);
        if (! ramping && same (cur, target))
        {
            if (same (cur, Matrix2 {})) return; // plain stereo: nothing to do
            for (int i = 0; i < n; ++i) apply (cur, L[i], R[i]);
            return;
        }
        if (! same (rampTo, target)) { rampFrom = cur; rampTo = target; rampPos = 0; ramping = true; }
        for (int i = 0; i < n; ++i)
        {
            if (ramping)
            {
                const float t = (float) ++rampPos / (float) rampLen;
                cur = lerp (rampFrom, rampTo, std::min (1.0f, t));
                if (rampPos >= rampLen) { cur = rampTo; ramping = false; }
            }
            apply (cur, L[i], R[i]);
        }
    }

private:
    static bool same (const Matrix2& a, const Matrix2& b)
    {
        return std::abs (a.ll - b.ll) < 1e-6f && std::abs (a.lr - b.lr) < 1e-6f && std::abs (a.rl - b.rl) < 1e-6f && std::abs (a.rr - b.rr) < 1e-6f;
    }
    static Matrix2 lerp (const Matrix2& a, const Matrix2& b, float t)
    {
        return { a.ll + (b.ll - a.ll) * t, a.lr + (b.lr - a.lr) * t, a.rl + (b.rl - a.rl) * t, a.rr + (b.rr - a.rr) * t };
    }
    static void apply (const Matrix2& m, float& l, float& r)
    {
        const float a = l, b = r;
        l = m.ll * a + m.lr * b;
        r = m.rl * a + m.rr * b;
    }

    Matrix2 cur, rampFrom, rampTo;
    int rampLen = 480, rampPos = 0;
    bool ramping = false;
};

} // namespace refdeck
