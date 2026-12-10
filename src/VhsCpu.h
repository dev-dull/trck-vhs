// trck-vhs: the whole frame on the CPU. The reference for the Metal path and
// the fallback when there is no GPU to hand. C++ only.

#ifndef VHS_CPU_H
#define VHS_CPU_H

#include <algorithm>
#include <thread>
#include <vector>

#include "VhsCore.h"

template <typename Fn>
inline void vhs_parallel_rows(int rows, Fn fn)
{
    int n = (int)std::thread::hardware_concurrency();
    n = std::max(1, std::min(n, rows));
    std::vector<std::thread> pool;
    for (int t = 0; t < n; ++t)
        pool.emplace_back([=] {
            for (int y = rows * t / n; y < rows * (t + 1) / n; ++y)
                fn(y);
        });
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

#endif // VHS_CPU_H
