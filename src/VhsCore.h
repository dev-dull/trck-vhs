// trck-vhs: the tape model, per pixel.
//
// This one file is compiled twice: as C++ for the CPU path and the
// command-line tool, and as Metal Shading Language for the GPU kernel, so both
// back ends run the same arithmetic. Keep it to the subset the two languages
// share: float and int only, 'f' on every literal, no pointers beyond the
// buffer macros, and no identifier that Metal reserves (half, kernel, device,
// constant, ...).
//
// Everything here is a function of one output pixel. The two clips are only
// ever read, never written, so the whole frame is a single pass.

#ifndef VHS_CORE_H
#define VHS_CORE_H

#ifdef __METAL_VERSION__
    #define VHS_INLINE   static inline
    #define VHS_PARAMS   constant VhsParams&
    #define VHS_BUF      const device float*
    typedef uint vhs_u32;
    #define vhs_floor(x)   floor(x)
    #define vhs_ceil(x)    ceil(x)
    #define vhs_fabs(x)    fabs(x)
    #define vhs_sin(x)     sin(x)
    #define vhs_fmin(x, y) fmin(x, y)
    #define vhs_fmax(x, y) fmax(x, y)
#else
    #include <cmath>
    #define VHS_INLINE   static inline
    #define VHS_PARAMS   const VhsParams&
    #define VHS_BUF      const float*
    typedef unsigned int vhs_u32;
    #define vhs_floor(x)   std::floor(x)
    #define vhs_ceil(x)    std::ceil(x)
    #define vhs_fabs(x)    std::fabs(x)
    #define vhs_sin(x)     std::sin(x)
    #define vhs_fmin(x, y) std::fmin(x, y)
    #define vhs_fmax(x, y) std::fmax(x, y)
#endif

#define VHS_MAX_BANDS 4
#define VHS_TAPS      7         // horizontal taps for the luma and the chroma filters

// Everything the kernel needs, already reduced to the units it uses: pixel
// distances are output pixels, heights are output rows. Built by
// vhs_make_params() in VhsSettings.h. Only 4-byte members, so the layout is
// the same in C++ and in Metal.
struct VhsParams
{
    int   width, height;            // output frame
    int   fromW, fromH;             // outgoing clip
    int   toW, toH;                 // incoming clip
    int   flipY;                    // buffer row 0 is the bottom of the picture
    int   frameSeed;                // changes every frame
    int   roll;                     // whole frames the picture slips through
    int   rollSlot;                 // first slot, counted down from the top, that is the incoming clip
    int   cutDone;                  // with no roll: past the cut point
    int   bands;                    // tracking noise bands

    float env;                      // 0 at either end of the transition, 1 at its peak
    float rollOffset;               // frames slipped so far, 0..roll
    float gap;                      // vertical blanking bar, rows
    float vJitter;                  // this frame's vertical bounce, rows
    float lineH;                    // rows per tape line

    float bandY[VHS_MAX_BANDS];     // band centres, rows from the top
    float bandHalf;                 // band half-height, rows
    float tear;                     // sideways tear inside a band, px
    float bandNoise;                // how much of a band is snow
    float streaks;                  // density of white streaks in a band

    float jitter;                   // line timebase jitter, px
    float flag;                     // top-of-frame skew, px (signed, per frame)
    float flagH;                    // rows it reaches down
    float headSwitch;               // bottom-of-frame skew, px
    float headSwitchH;              // rows it reaches up

    float soft;                     // luma filter half-width, px
    float chromaSoft;               // chroma filter half-width, px
    float chromaDelay;              // chroma lag behind luma, px
    float chromaKeep;               // 1 - chroma loss
    float chromaNoise;
    float snow;
    float dropouts;                 // chance a tape line carries a dropout
    float refScale;                 // output rows / 1080
};

struct VhsRGB { float r, g, b; };

VHS_INLINE float vhs_clamp(float x, float lo, float hi)
{
    return vhs_fmin(vhs_fmax(x, lo), hi);
}

VHS_INLINE float vhs_smooth(float x)
{
    x = vhs_clamp(x, 0.0f, 1.0f);
    return x * x * (3.0f - 2.0f * x);
}

// --------------------------------------------------------------------- noise

VHS_INLINE vhs_u32 vhs_hash(vhs_u32 x, vhs_u32 y, vhs_u32 s)
{
    vhs_u32 h = x * 374761393u + y * 668265263u + s * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h = (h ^ (h >> 16)) * 2654435761u;
    return h ^ (h >> 15);
}

// uniform in [0, 1)
VHS_INLINE float vhs_rand(int x, int y, int s)
{
    return (float)(vhs_hash((vhs_u32)x, (vhs_u32)y, (vhs_u32)s) >> 8) * (1.0f / 16777216.0f);
}

