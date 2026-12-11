// trck-vhs: the user-facing settings and their reduction to the VhsParams
// block the kernel reads. C++ only.
//
// The transition is shaped by one envelope: 0 at either end, rising to 1 at
// the cut and holding there for a while. Every disturbance is scaled by it, so
// the first and last frames are the clips untouched and the cut is buried in
// the worst of the mistracking.

#ifndef VHS_SETTINGS_H
#define VHS_SETTINGS_H

#include <algorithm>
#include <cmath>

#include "VhsCore.h"

// Distances are given in pixels at this frame height and scale with the frame,
// so a proxy and a UHD timeline look the same.
static const double kVhsReferenceHeight = 1080.0;

struct VhsSettings
{
    double progress = 0.0;      // the host's Transition value, 0..1

    // Transition
    double cut = 0.5, hold = 0.25, amount = 1.0;
    int    roll = 1;
    double rollWindow = 0.35, blanking = 0.08;

    // Tracking
    int    bands = 2;
    double bandHeight = 0.10, bandDrift = 1.2, tear = 70.0;
    double bandNoise = 0.75, streaks = 0.35;

    // Timebase
    double lines = 480.0, jitter = 3.0, vJitter = 6.0;
    double flag = 45.0, flagHeight = 0.09;
    double headSwitch = 35.0, headSwitchHeight = 0.03;

    // Signal
    double softness = 2.5, chromaSoft = 9.0, chromaDelay = 5.0;
    double chromaLoss = 0.55, chromaNoise = 0.25, snow = 0.10, dropouts = 0.12;

    int    seed = 0;
    int    frame = 0;           // the host's frame number
};

inline double vhs_smoothstep(double x)
{
    x = std::min(std::max(x, 0.0), 1.0);
    return x * x * (3.0 - 2.0 * x);
}

inline double vhs_smootherstep(double x)
{
    x = std::min(std::max(x, 0.0), 1.0);
    return x * x * x * (x * (x * 6.0 - 15.0) + 10.0);
}

// The same hash the kernel uses, for the per-frame values worked out here
inline float vhs_frame_rand(int a, int b, int seed)
{
    return vhs_rand(a, b, seed);
}

// 0 at the ends, 1 across a plateau `hold` wide centred on the cut. The ends
// are 0 whatever the settings, even when the plateau reaches them, so the
// first and last frames are always the clips.
inline double vhs_envelope(const VhsSettings& s)
{
    const double t = std::min(std::max(s.progress, 0.0), 1.0);
    if (t <= 0.0 || t >= 1.0)
        return 0.0;
    const double c = std::min(std::max(s.cut, 0.0), 1.0);
    const double h = std::max(s.hold, 0.0);
    const double a = std::max(c - h * 0.5, 0.0);
    const double b = std::min(c + h * 0.5, 1.0);
    double e;
    if (t < a)
        e = vhs_smoothstep(t / a);
    else if (t > b)
        e = vhs_smoothstep((1.0 - t) / std::max(1.0 - b, 1e-6));
    else
        e = 1.0;
    return e * std::max(s.amount, 0.0);
}

inline VhsParams vhs_make_params(const VhsSettings& s, int width, int height,
                                 int fromW, int fromH, int toW, int toH, bool flipY)
{
    VhsParams p = {};
    p.width = width;
    p.height = height;
    p.fromW = std::max(fromW, 1);
    p.fromH = std::max(fromH, 1);
    p.toW = std::max(toW, 1);
    p.toH = std::max(toH, 1);
    p.flipY = flipY ? 1 : 0;

    const double H = height;
    const double px = H / kVhsReferenceHeight;  // one reference pixel, in output pixels
    const double t = std::min(std::max(s.progress, 0.0), 1.0);
    const double e = vhs_envelope(s);
    const int seed = s.frame + s.seed * 7919;
    p.frameSeed = seed;
    p.env = (float)e;
    p.refScale = (float)px;

    // the roll: whole frames, inside a window centred on the cut and clamped
    // to the transition, so it starts and finishes at rest
    p.roll = std::max(s.roll, 0);
    const double c = std::min(std::max(s.cut, 0.0), 1.0);
    const double w = std::max(s.rollWindow, 1e-3);
    const double ra = std::max(c - w * 0.5, 0.0);
    const double rb = std::min(c + w * 0.5, 1.0);
    p.rollOffset = (float)(p.roll * vhs_smootherstep((t - ra) / std::max(rb - ra, 1e-6)));
    // the slot that brings the incoming clip: the first one in by default, a
    // later one when the cut is set late in a long roll
    p.rollSlot = std::max(1, (int)std::ceil(p.roll * c - 1e-6));
    // progress 0 is the outgoing clip even with the cut at 0, as 1 is the
    // incoming one with the cut at 1
    p.cutDone = (t >= c && t > 0.0) || t >= 1.0 ? 1 : 0;
    p.gap = (float)std::max(s.blanking * H, 1.0);

    p.lineH = (float)std::max(H / std::max(s.lines, 8.0), 1.0);
    p.vJitter = (float)(s.vJitter * px * e * (vhs_frame_rand(seed, 1, 101) * 2.0 - 1.0));

    // tracking bands: each drifts at its own rate and narrows as the
    // envelope falls, the way it does while someone works the knob
    p.bands = std::min(std::max(s.bands, 0), VHS_MAX_BANDS);
    for (int i = 0; i < VHS_MAX_BANDS; ++i)
    {
        const double start = vhs_frame_rand(i, s.seed, 202);
        const double rate = (0.6 + 0.8 * vhs_frame_rand(i, s.seed, 203)) * (i % 2 ? -1.0 : 1.0);
        double y = std::fmod(start + s.bandDrift * rate * t, 1.0);
        if (y < 0.0) y += 1.0;
        p.bandY[i] = (float)(y * H);
    }
    p.bandHalf = (float)std::max(s.bandHeight * H * 0.5 * (0.35 + 0.65 * e), 1.0);
    p.tear = (float)(s.tear * px * e);
    p.bandNoise = (float)std::min(std::max(s.bandNoise, 0.0), 1.0);
    p.streaks = (float)std::max(s.streaks, 0.0);
    if (e <= 0.0)
        p.bands = 0;

    p.jitter = (float)(s.jitter * px * e);
    // the top of the frame bends one way or the other, mostly to the right
    const double lean = vhs_frame_rand(seed, 2, 104) < 0.8 ? 1.0 : -0.6;
    p.flag = (float)(s.flag * px * e * lean * (0.5 + 0.5 * vhs_frame_rand(seed, 3, 105)));
    p.flagH = (float)std::max(s.flagHeight * H, 1.0);
    p.headSwitch = (float)(s.headSwitch * px * e);
    p.headSwitchH = (float)std::max(s.headSwitchHeight * H, 1.0);

    p.soft = (float)(s.softness * px * e);
    p.chromaSoft = (float)(s.chromaSoft * px * e);
    p.chromaDelay = (float)(s.chromaDelay * px * e);
    p.chromaKeep = (float)std::max(1.0 - s.chromaLoss * e, 0.0);
    p.chromaNoise = (float)(s.chromaNoise * e);
    p.snow = (float)(s.snow * e);
    p.dropouts = (float)(s.dropouts * e);
    return p;
}

#endif // VHS_SETTINGS_H
