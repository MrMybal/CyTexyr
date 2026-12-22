---
id: svt
title: Sparse Virtual Texturing
description: Bake bordered tiles and drive a feedback-based physical cache.
section: Runtime
parent: runtime
order: 7
revision: 2
---

## Bake tiled assets {#bake}

```sh
cytexyr_cli cook terrain.png terrain.cytex --svt 128 --svt-border 4 --wrap
```

Choose tile size 128 or 256 and border 4 or 8. Payload dimensions are
`(tileSize + 2 * border)` on each side. Borders copy neighboring texels at the same
mip, wrapping or clamping according to the asset setting. Levels larger than
the tile size are tiled; the remaining levels form the resident mip tail.
Use `.cytex` to preserve tile payloads and metadata.

## Allocate renderer resources {#resources}

Create a physical texture cache with `physicalTilesX * physicalTilesY` slots.
Each slot holds one bordered tile. Provide a separate regular texture for the
resident tail, a page-table buffer, `GpuSvtMipInfo` records and the 64-byte
`GpuSvtTextureDesc`. Obtain them through `SvtPageTable::pageEntries()`,
`mipInfos()` and `gpuDesc()` after initialization.

Page entries pack slot X (12 bits), slot Y (12), held mip (5) and residency (1).
A virtual page maps to its finest resident ancestor; when none exists, the
shader falls back to the tail.

## Frame loop {#frame-loop}

1. Produce packed GPU feedback with `svtMakeFeedbackWord`; clear unused words to `0xFFFFFFFF`.
2. Read feedback back to CPU, call `beginFrame()`, then `addFeedback(words)`.
3. Call `update(requests)` to allocate free or LRU slots, coarse mips first.
4. Read each request's `offset` / `storedSize`, and upload into its physical slot.
5. Call `onTileLoaded(request)` with the whole request after the payload is available
   to rendering; its `generation` lets a late request be ignored.
6. Collect `takeDirtyEntries()` and update the GPU page table.

`maxRequestsPerUpdate` limits scheduling per call. Pages wanted in the current
frame are not evicted. Include required synchronization between tile copies,
page-table changes and draws. Keep the resident tail available as fallback.

## Shader translation {#shader}

Compile `CyTexyrShared.slang` in your renderer and bind the resources above.
`svtComputeMipFromGradients` selects the virtual mip. `svtTranslate` returns a
physical UV and mapping state; sample the physical cache at mip 0 when mapped,
otherwise sample the tail at `lod - tiledMipCount`.

A coarser tile that stands in is addressed from its own origin, up to one texel into
its border. A shader that has its own copy of the translation must do the same.

Match filtering/anisotropy to the baked border width so sampling stays within
each slot. `SvtPageTable::translate` is a CPU mirror useful for integration
diagnostics. The example `SvtStreamingSimulation.cpp` demonstrates scheduling
with a simulated cache; GPU uploads and feedback rendering belong to your engine.