// smooth value noise along one axis, in [-1, 1]
VHS_INLINE float vhs_vnoise(float t, int y, int s)
{
    float f = vhs_floor(t);
    float a = t - f;
    int i = (int)f;
    float u = a * a * (3.0f - 2.0f * a);
    return (vhs_rand(i, y, s) * (1.0f - u) + vhs_rand(i + 1, y, s) * u) * 2.0f - 1.0f;
}

// ------------------------------------------------------------------ the tape

// Bilinear read of a clip at a pixel position measured from its top-left.
// Off the edge of the picture is black: a line torn sideways shows the
// blanking at its start, not a smear of the edge pixel.
VHS_INLINE VhsRGB vhs_fetch(VHS_BUF src, int sw, int sh, int flip, float x, float y)
{
    VhsRGB r;
    r.r = 0.0f; r.g = 0.0f; r.b = 0.0f;
    x -= 0.5f;
    y -= 0.5f;
    float fx = vhs_floor(x), fy = vhs_floor(y);
    float ax = x - fx, ay = y - fy;
    int x0 = (int)fx, y0 = (int)fy;
    for (int j = 0; j < 2; ++j)
    {
        int yy = y0 + j;
        yy = yy < 0 ? 0 : (yy > sh - 1 ? sh - 1 : yy);
        int row = flip ? (sh - 1 - yy) : yy;
        float wy = j == 0 ? 1.0f - ay : ay;
        for (int i = 0; i < 2; ++i)
        {
            int xx = x0 + i;
            if (xx < 0 || xx > sw - 1)
                continue;
            float w = wy * (i == 0 ? 1.0f - ax : ax);
            int k = (row * sw + xx) * 4;
            r.r += src[k] * w;
            r.g += src[k + 1] * w;
            r.b += src[k + 2] * w;
        }
    }
    return r;
}

// Distance to a band centre, wrapping top to bottom: a band drifting off the
// bottom of the screen comes back in at the top, as a mistracked one does.
VHS_INLINE float vhs_band_weight(VHS_PARAMS p, float row, int line)
{
    float best = 0.0f;
    float H = (float)p.height;
    for (int i = 0; i < VHS_MAX_BANDS; ++i)
    {
        if (i >= p.bands)
            break;
        float d = vhs_fabs(row - p.bandY[i]);
        d = vhs_fmin(d, H - d);
        // ragged edges: each line ends the band at a slightly different place
        float q = d / p.bandHalf + 0.35f * (vhs_rand(line, i, p.frameSeed + 17) - 0.5f);
        best = vhs_fmax(best, 1.0f - vhs_smooth(q));
    }
    return best;
}

// --------------------------------------------------------------- the picture

