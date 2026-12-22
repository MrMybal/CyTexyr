---
id: runtime
title: Runtime integration
description: Read exact byte ranges and schedule texture residency in a renderer.
section: Runtime
order: 5
revision: 2
---

## Read a texture {#read}

Link `CyTexyr::Runtime`. This layer does not depend on image codecs or encoders.

```cpp
#include <cytexyr/runtime/CytexReader.h>
#include <memory>
#include <vector>

cytexyr::Status readTail() {
    std::unique_ptr<cytexyr::FileReadSource> source;
    CYTEXYR_RETURN_IF_ERROR(cytexyr::FileReadSource::open("demo.cytex", source));
    cytexyr::CytexReader reader;
    CYTEXYR_RETURN_IF_ERROR(reader.open(*source));
    std::vector<std::uint8_t> tail;
    CYTEXYR_RETURN_IF_ERROR(reader.readMipTail(tail));
    // Upload/copy tail subresources here before these local objects are destroyed.
    return cytexyr::Status::success();
}
```

Opening reads the 64-byte header and directory in two requests. Reading the mip
tail takes one request. `asset()` describes dimensions, layers, format and byte
ranges. `tailSubresource(tail, layer, mip)` returns a view into a raw-codec tail;
the vector must outlive the view. `readMip` and `readSvtTile` return individual payloads.
`verifyContentHash()` reads the entire file, so keep it outside latency-sensitive loads.

## Supply files, memory or pak ranges {#sources}

`IReadSource` exposes `size()` and `read(offset, dst, bytes)`. Implement exact,
thread-safe reads and return `outOfRange` for invalid ranges. Keep the source
alive while a reader uses it. `MemoryReadSource` also borrows its buffer.

A pak adapter maps a local texture offset to `entryOffset + offset`. Store `.cytex`
entries without whole-entry compression and align their starts to 4 KiB to retain
independent aligned mip/tile reads. `CountingReadSource` measures the requests
when profiling an integration.

## Schedule mip residency {#streaming}

1. Open a texture, upload the contiguous tail and register its asset with `MipStreamer`.
2. Set the GPU memory budget. Use `computeDesiredMip` from projected size, then
   `setDesiredMip` with the texture handle and priority.
3. Call `update(loads, evictions)`. Fetch the byte ranges of each `MipLoadRequest`.
4. Upload a completed mip and call `onMipLoaded`; then lower the renderer's minimum LOD.
5. Before reusing evicted GPU storage, raise the minimum LOD to a resident level.

Report every load once, with `onMipLoaded` or `onMipLoadFailed`, even if the texture
was removed meanwhile: its handle is not given to another texture until then.

A fractional desired mip that hovers around an integer does not reload anything: a
mip is released once the desired level is `releaseMargin` (0.25) coarser. Integral
levels are applied as is. Under memory pressure, a mip is evicted only when that
makes enough room for the load.

The planner requests coarse levels before fine levels and preserves a contiguous
resident chain. It plans I/O and memory use; your application performs asynchronous
reads, GPU synchronization and upload completion handling.

## Connect the renderer {#renderer}

Map `PixelFormat` through `pixelFormatInfo(format).vkFormat` or `.dxgiFormat` as
appropriate. Payloads contain tightly packed, row-major blocks. Follow the asset's
color space and sRGB format, layers, mip count and cube face order.

Include `CyTexyrShared.slang` from `CyTexyr_SHADERS_DIR/cytexyr/` and add
`CyTexyr_SHARED_HEADERS_DIR` to the shader include path for SVT. Compile this
include in your own shader toolchain before using its helpers. The C++ structs
share their layouts with Slang; resource binding remains renderer-owned.
