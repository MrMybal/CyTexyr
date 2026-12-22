---
id: troubleshooting
title: Troubleshooting
description: Diagnose build failures, incorrect colors, unsupported formats and streaming issues.
section: Reference
order: 9
revision: 2
---

## Build or package not found {#build}

If the Visual Studio generator is unavailable, install its C++ workload or select
the Ninja portable preset with a configured compiler environment. If `find_package`
fails, install CyTexyr first and point `CMAKE_PREFIX_PATH` at that installation.
Match architecture and build configuration; Debug libraries use a `d` postfix.
ARM64EC requires a separate implementation and is explicitly unsupported.

## Unsupported image or GPU format {#unsupported}

Check `Status::code()` and `message()`. An ASTC request needs the opt-in backend.
DDS cannot represent ASTC; use KTX2 or `.cytex`. KTX2 supercompression (Basis/Zstd)
is not read. BC2 and BC4/BC5 signed encoding are absent. PNG output is 8-bit;
use EXR for floating-point output. A readable format is not necessarily encodable.

## Dark mips, invalid normals or specular shimmer {#appearance}

Check source color tagging first. Albedo should use its real color space;
normals, masks and ORM must use `ColorSpace::data`. Linear filtering should happen
before transfer encoding. `resizeImage` called with a filter works on stored
values; the variant with a `MipSettings` works in linear light. A dark fringe
around premultiplied colors means they were weighted by alpha twice: turn
`alphaWeighting` off.

Set normal usage for vector-aware mips. BC5 requires shader reconstruction of Z.
For roughness shimmer, supply a matching-size Toksvig normal map and the correct
roughness channel. For shrinking foliage, match `alphaCutoff` to the renderer and
enable coverage preservation. Check cube face order and edge fixing for cubemap seams.

## Missing or stale streamed content {#streaming}

Keep the read source alive and validate exact ranges. Confirm that mip-tail data
is resident and that the renderer clamps its minimum LOD to the available chain.
Call `onMipLoaded` / `onTileLoaded` only after successful load/upload handling.
Do not reuse evicted storage while it is still visible to rendering.

For SVT, verify feedback texture slots, the `0xFFFFFFFF` empty value, bordered
slot dimensions, page-table uploads and resource barriers. Compare CPU
`translate` with the shader. Store pak entries without whole-file compression
and preserve their 4 KiB start alignment.

## Reader reports corrupt data {#corrupt}

Re-cook the original image, compare file sizes and run `verifyContentHash()` in a
diagnostic path. Confirm major version 1 and that transfer/storage preserved all
bytes. Custom payload codecs need a matching `ITileDecompressor`. Do not bypass
range validation to accept inconsistent files.

Report reproducible problems in the [issue tracker](https://github.com/MrMybal/CyTexyr/issues)
with build options, target platform, exact error and a small non-private sample.