VHS_INLINE VhsRGB vhs_pixel(VHS_PARAMS p, VHS_BUF from, VHS_BUF to, int x, int y)
{
    const float W = (float)p.width, H = (float)p.height;
    const float row = (float)(p.flipY ? (p.height - 1 - y) : y) + 0.5f;   // from the top
    const float col = (float)x + 0.5f;
    const float e = p.env;
    const int seed = p.frameSeed;
    const int line = (int)vhs_floor(row / p.lineH);

    VhsRGB black;
    black.r = 0.0f; black.g = 0.0f; black.b = 0.0f;

    // ---- vertical: the picture slips through whole frames, each followed by
    // the blanking bar. Slot 0 is the frame we started on; slots above it
    // arrived later.
    const float period = H + p.gap;
    const float yv = row - p.rollOffset * period;
    const float k = vhs_floor(yv / period);
    const int slot = -(int)k;
    const float local = yv - k * period + p.vJitter;
    if (local < 0.0f || local >= H)
    {
        // the blanking interval: black, with the faint dashes of the data line
        // near its foot, the way a rolling set shows it
        float u = (local < 0.0f ? local + period : local) - H;
        float n = vhs_rand(x / (int)vhs_fmax(3.0f * p.refScale, 1.0f), line, seed) * 0.02f;
        VhsRGB o;
        float dash = 0.0f;
        if (vhs_fabs(u - p.gap * 0.78f) < p.lineH * 0.5f
            && vhs_rand((int)(col / (14.0f * p.refScale)), 21, seed / 2) > 0.5f)
            dash = 0.45f;
        o.r = n + dash; o.g = n + dash; o.b = n + dash;
        return o;
    }

    bool useTo = p.roll > 0 ? slot >= p.rollSlot : p.cutDone != 0;
    VHS_BUF src = useTo ? to : from;
    int sw = useTo ? p.toW : p.fromW;
    int sh = useTo ? p.toH : p.fromH;

    // ---- horizontal: where on the tape this line's signal really starts
    float dx = 0.0f;
    dx += p.jitter * (0.7f * vhs_vnoise((float)line * 0.13f, 0, seed + 3)
                    + 0.3f * (vhs_rand(line, 1, seed) * 2.0f - 1.0f));

    float ft = vhs_clamp(1.0f - local / p.flagH, 0.0f, 1.0f);
    dx += p.flag * ft * ft * (1.0f + 0.25f * vhs_vnoise((float)line * 0.4f, 2, seed));

    float hs = vhs_clamp((local - (H - p.headSwitchH)) / p.headSwitchH, 0.0f, 1.0f);
    dx += p.headSwitch * hs * (0.6f + 0.4f * vhs_rand(line, 3, seed));

    float band = vhs_band_weight(p, row, line);
    float bandE = band * e;
    dx += p.tear * band * (0.3f + 0.9f * vhs_rand(line, 4, seed));

    float sx = (col - dx) / W * (float)sw;
    float sy = local / H * (float)sh;
    float pxs = (float)sw / W;                  // source px per output px

    // ---- the signal: luma and colour difference through their own narrow
    // filters, the colour lagging behind, as a deck carries them. Written as
    // Y plus (RGB - Y) so that with every control at rest it is the clip,
    // bit for bit, not a round trip through a rounded matrix.
    const float tw[VHS_TAPS] = { 1.0f, 3.0f, 6.0f, 8.0f, 6.0f, 3.0f, 1.0f };
    float Y = 0.0f, cr = 0.0f, cg = 0.0f, cb = 0.0f, nw = 0.0f;
    for (int t = 0; t < VHS_TAPS; ++t)
    {
        float o = (float)(t - VHS_TAPS / 2) / (float)(VHS_TAPS / 2);
        VhsRGB a = vhs_fetch(src, sw, sh, p.flipY, sx + o * p.soft * pxs, sy);
        VhsRGB c = vhs_fetch(src, sw, sh, p.flipY,
                             sx + (o * p.chromaSoft - p.chromaDelay) * pxs, sy);
        float yc = 0.299f * c.r + 0.587f * c.g + 0.114f * c.b;
        Y  += tw[t] * (0.299f * a.r + 0.587f * a.g + 0.114f * a.b);
        cr += tw[t] * (c.r - yc);
        cg += tw[t] * (c.g - yc);
        cb += tw[t] * (c.b - yc);
        nw += tw[t];
    }
    Y /= nw; cr /= nw; cg /= nw; cb /= nw;

    float keep = p.chromaKeep;
    if (p.chromaNoise > 0.0f)
    {
        // colour noise comes in long horizontal smears; G-Y follows from the
        // other two, so the noise carries no luma
        float cs = col / (24.0f * p.refScale);
        float nr = p.chromaNoise * vhs_vnoise(cs, line, seed + 5) * 0.2f;
        float nb = p.chromaNoise * vhs_vnoise(cs, line, seed + 6) * 0.2f;
        cr = cr * keep + nr;
        cb = cb * keep + nb;
        cg = cg * keep - (0.299f * nr + 0.114f * nb) / 0.587f;
        keep = 1.0f;
    }

    // snow: luma noise, stretched along the line
    int nx = (int)(col / vhs_fmax(2.0f * p.refScale, 1.0f));
    float grain = vhs_rand(nx, (int)row, seed + 7) * 2.0f - 1.0f;
    Y += p.snow * grain * 0.5f;

    // the band: washed out, half snow, crossed by white streaks
    if (bandE > 0.0f)
    {
        float hiss = vhs_rand(nx, (int)row, seed + 8);
        Y = Y * (1.0f - 0.25f * bandE) + 0.08f * bandE;
        Y += (hiss * 0.9f - Y) * bandE * p.bandNoise * hiss;
        keep *= 1.0f - 0.6f * bandE;

        float segLen = (30.0f + 120.0f * vhs_rand(line, 9, seed)) * p.refScale;
        float sc = col / segLen + vhs_rand(line, 10, seed);
        int seg = (int)vhs_floor(sc);
        if (vhs_rand(seg, line, seed + 11) < p.streaks * band)
        {
            float f = sc - (float)seg;
            float shape = vhs_smooth(f * 6.0f) * (1.0f - f);     // sharp head, long tail
            Y += 0.9f * shape * e;
        }
    }

    // head switching hash along the bottom lines
    if (hs > 0.0f && e > 0.0f)
        Y += hs * e * 0.35f * (vhs_rand(nx, (int)row, seed + 12) - 0.3f);

    // dropouts: a line here and there loses its oxide and goes white
    if (vhs_rand(line, 13, seed) < p.dropouts)
    {
        float start = vhs_rand(line, 14, seed) * W;
        float len = (15.0f + 220.0f * vhs_rand(line, 15, seed)) * p.refScale;
        float f = (col - start) / len;
        if (f >= 0.0f && f < 1.0f)
            Y = Y + (0.85f - Y) * vhs_smooth(f * 8.0f) * (1.0f - f * f);
    }

    VhsRGB o;
    o.r = vhs_fmax(Y + cr * keep, 0.0f);
    o.g = vhs_fmax(Y + cg * keep, 0.0f);
    o.b = vhs_fmax(Y + cb * keep, 0.0f);
    return o;
}

#endif // VHS_CORE_H
