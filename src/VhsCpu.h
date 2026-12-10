// trck-vhs: the whole frame on the CPU. The reference for the Metal path and
// the fallback when there is no GPU to hand. C++ only.

#ifndef VHS_CPU_H
#define VHS_CPU_H

#include <algorithm>
#include <cstring>
#include <thread>
#include <vector>

#include "VhsCore.h"

template <typename Fn>
inline void vhs_parallel_rows(int rows, Fn fn)
{
    int n = (int)std::thread::hardware_concurrency();
    n = std::max(1, std::min(n, rows));
    std::vector<std::thread> pool;
    try
    {
        pool.reserve((size_t)n);
        for (int t = 0; t < n; ++t)
            pool.emplace_back([=] {
                for (int y = rows * t / n; y < rows * (t + 1) / n; ++y)
                    fn(y);
            });
    }
    catch (...)
    {
        // a joinable thread destroyed during unwinding would terminate the
        // host, so wait for the ones that did start before passing it on
        for (auto& th : pool)
            th.join();
        throw;
    }
    for (auto& th : pool)
        th.join();
}

// from: fromW x fromH RGBA float, to: toW x toH RGBA float,
// dst: width x height RGBA float.
inline void vhs_render_cpu(const VhsParams& p, const float* from, const float* to, float* dst)
{
    vhs_parallel_rows(p.height, [&](int y) {
        for (int x = 0; x < p.width; ++x)
        {
            VhsRGB c = vhs_pixel(p, from, to, x, y);
            float* o = &dst[((size_t)y * p.width + x) * 4];
            o[0] = c.r; o[1] = c.g; o[2] = c.b; o[3] = 1.0f;
        }
    });
}

// The same, for images as a host lays them out: `data` points at the first
// row in memory and each row is `rowBytes` on from the one before, which may
// be more than the pixels need, or negative. Rows that are not tightly packed
// are copied into packed buffers around the render, keeping their order.
struct VhsImageRef
{
    const void* data;
    long        rowBytes;
    int         width, height;
};

inline const float* vhs_packed(const VhsImageRef& img, std::vector<float>& store)
{
    const long tight = (long)img.width * 4 * (long)sizeof(float);
    if (img.rowBytes == tight)
        return static_cast<const float*>(img.data);
    store.resize((size_t)img.width * img.height * 4);
    for (int r = 0; r < img.height; ++r)
        memcpy(&store[(size_t)r * img.width * 4],
               static_cast<const char*>(img.data) + (long)r * img.rowBytes, (size_t)tight);
    return store.data();
}

inline void vhs_render_cpu_strided(const VhsParams& p, const VhsImageRef& from,
                                   const VhsImageRef& to, void* dst, long dstRowBytes)
{
    std::vector<float> a, b, out;
    const float* fa = vhs_packed(from, a);
    const float* fb = vhs_packed(to, b);
    const long tight = (long)p.width * 4 * (long)sizeof(float);
    if (dstRowBytes == tight)
    {
        vhs_render_cpu(p, fa, fb, static_cast<float*>(dst));
        return;
    }
    out.resize((size_t)p.width * p.height * 4);
    vhs_render_cpu(p, fa, fb, out.data());
    for (int r = 0; r < p.height; ++r)
        memcpy(static_cast<char*>(dst) + (long)r * dstRowBytes,
               &out[(size_t)r * p.width * 4], (size_t)tight);
}

#endif // VHS_CPU_H
