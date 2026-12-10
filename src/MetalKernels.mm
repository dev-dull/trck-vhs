// trck-vhs: the Metal back end. Compiled with ARC.
//
// One pass, one kernel. Its source is VhsCore.h and VhsKernels.metal,
// embedded by the build as VhsMetalSource.h and compiled the first time a
// device is seen.

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "MetalKernels.h"
#include "VhsMetalSource.h"         // generated: kVhsMetalSource, kVhsMetalSource_len

namespace {

struct Pipeline
{
    id<MTLDevice> device;
    id<MTLComputePipelineState> state;
};

std::mutex gMutex;
std::vector<Pipeline> gPipelines;

id<MTLComputePipelineState> pipelineFor(id<MTLDevice> device, std::string& err)
{
    std::lock_guard<std::mutex> lock(gMutex);
    for (const Pipeline& p : gPipelines)
        if (p.device == device) return p.state;

    NSString* body = [[NSString alloc] initWithBytes:kVhsMetalSource
                                              length:kVhsMetalSource_len
                                            encoding:NSUTF8StringEncoding];
    NSString* source = [@"#include <metal_stdlib>\nusing namespace metal;\n"
                        stringByAppendingString:body];
    NSError* e = nil;
    id<MTLLibrary> lib = [device newLibraryWithSource:source
                                              options:[MTLCompileOptions new]
                                                error:&e];
    if (!lib)
    {
        err = std::string("kernel compile: ") + (e ? e.localizedDescription.UTF8String : "?");
        return nil;
    }
    id<MTLFunction> fn = [lib newFunctionWithName:@"VhsKernel"];
    if (!fn)
    {
        err = "kernel not found: VhsKernel";
        return nil;
    }
    id<MTLComputePipelineState> ps = [device newComputePipelineStateWithFunction:fn error:&e];
    if (!ps)
    {
        err = std::string("pipeline: ") + (e ? e.localizedDescription.UTF8String : "?");
        return nil;
    }
    gPipelines.push_back({ device, ps });
    return ps;
}

bool render(id<MTLCommandQueue> queue, const VhsParams& p, id<MTLBuffer> from,
            id<MTLBuffer> to, id<MTLBuffer> dst, bool wait, std::string& err)
{
    const int W = p.width, H = p.height;
    if (W < 1 || H < 1)
    {
        err = "empty frame";
        return false;
    }
    if (!from || !to || !dst)
    {
        err = "missing buffer";
        return false;
    }
    if (dst.length < (NSUInteger)W * H * 4 * sizeof(float)
        || from.length < (NSUInteger)p.fromW * p.fromH * 4 * sizeof(float)
        || to.length < (NSUInteger)p.toW * p.toH * 4 * sizeof(float))
    {
        err = "host buffer smaller than the frame";
        return false;
    }

    id<MTLComputePipelineState> ps = pipelineFor(queue.device, err);
    if (!ps)
        return false;

    // either can come back nil, and messages to nil do nothing: without
    // these checks the host would be told the frame was written when it wasn't
    id<MTLCommandBuffer> cb = [queue commandBuffer];
    if (!cb)
    {
        err = "command buffer unavailable";
        return false;
    }
    cb.label = @"trck-vhs";
    id<MTLComputeCommandEncoder> enc = [cb computeCommandEncoder];
    if (!enc)
    {
        err = "compute encoder unavailable";
        return false;
    }
    [enc setComputePipelineState:ps];
    [enc setBytes:&p length:sizeof(p) atIndex:0];
    [enc setBuffer:from offset:0 atIndex:1];
    [enc setBuffer:to offset:0 atIndex:2];
    [enc setBuffer:dst offset:0 atIndex:3];
    const NSUInteger tw = ps.threadExecutionWidth;
    const NSUInteger th = MAX((NSUInteger)1, ps.maxTotalThreadsPerThreadgroup / tw);
    [enc dispatchThreadgroups:MTLSizeMake(((NSUInteger)W + tw - 1) / tw,
                                          ((NSUInteger)H + th - 1) / th, 1)
        threadsPerThreadgroup:MTLSizeMake(tw, th, 1)];
    [enc endEncoding];
    [cb commit];
    if (wait)
    {
        [cb waitUntilCompleted];
        if (cb.status != MTLCommandBufferStatusCompleted)
        {
            err = std::string("command buffer failed: ")
                + (cb.error ? cb.error.localizedDescription.UTF8String : "?");
            return false;
        }
    }
    return true;
}

} // namespace

bool VhsRenderMetal(void* commandQueue, const VhsParams& p, void* fromBuffer,
                    void* toBuffer, void* dstBuffer, std::string& err)
{
    @autoreleasepool
    {
        if (!commandQueue)
        {
            err = "no command queue";
            return false;
        }
        return render((__bridge id<MTLCommandQueue>)commandQueue, p,
                      (__bridge id<MTLBuffer>)fromBuffer,
                      (__bridge id<MTLBuffer>)toBuffer,
                      (__bridge id<MTLBuffer>)dstBuffer, false, err);
    }
}

bool VhsRenderMetalStandalone(const VhsParams& p, const float* from, const float* to,
                              float* dst, std::string& err)
{
    @autoreleasepool
    {
        id<MTLDevice> device = MTLCreateSystemDefaultDevice();
        if (!device)
        {
            err = "no Metal device";
            return false;
        }
        id<MTLCommandQueue> queue = [device newCommandQueue];
        const NSUInteger outLen = (NSUInteger)p.width * p.height * 4 * sizeof(float);
        id<MTLBuffer> out = [device newBufferWithLength:outLen options:MTLResourceStorageModeShared];
        id<MTLBuffer> a = [device newBufferWithBytes:from
                                              length:(NSUInteger)p.fromW * p.fromH * 4 * sizeof(float)
                                             options:MTLResourceStorageModeShared];
        id<MTLBuffer> b = [device newBufferWithBytes:to
                                              length:(NSUInteger)p.toW * p.toH * 4 * sizeof(float)
                                             options:MTLResourceStorageModeShared];
        if (!queue || !out || !a || !b)
        {
            err = "could not allocate buffers";
            return false;
        }
        if (!render(queue, p, a, b, out, true, err))
            return false;
        memcpy(dst, out.contents, outLen);
        return true;
    }
}
