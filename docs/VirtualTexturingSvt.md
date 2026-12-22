# Mip streaming and Sparse Virtual Texturing

## Classic textures: MipTail + range-streamed mips

* `CytexReader::open` = 2 reads (64 B header, directory). `readMipTail` = 1 read: every mip whose
  largest side is <= 64 (configurable) for every layer, contiguous -> the texture is always
  drawable.
* High mips are 4 KiB aligned, one range per (mip, layer): `readMip` = exactly one read of exactly
  `storedSize` bytes (tested with `CountingReadSource`: opening a 2048x1024 BC1 file and reading
  its tail touches 1976 bytes and never reaches mip 0).
* `MipStreamer` plans residency under a GPU byte budget: tails resident from `addTexture`, one
  level at a time coarse -> fine (contiguous chain, min-LOD clamp friendly), finest mips evicted
  first when the desired LOD becomes coarser, lower-priority textures evicted under pressure and
  only when that makes enough room.
  A mip is released once a fractional desired LOD is `releaseMargin` (0.25) past the level that needs
  it, so an LOD hovering around an integer does not read it again; under pressure such mips leave
  first. An integral LOD is applied as is, for hosts that have their own hysteresis.
  `MipLoadRequest::ranges` are the exact `.cytex` ranges to hand to `CyPakyr::ReadRange`.
  `computeDesiredMip(texW, texH, screenW, screenH)` gives the LOD from projected size.

## SVT baking

`TexCookSettings::svtTileSize = 128 | 256`, `svtBorder = 4 | 8`. Mips whose largest side exceeds
the tile size are cut into tiles of `(T + 2B)^2` texels; border texels are the neighbouring texels
of the same mip (clamped at the edge, wrapped for `MipWrap::wrap`), so hardware bilinear /
anisotropic filtering inside a slot never reads foreign data. The remaining mips form the
resident tail (uploaded as a small regular texture). Tiles are block-encoded independently
(parallel, deterministic) and stored 4 KiB aligned. Tiled mips are encoded only once:
`CookedTexture::image` receives a copy of the tile interiors, so it still holds every mip.

Guarantees tested: every border texel equals the clamped/wrapped virtual texel, adjacent tiles
agree on shared seams, tile interiors re-assemble to the classic block encoding bit for bit, the
SVT `.cytex` is identical for 1 or 8 cook threads.

## Runtime: `SvtPageTable`

```text
GPU (Cyveyl)                                   CPU (CyTexyr::Runtime)
 sample -> svtMakeFeedbackWord() -> R32 target -> addFeedback(words)    // decode, ancestors
 svtTranslate(uv, mip, desc, mipInfos, table)  <- update(requests)      // coarse first, LRU slots
   uses pageEntries() + mipInfos() + gpuDesc()   load range -> upload tile into slot
                                                 onTileLoaded(request)  // page entries rebuilt
                                                 takeDirtyEntries()     // partial upload list
```

* **Page entry** (32 bit): slot X (12) | slot Y (12) | held mip (5) | resident (1). Every virtual
  tile points at its finest resident ancestor; with none it is non-resident -> sample the tail.
* **Feedback**: packed 32-bit words (`svtPackFeedback`, `0xFFFFFFFF` = empty) or 16-byte
  `GpuSvtFeedbackEntry`; other texture slots are ignored.
* **Address in a coarser tile**: measured from the origin of the ancestor the entry names, not from the
  tile under the UV. In a mip of odd size the two differ now and then, and the lookup then falls up to
  one texel into the border of the slot, which holds the right value. `SvtPageTable::translate` and
  `svtTranslate` do the same; a shader of your own that translates addresses must do it too.
* **Scheduling**: wanted tiles (and their ancestors) of the current frame, coarsest mip first,
  `maxRequestsPerUpdate` per call.
* **Physical cache**: `physicalTilesX x physicalTilesY` slots of `(T + 2B)^2` texels. Free slots
  first, then LRU among tiles not wanted this frame; tiles wanted in the current frame are never
  evicted.
* `translate(u, v, mip)` is the CPU mirror of the shader function; the regression test streams real
  tiles into a simulated RGBA8 physical cache and checks 2000+ translated samples against the
  virtual texture: 0 mismatches.

## Shader side (`shaders/cytexyr/CyTexyrShared.slang`)

```slang
#include "GpuSvtDesc.h"            // -I ${CyTexyr_SHARED_HEADERS_DIR}
StructuredBuffer<GpuSvtMipInfo> gSvtMips;
StructuredBuffer<uint>          gSvtPages;
ConstantBuffer<GpuSvtTextureDesc> gSvt;

float lod = svtComputeMipFromGradients(ddx(uv), ddy(uv), gSvt);
SvtTranslation t = svtTranslate(uv, uint(lod), gSvt, gSvtMips, gSvtPages);
float4 c = t.mapped ? gPhysicalCache.SampleLevel(s, t.physicalUv, 0)
                    : gTail.SampleLevel(s, uv, lod - gSvt.tiledMipCount);
gFeedback[pixel] = svtMakeFeedbackWord(uv, uint(lod), slot, gSvt, gSvtMips);
```

Struct layouts are shared with C++ through `GpuCommon.h` macros and checked by `static_assert`
(16-byte alignment, sizes, offsets). `slangc` was not available on the development machine: the
Slang file is validated by `scripts/validate.py` when `slangc` is on `PATH`.
