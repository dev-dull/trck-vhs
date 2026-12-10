// trck-vhs: the Metal compute kernel. A thin wrapper only; the model is in
// VhsCore.h, which the build pastes in ahead of this file (after the Metal
// standard library), so nothing here is included by name.

kernel void VhsKernel(constant VhsParams& p   [[buffer(0)]],
                      const device float* from [[buffer(1)]],
                      const device float* to   [[buffer(2)]],
                      device float*       dst  [[buffer(3)]],
                      uint2 id [[thread_position_in_grid]])
{
    if (id.x >= (uint)p.width || id.y >= (uint)p.height)
        return;
    VhsRGB c = vhs_pixel(p, from, to, (int)id.x, (int)id.y);
    int i = ((int)id.y * p.width + (int)id.x) * 4;
    dst[i]     = c.r;
    dst[i + 1] = c.g;
    dst[i + 2] = c.b;
    dst[i + 3] = 1.0f;
}
