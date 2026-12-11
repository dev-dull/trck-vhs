// trck-vhs: the Metal back end, as seen from plain C++.

#ifndef VHS_METAL_KERNELS_H
#define VHS_METAL_KERNELS_H

#include <string>

#include "VhsCore.h"

// Render one frame on the host's command queue. The buffers are the host's
// id<MTLBuffer> handles (four floats per pixel). The work is committed, not
// waited for, which is what the host expects. Returns false and fills `err`
// if anything could not be set up, in which case nothing was queued.
bool VhsRenderMetal(void* commandQueue, const VhsParams& p,
                    void* fromBuffer, void* toBuffer, void* dstBuffer, std::string& err);

// The same kernel on the default device, with ordinary memory in and out.
// For the command-line tool and its tests.
bool VhsRenderMetalStandalone(const VhsParams& p, const float* from, const float* to,
                              float* dst, std::string& err);

#endif // VHS_METAL_KERNELS_H
